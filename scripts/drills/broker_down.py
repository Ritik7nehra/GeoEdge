#!/usr/bin/env python3
"""Drill: the broker refuses connections for every message. Runs the fleet against a sink that raises ConnectionRefusedError and
scrapes the fleet's own /metrics and /healthz while it runs. A real MQTT broker is not involved (this machine has no paho-mqtt
or broker), so this shows how the fleet reports a failing sink, not how paho behaves."""
import asyncio
import json
import socket
import urllib.request

import _common
import fleet


class DownSink:
    def publish(self, device, line):
        raise ConnectionRefusedError("[Errno 61] Connection refused")

    def close(self):
        pass


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def scrape(port, path):
    try:
        with urllib.request.urlopen(f"http://127.0.0.1:{port}{path}", timeout=3) as r:
            return r.status, r.read().decode()
    except Exception as exc:  # noqa: BLE001
        return getattr(exc, "code", None), str(exc)


async def main():
    port = free_port()
    fleet.make_sink = lambda args: DownSink()
    args = fleet.parse_args(["--devices", "3", "--damaged", "0", "--messages", "6", "--period", "0.25", "--realtime", "--metrics-port", str(port),
                             "--binary", str(_common.BINARY)])
    run = asyncio.create_task(fleet.main_async(args))
    await asyncio.sleep(0.8)
    loop = asyncio.get_running_loop()
    _, metrics = await loop.run_in_executor(None, scrape, port, "/metrics")
    code, _ = await loop.run_in_executor(None, scrape, port, "/healthz")
    for line in metrics.splitlines():
        if line.startswith(("geoedge_fleet_messages_published_total", "geoedge_fleet_publish_errors_total")):
            print("while running:", line)
    print("while running: /healthz ->", code, "(the process is alive; only the error counter shows the failure)")
    exit_code = await run
    print("fleet exit code:", exit_code, "(3 = some messages could not be published)")
    return exit_code


raise SystemExit(0 if asyncio.run(main()) == 3 else 1)
