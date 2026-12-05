#!/usr/bin/env python3
"""Calibrate and classify AMR14095 clicks from timed HID reports."""

import argparse
import json
from dataclasses import asdict, dataclass
from pathlib import Path
from statistics import median

if __package__:
    from .touch_calibration import LOGICAL_MAX, Bounds
else:
    from touch_calibration import LOGICAL_MAX, Bounds


def elapsed_ms(now, then):
    return ((now - then) & 0xffffffff) / 8000


def contact_points(report):
    # A Tip Switch release can carry the last reliable position.
    contacts = [contact for contact in report["contacts"] if contact["confidence"]]
    if len(contacts) != report["contact_count"]:
        return []
    points = [(contact["x"], contact["y"]) for contact in contacts]
    if any(not (0 <= x <= LOGICAL_MAX[0] and 0 <= y <= LOGICAL_MAX[1]) for x, y in points):
        return []
    return points


@dataclass(frozen=True)
class ButtonProfile:
    split_x: int
    deadband_x: int
    min_y: int
    lookback_ms: int
    pending_ms: int

    def __post_init__(self):
        if any(type(value) is not int for value in asdict(self).values()):
            raise ValueError("button parameters must be integers")
        if not (0 <= self.deadband_x < min(self.split_x, LOGICAL_MAX[0] - self.split_x)
                and 0 <= self.min_y <= LOGICAL_MAX[1]
                and 0 < self.lookback_ms <= 2000 and 0 <= self.pending_ms <= 500):
            raise ValueError("button parameters are out of range")

    @classmethod
    def load(cls, path):
        document = json.loads(path.read_text())
        if not isinstance(document, dict) or document.get("version") != 1:
            raise ValueError("unsupported button calibration profile version")
        try:
            return cls(**document["buttons"])
        except (KeyError, TypeError) as exc:
            raise ValueError("button calibration profile is missing valid parameters") from exc

    def side(self, points):
        if not points or any(y < self.min_y for _, y in points):
            return None
        if all(x < self.split_x - self.deadband_x for x, _ in points):
            return "left"
        if all(x > self.split_x + self.deadband_x for x, _ in points):
            return "right"
        return None


class ClickClassifier:
    def __init__(self, profile):
        self.profile = profile
        self.recent = None
        self.pressed = False
        self.pending_since = None
        self.side = None

    def update(self, report):
        if report["type"] == "reset":
            event = (self.side, "up") if self.side else None
            self.__init__(self.profile)
            return event
        if report["type"] != "touchpad" or report.get("unexpected_length"):
            return None
        ticks = report.get("ticks_8mhz")
        if ticks is None:
            raise ValueError("button classification requires a timed OpenOCD capture")
        points = contact_points(report)
        has_contacts = report["contact_count"] > 0
        if not report["button"]:
            event = (self.side, "up") if self.side else None
            self.pressed = False
            self.pending_since = None
            self.side = None
            if has_contacts:
                # Even unusable coordinates replace an older sample on another side.
                self.recent = (ticks, self.profile.side(points))
            return event

        if not self.pressed:
            self.pressed = True
            if has_contacts:
                self.side = self.profile.side(points)
            elif self.recent and elapsed_ms(ticks, self.recent[0]) <= self.profile.lookback_ms:
                self.side = self.recent[1]
            if not self.side and not has_contacts:
                self.pending_since = ticks
            self.recent = None
            if self.side:
                return self.side, "down"
        elif self.pending_since is not None:
            if elapsed_ms(ticks, self.pending_since) > self.profile.pending_ms:
                self.pending_since = None
            elif has_contacts:
                self.pending_since = None
                self.side = self.profile.side(points)
                if self.side:
                    return self.side, "down"
        return None


def press_samples(reports):
    # Calibrate from observed rising edges and single-finger positions only.
    recent = None
    pressed = None
    for report in reports:
        if report["type"] != "touchpad" or report.get("unexpected_length"):
            continue
        ticks = report.get("ticks_8mhz")
        if ticks is None:
            raise ValueError("button calibration requires timed OpenOCD captures")
        points = contact_points(report)
        if not report["button"]:
            if report["contact_count"]:
                recent = (ticks, points[0]) if len(points) == 1 else None
        elif not pressed:
            if pressed is False and len(points) == 1:
                yield {"capture": report["capture"], "raw": points[0], "age_ms": 0.0}
            elif pressed is False and report["contact_count"] == 0 and recent:
                age = elapsed_ms(ticks, recent[0])
                if age <= 1500:
                    yield {"capture": report["capture"], "raw": recent[1], "age_ms": round(age, 2)}
            recent = None
        pressed = report["button"]


def main():
    if __package__:
        from .decode_touch import decode_log
    else:
        from decode_touch import decode_log

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--coordinates", required=True, type=Path, help="calibrated coordinate profile")
    parser.add_argument("--left", required=True, type=Path)
    parser.add_argument("--right", required=True, type=Path)
    args = parser.parse_args()
    try:
        bounds = Bounds.load(args.coordinates)
        left = list(press_samples(decode_log(args.left)))
        right = list(press_samples(decode_log(args.right)))
        if not left or not right:
            raise ValueError("need at least one press with a recent position on each side")
        width = bounds.x_max - bounds.x_min
        height = bounds.y_max - bounds.y_min
        split = round((median(s["raw"][0] for s in left) + median(s["raw"][0] for s in right)) / 2)
        min_y = max(bounds.y_min, round(min(s["raw"][1] for s in left + right) - height * 0.1))
        age = max(s["age_ms"] for s in left + right)
        lookback = min(2000, (int(age + 300) // 250 + 1) * 250)
        profile = ButtonProfile(split, round(width * 0.02), min_y, lookback, 150)
        for side, samples in (("left", left), ("right", right)):
            if any(profile.side([sample["raw"]]) != side for sample in samples):
                raise ValueError("left and right samples overlap around the split")
    except (OSError, ValueError) as exc:
        parser.error(str(exc))

    print(json.dumps({"version": 1, "buttons": asdict(profile),
                      "left": {"log": str(args.left), "samples": left},
                      "right": {"log": str(args.right), "samples": right}}, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
