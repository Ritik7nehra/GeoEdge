"""An independent computation of what the dbt models should produce, from the raw JSON lines, with no SQL.

If this and the SQL agree on a dataset that has duplicates, late data, a fast clock, a gap and spoofing in it, the SQL does what the
model comments say it does. It uses the same conventions as the SQL shim (integer-second timestamps, nearest-rank percentile)."""
import json
from collections import defaultdict
from datetime import datetime, timezone
from pathlib import Path


def read_rows(lake):
    rows = []
    for path in sorted(Path(lake).glob("dt=*/*.jsonl")):
        for line in path.read_text(encoding="utf-8").splitlines():
            if line.strip():
                r = json.loads(line)
                r["dt"] = path.parent.name[3:]
                rows.append(r)
    return rows


def dedupe(rows, keep="last"):
    """One row per (device_id, seq): the copy that arrived last (greatest ingest_ts_ms), or with keep="first" the one that arrived first."""
    best = {}
    for r in rows:
        k = (r["device_id"], r["seq"])
        later = k in best and r["ingest_ts_ms"] > best[k]["ingest_ts_ms"]
        if k not in best or (later if keep == "last" else not later and r["ingest_ts_ms"] < best[k]["ingest_ts_ms"]):
            best[k] = r
    return best


def iso(sec):
    return datetime.fromtimestamp(int(sec), tz=timezone.utc).strftime("%Y-%m-%d %H:%M:%S")


def nearest_rank(values, p):
    v = sorted(values)
    return v[min(len(v) - 1, int(p * len(v)))] if v else None


def staging(rows, keep="last"):
    out = []
    for r in dedupe(rows, keep).values():
        out.append({**r, "event_time": iso(r["ts"] // 1000), "delivery_delay_ms": r["ingest_ts_ms"] - r["ts"]})
    return out


def device_latest(stg):
    by = defaultdict(list)
    for r in stg:
        by[r["device_id"]].append(r)
    out = {}
    for dev, rs in by.items():
        last = max(rs, key=lambda r: r["event_time"])
        out[dev] = {"status": last["status"], "damage_loss": last["damage_loss"], "damage_pos_m": last["damage_pos_m"],
                    "last_event_time": last["event_time"], "messages": len(rs), "alert_messages": sum(r["status"] == "alert" for r in rs)}
    return out


def fleet_health_hourly(stg):
    by = defaultdict(list)
    for r in stg:
        by[r["event_time"][:13] + ":00:00"].append(r)
    out = {}
    for hour, rs in by.items():
        alerts = sum(r["status"] == "alert" for r in rs)
        delays = [r["delivery_delay_ms"] for r in rs]
        out[hour] = {"messages": len(rs), "devices": len({r["device_id"] for r in rs}), "alert_messages": alerts,
                     "alert_share": alerts / len(rs), "delay_p50_ms": nearest_rank(delays, 0.5), "delay_p99_ms": nearest_rank(delays, 0.99)}
    return out


def quality(rows):
    by = defaultdict(list)
    for r in rows:
        by[r["device_id"]].append(r)
    out = {}
    for dev, rs in by.items():
        seqs = {r["seq"] for r in rs}
        out[dev] = {"rows_delivered": len(rs), "duplicate_deliveries": len(rs) - len(seqs), "missing_seq": max(seqs) - min(seqs) + 1 - len(seqs),
                    "claims_to_be_another_device": sum(r["thing"] != r["device_id"] for r in rs)}
    return out
