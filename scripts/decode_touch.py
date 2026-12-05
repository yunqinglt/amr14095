#!/usr/bin/env python3
"""Decode CST128-A I2C-HID input from an OpenOCD snapshot or raw hex."""

import argparse
import json
import re
from pathlib import Path


REPORT_LENGTHS = {0x01: 6, 0x04: 27}
SLOT_LINE = re.compile(r"SLOT (\d+) \{([^}]*)\}")
TICKS_LINE = re.compile(r"CAPTURE_TICKS_8MHZ \{([^}]*)\}")


def decode(frame: bytes) -> dict:
    if len(frame) < 2:
        raise ValueError("missing the two-byte I2C-HID length")
    length = int.from_bytes(frame[:2], "little")
    if length == 0 and len(frame) in (2, 27):
        return {"type": "reset"}
    if len(frame) == 27 and frame == b"\xa5" * 27:
        return {"type": "padding"}
    if len(frame) < 3 or frame[2] not in REPORT_LENGTHS:
        raise ValueError("missing or unknown input report ID")

    report_id = frame[2]
    expected = REPORT_LENGTHS[report_id]
    if len(frame) not in (expected, 27):
        raise ValueError(f"report 0x{report_id:02x} requires {expected} bytes")
    if 3 <= length <= 27 and length != expected:
        raise ValueError(f"length header {length} disagrees with report ID 0x{report_id:02x}")
    result = {"report_id": report_id, "length_header": length}
    if length != expected:
        result["unexpected_length"] = True

    if report_id == 0x01:
        result.update(
            type="mouse",
            left_button=bool(frame[3] & 1),
            right_button=bool(frame[3] & 2),
            dx=int.from_bytes(frame[4:5], signed=True, byteorder="little"),
            dy=int.from_bytes(frame[5:6], signed=True, byteorder="little"),
        )
        return result

    contacts = []
    for slot, offset in enumerate(range(3, 23, 5)):
        flags = frame[offset]
        contacts.append({
            "slot": slot,
            "confidence": bool(flags & 1),
            "tip": bool(flags & 2),
            "id": (flags >> 2) & 7,
            "x": int.from_bytes(frame[offset + 1:offset + 3], "little"),
            "y": int.from_bytes(frame[offset + 3:offset + 5], "little"),
        })
    result.update(
        type="touchpad",
        scan_time_100us=int.from_bytes(frame[23:25], "little"),
        contact_count=frame[25],
        button=bool(frame[26] & 1),
        contacts=contacts,
    )
    return result


def decode_log(path: Path):
    lines = path.read_text().splitlines()
    ticks = None
    for line in lines:
        match = TICKS_LINE.fullmatch(line.strip())
        if match:
            ticks = [int(value, 0) for value in match[1].split()]
            break
    for line in lines:
        match = SLOT_LINE.fullmatch(line.strip())
        if not match:
            continue
        index, data = match.groups()
        record = bytes(int(value, 0) for value in data.split())
        if len(record) != 28 or record[0] not in (0, 6, 27):
            raise ValueError(f"invalid capture slot {index}")
        result = {"capture": int(index), **decode(record[1:1 + record[0]] if record[0] else b"\0\0")}
        if ticks is not None:
            slot = int(index) % 128
            if slot >= len(ticks):
                raise ValueError(f"missing timestamp for capture slot {index}")
            result["ticks_8mhz"] = ticks[slot]
        yield result


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    inputs = parser.add_mutually_exclusive_group(required=True)
    inputs.add_argument("--log", type=Path, help="OpenOCD amr_snapshot output")
    inputs.add_argument("--hex", help="input bytes including the length header and report ID")
    parser.add_argument("--calibration", type=Path, help="add normalized coordinates for active tips")
    parser.add_argument("--buttons", type=Path, help="classify clicks in a timed touchpad capture")
    args = parser.parse_args()
    try:
        results = list(decode_log(args.log)) if args.log else [decode(bytes.fromhex(args.hex))]
        if args.buttons:
            if __package__:
                from .button_calibration import ButtonProfile, ClickClassifier
            else:
                from button_calibration import ButtonProfile, ClickClassifier
            classifier = ClickClassifier(ButtonProfile.load(args.buttons))
            for report in results:
                event = classifier.update(report)
                if report["type"] == "touchpad":
                    report["button_side"] = classifier.side
                if event:
                    report["button_event"] = {"side": event[0], "action": event[1]}
        if args.calibration:
            if __package__:
                from .touch_calibration import Bounds
            else:
                from touch_calibration import Bounds
            bounds = Bounds.load(args.calibration)
            for report in results:
                for contact in report.get("contacts", ()):
                    if contact["tip"]:
                        contact["x_norm"], contact["y_norm"] = bounds.normalize(contact["x"], contact["y"])
    except (OSError, ValueError) as exc:
        parser.error(str(exc))
    print(json.dumps(results, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
