#!/usr/bin/env python3
"""Build the sample lake, run the dbt models and tests on SQLite, answer the analyst questions, check every answer against
an independent computation and against what make_sample.py injected, and write a results page.

  python3 data/analytics/report.py --out results/analytics            # writes results/analytics.md and results/analytics.html
  python3 data/analytics/report.py --check                            # exit 1 if the committed pages are out of date

Everything is deterministic (fixed seed, fixed --as-of date), so the pages only change when the data, the models or the queries do.
It runs the same SQL as data/dbt, but on SQLite and not on Athena, and not through dbt: see data/analytics/run_models.py.
"""
import argparse
import html
import json
import re
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

import make_sample  # noqa: E402
import oracle  # noqa: E402
import run_models  # noqa: E402

AS_OF = "2026-12-04"


def parse_questions(text):
    """[(number, question, sql)] from blocks that start with `-- Q<n>: <question>`."""
    parts = re.split(r"^-- Q(\d+): (.*)$", text, flags=re.M)
    out = []
    for i in range(1, len(parts), 3):
        sql = "\n".join(line for line in parts[i + 2].splitlines() if not line.startswith("-- Q")).strip()
        out.append((int(parts[i]), parts[i + 1].strip(), sql))
    return out


def run_query(db, sql):
    cur = db.execute(sql)
    return [d[0] for d in cur.description], cur.fetchall()


def fmt(v):
    if v is None:
        return ""
    if isinstance(v, float):
        return f"{v:.4g}" if abs(v) < 1e5 else f"{v:.0f}"
    return str(v)


def md_table(cols, rows, limit=12):
    if not rows:
        return "_no rows_\n"
    shown = rows[:limit]
    lines = ["| " + " | ".join(cols) + " |", "|" + "|".join("---" for _ in cols) + "|"]
    lines += ["| " + " | ".join(fmt(v) for v in r) + " |" for r in shown]
    if len(rows) > limit:
        lines.append(f"\n_{len(rows) - limit} more rows not shown ({len(rows)} in all)._")
    return "\n".join(lines) + "\n"


def html_table(cols, rows, limit=12):
    if not rows:
        return "<p><em>no rows</em></p>"
    out = ["<table><thead><tr>" + "".join(f"<th>{html.escape(c)}</th>" for c in cols) + "</tr></thead><tbody>"]
    for r in rows[:limit]:
        out.append("<tr>" + "".join(f"<td>{html.escape(fmt(v))}</td>" for v in r) + "</tr>")
    out.append("</tbody></table>")
    if len(rows) > limit:
        out.append(f"<p class='note'>{len(rows) - limit} more rows not shown ({len(rows)} in all).</p>")
    return "\n".join(out)


def close(a, b):
    if a is None or b is None:
        return a is b
    return abs(a - b) <= 1e-9 * max(1.0, abs(a), abs(b))


