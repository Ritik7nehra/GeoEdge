import asyncio
import json
import tempfile
import unittest
from pathlib import Path

import fleet
from helpers import BINARY


class FakeInfo:
    def wait_for_publish(self, timeout=None):
        return True


class FakeClient:
    def __init__(self, device, log):
        self.device, self.log, self.state = device, log, []

    def connect(self, host, port, keepalive):
        self.state.append(("connect", host, port))

    def loop_start(self):
        self.state.append("loop_start")

    def publish(self, topic, payload, qos=0):
        self.log.append((self.device, topic, json.loads(payload), qos))
        return FakeInfo()

    def loop_stop(self):
        self.state.append("loop_stop")

    def disconnect(self):
        self.state.append("disconnect")


class FleetTests(unittest.TestCase):
    def test_fleet_is_deterministic_and_has_the_requested_mix(self):
        a = fleet.make_fleet(40, 0.25, 0.5, seed=7)
        self.assertEqual(a, fleet.make_fleet(40, 0.25, 0.5, seed=7))
        self.assertNotEqual(a, fleet.make_fleet(40, 0.25, 0.5, seed=8))
        self.assertEqual(sum(d["loss"] > 0 for d in a), 10)
        self.assertEqual(len({d["device"] for d in a}), 40)
        for d in a:
            self.assertRegex(d["device"], fleet.DEVICE_RE)
            self.assertTrue(d["device"].startswith(d["platform"]))

    def test_mqtt_sink_uses_one_client_per_device_and_its_own_topic(self):
        log, clients = [], {}

        def factory(device):
            clients[device] = FakeClient(device, log)
            return clients[device]

        sink = fleet.MqttSink("broker.example", 8883, True, "certs", client_factory=factory)
        for dev in ("arm-1", "arm-2", "arm-1"):
            sink.publish(dev, json.dumps({"device_id": dev, "ts": 1}))
        sink.close()
        self.assertEqual(set(clients), {"arm-1", "arm-2"})
        self.assertEqual([(d, t, q) for d, t, _, q in log],
                         [("arm-1", "geoedge/v1/arm-1/telemetry", 1), ("arm-2", "geoedge/v1/arm-2/telemetry", 1),
                          ("arm-1", "geoedge/v1/arm-1/telemetry", 1)])
        self.assertIn("disconnect", clients["arm-1"].state)

    def test_score_counts_found_missed_and_false_alarms(self):
        fl = [dict(device="arm-1", platform="arm", loss=0.3, pos=0.5), dict(device="arm-2", platform="arm", loss=0.3, pos=0.5),
              dict(device="arm-3", platform="arm", loss=0.0, pos=0.5), dict(device="arm-4", platform="arm", loss=0.0, pos=0.5)]
        msg = lambda found, pos=0.0: json.dumps({"damage_found": found, "damage_pos_m": pos})
        last = {"arm-1": msg(True, 0.151), "arm-2": msg(False), "arm-3": msg(True, 0.1), "arm-4": msg(False)}
        s = fleet.score(fl, last)
        self.assertEqual((s["found"], s["missed"], s["false_alarms"], s["healthy_ok"]), (1, 1, 1, 1))
        self.assertAlmostEqual(s["median_position_error_mm"], 1.0, places=3)

    def test_dir_sink_partitions_by_utc_date(self):
        with tempfile.TemporaryDirectory() as tmp:
            sink = fleet.DirSink(tmp)
            sink.publish("arm-1", json.dumps({"ts": 1700000000000}))      # 2023-11-14 UTC
            sink.publish("arm-1", json.dumps({"ts": 1700000000000 + 86400000}))
            sink.close()
            self.assertTrue((Path(tmp) / "dt=2023-11-14" / "arm-1.jsonl").exists())
            self.assertTrue((Path(tmp) / "dt=2023-11-15" / "arm-1.jsonl").exists())

    @unittest.skipUnless(BINARY.exists(), "build the binary first")
    def test_end_to_end_finds_every_injected_damage(self):
        with tempfile.TemporaryDirectory() as tmp:
            args = fleet.parse_args(["--devices", "12", "--damaged", "0.25", "--messages", "25", "--sink", f"dir:{tmp}/lake",
                                     "--seed", "11", "--t0", "1700000000000", "--truth", f"{tmp}/truth.json", "--binary", str(BINARY)])
            asyncio.run(fleet.main_async(args))
            truth = json.loads(Path(f"{tmp}/truth.json").read_text())
            lines = [json.loads(line) for p in Path(f"{tmp}/lake").rglob("*.jsonl") for line in p.read_text().splitlines()]
            self.assertEqual(len(lines), 12 * 25)
            last = {}
            for m in sorted(lines, key=lambda m: m["ts"]):
                last[m["device_id"]] = m
            damaged = {d["device"] for d in truth if d["loss"] > 0}
            self.assertEqual(len(damaged), 3)
            self.assertEqual({k for k, m in last.items() if m["status"] == "alert"}, damaged)


if __name__ == "__main__":
    unittest.main()
