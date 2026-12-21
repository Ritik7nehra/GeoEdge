#!/usr/bin/env python3
"""Build the Lambda packages Terraform deploys: build/lambda/alert_handler.zip and build/lambda/api.zip.

Each zip holds its handler module and cloud/lambda/common/alertstore.py at the top level. Entries are sorted and carry a
fixed timestamp and mode, so the same sources always give the same bytes (and so the same Terraform source_code_hash).
Needs only the standard library; boto3 is part of the Lambda Python runtime and is not packaged.

  python3 cloud/scripts/build_lambda.py [--out build/lambda]
"""
import argparse
import hashlib
import sys
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
LAMBDA = ROOT / "cloud" / "lambda"
PACKAGES = {
    "alert_handler": [LAMBDA / "alert_handler" / "alert_handler.py", LAMBDA / "common" / "alertstore.py"],
    "api": [LAMBDA / "api" / "api_handler.py", LAMBDA / "common" / "alertstore.py"],
}
FIXED_TIME = (2024, 1, 1, 0, 0, 0)


def build(name, files, out_dir):
    path = out_dir / f"{name}.zip"
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
        for f in sorted(files, key=lambda p: p.name):
            info = zipfile.ZipInfo(f.name, FIXED_TIME)
            info.external_attr = 0o644 << 16
            info.compress_type = zipfile.ZIP_DEFLATED
            z.writestr(info, f.read_bytes())
    return path


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--out", default=str(ROOT / "build" / "lambda"))
    args = p.parse_args(argv)
    out = Path(args.out)
    out.mkdir(parents=True, exist_ok=True)
    for name, files in PACKAGES.items():
        missing = [f for f in files if not f.exists()]
        if missing:
            sys.exit(f"missing source file(s): {missing}")
        path = build(name, files, out)
        print(f"{path}  {path.stat().st_size} bytes  sha256 {hashlib.sha256(path.read_bytes()).hexdigest()[:16]}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
