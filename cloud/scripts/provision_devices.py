#!/usr/bin/env python3
"""Create (or remove) one X.509 certificate per virtual device in AWS IoT Core.

Terraform creates the IoT "things" and the policy. Certificates are made here, not in Terraform, so that private keys
never enter the Terraform state file.

  python3 cloud/scripts/provision_devices.py create  --policy geoedge-dev-device --things arm-0001 arm-0002 --out certs/
  python3 cloud/scripts/provision_devices.py create  --policy geoedge-dev-device --from-terraform cloud/terraform --out certs/
  python3 cloud/scripts/provision_devices.py destroy --things arm-0001 arm-0002        # before `terraform destroy`

Needs boto3 and AWS credentials for the account (see docs/CLOUD.md). Private keys are written with mode 600 into
<out>/<thing>/key.pem next to cert.pem; <out> is git-ignored. Nothing is printed except file names.
"""
import argparse
import json
import os
import re
import subprocess
import sys
import urllib.request
from pathlib import Path

THING_RE = re.compile(r"^[A-Za-z0-9_-]{1,64}$")
ROOT_CA_URL = "https://www.amazontrust.com/repository/AmazonRootCA1.pem"


def write_private(path: Path, text: str):
    fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)  # fails if it exists: never overwrite a key silently
    with os.fdopen(fd, "w", encoding="utf-8") as f:
        f.write(text)


def create(iot, things, policy, out: Path):
    """One certificate per thing, attached to the thing and to the device policy."""
    made = []
    for thing in things:
        if not THING_RE.match(thing):
            raise ValueError(f"bad thing name {thing!r}")
        d = out / thing
        if (d / "key.pem").exists():
            print(f"skip {thing}: {d / 'key.pem'} already exists")
            continue
        d.mkdir(parents=True, exist_ok=True)
        res = iot.create_keys_and_certificate(setAsActive=True)
        arn = res["certificateArn"]
        iot.attach_policy(policyName=policy, target=arn)
        iot.attach_thing_principal(thingName=thing, principal=arn)
        write_private(d / "key.pem", res["keyPair"]["PrivateKey"])
        (d / "cert.pem").write_text(res["certificatePem"], encoding="utf-8")
        made.append(thing)
        print(f"created {d / 'cert.pem'}")
    return made


def destroy(iot, things):
    """Detach and delete every certificate of each thing, so that `terraform destroy` can remove the thing."""
    for thing in things:
        principals = iot.list_thing_principals(thingName=thing).get("principals", [])
        for arn in principals:
            cert_id = arn.rsplit("/", 1)[-1]
            iot.detach_thing_principal(thingName=thing, principal=arn)
            for pol in iot.list_attached_policies(target=arn).get("policies", []):
                iot.detach_policy(policyName=pol["policyName"], target=arn)
            iot.update_certificate(certificateId=cert_id, newStatus="INACTIVE")
            iot.delete_certificate(certificateId=cert_id)
            print(f"deleted certificate {cert_id} of {thing}")


def things_from_terraform(tf_dir):
    out = subprocess.run(["terraform", f"-chdir={tf_dir}", "output", "-json", "thing_names"], check=True, capture_output=True, text=True)
    names = json.loads(out.stdout)
    if not isinstance(names, list):
        raise ValueError("terraform output thing_names is not a list")
    return names


def fetch_root_ca(out: Path):
    target = out / "AmazonRootCA1.pem"
    if not target.exists():
        with urllib.request.urlopen(ROOT_CA_URL, timeout=20) as r:  # noqa: S310 - fixed https URL
            target.write_bytes(r.read())
        print(f"wrote {target}")


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("action", choices=["create", "destroy"])
    p.add_argument("--things", nargs="*", default=[])
    p.add_argument("--from-terraform", metavar="DIR", help="read thing names from `terraform output thing_names` in DIR")
    p.add_argument("--policy", help="IoT policy name (terraform output device_policy)")
    p.add_argument("--out", default="certs")
    p.add_argument("--region", default=None)
    p.add_argument("--fetch-root-ca", action="store_true", help="also download AmazonRootCA1.pem from amazontrust.com")
    args = p.parse_args(argv)
    things = list(args.things)
    if args.from_terraform:
        things += things_from_terraform(args.from_terraform)
    if not things:
        p.error("give --things or --from-terraform")
    if args.action == "create" and not args.policy:
        p.error("create needs --policy")
    try:
        import boto3
    except ImportError:
        sys.exit("needs boto3: pip install boto3")
    iot = boto3.client("iot", region_name=args.region)
    out = Path(args.out)
    if args.action == "create":
        out.mkdir(parents=True, exist_ok=True)
        create(iot, things, args.policy, out)
        if args.fetch_root_ca:
            fetch_root_ca(out)
    else:
        destroy(iot, things)
    return 0


if __name__ == "__main__":
    sys.exit(main())
