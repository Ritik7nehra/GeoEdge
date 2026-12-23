"""Tests for data/analytics: the reproducible sample, the SQLite runner for the dbt project, the independent oracle and the results page.
These do not run dbt or Athena (neither is installed); they check that the SQL in data/dbt gives the answers an independent computation gives,
on data with known problems, and that the committed results pages are the ones the code produces."""
import json
import sqlite3
import sys
import tempfile
import unittest
from pathlib import Path

import helpers  # noqa: F401
from helpers import ROOT

sys.path.insert(0, str(ROOT / "data" / "analytics"))
import make_sample  # noqa: E402
import oracle  # noqa: E402
import report  # noqa: E402
import run_models  # noqa: E402

MANIFEST = json.loads((ROOT / "data" / "analytics" / "sample_manifest.json").read_text())


class Fixture(unittest.TestCase):
    """One sample lake and one populated database for the whole module (building them takes a second or two)."""

    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.lake = Path(cls.tmp.name) / "lake"
        cls.rows, cls.truth = make_sample.build()
        make_sample.write(cls.rows, cls.lake)
        cls.manifest = make_sample.manifest(cls.rows, cls.truth, cls.lake)
        cls.db = run_models.connect()
        run_models.load_lake(cls.db, cls.lake)
        cls.built = run_models.run_models(cls.db, report.AS_OF)

    @classmethod
    def tearDownClass(cls):
        cls.db.close()
        cls.tmp.cleanup()


class Sample(Fixture):
    def test_matches_the_committed_manifest(self):
        self.assertEqual(self.manifest, MANIFEST)

    def test_is_deterministic(self):
        again, _ = make_sample.build()
        self.assertEqual(again, self.rows)

    def test_injected_problems_are_in_the_data(self):
        inj = MANIFEST["injected"]
        self.assertEqual(MANIFEST["duplicate_deliveries"], len(self.rows) - len({(r["device_id"], r["seq"]) for r in self.rows}))
        self.assertEqual(len(self.truth["dropped"]), inj["sequence_gap"]["missing"])
        self.assertEqual(sum(r["thing"] != r["device_id"] for r in self.rows), inj["spoofing"]["messages"])
        self.assertTrue(any(r["ingest_ts_ms"] - r["ts"] < 0 for r in self.rows))

    def test_clean_variant_has_no_injected_problems_except_damage(self):
        rows, _ = make_sample.build(problems=False)
        keys = {(r["device_id"], r["seq"]) for r in rows}
        self.assertEqual(len(keys), len(rows))
        self.assertTrue(all(r["thing"] == r["device_id"] for r in rows))
        self.assertTrue(all(r["ingest_ts_ms"] > r["ts"] for r in rows))
        self.assertTrue(any(r["status"] == "alert" for r in rows))

    def test_records_have_the_schema_of_the_lake(self):
        """The sample is accepted by the data-quality checker's column rules, apart from the problems injected on purpose."""
        import check_lake
        rep = check_lake.check(check_lake.read_lake(self.lake))
        failed = {c["check"] for c in rep["checks"] if not c["ok"]}
        self.assertEqual(failed, {"device_matches_authenticated_thing", "no_duplicate_device_seq", "sequence_gaps"})
        clean = Path(self.tmp.name) / "clean"
        rows, _ = make_sample.build(problems=False)
        make_sample.write(rows, clean)
        self.assertTrue(check_lake.check(check_lake.read_lake(clean))["ok"])


class Shim(unittest.TestCase):
    def setUp(self):
        self.db = run_models.connect()

    def q(self, sql):
        return self.db.execute(sql).fetchall()

    def test_count_if(self):
        self.assertEqual(self.q("select count_if(x > 1) from (select 1 x union all select 2 union all select 3)"), [(2,)])

    def test_max_by_ignores_null_keys(self):
        self.assertEqual(self.q("select max_by(v, k) from (select 'a' v, 1 k union all select 'b', 3 union all select 'c', null)"), [("b",)])

    def test_approx_percentile_nearest_rank(self):
        vals = " union all ".join(f"select {i} v" for i in range(1, 101))
        self.assertEqual(self.q(f"select approx_percentile(v, 0.5), approx_percentile(v, 0.99) from ({vals})"), [(51, 100)])
        self.assertEqual(self.q("select approx_percentile(v, 0.5) from (select 1 v where 0)"), [(None,)])

    def test_time_functions(self):
        self.assertEqual(self.q("select from_unixtime(1796083200)"), [("2026-12-01 00:00:00",)])
        self.assertEqual(self.q("select date_trunc('hour', '2026-12-01 05:47:12')"), [("2026-12-01 05:00:00",)])
        self.assertEqual(self.q("select date_add('day', -7, '2026-12-04')"), [("2026-11-27",)])
        with self.assertRaises(sqlite3.OperationalError):
            self.q("select date_trunc('week', '2026-12-01 05:47:12')")

    def test_render_resolves_jinja_and_refuses_what_it_cannot(self):
        v = {"lookback_days": 7}
        sql = run_models.render("select * from {{ source('lake', 'telemetry') }} join {{ ref('x') }} "
                                "where dt >= date_add('day', -{{ var('lookback_days') }}, current_date) {{ config(a='b') }}", "2026-12-04", v)
        self.assertEqual(sql.split(), "select * from lake_telemetry join x where dt >= date_add('day', -7, '2026-12-04')".split())
        with self.assertRaises(ValueError):
            run_models.render("select {{ some_macro(1) }}", "2026-12-04", v)


