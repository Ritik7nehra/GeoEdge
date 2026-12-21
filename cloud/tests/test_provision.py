import os
import stat
import tempfile
import unittest
from pathlib import Path

import provision_devices as pd


class FakeIot:
    def __init__(self):
        self.calls = []
        self.principals = {}

    def create_keys_and_certificate(self, setAsActive):
        n = len([c for c in self.calls if c[0] == "create"]) + 1
        self.calls.append(("create", setAsActive))
        return {"certificateArn": f"arn:aws:iot:us-east-2:111122223333:cert/id{n}", "certificatePem": f"CERT{n}",
                "keyPair": {"PrivateKey": f"KEY{n}", "PublicKey": "PUB"}}

    def attach_policy(self, policyName, target):
        self.calls.append(("attach_policy", policyName, target))

    def attach_thing_principal(self, thingName, principal):
        self.calls.append(("attach_thing", thingName, principal))
        self.principals.setdefault(thingName, []).append(principal)

    def list_thing_principals(self, thingName):
        return {"principals": list(self.principals.get(thingName, []))}

    def detach_thing_principal(self, thingName, principal):
        self.calls.append(("detach_thing", thingName, principal))

    def list_attached_policies(self, target):
        return {"policies": [{"policyName": "p"}]}

    def detach_policy(self, policyName, target):
        self.calls.append(("detach_policy", policyName, target))

    def update_certificate(self, certificateId, newStatus):
        self.calls.append(("update", certificateId, newStatus))

    def delete_certificate(self, certificateId):
        self.calls.append(("delete", certificateId))


class ProvisionTests(unittest.TestCase):
    def test_create_writes_private_key_with_mode_600_and_never_overwrites(self):
        iot = FakeIot()
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp)
            self.assertEqual(pd.create(iot, ["arm-1", "arm-2"], "pol", out), ["arm-1", "arm-2"])
            key = out / "arm-1" / "key.pem"
            self.assertEqual(stat.S_IMODE(os.stat(key).st_mode), 0o600)
            self.assertEqual(key.read_text(), "KEY1")
            self.assertEqual((out / "arm-2" / "cert.pem").read_text(), "CERT2")
            self.assertEqual(pd.create(iot, ["arm-1"], "pol", out), [])        # second run: skipped
            self.assertEqual(key.read_text(), "KEY1")
        attach = [c for c in iot.calls if c[0] == "attach_policy"]
        self.assertEqual([c[1] for c in attach], ["pol", "pol"])

    def test_rejects_bad_thing_names(self):
        with tempfile.TemporaryDirectory() as tmp:
            for bad in ("../x", "a b", "", "x/y", "a" * 65):
                with self.assertRaises(ValueError):
                    pd.create(FakeIot(), [bad], "pol", Path(tmp))

    def test_destroy_detaches_before_deleting(self):
        iot = FakeIot()
        with tempfile.TemporaryDirectory() as tmp:
            pd.create(iot, ["arm-1"], "pol", Path(tmp))
        iot.calls.clear()
        pd.destroy(iot, ["arm-1"])
        self.assertEqual([c[0] for c in iot.calls], ["detach_thing", "detach_policy", "update", "delete"])
        self.assertEqual(iot.calls[-1], ("delete", "id1"))


if __name__ == "__main__":
    unittest.main()
