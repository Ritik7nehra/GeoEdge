#!/usr/bin/env python3
"""Data-quality checks for the telemetry lake.

Runs on the local lake layout that `cloud/fleet/fleet.py --sink dir:PATH` writes (PATH/dt=YYYY-MM-DD/<device>.jsonl), which
has the same fields as the Parquet files in S3. The checks are the ones worth running on the real lake as well (schema,
nulls, duplicates, gaps, late data, internal consistency); against S3 you would run the same rules in Athena. Nothing here
talks to AWS.

    python3 data/dq/check_lake.py build/lake
    python3 data/dq/check_lake.py build/lake --max-delay-ms 600000 --json

Exit code: 0 all checks pass, 1 at least one check failed, 2 no data found.
A "warning" does not change the exit code: it marks something that is legal but worth looking at.
"""
import argparse
import json
import sys
from collections import defaultdict
from pathlib import Path

KNOWN_SCHEMA_VERSIONS = {1}

# name -> (Glue type, required). Must equal the Glue table in cloud/terraform/lake.tf; cloud/tests/test_data_quality.py
# checks that, so the two cannot drift apart unnoticed.
COLUMNS = {
    "device_id": ("string", True),
    "ts": ("bigint", True),
    "seq": ("bigint", True),
    "platform": ("string", True),
    "fw": ("string", True),
    "schema_version": ("int", True),
    "tip_mm": ("array<double>", True),
    "force_n": ("array<double>", True),
    "moment_nm": ("array<double>", True),
    "damage_found": ("boolean", True),
    "damage_pos_m": ("double", True),
    "damage_loss": ("double", True),
    "damage_z": ("double", True),
    "status": ("string", True),
    "warn": ("string", False),            # only when the solver did not converge
    "thing": ("string", False),           # added by the IoT rule, so absent in a local lake
    "ingest_ts_ms": ("bigint", False),    # likewise
}
ARRAY_LENGTHS = {"tip_mm": 3, "force_n": 3, "moment_nm": 3}


def is_type(value, glue_type):
    if glue_type == "string":
        return isinstance(value, str)
    if glue_type in ("bigint", "int"):
        return isinstance(value, int) and not isinstance(value, bool)
    if glue_type == "double":
        return isinstance(value, (int, float)) and not isinstance(value, bool)
    if glue_type == "boolean":
        return isinstance(value, bool)
    if glue_type == "array<double>":
        return isinstance(value, list) and all(isinstance(x, (int, float)) and not isinstance(x, bool) for x in value)
    raise ValueError(glue_type)


def read_lake(root):
    """Yield (partition, file name, line number, parsed record or None, raw text) for every line of every file."""
    for path in sorted(Path(root).glob("dt=*/*.jsonl")):
        partition = path.parent.name[3:]
        with open(path, encoding="utf-8") as f:
            for n, line in enumerate(f, 1):
                line = line.strip()
                if not line:
                    continue
                try:
                    yield partition, path.name, n, json.loads(line), line
                except json.JSONDecodeError:
                    yield partition, path.name, n, None, line


