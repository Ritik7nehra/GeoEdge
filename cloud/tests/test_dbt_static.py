"""Static checks of the dbt project (data/dbt) and the Iceberg compaction SQL (cloud/athena/compaction.sql). dbt and Athena
are not run here, so these tests only catch the mistakes a text check can: a column the Glue table does not have, a model
that reads a column the staging model dropped, accepted values that differ from what `emit` can produce."""
import re
import unittest

import helpers  # noqa: F401
from helpers import ROOT, load_yaml_docs

import check_lake
from test_contract import glue_columns

DBT = ROOT / "data" / "dbt"
GLUE = dict(glue_columns())
# the partition key is declared separately from the columns in lake.tf
PARTITION_KEYS = re.findall(r'partition_keys \{\s*name = "(\w+)"', (ROOT / "cloud/terraform/lake.tf").read_text())
READABLE = set(GLUE) | set(PARTITION_KEYS)


def read(rel):
    return (DBT / rel).read_text()


def stg_outputs():
    """Column names the staging model produces: its bare select-list items and its `as` aliases."""
    sql = read("models/staging/stg_telemetry.sql")
    outer = sql[:sql.index("from (")]
    bare = re.findall(r"^\s{4}(\w+),?$", outer, flags=re.M)
    aliases = re.findall(r"\bas (\w+)\b", outer)
    return set(bare) | set(aliases)


def model_files():
    return {p.stem: p for p in (DBT / "models").rglob("*.sql")}


class DbtProject(unittest.TestCase):
    def test_project_and_profile_are_consistent(self):
        proj = load_yaml_docs(DBT / "dbt_project.yml")
        prof = load_yaml_docs(DBT / "profiles.yml.example")
        if proj is None or prof is None:
            self.skipTest("needs PyYAML or ruby")
        self.assertEqual(proj[0]["profile"], "geoedge")
        self.assertIn("geoedge", prof[0])
        self.assertEqual(prof[0]["geoedge"]["outputs"]["dev"]["type"], "athena")
        # the Glue database the source points at is the one Terraform creates: "<project>-<env>_lake" with - as _
        self.assertEqual(proj[0]["vars"]["lake_database"], "geoedge_dev_lake")
        self.assertIn('replace("${local.name}_lake", "-", "_")', (ROOT / "cloud/terraform/lake.tf").read_text())

    def test_every_ref_and_source_resolves(self):
        models = model_files()
        sources = load_yaml_docs(DBT / "models/sources.yml")
        if sources is None:
            self.skipTest("needs PyYAML or ruby")
        declared = {(s["name"], t["name"]) for s in sources[0]["sources"] for t in s["tables"]}
        for path in list((DBT / "models").rglob("*.sql")) + list((DBT / "tests").glob("*.sql")):
            text = path.read_text()
            for ref in re.findall(r"ref\('(\w+)'\)", text):
                self.assertIn(ref, models, f"{path.name} refs a model that does not exist")
            for src in re.findall(r"source\('(\w+)',\s*'(\w+)'\)", text):
                self.assertIn(src, declared, f"{path.name} reads an undeclared source")

    def test_source_columns_exist_in_the_glue_table(self):
        sources = load_yaml_docs(DBT / "models/sources.yml")
        if sources is None:
            self.skipTest("needs PyYAML or ruby")
        for table in sources[0]["sources"][0]["tables"]:
            for col in table["columns"]:
                self.assertIn(col["name"], READABLE, col["name"])

    def test_staging_reads_only_glue_columns_and_always_filters_the_partition(self):
        sql = read("models/staging/stg_telemetry.sql")
        outer = sql[:sql.index("from (")]
        for col in re.findall(r"^\s{4}(\w+),?$", outer, flags=re.M):
            self.assertIn(col, READABLE, f"stg_telemetry selects {col}, which is not in the Glue table")
        self.assertEqual(PARTITION_KEYS, ["dt"])
        for col in ("ts", "ingest_ts_ms", "device_id", "seq"):
            self.assertIn(col, GLUE)
        self.assertRegex(sql, r"where dt >= ")                       # partition projection: no dt filter means a full scan
        self.assertRegex(sql, r"partition by device_id, seq")        # the deduplication key

    def test_marts_only_use_what_staging_provides(self):
        provided = stg_outputs()
        dropped = set(GLUE) - provided          # Glue columns the staging model does not pass on (ts, tip_mm, ...)
        for name in ("device_latest", "fleet_health_hourly"):
            sql = re.sub(r"--.*", "", read(f"models/marts/{name}.sql"))
            words = set(re.findall(r"\b\w+\b", sql))
            self.assertEqual(words & dropped - {"status"}, set(), f"{name} uses a column staging dropped")

    def test_accepted_values_match_what_emit_can_produce(self):
        schema = load_yaml_docs(DBT / "models/schema.yml")
        if schema is None:
            self.skipTest("needs PyYAML or ruby")
        cols = {c["name"]: c for m in schema[0]["models"] if m["name"] == "stg_telemetry" for c in m["columns"]}

        def accepted(col):
            for t in cols[col]["tests"]:
                if isinstance(t, dict) and "accepted_values" in t:
                    return t["accepted_values"]["values"]

        emit_src = (ROOT / "src" / "emit_cmd.cpp").read_text()
        self.assertEqual(set(accepted("status")), {"ok", "alert"})
        for v in accepted("status"):
            self.assertIn(f'"{v}"', emit_src)
        for v in accepted("platform"):
            self.assertIn(f'"{v}"', emit_src)
        self.assertEqual(set(accepted("schema_version")), check_lake.KNOWN_SCHEMA_VERSIONS)

    def test_every_model_in_schema_yml_has_a_sql_file(self):
        schema = load_yaml_docs(DBT / "models/schema.yml")
        if schema is None:
            self.skipTest("needs PyYAML or ruby")
        for m in schema[0]["models"]:
            self.assertIn(m["name"], model_files())


