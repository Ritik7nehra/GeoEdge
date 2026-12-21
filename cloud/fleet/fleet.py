#!/usr/bin/env python3
"""Fleet simulator: many virtual GeoEdge devices sending telemetry to a sink.

Each virtual device is one `geoedge emit` process (the C++ edge code, simulated sensors). Some devices are given
simulated damage, so the whole chain can be checked against a known answer.

  python3 cloud/fleet/fleet.py --devices 20 --damaged 0.25 --messages 30 --sink stdout
  python3 cloud/fleet/fleet.py --devices 200 --messages 600 --sink dir:out/lake            # backfill, as fast as possible
  python3 cloud/fleet/fleet.py --devices 20 --realtime --sink mqtt --endpoint HOST --certs certs/   # AWS IoT Core
  python3 cloud/fleet/fleet.py --devices 5 --realtime --sink mqtt --endpoint localhost --port 1883 --no-tls   # local broker

Sinks
  stdout        one JSON line per message
  dir:PATH      PATH/dt=YYYY-MM-DD/<device>.jsonl  (the same date layout as the S3 lake, for local tests)
  mqtt          one MQTT client per device, topic geoedge/v1/<device_id>/telemetry, QoS 1.
                With TLS (default, port 8883) each device needs <certs>/<device_id>/cert.pem and key.pem plus
                <certs>/AmazonRootCA1.pem; make them with cloud/scripts/provision_devices.py.

Metrics: with --metrics-port N the process serves Prometheus text metrics at /metrics and a liveness check at /healthz
(stdlib only; bound to 127.0.0.1 unless --metrics-host says otherwise; 0 = off). See observability/ and docs/TROUBLESHOOTING.md.

At the end it prints how the fleet's alerts compare with the damage it injected (devices whose last message is an
alert against devices that really have damage). This checks the plumbing and the detector on simulated data only.
"""
import argparse
import asyncio
import json
import os
import random
import re
import shutil
import sys
import threading
import time
from datetime import datetime, timezone
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

TOPIC = "geoedge/v1/{device}/telemetry"
DEVICE_RE = re.compile(r"^[A-Za-z0-9_-]{1,64}$")


def make_fleet(n, damaged_fraction, wing_fraction, seed):
    """Device list with ground truth: id, platform, loss (0 = healthy), pos (fraction of length), seed."""
    rng = random.Random(seed)
    n_damaged = round(n * damaged_fraction)
    damaged = set(rng.sample(range(n), n_damaged))
    fleet = []
    for i in range(n):
        platform = "wing" if rng.random() < wing_fraction else "arm"
        loss = round(rng.uniform(0.25, 0.5), 3) if i in damaged else 0.0
        fleet.append(dict(device=f"{platform}-{i + 1:04d}", platform=platform, loss=loss,
                          pos=round(rng.uniform(0.25, 0.7), 3), seed=rng.randrange(1, 10**9)))
    return fleet


def emit_command(binary, dev, args, t0_ms):
    cmd = [str(binary), "emit", "--device", dev["device"], "--platform", dev["platform"], "--seed", str(dev["seed"]),
           "--period", str(args.period), "--burst", str(args.burst), "--messages", str(args.messages), "--t0", str(t0_ms)]
    if dev["loss"] > 0:
        cmd += ["--loss", str(dev["loss"]), "--pos", str(dev["pos"])]
    if args.realtime:
        cmd.append("--realtime")
    return cmd


