#!/usr/bin/env python3
"""Run the repository's dbt models and tests on SQLite, against a local lake (a folder of dt=YYYY-MM-DD/*.jsonl).

  python3 data/analytics/make_sample.py build/analytics/lake
  python3 data/analytics/run_models.py build/analytics/lake [--db build/analytics/lake.db] [--as-of 2026-12-04] [--json]

WHAT THIS IS, AND IS NOT. It is not dbt. dbt is not installed here and there is no Athena behind it. What it does is take the files in
data/dbt (models/staging/*.sql, models/marts/*.sql, tests/*.sql and the generic tests in models/schema.yml), resolve the few Jinja calls
they contain (source, ref, var, config) and run the SQL as written in SQLite, with the Athena functions they use provided as small
user-defined functions (from_unixtime, date_trunc, date_add, count_if, max_by, approx_percentile). Differences from Athena to keep in mind:
approx_percentile here is exact (nearest rank); timestamps are text; `current_date` is replaced by the fixed --as-of date so that
the lookback window, and therefore the result, does not depend on the day it is run; the Iceberg table format of fleet_health_hourly is ignored.
The point is that the same SQL, on a reproducible dataset with known problems, gives answers that an independent Python computation
(data/analytics/oracle.py) agrees with, and that the dbt tests fail when they should.
"""
import argparse
import json
import re
import sqlite3
import subprocess
import shutil
import sys
from datetime import datetime, timedelta, timezone
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
DBT = ROOT / "data" / "dbt"

COLUMNS = [  # (name, sqlite type)
    ("device_id", "TEXT"), ("ts", "INTEGER"), ("seq", "INTEGER"), ("platform", "TEXT"), ("fw", "TEXT"), ("schema_version", "INTEGER"),
    ("tip_mm", "TEXT"), ("force_n", "TEXT"), ("moment_nm", "TEXT"), ("damage_found", "INTEGER"), ("damage_pos_m", "REAL"),
    ("damage_loss", "REAL"), ("damage_z", "REAL"), ("status", "TEXT"), ("warn", "TEXT"), ("thing", "TEXT"), ("ingest_ts_ms", "INTEGER"),
    ("dt", "TEXT"),
]


# ---------------------------------------------------------------- Athena functions the models use


class CountIf:
    def __init__(self):
        self.n = 0

    def step(self, v):
        self.n += 1 if v else 0

    def finalize(self):
        return self.n


class MaxBy:
    def __init__(self):
        self.best = None
        self.val = None

    def step(self, value, by):
        if by is not None and (self.best is None or by > self.best):
            self.best, self.val = by, value

    def finalize(self):
        return self.val


class ApproxPercentile:
    """Exact nearest rank: the value at index floor(p * n), clipped. Athena's is approximate."""

    def __init__(self):
        self.v = []
        self.p = 0.5

    def step(self, value, p):
        if value is not None:
            self.v.append(value)
        self.p = p

    def finalize(self):
        if not self.v:
            return None
        v = sorted(self.v)
        return v[min(len(v) - 1, int(self.p * len(v)))]


def from_unixtime(sec):
    return None if sec is None else datetime.fromtimestamp(int(sec), tz=timezone.utc).strftime("%Y-%m-%d %H:%M:%S")


def date_trunc(unit, ts):
    if ts is None:
        return None
    if unit == "hour":
        return ts[:13] + ":00:00"
    if unit == "day":
        return ts[:10] + " 00:00:00"
    raise ValueError(f"date_trunc unit {unit!r} is not provided by this shim")


def date_add(unit, n, d):
    if unit != "day":
        raise ValueError(f"date_add unit {unit!r} is not provided by this shim")
    return (datetime.strptime(d[:10], "%Y-%m-%d") + timedelta(days=int(n))).strftime("%Y-%m-%d")


def connect(path=":memory:"):
    db = sqlite3.connect(path)
    db.create_aggregate("count_if", 1, CountIf)
    db.create_aggregate("max_by", 2, MaxBy)
    db.create_aggregate("approx_percentile", 2, ApproxPercentile)
    db.create_function("from_unixtime", 1, from_unixtime, deterministic=True)
    db.create_function("date_trunc", 2, date_trunc, deterministic=True)
    db.create_function("date_add", 3, date_add, deterministic=True)
    return db


# ---------------------------------------------------------------- loading the lake


def load_lake(db, lake):
    db.execute("DROP TABLE IF EXISTS lake_telemetry")
    db.execute("CREATE TABLE lake_telemetry (" + ", ".join(f"{c} {t}" for c, t in COLUMNS) + ")")
    n = 0
    for path in sorted(Path(lake).glob("dt=*/*.jsonl")):
        dt = path.parent.name[3:]
        rows = []
        for line in path.read_text(encoding="utf-8").splitlines():
            if not line.strip():
                continue
            r = json.loads(line)
            rows.append(tuple(
                dt if c == "dt" else
                json.dumps(r.get(c)) if c in ("tip_mm", "force_n", "moment_nm") else
                (None if r.get(c) is None else int(r[c]) if c == "damage_found" else r[c])
                for c, _ in COLUMNS))
        db.executemany(f"INSERT INTO lake_telemetry VALUES ({','.join('?' * len(COLUMNS))})", rows)
        n += len(rows)
    db.commit()
    return n


# ---------------------------------------------------------------- the dbt project, read and rendered


def project_vars():
    text = (DBT / "dbt_project.yml").read_text()
    block = text[text.index("vars:"):]
    out = {}
    for m in re.finditer(r"^\s{2}(\w+):\s*([^\s#]+)", block, flags=re.M):
        v = m.group(2)
        out[m.group(1)] = int(v) if v.isdigit() else v
    return out


