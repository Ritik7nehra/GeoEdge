import asyncio
import contextlib
import io
import json
import time
import unittest
import urllib.error
import urllib.request

import helpers  # noqa: F401
import fleet
from helpers import BINARY


def get(server, path):
    url = f"http://127.0.0.1:{server.server_address[1]}{path}"
    try:
        with urllib.request.urlopen(url, timeout=5) as r:
            return r.status, r.read().decode()
    except urllib.error.HTTPError as e:
        return e.code, e.read().decode()


class MetricsTests(unittest.TestCase):
    def test_prometheus_text_format(self):
        m = fleet.Metrics(devices=3)
        m.record_publish("arm-0001", 0.0004, alert=False)
        m.record_publish("arm-0002", 0.02, alert=True)
        m.record_error()
        text = m.render()
        self.assertIn("geoedge_fleet_messages_published_total 2\n", text)
        self.assertIn("geoedge_fleet_publish_errors_total 1\n", text)
        self.assertIn("geoedge_fleet_devices 3\n", text)
        self.assertIn("geoedge_fleet_devices_alerting 1\n", text)
        self.assertIn('geoedge_fleet_device_alert{device="arm-0002"} 1\n', text)
        # cumulative histogram: 0.0004 s is in every bucket, 0.02 s only from le=0.05 up
        self.assertIn('geoedge_fleet_publish_duration_seconds_bucket{le="0.0005"} 1\n', text)
        self.assertIn('geoedge_fleet_publish_duration_seconds_bucket{le="0.01"} 1\n', text)
        self.assertIn('geoedge_fleet_publish_duration_seconds_bucket{le="0.05"} 2\n', text)
        self.assertIn('geoedge_fleet_publish_duration_seconds_bucket{le="+Inf"} 2\n', text)
        self.assertIn("geoedge_fleet_publish_duration_seconds_count 2\n", text)
        for line in text.splitlines():  # every sample line is "name{labels} number"
            if not line.startswith("#"):
                float(line.rsplit(" ", 1)[1])

    def test_endpoints(self):
        m = fleet.Metrics(devices=1)
        server = fleet.start_metrics_server("127.0.0.1", 0, m, stall_seconds=0.3)
        self.addCleanup(server.server_close)
        self.addCleanup(server.shutdown)
        self.assertEqual(get(server, "/metrics")[0], 200)
        self.assertEqual(get(server, "/healthz"), (200, "ok\n"))
        self.assertEqual(get(server, "/nope")[0], 404)
        time.sleep(0.4)                                   # nothing published for longer than the stall limit
        code, body = get(server, "/healthz")
        self.assertEqual(code, 503)
        self.assertIn("no message published", body)
        m.record_publish("arm-0001", 0.001, alert=False)  # progress again
        self.assertEqual(get(server, "/healthz")[0], 200)
        m.finished = True
        time.sleep(0.4)
        self.assertEqual(get(server, "/healthz")[0], 200)  # a finished run is not "stalled"

    def test_metrics_server_binds_to_localhost_by_default(self):
        self.assertEqual(fleet.parse_args([]).metrics_host, "127.0.0.1")
        self.assertEqual(fleet.parse_args([]).metrics_port, 0)
        with self.assertRaises(SystemExit), contextlib.redirect_stderr(io.StringIO()):
            fleet.parse_args(["--metrics-port", "70000"])

    @unittest.skipUnless(BINARY.exists(), "build the binary first")
    def test_a_failing_sink_is_counted_and_the_exit_code_says_so(self):
        class BrokenSink:
            calls = 0

            def publish(self, device, line):
                BrokenSink.calls += 1
                if BrokenSink.calls % 2 == 0:
                    raise ConnectionRefusedError("broker is down")

            def close(self):
                pass

        original = fleet.make_sink
        fleet.make_sink = lambda args: BrokenSink()
        self.addCleanup(setattr, fleet, "make_sink", original)
        args = fleet.parse_args(["--devices", "2", "--damaged", "0", "--messages", "4", "--binary", str(BINARY)])
        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            code = asyncio.run(fleet.main_async(args))
        self.assertEqual(code, 3)
        summary = json.loads(err.getvalue().strip().splitlines()[-1])["fleet_summary"]
        self.assertEqual((summary["publish_errors"], summary["messages"]), (4, 4))
        self.assertIn("publish error #1", err.getvalue())

    @unittest.skipUnless(BINARY.exists(), "build the binary first")
    def test_a_healthy_run_exits_zero(self):
        args = fleet.parse_args(["--devices", "2", "--messages", "3", "--binary", str(BINARY)])
        buf = io.StringIO()
        original = fleet.make_sink
        fleet.make_sink = lambda a: fleet.StdoutSink()
        self.addCleanup(setattr, fleet, "make_sink", original)
        with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(buf):
            code = asyncio.run(fleet.main_async(args))
        self.assertEqual(code, 0)
        self.assertEqual(json.loads(buf.getvalue().strip().splitlines()[-1])["fleet_summary"]["publish_errors"], 0)


if __name__ == "__main__":
    unittest.main()