class Metrics:
    """Counters, gauges and one histogram in the Prometheus text format (no client library needed)."""

    BUCKETS = (0.0005, 0.001, 0.005, 0.01, 0.05, 0.1, 0.5, 1.0)  # seconds the sink's publish() call took

    def __init__(self, devices=0):
        self.lock = threading.Lock()
        self.devices = devices
        self.started = time.time()
        self.last_publish = 0.0
        self.published = 0
        self.errors = 0
        self.alerting = {}                       # device -> 0/1: is its latest message an alert
        self.buckets = [0] * len(self.BUCKETS)
        self.hist_sum = 0.0
        self.hist_count = 0
        self.finished = False

    def record_publish(self, device, seconds, alert):
        with self.lock:
            self.published += 1
            self.last_publish = time.time()
            self.alerting[device] = 1 if alert else 0
            self.hist_sum += seconds
            self.hist_count += 1
            for i, bound in enumerate(self.BUCKETS):
                if seconds <= bound:
                    self.buckets[i] += 1

    def record_error(self):
        with self.lock:
            self.errors += 1

    def healthy(self, stall_seconds):
        """Alive and making progress: finished, or something was published (or the run started) recently."""
        with self.lock:
            return self.finished or time.time() - max(self.started, self.last_publish) < stall_seconds

    def render(self):
        with self.lock:
            out = []

            def metric(name, kind, helptext, value):
                out.extend([f"# HELP {name} {helptext}", f"# TYPE {name} {kind}", f"{name} {value}"])

            metric("geoedge_fleet_messages_published_total", "counter", "Messages handed to the sink.", self.published)
            metric("geoedge_fleet_publish_errors_total", "counter", "Messages the sink failed to take.", self.errors)
            metric("geoedge_fleet_devices", "gauge", "Virtual devices in this fleet.", self.devices)
            metric("geoedge_fleet_devices_alerting", "gauge", "Devices whose latest message is a damage alert.", sum(self.alerting.values()))
            metric("geoedge_fleet_last_publish_timestamp_seconds", "gauge", "Unix time of the last published message (0: none yet).", round(self.last_publish, 3))
            metric("geoedge_fleet_uptime_seconds", "gauge", "Seconds since the fleet started.", round(time.time() - self.started, 1))
            out.extend(["# HELP geoedge_fleet_device_alert 1 if the device's latest message is a damage alert.", "# TYPE geoedge_fleet_device_alert gauge"])
            out.extend(f'geoedge_fleet_device_alert{{device="{d}"}} {v}' for d, v in sorted(self.alerting.items()))
            name = "geoedge_fleet_publish_duration_seconds"
            out.extend([f"# HELP {name} Time the sink's publish() call took (for MQTT: queueing the message, not the broker's acknowledgement).",
                        f"# TYPE {name} histogram"])
            out.extend(f'{name}_bucket{{le="{b}"}} {c}' for b, c in zip(self.BUCKETS, self.buckets))
            out.extend([f'{name}_bucket{{le="+Inf"}} {self.hist_count}', f"{name}_sum {self.hist_sum:.6f}", f"{name}_count {self.hist_count}"])
            return "\n".join(out) + "\n"


def start_metrics_server(host, port, metrics, stall_seconds=120):
    """Serve /metrics and /healthz on a daemon thread. port 0 picks a free port (see server.server_address)."""

    class Handler(BaseHTTPRequestHandler):
        def do_GET(self):  # noqa: N802 - http.server's name
            if self.path == "/metrics":
                code, body, ctype = 200, metrics.render(), "text/plain; version=0.0.4"
            elif self.path == "/healthz":
                ok = metrics.healthy(stall_seconds)
                code, body, ctype = (200 if ok else 503), ("ok\n" if ok else f"no message published for {stall_seconds} s\n"), "text/plain"
            else:
                code, body, ctype = 404, "not found\n", "text/plain"
            data = body.encode()
            self.send_response(code)
            self.send_header("Content-Type", ctype)
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)

        def log_message(self, *_):  # keep the console for fleet output
            pass

    server = ThreadingHTTPServer((host, port), Handler)
    threading.Thread(target=server.serve_forever, name="metrics", daemon=True).start()
    return server


class StdoutSink:
    def publish(self, device, line):
        sys.stdout.write(line + "\n")

    def close(self):
        sys.stdout.flush()


class DirSink:
    def __init__(self, root):
        self.root = Path(root)
        self.files = {}

    def publish(self, device, line):
        ts = json.loads(line)["ts"]
        day = datetime.fromtimestamp(ts / 1000, tz=timezone.utc).strftime("%Y-%m-%d")
        key = (day, device)
        if key not in self.files:
            path = self.root / f"dt={day}"
            path.mkdir(parents=True, exist_ok=True)
            self.files[key] = open(path / f"{device}.jsonl", "a", encoding="utf-8")
        self.files[key].write(line + "\n")

    def close(self):
        for f in self.files.values():
            f.close()