def render(sql, as_of, vars_):
    sql = re.sub(r"\{\{\s*config\([^}]*\)\s*\}\}", "", sql)
    sql = re.sub(r"\{\{\s*source\('(\w+)',\s*'(\w+)'\)\s*\}\}", lambda m: f"{m.group(1)}_{m.group(2)}", sql)
    sql = re.sub(r"\{\{\s*ref\('(\w+)'\)\s*\}\}", lambda m: m.group(1), sql)
    sql = re.sub(r"\{\{\s*var\('(\w+)'\)\s*\}\}", lambda m: str(vars_[m.group(1)]), sql)
    sql = re.sub(r"\bcurrent_date\b", f"'{as_of}'", sql)
    if "{{" in sql or "{%" in sql:
        raise ValueError("unresolved Jinja left in a model: " + sql[sql.index("{"):][:60])
    return sql


def models():
    """{name: (path, kind)} in dependency order (a model after every model it refs)."""
    found = {p.stem: (p, p.parent.name) for p in sorted((DBT / "models").rglob("*.sql"))}
    deps = {n: set(re.findall(r"ref\('(\w+)'\)", p.read_text())) for n, (p, _) in found.items()}
    order, done = [], set()
    while len(order) < len(found):
        ready = sorted(n for n in found if n not in done and deps[n] <= done)
        if not ready:
            raise ValueError("circular refs between models")
        order += ready
        done |= set(ready)
    return {n: found[n] for n in order}


def run_models(db, as_of):
    v = project_vars()
    out = {}
    for name, (path, kind) in models().items():
        sql = render(path.read_text(), as_of, v)
        db.execute(f"DROP VIEW IF EXISTS {name}")
        db.execute(f"DROP TABLE IF EXISTS {name}")
        db.execute(f"CREATE {'VIEW' if kind == 'staging' else 'TABLE'} {name} AS {sql}")
        out[name] = db.execute(f"SELECT count(*) FROM {name}").fetchone()[0]
    db.commit()
    return out


def load_yaml(path):
    try:
        import yaml  # optional

        return yaml.safe_load(Path(path).read_text())
    except ImportError:
        ruby = shutil.which("ruby")
        if not ruby:
            return None
        r = subprocess.run([ruby, "-ryaml", "-rjson", "-e", "puts JSON.generate(YAML.load(File.read(ARGV[0])))", str(path)],
                           capture_output=True, text=True, check=True)
        return json.loads(r.stdout)


def generic_tests():
    """(model, column, test name, arguments) for the tests declared in models/schema.yml."""
    doc = load_yaml(DBT / "models" / "schema.yml")
    if doc is None:
        return None
    out = []
    for m in doc["models"]:
        for col in m.get("columns", []):
            for t in col.get("tests", []):
                if isinstance(t, str):
                    out.append((m["name"], col["name"], t, {}))
                else:
                    (name, args), = t.items()
                    out.append((m["name"], col["name"], name, args or {}))
    return out


def run_tests(db, as_of):
    """Every test returns the rows that break its rule; it passes when there are none. Returns a list of dicts."""
    v = project_vars()
    results = []
    for path in sorted((DBT / "tests").glob("*.sql")):
        rows = db.execute(render(path.read_text(), as_of, v)).fetchall()
        results.append({"test": path.stem, "kind": "singular", "failing_rows": len(rows), "examples": [list(r) for r in rows[:3]]})
    tests = generic_tests()
    if tests is None:
        results.append({"test": "schema.yml generic tests", "kind": "skipped", "failing_rows": 0, "examples": ["needs PyYAML or ruby"]})
        return results
    for model, col, name, args in tests:
        if name == "not_null":
            sql = f"select * from {model} where {col} is null"
        elif name == "unique":
            sql = f"select {col}, count(*) from {model} group by {col} having count(*) > 1"
        elif name == "accepted_values":
            vals = ", ".join(repr(x) for x in args["values"])
            sql = f"select {col} from {model} where {col} not in ({vals})"
        else:
            raise ValueError(f"generic test {name!r} is not implemented by this runner")
        rows = db.execute(sql).fetchall()
        results.append({"test": f"{name}({model}.{col})", "kind": "generic", "failing_rows": len(rows), "examples": [list(r) for r in rows[:3]]})
    return results


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("lake")
    ap.add_argument("--db", default=":memory:")
    ap.add_argument("--as-of", default="2026-12-04", help="replaces current_date in the models (default: the day after the sample ends)")
    ap.add_argument("--json", action="store_true")
    a = ap.parse_args(argv)
    if a.db != ":memory:":
        Path(a.db).parent.mkdir(parents=True, exist_ok=True)
        Path(a.db).unlink(missing_ok=True)
    db = connect(a.db)
    rows = load_lake(db, a.lake)
    built = run_models(db, a.as_of)
    tests = run_tests(db, a.as_of)
    if a.json:
        print(json.dumps({"rows_loaded": rows, "models": built, "tests": tests}, indent=2))
    else:
        print(f"loaded {rows} rows from {a.lake}; as of {a.as_of}")
        for n, c in built.items():
            print(f"  model {n}: {c} rows")
        for t in tests:
            mark = "ok  " if t["failing_rows"] == 0 else "FAIL"
            extra = "" if t["failing_rows"] == 0 else f"  {t['failing_rows']} failing rows, e.g. {t['examples'][:2]}"
            print(f"  {mark} {t['kind']:8} {t['test']}{extra}")
    return 0 if all(t["failing_rows"] == 0 for t in tests) else 1


if __name__ == "__main__":
    sys.exit(main())