class Models(Fixture):
    def test_every_model_and_test_file_of_the_project_ran(self):
        files = {p.stem for p in (ROOT / "data" / "dbt" / "models").rglob("*.sql")}
        self.assertEqual(set(self.built), files)
        self.assertTrue(all(n > 0 for n in self.built.values()))
        tests = run_models.run_tests(self.db, report.AS_OF)
        singular = {t["test"] for t in tests if t["kind"] == "singular"}
        self.assertEqual(singular, {p.stem for p in (ROOT / "data" / "dbt" / "tests").glob("*.sql")})
        self.assertFalse([t for t in tests if t["kind"] == "skipped"], "generic tests were skipped: needs PyYAML or ruby")

    def test_models_equal_the_independent_computation_and_the_injected_truth(self):
        checks = report.cross_checks(self.db, self.lake, MANIFEST)
        self.assertGreaterEqual(len(checks), 12)
        self.assertEqual([s for s, ok, _ in checks if not ok], [])

    def test_only_the_spoofing_test_fails_on_the_sample(self):
        failing = [t["test"] for t in run_models.run_tests(self.db, report.AS_OF) if t["failing_rows"]]
        self.assertEqual(failing, ["assert_payload_matches_authenticated_thing"])

    def test_all_tests_pass_on_the_clean_sample(self):
        rows, _ = make_sample.build(problems=False)
        clean = Path(self.tmp.name) / "clean2"
        make_sample.write(rows, clean)
        db = run_models.connect()
        run_models.load_lake(db, clean)
        run_models.run_models(db, report.AS_OF)
        self.assertEqual([t["test"] for t in run_models.run_tests(db, report.AS_OF) if t["failing_rows"]], [])

    def test_a_broken_staging_model_is_caught(self):
        """Mutation check: staging without the de-duplication must fail the duplicate test and the cross-checks."""
        db = run_models.connect()
        run_models.load_lake(db, self.lake)
        run_models.run_models(db, report.AS_OF)
        sql = run_models.render((ROOT / "data/dbt/models/staging/stg_telemetry.sql").read_text(), report.AS_OF, run_models.project_vars())
        self.assertIn("where rn = 1", sql)
        db.execute("drop view stg_telemetry")
        db.execute("create view stg_telemetry as " + sql.replace("where rn = 1", "where rn >= 1"))
        failing = [t["test"] for t in run_models.run_tests(db, report.AS_OF) if t["failing_rows"]]
        self.assertIn("assert_no_duplicate_device_seq", failing)
        self.assertTrue([s for s, ok, _ in report.cross_checks(db, self.lake, MANIFEST) if not ok])

    def test_lookback_window_uses_the_fixed_date(self):
        """With --as-of far in the future every arrival day is outside the window and the staging model is empty."""
        db = run_models.connect()
        run_models.load_lake(db, self.lake)
        run_models.run_models(db, "2027-06-01")
        self.assertEqual(db.execute("select count(*) from stg_telemetry").fetchone()[0], 0)


class Questions(Fixture):
    def test_every_question_runs_and_answers(self):
        qs = report.parse_questions((ROOT / "data" / "analytics" / "questions.sql").read_text())
        self.assertEqual([n for n, _, _ in qs], list(range(1, len(qs) + 1)))
        for n, q, sql in qs:
            cols, rows = report.run_query(self.db, sql)
            self.assertTrue(rows, f"Q{n} ({q}) returned nothing")

    def test_known_answers(self):
        qs = {n: sql for n, _, sql in report.parse_questions((ROOT / "data" / "analytics" / "questions.sql").read_text())}
        _, q1 = report.run_query(self.db, qs[1])
        self.assertEqual({r[0] for r in q1}, set(MANIFEST["injected"]["damaged_devices"]))
        _, q5 = report.run_query(self.db, qs[5])
        self.assertEqual([r[0] for r in q5], [MANIFEST["injected"]["clock_ahead_device"]])
        _, q9 = report.run_query(self.db, qs[9])
        self.assertEqual({r[0] for r in q9}, set(MANIFEST["injected"]["outage_devices"]) | {MANIFEST["injected"]["sequence_gap"]["device"]})


class Oracle(unittest.TestCase):
    def test_nearest_rank_and_dedupe_on_hand_made_rows(self):
        self.assertEqual(oracle.nearest_rank([5, 1, 3], 0.5), 3)
        self.assertEqual(oracle.nearest_rank([], 0.5), None)
        rows = [{"device_id": "a", "seq": 1, "ingest_ts_ms": 10, "v": "early"}, {"device_id": "a", "seq": 1, "ingest_ts_ms": 20, "v": "late"},
                {"device_id": "a", "seq": 2, "ingest_ts_ms": 5, "v": "only"}]
        self.assertEqual({k: r["v"] for k, r in oracle.dedupe(rows).items()}, {("a", 1): "late", ("a", 2): "only"})
        self.assertEqual({k: r["v"] for k, r in oracle.dedupe(rows, "first").items()}, {("a", 1): "early", ("a", 2): "only"})


class Page(unittest.TestCase):
    def test_committed_results_pages_are_up_to_date(self):
        """results/analytics.md and .html are generated; they must be what the code produces now (a changed model, query or sample shows here)."""
        self.assertEqual(report.main(["--check"]), 0)

    def test_page_states_what_did_not_run(self):
        text = (ROOT / "results" / "analytics.md").read_text()
        self.assertIn("dbt did not run and Athena did not run", text)
        self.assertNotIn("FAIL —", text)


if __name__ == "__main__":
    unittest.main()
