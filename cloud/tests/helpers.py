import os
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BINARY = Path(os.environ.get("GEOEDGE_BIN", ROOT / "build" / "geoedge"))
sys.path.insert(0, str(ROOT / "cloud" / "fleet"))
sys.path.insert(0, str(ROOT / "cloud" / "scripts"))
sys.path.insert(0, str(ROOT / "data" / "dq"))
for sub in ("common", "alert_handler", "api"):
    sys.path.insert(0, str(ROOT / "cloud" / "lambda" / sub))


def load_yaml_docs(path):
    """All documents of a YAML file, as Python objects. Uses PyYAML (cloud/tests/requirements.txt); on a machine
    without it, falls back to Ruby's parser (macOS ships Ruby). Returns None if neither is available."""
    import json
    import shutil
    import subprocess
    try:
        import yaml
        with open(path, encoding="utf-8") as f:
            return [d for d in yaml.safe_load_all(f) if d is not None]
    except ImportError:
        pass
    ruby = shutil.which("ruby")
    if not ruby:
        return None
    out = subprocess.run([ruby, "-ryaml", "-rjson", "-e", "puts JSON.generate(YAML.load_stream(File.read(ARGV[0])).compact)", str(path)],
                         capture_output=True, text=True, check=True)
    return json.loads(out.stdout)
