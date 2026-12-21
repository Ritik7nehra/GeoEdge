#!/usr/bin/env python3
"""Drill: a device whose clock is wrong. Athena query 4 (cloud/athena/queries.sql) reports ingest_ts_ms - ts per message.
Here the cloud's arrival time is this machine's clock, and the devices' clocks are set with `--t0`. No AWS."""
import json
import statistics
import subprocess
import time

import _common

arrival = int(time.time() * 1000)


def delays(t0):
    out = subprocess.run([str(_common.BINARY), "emit", "--device", "arm-1", "--messages", "1", "--t0", str(t0)],
                         capture_output=True, text=True, check=True).stdout
    return [arrival - json.loads(line)["ts"] for line in out.splitlines()]


print(f"{'device clock':<28} {'median ingest_ts_ms - ts':>26}   reading")
for label, offset, meaning in (("correct", 200, "normal link delay"), ("5 s behind", 5000, "slow link or a backlog"),
                               ("1 h ahead", -3_600_000, "NEGATIVE delay: the device clock runs ahead, not a fast network")):
    med = statistics.median(delays(arrival - offset))
    print(f"{label:<28} {med:>23.0f} ms   {meaning}")
print("Also: without --realtime the fleet stamps message n at t0 + n x period, so a backfill run has timestamps in the future and\n"
      "query 4 shows negative delays for it. Read query 4 only for --realtime runs.")