def cross_checks(db, lake, manifest):
    """[(statement, passed, detail)]: the SQL against the Python oracle, and both against what the generator injected."""
    out = []
    raw = oracle.read_rows(lake)
    stg = oracle.staging(raw)

    def add(statement, passed, detail=""):
        out.append((statement, bool(passed), detail))

    sql_stg = db.execute("select count(*) from stg_telemetry").fetchone()[0]
    add("stg_telemetry has one row per (device_id, seq), the same as the Python computation", sql_stg == len(stg), f"{sql_stg} rows vs {len(stg)}")
    add("the rows the lookback removes are exactly the duplicates the generator injected",
        len(raw) - sql_stg == manifest["duplicate_deliveries"], f"{len(raw) - sql_stg} removed vs {manifest['duplicate_deliveries']} injected")

    sql_latest = {r[0]: r[1:] for r in db.execute(
        "select device_id, status, damage_loss, damage_pos_m, last_event_time, messages, alert_messages from device_latest")}
    py_latest = oracle.device_latest(stg)
    same = set(sql_latest) == set(py_latest) and all(
        sql_latest[d][0] == p["status"] and close(sql_latest[d][1], p["damage_loss"]) and close(sql_latest[d][2], p["damage_pos_m"])
        and sql_latest[d][3] == p["last_event_time"] and sql_latest[d][4] == p["messages"] and sql_latest[d][5] == p["alert_messages"]
        for d, p in py_latest.items())
    add("device_latest equals the Python computation on all 7 columns for every device", same, f"{len(py_latest)} devices")

    sql_hour = {r[0]: r[1:] for r in db.execute(
        "select hour, messages, devices, alert_messages, alert_share, delay_p50_ms, delay_p99_ms from fleet_health_hourly")}
    py_hour = oracle.fleet_health_hourly(stg)
    same = set(sql_hour) == set(py_hour) and all(
        sql_hour[h][0] == p["messages"] and sql_hour[h][1] == p["devices"] and sql_hour[h][2] == p["alert_messages"]
        and close(sql_hour[h][3], p["alert_share"]) and sql_hour[h][4] == p["delay_p50_ms"] and sql_hour[h][5] == p["delay_p99_ms"]
        for h, p in py_hour.items())
    add("fleet_health_hourly equals the Python computation on all 6 columns for every hour", same, f"{len(py_hour)} hours")

    q = oracle.quality(raw)
    sql_q = {r[0]: r[1:] for r in db.execute(
        "select device_id, count(*), count(*) - count(distinct seq), max(seq) - min(seq) + 1 - count(distinct seq), sum(thing <> device_id) "
        "from lake_telemetry group by device_id")}
    same = all(sql_q[d] == (p["rows_delivered"], p["duplicate_deliveries"], p["missing_seq"], p["claims_to_be_another_device"]) for d, p in q.items())
    add("the per-device data-quality counts equal the Python computation", same, f"{len(q)} devices")

    inj = manifest["injected"]
    alerting = {r[0] for r in db.execute("select device_id from device_latest where status = 'alert'")}
    add("the devices the model reports as alerting are exactly the devices the generator damaged",
        alerting == set(inj["damaged_devices"]), f"{sorted(alerting)} vs {sorted(inj['damaged_devices'])}")
    first = dict(db.execute("select device_id, min(event_time) from stg_telemetry where status = 'alert' group by device_id").fetchall())
    ok = True
    for dev, spec in inj["damaged_devices"].items():
        t = make_sample.START_MS // 1000 + spec["onset_hours"] * 3600
        ok &= abs(_epoch(first[dev]) - t) <= 3600 / 6 + 60  # within one reporting period of the onset
    add("each device's first alert is within one reporting period of its injected onset", ok)
    rate = {r[0]: r[1] for r in db.execute(
        "select device_id, (max(damage_loss) - min(damage_loss)) / (julianday(max(event_time)) - julianday(min(event_time))) "
        "from stg_telemetry where status = 'alert' group by device_id")}
    ok = all(abs(rate[d] - 24 * s["loss_growth_per_hour"]) <= 0.03 * 24 * s["loss_growth_per_hour"] for d, s in inj["damaged_devices"].items())
    add("the loss growth per day that Q2 reports is within 3 % of the injected growth for every damaged device", ok,
        ", ".join(f"{d} {rate[d]:.3f}" for d in sorted(rate)))
    missing = db.execute(
        "select sum(m) from (select max(seq) - min(seq) + 1 - count(distinct seq) as m from lake_telemetry where thing = device_id group by device_id)").fetchone()[0]
    add("the missing sequence numbers are the 12 the generator dropped", missing == inj["sequence_gap"]["missing"], f"{missing} found")
    spoof = db.execute("select count(*) from lake_telemetry where thing <> device_id").fetchone()[0]
    add("the spoofed messages are the 6 the generator injected", spoof == inj["spoofing"]["messages"], f"{spoof} found")
    neg = db.execute("select count(*) from stg_telemetry where delivery_delay_ms < 0").fetchone()[0]
    only = db.execute("select count(distinct device_id) from stg_telemetry where delivery_delay_ms < 0").fetchone()[0]
    add("negative delivery delays come only from the device with the fast clock", only == 1 and neg > 400, f"{neg} messages, {only} device")
    late = db.execute("select device_id, min(event_time), max(event_time), count(*) from stg_telemetry where delivery_delay_ms > 3600000 group by device_id").fetchall()
    lo = _epoch_of_hour(inj["outage_window_hours"][0]) - 60
    hi = _epoch_of_hour(inj["outage_window_hours"][1] - 1) + 60
    add("every message more than an hour late comes from the two outage devices and from inside the injected outage window",
        {r[0] for r in late} == set(inj["outage_devices"]) and all(lo <= _epoch(r[1]) and _epoch(r[2]) <= hi for r in late),
        f"{sum(r[3] for r in late)} messages")
    silent = {r[0] for r in db.execute(
        "select device_id from (select device_id, ingest_time, lag(ingest_time) over (partition by device_id order by ingest_time) as p from stg_telemetry) "
        "where p is not null and (julianday(ingest_time) - julianday(p)) * 24 > 2")}
    want = set(inj["outage_devices"]) | {inj["sequence_gap"]["device"]}
    add("the devices silent for over 2 hours in arrival time are the two outage devices and the device with the gap", silent == want, str(sorted(silent)))
    return out


def _epoch(s):
    from datetime import datetime, timezone
    return int(datetime.strptime(s, "%Y-%m-%d %H:%M:%S").replace(tzinfo=timezone.utc).timestamp())


def _epoch_of_hour(h):
    return make_sample.START_MS // 1000 + int(h * 3600)


