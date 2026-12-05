#!/usr/bin/env python3
"""Generate the firmware constants from the measured button profile."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from scripts.button_calibration import ButtonProfile

profile = ButtonProfile.load(Path(sys.argv[1]))
for key, value in vars(profile).items():
    print(f"#define AMR_{key.upper()} {value}")
