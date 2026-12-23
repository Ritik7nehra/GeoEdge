#!/usr/bin/env python3
"""A reproducible sample of the telemetry lake, with known problems injected.

  python3 data/analytics/make_sample.py build/analytics/lake                 # write the sample
  python3 data/analytics/make_sample.py build/analytics/lake --check         # ... and compare with data/analytics/sample_manifest.json
  python3 data/analytics/make_sample.py build/analytics/lake --write-manifest

SYNTHETIC. It has the schema of `geoedge emit` (and of the Glue table in cloud/terraform/lake.tf) plus the two fields the IoT rule adds
(`thing`, `ingest_ts_ms`), laid out like the S3 lake (dt=YYYY-MM-DD/<device>.jsonl, dt = arrival date). The physics columns (tip_mm,
force_n, moment_nm) are random numbers of the right shape, not simulator output: the data-engineering questions only use ids, times,
status and the damage fields. Only addition, multiplication and a seeded uniform generator are used, so the files are byte-identical on
every machine (the manifest's hash says so).

24 devices (16 arms, 8 wings), 3 days from 2026-12-01 00:00 UTC, one message every 10 minutes (432 per device), and these problems,
which the analytics (data/analytics/run_models.py), the dbt tests and data/dq/check_lake.py must find:

  damage          5 devices develop damage at known times; their status turns to "alert" and the loss grows
  duplicates      3 % of messages are delivered twice (at-least-once delivery)
  late data       two devices lose their link for 3 hours on day 2 and deliver everything afterwards
  clock ahead     one device's clock runs 45 s fast, so its "delivery delay" is negative
  sequence gap    one device never delivers 12 consecutive messages
  spoofing        the certificate of one wing publishes 6 messages that claim to be an arm
"""
import argparse
import hashlib
import json
import sys
from datetime import datetime, timezone
from pathlib import Path

SEED = 20261222
START = datetime(2026, 12, 1, tzinfo=timezone.utc)
START_MS = int(START.timestamp() * 1000)
DAYS = 3
PERIOD_MS = 600_000
PER_DEVICE = DAYS * 24 * 3600 * 1000 // PERIOD_MS  # 432
N_ARMS, N_WINGS = 16, 8
LENGTH_M = {"arm": 0.30, "wing": 1.20}
HOUR_MS = 3_600_000

DAMAGED = {  # device -> (onset in hours after the start, position as a fraction of the length, loss growth per hour after onset)
    "arm-0002": (6, 0.31, 0.0045),
    "arm-0005": (20, 0.52, 0.0030),
    "arm-0009": (30, 0.24, 0.0060),
    "wing-0018": (44, 0.40, 0.0040),
    "wing-0023": (12, 0.63, 0.0035),
}
OUTAGE_DEVICES = ("arm-0003", "wing-0020")
OUTAGE_FROM_H, OUTAGE_TO_H = 26, 29  # on day 2
CLOCK_AHEAD_DEVICE, CLOCK_AHEAD_MS = "arm-0007", 45_000
GAP_DEVICE, GAP_FROM, GAP_COUNT = "arm-0010", 120, 12
SPOOF_THING, SPOOF_CLAIMS, SPOOF_COUNT = "wing-0021", "arm-0001", 6
DUPLICATE_RATE = 0.03
WARN_EVERY = 211  # a device reports solver_not_converged now and then


class Uniform:
    """xorshift64*: integer arithmetic only, the same on every machine."""

    def __init__(self, seed):
        self.s = (seed * 0x9E3779B97F4A7C15 + 1) & 0xFFFFFFFFFFFFFFFF

    def random(self):
        s = self.s
        s ^= s >> 12
        s ^= (s << 25) & 0xFFFFFFFFFFFFFFFF
        s ^= s >> 27
        self.s = s
        return (((s * 0x2545F4914F6CDD1D) & 0xFFFFFFFFFFFFFFFF) >> 11) * (1.0 / (1 << 53))

    def normal(self):  # Irwin-Hall: sum of 12 uniforms minus 6, mean 0, sd 1, no transcendental functions
        return sum(self.random() for _ in range(12)) - 6.0


def device_ids():
    return [f"arm-{i:04d}" for i in range(1, N_ARMS + 1)] + [f"wing-{i:04d}" for i in range(N_ARMS + 1, N_ARMS + N_WINGS + 1)]


