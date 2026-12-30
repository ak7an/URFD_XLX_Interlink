#!/usr/bin/env python3
"""Validate optional YSF VD2 configuration using a synthetic example config."""

from pathlib import Path
import subprocess
import tempfile


root = Path(__file__).resolve().parents[1]
example = (root / "config/urfd.ini").read_text()
example = example.replace("Callsign = URF???", "Callsign = URF123")
example = example.replace("# IPv4External = 4.3.2.1", "IPv4External = 4.3.2.1")
setting = "NativeVD2Preservation = false"
assert setting in example

for label, replacement, valid in (
    ("omitted", "", True),
    ("false", setting, True),
    ("true", "NativeVD2Preservation = true", True),
    ("invalid", "NativeVD2Preservation = perhaps", False),
):
    with tempfile.TemporaryDirectory(prefix="ysf-vd2-config-") as directory:
        path = Path(directory) / "urfd.ini"
        path.write_text(example.replace(setting, replacement))
        result = subprocess.run(
            [str(root / "reflector/inicheck"), "-q", str(path)],
            capture_output=True,
            text=True,
            check=False,
        )
        if (result.returncode == 0) != valid:
            raise AssertionError(f"{label}: unexpected validation result: {result.stderr}")
        if not valid and "NativeVD2Preservation must be true or false" not in result.stderr:
            raise AssertionError(f"{label}: expected error missing: {result.stderr}")

print("PASS: YSF VD2 configuration validation")