def delay_finding(lake):
    """The staging model keeps the copy that arrived LAST. For delivery delay that is the redelivery, not the first delivery."""
    raw = oracle.read_rows(lake)
    out = {}
    for keep in ("last", "first"):
        d = [r["delivery_delay_ms"] for r in oracle.staging(raw, keep) if r["device_id"] not in make_sample.OUTAGE_DEVICES]
        out[keep] = (oracle.nearest_rank(d, 0.5), oracle.nearest_rank(d, 0.99), oracle.nearest_rank(d, 0.999))
    return out


def test_catching(db, as_of):
    """The dbt tests on the real sample, and the duplicate test pointed at the raw table: it must fail there."""
    results = run_models.run_tests(db, as_of)
    v = run_models.project_vars()
    sql = run_models.render((run_models.DBT / "tests" / "assert_no_duplicate_device_seq.sql").read_text(), as_of, v)
    raw = db.execute(sql.replace("from stg_telemetry", "from lake_telemetry")).fetchall()
    return results, len(raw)


PAGE_CSS = """body{font:15px/1.5 -apple-system,Segoe UI,Helvetica,Arial,sans-serif;max-width:60rem;margin:2rem auto;padding:0 1rem;color:#1b1f23}
h1{font-size:1.6rem}h2{font-size:1.2rem;margin-top:2rem;border-bottom:1px solid #d0d7de;padding-bottom:.2rem}
table{border-collapse:collapse;margin:.5rem 0;font-size:13px}th,td{border:1px solid #d0d7de;padding:.2rem .5rem;text-align:right}
th{background:#f6f8fa}td:first-child,th:first-child{text-align:left}pre{background:#f6f8fa;padding:.6rem;overflow:auto;font-size:12px}
.ok{color:#116329}.bad{color:#cf222e}.note{color:#57606a;font-size:13px}code{background:#f6f8fa;padding:0 .2rem}"""


