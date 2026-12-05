#!/usr/bin/env python3
"""Fit AMR14095 coordinate bounds from labeled single-finger captures."""

import argparse
import json
from dataclasses import asdict, dataclass
from pathlib import Path
from statistics import median


LOGICAL_MAX = (1818, 1234)


@dataclass(frozen=True)
class Bounds:
    x_min: int
    x_max: int
    y_min: int
    y_max: int

    def __post_init__(self):
        for low, high, limit in ((self.x_min, self.x_max, LOGICAL_MAX[0]),
                                 (self.y_min, self.y_max, LOGICAL_MAX[1])):
            if type(low) is not int or type(high) is not int or not 0 <= low < high <= limit:
                raise ValueError("each axis needs ordered integer bounds within the HID range")

    @classmethod
    def load(cls, path: Path):
        profile = json.loads(path.read_text())
        if not isinstance(profile, dict) or profile.get("version") != 1:
            raise ValueError("unsupported calibration profile version")
        try:
            return cls(**profile["bounds"])
        except (KeyError, TypeError) as exc:
            raise ValueError("calibration profile is missing valid bounds") from exc

    def normalize(self, x: float, y: float) -> tuple[float, float]:
        def scale(raw, low, high):
            return min(1.0, max(0.0, (raw - low) / (high - low)))

        return scale(x, self.x_min, self.x_max), scale(y, self.y_min, self.y_max)


def single_finger(report):
    if report.get("type") != "touchpad" or report.get("unexpected_length"):
        return None
    active = [contact for contact in report["contacts"] if contact["tip"]]
    if report["contact_count"] != 1 or report["button"] or len(active) != 1:
        return None
    contact = active[0]
    x, y = contact["x"], contact["y"]
    if contact["confidence"] and 0 <= x <= LOGICAL_MAX[0] and 0 <= y <= LOGICAL_MAX[1]:
        return x, y
    return None


def fit_edge(reports, axis: int, high: bool):
    other_max = LOGICAL_MAX[1 - axis]
    # Keep the middle two thirds of the edge to exclude the corners.
    points = set()
    for report in reports:
        point = single_finger(report)
        if point is not None and other_max / 6 <= point[1 - axis] <= 5 * other_max / 6:
            points.add(point)
    if len(points) < 3:
        raise ValueError(f"need at least 3 distinct positions along the edge, got {len(points)}")
    values = sorted((point[axis] for point in points), reverse=high)
    # Use the outermost quarter, with at least three values to resist isolated outliers.
    outer = values[:max(3, (len(values) + 3) // 4)]
    estimate = round(median(outer))
    axis_max = LOGICAL_MAX[axis]
    distance = axis_max - estimate if high else estimate
    if distance > axis_max / 4:
        raise ValueError(f"estimate {estimate} is too far from the expected edge")
    return estimate, {"distinct_positions": len(points), "outer_samples": outer,
                      "observed_range": [min(values), max(values)]}


def center_check(reports, bounds: Bounds):
    holds = []
    current = []
    for report in reports:
        if report.get("type") != "touchpad":
            continue
        point = single_finger(report)
        if point is not None:
            current.append(point)
        elif current:
            holds.append(current)
            current = []
    if current:
        holds.append(current)
    if not holds:
        raise ValueError("center capture contains no valid single-finger samples")

    # Weight each captured contact equally regardless of how long it was held.
    centers = [(median(x), median(y)) for x, y in (zip(*hold) for hold in holds)]
    raw_x, raw_y = (median(axis) for axis in zip(*centers))
    x, y = bounds.normalize(raw_x, raw_y)
    return {"samples": sum(map(len, holds)), "raw": [raw_x, raw_y],
            "normalized": [x, y], "offset_from_center": [x - 0.5, y - 0.5],
            "holds": [{"samples": len(hold), "raw": point,
                       "normalized": bounds.normalize(*point)}
                      for hold, point in zip(holds, centers)]}


def main() -> int:
    if __package__:
        from .decode_touch import decode_log
    else:
        from decode_touch import decode_log

    parser = argparse.ArgumentParser(description=__doc__)
    edges = (("left", 0, False), ("right", 0, True), ("top", 1, False), ("bottom", 1, True))
    for name, _, _ in edges:
        parser.add_argument(f"--{name}", type=Path, nargs="+", required=True, metavar="LOG")
    parser.add_argument("--center", type=Path, help="independent validation log")
    args = parser.parse_args()

    try:
        estimates, evidence = [], {}
        for name, axis, high in edges:
            paths = getattr(args, name)
            try:
                estimate, statistics = fit_edge((report for path in paths
                                                for report in decode_log(path)), axis, high)
            except ValueError as exc:
                raise ValueError(f"{name}: {exc}") from exc
            estimates.append(estimate)
            evidence[name] = {"logs": [str(path) for path in paths], **statistics}
        bounds = Bounds(*estimates)
        profile = {"version": 1, "bounds": asdict(bounds), "edges": evidence}
        if args.center:
            profile["center_check"] = {"log": str(args.center),
                                       **center_check(decode_log(args.center), bounds)}
    except (OSError, ValueError) as exc:
        parser.error(str(exc))

    print(json.dumps(profile, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