class CompactionSql(unittest.TestCase):
    sql = (ROOT / "cloud" / "athena" / "compaction.sql").read_text()

    def create_columns(self):
        body = re.search(r"CREATE TABLE <db>\.telemetry_compacted \((.*?)\)\s*PARTITIONED BY", self.sql, flags=re.S).group(1)
        return [tuple(line.strip().rstrip(",").split(" ", 1)) for line in body.strip().splitlines()]

    def test_table_is_the_glue_table_plus_event_time(self):
        self.assertEqual(self.create_columns(), glue_columns() + [("event_time", "timestamp")])

    def test_merge_inserts_every_column_once(self):
        cols = [n for n, _ in self.create_columns()]
        inserted = re.search(r"WHEN NOT MATCHED THEN INSERT \((.*?)\)\s*VALUES", self.sql, flags=re.S).group(1)
        self.assertEqual([c.strip() for c in inserted.split(",")], cols)
        values = re.search(r"VALUES \((.*?)\);", self.sql, flags=re.S).group(1)
        self.assertEqual([v.strip() for v in values.split(",")], [f"s.{c}" for c in cols])

    def test_the_merge_is_idempotent_and_deduplicates(self):
        self.assertIn("ON t.device_id = s.device_id AND t.seq = s.seq", self.sql)
        self.assertIn("PARTITION BY device_id, seq", self.sql)

    def test_the_iceberg_location_is_not_under_an_expiring_prefix(self):
        location = re.search(r"LOCATION 's3://<bucket>/(\w+)/", self.sql).group(1)
        lake = (ROOT / "cloud/terraform/locals.tf").read_text()
        prefixes = re.search(r"expiring_prefixes = toset\(\[(.*?)\]\)", lake).group(1)
        self.assertNotIn(f'"{location}/"', prefixes)


if __name__ == "__main__":
    unittest.main()
