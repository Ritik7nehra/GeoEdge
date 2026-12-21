"""Real `geoedge emit` output through the alert handler, with the AWS services faked. This is the check that a damaged
device now produces one alert, not one per message (the behaviour that motivated docs/ALERTS.md)."""
import json
import subprocess
import unittest

import helpers  # noqa: F401
import alertstore
from alertstore import AlertStore
from fakes import Clock, FakeSns, make_tables
from helpers import BINARY


def emit(*args):
    out = subprocess.run([str(BINARY), "emit", *args], capture_output=True, text=True, timeout=60, check=True)
    return [json.loads(line) for line in out.stdout.splitlines()]


@unittest.skipUnless(BINARY.exists(), f"build the binary first ({BINARY})")
class PipelineTests(unittest.TestCase):
    def run_fleet(self, device_args):
        db, sns, clock = make_tables(), FakeSns(), Clock(1_800_000_000_000)
        store = AlertStore(db, "alerts", clock=clock)
        counts = {}
        for args in device_args:
            for msg in emit(*args):
                # The IoT rule only forwards messages with damage_found = true, and takes device_id from the topic.
                if msg["damage_found"]:
                    outcome = store.process(msg, sns.publish)
                    counts[outcome] = counts.get(outcome, 0) + 1
        alerts = [alertstore.unmarshal_item(i) for i in db._items("alerts").values() if i["sk"]["S"].startswith("A#")]
        return alerts, sns.sent, counts

    def test_damaged_device_gives_one_alert_for_all_its_messages(self):
        alerts, sent, counts = self.run_fleet([("--device", "arm-0003", "--loss", "0.35", "--pos", "0.5", "--seed", "3", "--messages", "20")])
        self.assertEqual(len(alerts), 1)
        self.assertEqual(len(sent), 1)
        self.assertEqual(counts, {"opened": 1, "updated": 19})
        self.assertEqual(alerts[0]["hits"], 20)
        self.assertLess(abs(alerts[0]["damage_pos_m"] - 0.15), 0.01)   # injected at 0.5 x 0.30 m
        self.assertIn("arm-0003", sent[0][1])

    def test_healthy_devices_make_no_alerts_and_each_damaged_device_one(self):
        fleet = [("--device", "arm-0001", "--seed", "1", "--messages", "20"),
                 ("--device", "arm-0002", "--loss", "0.4", "--pos", "0.4", "--seed", "2", "--messages", "20"),
                 ("--device", "arm-0004", "--seed", "4", "--messages", "20"),
                 ("--device", "wing-0005", "--platform", "wing", "--loss", "0.35", "--pos", "0.5", "--seed", "5", "--messages", "20")]
        alerts, sent, _ = self.run_fleet(fleet)
        self.assertEqual(sorted(a["device_id"] for a in alerts), ["arm-0002", "wing-0005"])
        self.assertEqual(len(sent), 2)


if __name__ == "__main__":
    unittest.main()