def record(dev, n, ts, r, loss, pos_frac, warn):
    platform = dev.split("-")[0]
    length = LENGTH_M[platform]
    found = loss > 0
    z = round(8.0 + 40.0 * loss + 1.5 * abs(r.normal()), 2) if found else round(1.2 * abs(r.normal()), 2)
    rec = {
        "device_id": dev, "ts": ts, "seq": n, "platform": platform, "fw": "geoedge-0.3", "schema_version": 1,
        "tip_mm": [round(0.5 * r.normal(), 3), round(2.0 + 0.4 * r.normal(), 3), round(length * 1000 - 0.01 * abs(r.normal()), 3)],
        "force_n": [round(5 * r.normal(), 4), round(20 + 5 * r.normal(), 4), round(30 * r.normal(), 4)],
        "moment_nm": [round(0.02 * r.normal(), 5), round(0.4 + 0.05 * r.normal(), 5), round(0.6 + 0.05 * r.normal(), 5)],
        "damage_found": found,
        "damage_pos_m": round(pos_frac * length, 4) if found else 0.0,
        "damage_loss": round(loss, 4),
        "damage_z": z,
        "status": "alert" if found else "ok",
    }
    if warn:
        rec["warn"] = "solver_not_converged"
    return rec


def build(problems=True):
    """Returns (rows, truth). rows: list of dicts in arrival order, each with `thing` and `ingest_ts_ms` added.
    problems=False leaves out the duplicates, the outage, the fast clock, the gap and the spoofing (the damage stays)."""
    rows = []
    truth = {"dropped": [], "duplicated": 0, "delivered_late": 0, "negative_delay": 0}
    for i, dev in enumerate(device_ids(), 1):
        r = Uniform(SEED * 1000 + i)
        for n in range(PER_DEVICE):
            if problems and dev == GAP_DEVICE and GAP_FROM <= n < GAP_FROM + GAP_COUNT:
                truth["dropped"].append([dev, n])
                continue
            hour = n * PERIOD_MS / HOUR_MS
            ahead = CLOCK_AHEAD_MS if problems and dev == CLOCK_AHEAD_DEVICE else 0
            true_ts = START_MS + 10_000 + n * PERIOD_MS + int(1500 * r.normal())  # when the message really left the device
            ts = true_ts + ahead                                         # what the device's own clock said
            loss, pos = 0.0, 0.0
            if dev in DAMAGED and hour >= DAMAGED[dev][0]:
                loss = min(0.45, 0.10 + DAMAGED[dev][2] * (hour - DAMAGED[dev][0]))
                pos = DAMAGED[dev][1]
            rec = record(dev, n, ts, r, loss, pos, warn=(n % WARN_EVERY == WARN_EVERY - 1 and i % 4 == 0))
            delay = 60 + int(40 * abs(r.normal()))
            if r.random() < 0.02:
                delay += 500 + int(4000 * r.random())
            ingest = true_ts + delay
            if problems and dev in OUTAGE_DEVICES and OUTAGE_FROM_H <= hour < OUTAGE_TO_H:
                ingest = START_MS + OUTAGE_TO_H * HOUR_MS + (n - int(OUTAGE_FROM_H * HOUR_MS / PERIOD_MS)) * 50 + delay
                truth["delivered_late"] += 1
            if problems and dev == CLOCK_AHEAD_DEVICE:
                truth["negative_delay"] += 1  # ingest - ts = delay - 45 s < 0 for every message
            rec["thing"], rec["ingest_ts_ms"] = dev, ingest
            rows.append(rec)
            if problems and r.random() < DUPLICATE_RATE:
                dup = dict(rec)
                dup["ingest_ts_ms"] = ingest + 2000 + int(38000 * r.random())
                rows.append(dup)
                truth["duplicated"] += 1
    # spoofing: the certificate SPOOF_THING publishes messages that claim to be SPOOF_CLAIMS, numbered after its real ones
    r = Uniform(SEED * 1000 + 99)
    for k in range(SPOOF_COUNT if problems else 0):
        ts = START_MS + 36 * HOUR_MS + k * PERIOD_MS
        rec = record(SPOOF_CLAIMS, PER_DEVICE + k, ts, r, 0.0, 0.0, False)
        rec["thing"], rec["ingest_ts_ms"] = SPOOF_THING, ts + 90
        rows.append(rec)
    rows.sort(key=lambda x: (x["ingest_ts_ms"], x["device_id"], x["seq"]))
    return rows, truth