def check(records, max_delay_ms=3_600_000):
    """records: iterable of (partition, source, line_no, dict-or-None, raw). Returns a report dict."""
    failures = defaultdict(list)    # check name -> examples
    warnings = defaultdict(list)
    counts = defaultdict(int)       # check name -> how many records were affected
    rows = 0
    seen = {}
    seqs = defaultdict(set)
    null_counts = defaultdict(int)

    def fail(name, where, detail):
        counts[name] += 1
        if len(failures[name]) < 3:
            failures[name].append(f"{where}: {detail}")

    def warn(name, where, detail):
        counts[name] += 1
        if len(warnings[name]) < 3:
            warnings[name].append(f"{where}: {detail}")

    for partition, source, line_no, rec, _raw in records:
        rows += 1
        where = f"{partition}/{source}:{line_no}"
        if rec is None or not isinstance(rec, dict):
            fail("parseable_json", where, "line is not a JSON object")
            continue
        for col, (glue_type, required) in COLUMNS.items():
            if col not in rec or rec[col] is None:
                if required:
                    null_counts[col] += 1
                    fail("required_columns_present", where, f"{col} is missing or null")
                continue
            if not is_type(rec[col], glue_type):
                fail("column_types", where, f"{col}={rec[col]!r} is not {glue_type}")
        for col in rec:
            if col not in COLUMNS:
                fail("no_unknown_columns", where, f"unexpected field {col!r}")
        for col, n in ARRAY_LENGTHS.items():
            if isinstance(rec.get(col), list) and len(rec[col]) != n:
                fail("array_lengths", where, f"{col} has {len(rec[col])} values, expected {n}")
        if rec.get("schema_version") is not None and rec.get("schema_version") not in KNOWN_SCHEMA_VERSIONS:
            fail("known_schema_version", where, f"schema_version {rec['schema_version']!r}")

        # consistency inside one message
        if isinstance(rec.get("damage_found"), bool) and isinstance(rec.get("status"), str):
            if rec["status"] not in ("ok", "alert"):
                fail("status_values", where, f"status {rec['status']!r}")
            elif (rec["status"] == "alert") != rec["damage_found"]:
                fail("status_matches_damage_found", where, f"status={rec['status']} damage_found={rec['damage_found']}")
        loss = rec.get("damage_loss")
        if isinstance(loss, (int, float)) and not isinstance(loss, bool) and not 0.0 <= loss <= 1.0:
            fail("damage_loss_in_range", where, f"damage_loss={loss}")
        if rec.get("thing") is not None and rec.get("thing") != rec.get("device_id"):
            fail("device_matches_authenticated_thing", where, f"thing={rec['thing']!r} device_id={rec.get('device_id')!r}")

        # duplicates and gaps are per (device, seq)
        dev, seq = rec.get("device_id"), rec.get("seq")
        if isinstance(dev, str) and isinstance(seq, int) and not isinstance(seq, bool):
            key = (dev, seq)
            if key in seen:
                fail("no_duplicate_device_seq", where, f"{dev} seq {seq} also at {seen[key]}")
            else:
                seen[key] = where
            seqs[dev].add(seq)

        # timing
        ts, ingest = rec.get("ts"), rec.get("ingest_ts_ms")
        if isinstance(ts, int) and isinstance(ingest, int) and not isinstance(ts, bool) and not isinstance(ingest, bool):
            delay = ingest - ts
            if delay < 0:
                warn("negative_delivery_delay", where, f"{delay} ms (device clock ahead, or a backfill; see docs/postmortems)")
            elif delay > max_delay_ms:
                warn("late_data", where, f"{delay} ms after the device timestamp")

    gaps = 0
    for dev, s in seqs.items():
        gaps += (max(s) - min(s) + 1) - len(s)
    if gaps:
        counts["sequence_gaps"] = gaps
        failures["sequence_gaps"].append(f"{gaps} missing sequence numbers across {len(seqs)} devices")

    names = (
        ["parseable_json", "required_columns_present", "column_types", "no_unknown_columns", "array_lengths",
         "known_schema_version", "status_values", "status_matches_damage_found", "damage_loss_in_range",
         "device_matches_authenticated_thing", "no_duplicate_device_seq", "sequence_gaps"]
    )
    checks = [{"check": n, "ok": n not in failures, "affected": counts.get(n, 0), "examples": failures.get(n, [])} for n in names]
    warns = [{"check": n, "affected": counts[n], "examples": e} for n, e in warnings.items()]
    return {
        "rows": rows,
        "devices": len(seqs),
        "ok": all(c["ok"] for c in checks) and rows > 0,
        "checks": checks,
        "warnings": warns,
        "null_counts": dict(null_counts),
    }


def render(report):
    lines = [f"rows {report['rows']}, devices {report['devices']}"]
    for c in report["checks"]:
        lines.append(f"  {'ok  ' if c['ok'] else 'FAIL'} {c['check']}" + ("" if c["ok"] else f"  ({c['affected']} affected)"))
        lines += [f"         {e}" for e in c["examples"]]
    for w in report["warnings"]:
        lines.append(f"  warn {w['check']}  ({w['affected']} affected)")
        lines += [f"         {e}" for e in w["examples"]]
    lines.append("RESULT: " + ("pass" if report["ok"] else "FAIL"))
    return "\n".join(lines)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("lake", help="folder with dt=YYYY-MM-DD/*.jsonl")
    ap.add_argument("--max-delay-ms", type=int, default=3_600_000, help="warn when ingest_ts_ms - ts is larger (default 1 h)")
    ap.add_argument("--json", action="store_true", help="print the report as JSON")
    args = ap.parse_args(argv)
    report = check(read_lake(args.lake), args.max_delay_ms)
    print(json.dumps(report, indent=2) if args.json else render(report))
    if report["rows"] == 0:
        print(f"no records under {args.lake}", file=sys.stderr)
        return 2
    return 0 if report["ok"] else 1


if __name__ == "__main__":
    sys.exit(main())
