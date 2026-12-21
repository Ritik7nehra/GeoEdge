import os
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BINARY = Path(os.environ.get("GEOEDGE_BIN", ROOT / "build" / "geoedge"))
sys.path.insert(0, str(ROOT / "cloud" / "fleet"))
sys.path.insert(0, str(ROOT / "cloud" / "scripts"))