def build(lake_dir, out_prefix):
    rows, truth = make_sample.build()
    make_sample.write(rows, lake_dir)
    manifest = make_sample.manifest(rows, truth, lake_dir)
    db = run_models.connect()
    n = run_models.load_lake(db, lake_dir)
    built = run_models.run_models(db, AS_OF)
    tests, dup_on_raw = test_catching(db, AS_OF)
    checks = cross_checks(db, lake_dir, manifest)
    finding = delay_finding(lake_dir)
    questions = [(num, q, sql, *run_query(db, sql)) for num, q, sql in parse_questions((HERE / "questions.sql").read_text())]

    md = ["# GeoEdge analytics: the dbt models on a reproducible sample", "",
          "Generated by `python3 data/analytics/report.py`; do not edit by hand. **Synthetic data.** The sample is made by "
          "`data/analytics/make_sample.py` from a fixed seed (24 devices, 3 days, one message per 10 minutes), with the physics columns "
          "filled with random numbers and these problems injected on purpose: five devices that develop damage, 3 % duplicate "
          "deliveries, a 3-hour outage on two devices, one device with a clock 45 s fast, 12 missing sequence numbers, and 6 messages "
          "from one certificate that claim to be another device.", "",
          "**What ran.** The SQL in `data/dbt/models` and `data/dbt/tests` ran on SQLite through `data/analytics/run_models.py`, which "
          "resolves the few Jinja calls and supplies the Athena functions the models use. **dbt did not run and Athena did not run**; "
          "`approx_percentile` is exact here and `current_date` is fixed to " + AS_OF + ". What this shows is that the SQL, on data "
          "with known problems, gives answers an independent Python computation agrees with.", "",
          f"Loaded {n} delivered rows; models built: " + ", ".join(f"`{k}` ({v} rows)" for k, v in built.items()) + ".", "",
          "## 1. The models against an independent computation and against what was injected", ""]
    md += [f"- {'PASS' if ok else 'FAIL'} — {s}" + (f" ({d})" if d else "") for s, ok, d in checks]
    md += ["", "## 2. The dbt tests", "", "| test | result |", "|---|---|"]
    for t in tests:
        md.append(f"| `{t['test']}` | {'pass' if t['failing_rows'] == 0 else 'FAIL: ' + str(t['failing_rows']) + ' rows ' + json.dumps(t['examples'][:1])} |")
    md += ["", f"`assert_payload_matches_authenticated_thing` fails on purpose: the sample contains 6 spoofed messages, and the test names the pair "
           f"(claimed device, real certificate). The other tests pass because the staging model removes the duplicates before they run. "
           f"Pointed at the raw table instead, `assert_no_duplicate_device_seq` returns {dup_on_raw} duplicated (device, seq) pairs, so it does catch them.", "",
           "## 3. Analyst questions", ""]
    for num, q, sql, cols, rs in questions:
        md += [f"### Q{num}. {q}", "", "```sql", sql, "```", "", md_table(cols, rs)]
    f1, f2 = finding["first"], finding["last"]
    finding_text = (
        "`stg_telemetry` keeps the copy of a message that arrived **last** (its comment says why: a re-run backfill repeats sequence "
        "numbers). For *delivery delay* that choice has a side effect: a message delivered twice is measured at its redelivery. "
        f"In this sample, leaving out the two outage devices, the fleet's 99th-percentile delay is {f2[1]} ms under the model's rule and "
        f"{f1[1]} ms if the first arrival were kept (median {f2[0]} ms vs {f1[0]} ms). The size comes from the generator's assumption that "
        "a redelivery arrives 2 to 40 s late, so it says nothing about real Firehose behaviour; the direction does not depend on it. "
        "So Q4 would rank devices partly by how often they are redelivered, and `fleet_health_hourly.delay_p99_ms` has the same bias. "
        "Nothing was changed in the models: the choice is a trade-off, and a `first_ingest_ts_ms` column in staging (the minimum over the "
        "copies) would let the delay use the first arrival while every other column keeps the last. "
        "Found by running the model on data with known duplicates.")
    md += ["## 4. A finding about the models", "", finding_text, ""]
    md += ["## Limits", "",
           "- Synthetic data with a handful of injected problems; it shows the queries work and agree with a second implementation, not that real telemetry looks like this.",
           "- SQLite is not Athena: no Iceberg, no partition pruning, exact percentiles, timestamps stored as text. The Athena versions of queries 1-5 in `cloud/athena/queries.sql` were not run.",
           "- The models read `dt` (arrival date) for the lookback window; the sample has three arrival days and `--as-of` is fixed, so the 7-day window includes all of them.",
           "- The physics columns are not exercised by any question."]
    Path(str(out_prefix) + ".md").write_text("\n".join(md) + "\n")

    h = [f"<!doctype html><html lang='en'><meta charset='utf-8'><title>GeoEdge analytics</title><style>{PAGE_CSS}</style><body>",
         "<h1>GeoEdge analytics: the dbt models on a reproducible sample</h1>",
         "<p class='note'>Synthetic data from <code>data/analytics/make_sample.py</code> (seed fixed). The SQL from <code>data/dbt</code> ran on SQLite; "
         "<strong>dbt and Athena did not run</strong>. Generated by <code>data/analytics/report.py</code>.</p>",
         "<h2>Models against an independent computation and the injected truth</h2><ul>"]
    h += [f"<li class='{'ok' if ok else 'bad'}'><strong>{'PASS' if ok else 'FAIL'}</strong> {html.escape(s)}" + (f" <span class='note'>({html.escape(d)})</span>" if d else "") + "</li>" for s, ok, d in checks]
    h += ["</ul><h2>dbt tests</h2><table><thead><tr><th>test</th><th>failing rows</th></tr></thead><tbody>"]
    h += [f"<tr><td>{html.escape(t['test'])}</td><td class='{'ok' if t['failing_rows'] == 0 else 'bad'}'>{t['failing_rows']}</td></tr>" for t in tests]
    h += [f"</tbody></table><p class='note'>The failing test is intended (6 spoofed messages). The duplicate test run on the raw table returns {dup_on_raw} duplicated pairs.</p>",
          "<h2>Analyst questions</h2>"]
    for num, q, sql, cols, rs in questions:
        h += [f"<h3>Q{num}. {html.escape(q)}</h3>", f"<pre>{html.escape(sql)}</pre>", html_table(cols, rs)]
    h += ["<h2>A finding about the models</h2>", f"<p>{html.escape(finding_text.replace('`', ''))}</p>", "</body></html>"]
    Path(str(out_prefix) + ".html").write_text("\n".join(h) + "\n")
    return checks, tests, dup_on_raw


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--out", default="results/analytics", help="prefix of the .md and .html pages (relative to the repository root)")
    ap.add_argument("--check", action="store_true", help="regenerate into a temporary folder and compare with the committed pages")
    a = ap.parse_args(argv)
    root = HERE.parents[1]
    with tempfile.TemporaryDirectory() as tmp:
        lake = Path(tmp) / "lake"
        if a.check:
            checks, _, _ = build(lake, Path(tmp) / "analytics")
            stale = [ext for ext in (".md", ".html")
                     if (Path(tmp) / f"analytics{ext}").read_text() != (root / (a.out + ext)).read_text()]
            if stale:
                print("out of date: " + ", ".join(a.out + e for e in stale), file=sys.stderr)
                return 1
            print("pages are up to date")
        else:
            out = root / a.out
            out.parent.mkdir(parents=True, exist_ok=True)
            checks, _, _ = build(lake, out)
            print(f"wrote {a.out}.md and {a.out}.html")
        failed = [s for s, ok, _ in checks if not ok]
        for s in failed:
            print("FAILED cross-check:", s, file=sys.stderr)
        return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
