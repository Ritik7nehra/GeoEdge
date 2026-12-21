"""Shared set-up for the drill scripts: import paths and the real geoedge binary."""
import os
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
for sub in ("cloud/fleet", "cloud/lambda/common", "cloud/lambda/alert_handler", "cloud/lambda/api", "cloud/tests"):
    sys.path.insert(0, str(ROOT / sub))
BINARY = Path(os.environ.get("GEOEDGE_BIN", ROOT / "build" / "geoedge"))
if not BINARY.exists():
    sys.exit(f"build the binary first (make): {BINARY}")