class MqttSink:
    """One MQTT client per device (the broker's policy ties each client id to its own topic)."""

    def __init__(self, endpoint, port, tls, certs, keepalive=60, client_factory=None):
        self.endpoint, self.port, self.tls, self.certs, self.keepalive = endpoint, port, tls, certs, keepalive
        self.clients = {}
        self.pending = []
        self.failed = 0
        self.client_factory = client_factory

    def _client(self, device):
        if device in self.clients:
            return self.clients[device]
        if self.client_factory is not None:
            client = self.client_factory(device)
        else:
            try:
                import paho.mqtt.client as mqtt
            except ImportError:
                sys.exit("the mqtt sink needs paho-mqtt: pip install -r cloud/fleet/requirements.txt")
            client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=device)
            if self.tls:
                d = Path(self.certs) / device
                client.tls_set(ca_certs=str(Path(self.certs) / "AmazonRootCA1.pem"),
                               certfile=str(d / "cert.pem"), keyfile=str(d / "key.pem"))
        client.connect(self.endpoint, self.port, self.keepalive)
        client.loop_start()
        self.clients[device] = client
        return client

    def publish(self, device, line):
        info = self._client(device).publish(TOPIC.format(device=device), line, qos=1)
        self.pending.append(info)
        if len(self.pending) > 5000:  # do not let the list grow without bound
            self._drain(self.pending[:2500], timeout=30)
            self.pending = self.pending[2500:]

    def _drain(self, infos, timeout):
        for info in infos:
            try:
                info.wait_for_publish(timeout=timeout)
            except Exception:  # noqa: BLE001 - count it, keep going
                self.failed += 1

    def close(self):
        self._drain(self.pending, timeout=30)
        for c in self.clients.values():
            c.loop_stop()
            c.disconnect()
        if self.failed:
            print(f"warning: {self.failed} messages were not confirmed by the broker", file=sys.stderr)


def make_sink(args):
    if args.sink == "stdout":
        return StdoutSink()
    if args.sink.startswith("dir:"):
        return DirSink(args.sink[4:])
    if args.sink == "mqtt":
        if not args.endpoint:
            sys.exit("--sink mqtt needs --endpoint")
        return MqttSink(args.endpoint, args.port or (8883 if args.tls else 1883), args.tls, args.certs)
    sys.exit(f"unknown sink {args.sink!r}")


async def run_device(dev, args, binary, t0_ms, sink, sem, last, metrics=None):
    async with sem:
        proc = await asyncio.create_subprocess_exec(*emit_command(binary, dev, args, t0_ms), stdout=asyncio.subprocess.PIPE)
        count = 0
        async for raw in proc.stdout:
            line = raw.decode().rstrip("\n")
            if not line:
                continue
            started = time.perf_counter()
            try:
                sink.publish(dev["device"], line)
            except Exception as exc:  # noqa: BLE001 - a lost message is counted and reported, the rest of the fleet carries on
                if metrics is not None:
                    metrics.record_error()
                    if metrics.errors == 1 or metrics.errors % 100 == 0:
                        print(f"publish error #{metrics.errors} ({dev['device']}): {type(exc).__name__}: {exc}", file=sys.stderr)
                continue
            if metrics is not None:
                metrics.record_publish(dev["device"], time.perf_counter() - started, '"status":"alert"' in line)
            last[dev["device"]] = line
            count += 1
        code = await proc.wait()
        if code != 0:
            print(f"device {dev['device']}: emit exited with code {code}", file=sys.stderr)
        return count


