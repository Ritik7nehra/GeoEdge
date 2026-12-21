import json
import subprocess
import unittest

from helpers import BINARY


def emit(*args):
    out = subprocess.run([str(BINARY), "emit", *args], capture_output=True, text=True, timeout=60)
    return out.returncode, [json.loads(line) for line in out.stdout.splitlines()], out.stderr


@unittest.skipUnless(BINARY.exists(), f"build the binary first ({BINARY})")
class EmitTests(unittest.TestCase):
    def test_schema_and_timestamps(self):
        code, msgs, _ = emit("--device", "arm-9", "--messages", "5", "--period", "2", "--t0", "1700000000000")
        self.assertEqual(code, 0)
        self.assertEqual(len(msgs), 5)
        keys = {"device_id", "ts", "seq", "platform", "fw", "schema_version", "tip_mm", "force_n", "moment_nm", "damage_found",
                "damage_pos_m", "damage_loss", "damage_z", "status"}
        for i, m in enumerate(msgs):
            self.assertTrue(keys <= set(m), set(m) ^ keys)
            self.assertEqual(m["device_id"], "arm-9")
            self.assertEqual(m["schema_version"], 1)
            self.assertEqual(m["seq"], i)
            self.assertEqual(m["ts"], 1700000000000 + 2000 * i)
            self.assertEqual(len(m["tip_mm"]), 3)
            self.assertIn(m["status"], ("ok", "alert"))

    def test_healthy_device_never_alerts(self):
        _, msgs, _ = emit("--messages", "40", "--seed", "5")
        self.assertTrue(all(m["status"] == "ok" for m in msgs))

    def test_damage_is_found_where_it_was_put(self):
        _, msgs, _ = emit("--loss", "0.35", "--pos", "0.5", "--messages", "20", "--seed", "2")
        last = msgs[-1]
        self.assertEqual(last["status"], "alert")
        self.assertLess(abs(last["damage_pos_m"] - 0.5 * 0.30), 0.01)       # within 10 mm on the 0.30 m arm
        self.assertLess(abs(last["damage_loss"] - 0.35), 0.1)

    def test_wing_platform(self):
        _, msgs, _ = emit("--platform", "wing", "--loss", "0.35", "--pos", "0.5", "--messages", "20")
        self.assertEqual(msgs[-1]["platform"], "wing")
        self.assertEqual(msgs[-1]["status"], "alert")

    def test_same_seed_same_output(self):
        a = emit("--loss", "0.3", "--messages", "6", "--seed", "9", "--t0", "5")[1]
        b = emit("--loss", "0.3", "--messages", "6", "--seed", "9", "--t0", "5")[1]
        self.assertEqual(a, b)

    def test_rejects_bad_arguments(self):
        for bad in (["--device", "a/b"], ["--device", 'x"y'], ["--device", ""], ["--loss", "2"], ["--platform", "boat"],
                    ["--burst", "0"], ["--period", "0"], ["--nonsense", "1"], ["--loss"]):
            code, msgs, err = emit(*bad, "--messages", "1")
            self.assertEqual(code, 2, bad)
            self.assertEqual(msgs, [], bad)
            self.assertIn("emit:", err)


if __name__ == "__main__":
    unittest.main()