def dt_of(ms):
    return datetime.fromtimestamp(ms / 1000, tz=timezone.utc).strftime("%Y-%m-%d")


def write(rows, out):
    out = Path(out)
    files = {}
    for rec in rows:
        files.setdefault((dt_of(rec["ingest_ts_ms"]), rec["thing"]), []).append(json.dumps(rec, separators=(",", ":")))
    for (dt, thing), lines in sorted(files.items()):
        d = out / f"dt={dt}"
        d.mkdir(parents=True, exist_ok=True)
        (d / f"{thing}.jsonl").write_text("\n".join(lines) + "\n")
    return files


def digest(out):
    h = hashlib.sha256()
    for p in sorted(Path(out).glob("dt=*/*.jsonl")):
        h.update(str(p.relative_to(out)).encode())
        h.update(p.read_bytes())
    return h.hexdigest()


def manifest(rows, truth, out):
    pairs = {(x["device_id"], x["seq"]) for x in rows}
    by_dev = {}
    for x in rows:
        if x["device_id"] == x["thing"]:
            by_dev.setdefault(x["device_id"], set()).add(x["seq"])
    return {
        "note": "synthetic; see data/analytics/make_sample.py. Regenerate with --write-manifest.",
        "seed": SEED, "start": START.isoformat(), "days": DAYS, "period_s": PERIOD_MS // 1000, "devices": len(device_ids()),
        "rows_delivered": len(rows), "distinct_device_seq": len(pairs),
        "duplicate_deliveries": len(rows) - len(pairs),
        "injected": {
            "damaged_devices": {d: {"onset_hours": h, "position_fraction": p, "loss_growth_per_hour": g} for d, (h, p, g) in DAMAGED.items()},
            "outage_devices": list(OUTAGE_DEVICES), "outage_window_hours": [OUTAGE_FROM_H, OUTAGE_TO_H],
            "outage_messages_delivered_late": truth["delivered_late"],
            "clock_ahead_device": CLOCK_AHEAD_DEVICE, "clock_ahead_ms": CLOCK_AHEAD_MS,
            "sequence_gap": {"device": GAP_DEVICE, "from_seq": GAP_FROM, "missing": GAP_COUNT},
            "spoofing": {"authenticated_thing": SPOOF_THING, "claims_to_be": SPOOF_CLAIMS, "messages": SPOOF_COUNT},
        },
        "sha256": digest(out),
    }


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("out", help="folder to write dt=*/<device>.jsonl into (created; existing dt=* folders are replaced)")
    ap.add_argument("--manifest", default=str(Path(__file__).with_name("sample_manifest.json")))
    ap.add_argument("--write-manifest", action="store_true")
    ap.add_argument("--check", action="store_true", help="exit 1 if the files differ from the committed manifest")
    ap.add_argument("--clean", action="store_true", help="leave out every injected problem except the damage (for showing the checks pass)")
    a = ap.parse_args(argv)
    out = Path(a.out)
    for old in out.glob("dt=*"):
        for f in old.glob("*.jsonl"):
            f.unlink()
        old.rmdir()
    rows, truth = build(problems=not a.clean)
    write(rows, out)
    m = manifest(rows, truth, out)
    if a.clean and (a.write_manifest or a.check):
        print("--clean output is not described by the manifest", file=sys.stderr)
        return 2
    if a.write_manifest:
        Path(a.manifest).write_text(json.dumps(m, indent=2) + "\n")
        print(f"wrote {a.manifest}")
    print(f"{m['rows_delivered']} rows delivered, {m['distinct_device_seq']} distinct (device, seq), sha256 {m['sha256'][:16]}")
    if a.check:
        want = json.loads(Path(a.manifest).read_text())
        if want != m:
            print("MISMATCH with the committed manifest", file=sys.stderr)
            for k in m:
                if m[k] != want.get(k):
                    print(f"  {k}: now {m[k]!r}, manifest {want.get(k)!r}", file=sys.stderr)
            return 1
        print("matches the committed manifest")
    return 0


if __name__ == "__main__":
    sys.exit(main())