def score(fleet, last):
    """Compare each device's final status with the damage that was injected."""
    tp = fp = fn = tn = 0
    errs = []
    for dev in fleet:
        msg = json.loads(last[dev["device"]]) if dev["device"] in last else None
        alert = bool(msg and msg["damage_found"])
        damaged = dev["loss"] > 0
        if damaged and alert:
            tp += 1
            pos_true = dev["pos"]
            length = 0.30 if dev["platform"] == "arm" else 1.2
            errs.append(abs(msg["damage_pos_m"] - pos_true * length) * 1000)
        elif damaged:
            fn += 1
        elif alert:
            fp += 1
        else:
            tn += 1
    return dict(devices=len(fleet), damaged=tp + fn, found=tp, missed=fn, false_alarms=fp, healthy_ok=tn,
                median_position_error_mm=round(sorted(errs)[len(errs) // 2], 1) if errs else None)


async def main_async(args):
    binary = Path(args.binary)
    if not binary.exists():
        sys.exit(f"geoedge binary not found at {binary}; run `make` or pass --binary")
    fleet = make_fleet(args.devices, args.damaged, args.wing, args.seed)
    for dev in fleet:
        assert DEVICE_RE.match(dev["device"])
    t0_ms = args.t0 if args.t0 is not None else int(time.time() * 1000)
    if args.truth:
        Path(args.truth).write_text(json.dumps(fleet, indent=1), encoding="utf-8")
    sink = make_sink(args)
    sem = asyncio.Semaphore(args.devices if args.realtime else args.parallel)
    last = {}
    metrics = Metrics(len(fleet))
    server = start_metrics_server(args.metrics_host, args.metrics_port, metrics) if args.metrics_port else None
    started = time.time()
    try:
        counts = await asyncio.gather(*(run_device(d, args, binary, t0_ms, sink, sem, last, metrics) for d in fleet))
        sink.close()
    finally:
        metrics.finished = True
        if server:
            server.shutdown()
            server.server_close()
    elapsed = time.time() - started
    summary = score(fleet, last)
    summary.update(messages=sum(counts), publish_errors=metrics.errors, seconds=round(elapsed, 1),
                   messages_per_second=round(sum(counts) / max(elapsed, 1e-9), 1))
    print(json.dumps({"fleet_summary": summary}), file=sys.stderr)
    return 3 if metrics.errors else 0


def parse_args(argv=None):
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    root = Path(__file__).resolve().parents[2]
    p.add_argument("--devices", type=int, default=10)
    p.add_argument("--damaged", type=float, default=0.2, help="fraction of devices with simulated damage")
    p.add_argument("--wing", type=float, default=0.0, help="fraction of devices that are wings (the rest are arms)")
    p.add_argument("--messages", type=int, default=30, help="messages per device")
    p.add_argument("--period", type=float, default=1.0, help="simulated seconds between messages")
    p.add_argument("--burst", type=int, default=20, help="sensor frames processed per message")
    p.add_argument("--realtime", action="store_true", help="also space messages by --period on the wall clock")
    p.add_argument("--t0", type=int, default=None, help="timestamp of the first message, Unix ms (default: now)")
    p.add_argument("--seed", type=int, default=1)
    p.add_argument("--parallel", type=int, default=os.cpu_count() or 2, help="devices run at once when not --realtime")
    p.add_argument("--sink", default="stdout", help="stdout | dir:PATH | mqtt")
    p.add_argument("--endpoint", help="MQTT broker host (AWS IoT: the account's data endpoint)")
    p.add_argument("--port", type=int, default=None)
    p.add_argument("--tls", dest="tls", action="store_true", default=True)
    p.add_argument("--no-tls", dest="tls", action="store_false")
    p.add_argument("--certs", default="certs", help="folder with AmazonRootCA1.pem and one sub-folder per device")
    p.add_argument("--metrics-port", type=int, default=0, help="serve /metrics and /healthz on this port (0 = off)")
    p.add_argument("--metrics-host", default="127.0.0.1", help="address for --metrics-port (0.0.0.0 inside a container)")
    p.add_argument("--truth", help="write the injected damage (ground truth) to this JSON file")
    p.add_argument("--binary", default=os.environ.get("GEOEDGE_BIN") or shutil.which("geoedge") or str(root / "build" / "geoedge"))
    args = p.parse_args(argv)
    if not 0 <= args.metrics_port <= 65535:
        p.error("--metrics-port 0..65535")
    if not (1 <= args.devices <= 5000 and 0 <= args.damaged <= 1 and 0 <= args.wing <= 1 and args.messages >= 1):
        p.error("--devices 1..5000, --damaged and --wing 0..1, --messages >= 1")
    return args


if __name__ == "__main__":
    sys.exit(asyncio.run(main_async(parse_args())))
