"""The telemetry message is a contract between three places that are edited separately: the C++ `emit` command, the
Glue table (so Firehose can write Parquet and Athena can read it), and the IoT rules' SELECT lists. Nothing else
catches a drift between them before a deploy, so this does."""
import json
import re
import subprocess
import unittest

from helpers import BINARY, ROOT

TF = ROOT / "cloud" / "terraform"
ADDED_BY_IOT_RULE = {"thing", "ingest_ts_ms"}               # not sent by devices: the telemetry rule adds them
FROM_TOPIC_OR_COMPUTED = {"device_id", "ingest_ts_ms", "expires_at"}   # aliases the other rules compute


def glue_columns():
    text = (TF / "lake.tf").read_text()
    return re.findall(r'\{ name = "(\w+)", type = "([^"]+)" \}', text)


def emit_keys_in_source():
    src = (ROOT / "src" / "emit_cmd.cpp").read_text()
    body = src[src.index('std::printf('):src.index("std::fflush")]
    return set(re.findall(r'\\"(\w+)\\":', body))


def rule_selects():
    """(rule sql, plain fields, aliases) for every IoT rule in the Terraform."""
    out = []
    for f in sorted(TF.glob("*.tf")):
        for sql in re.findall(r'^\s*sql\s*=\s*"(SELECT .*?)"\s*$', f.read_text(), flags=re.M):
            select = re.match(r"SELECT (.*?) FROM ", sql).group(1)
            fields, depth, cur = [], 0, ""
            for ch in select:
                depth += ch == "("
                depth -= ch == ")"
                if ch == "," and depth == 0:
                    fields.append(cur.strip())
                    cur = ""
                else:
                    cur += ch
            fields.append(cur.strip())
            plain = [x for x in fields if re.fullmatch(r"\w+", x)]
            aliases = [m.group(1) for x in fields if (m := re.search(r" AS (\w+)$", x))]
            out.append((sql, plain, aliases))
    return out


class ContractTests(unittest.TestCase):
    def test_glue_table_lists_exactly_the_emitted_fields_plus_what_the_rule_adds(self):
        cols = [name for name, _ in glue_columns()]
        self.assertEqual(len(cols), len(set(cols)), "duplicate Glue column")
        self.assertEqual(set(cols) - ADDED_BY_IOT_RULE, emit_keys_in_source())

    def test_glue_types_match_the_json_types(self):
        types = dict(glue_columns())
        self.assertEqual(types["schema_version"], "int")
        self.assertEqual(types["ts"], "bigint")
        self.assertEqual(types["tip_mm"], "array<double>")
        self.assertEqual(types["damage_found"], "boolean")

    @unittest.skipUnless(BINARY.exists(), f"build the binary first ({BINARY})")
    def test_a_real_message_fits_the_table(self):
        types = dict(glue_columns())
        for args in (["--device", "arm-1"], ["--device", "arm-2", "--loss", "0.35"]):
            out = subprocess.run([str(BINARY), "emit", *args, "--messages", "3"], capture_output=True, text=True, check=True).stdout
            for line in out.splitlines():
                msg = json.loads(line)
                self.assertLessEqual(set(msg), set(types) - ADDED_BY_IOT_RULE, "a field the lake would not store")
                for key, value in msg.items():
                    kind = types[key]
                    if kind in ("bigint", "int"):
                        self.assertIsInstance(value, int, key)
                    elif kind == "double":
                        self.assertIsInstance(value, (int, float), key)
                    elif kind == "boolean":
                        self.assertIsInstance(value, bool, key)
                    elif kind == "string":
                        self.assertIsInstance(value, str, key)
                    elif kind == "array<double>":
                        self.assertTrue(all(isinstance(v, (int, float)) for v in value), key)

    def test_every_iot_rule_reads_only_fields_the_device_sends(self):
        rules = rule_selects()
        self.assertGreaterEqual(len(rules), 2)
        sendable = emit_keys_in_source()
        for sql, plain, aliases in rules:
            self.assertLessEqual(set(plain), sendable, sql)
            self.assertLessEqual(set(aliases), ADDED_BY_IOT_RULE | FROM_TOPIC_OR_COMPUTED, sql)
            if "SELECT *" not in sql:
                # Rules that list fields must take the device id from the topic, never from the payload.
                self.assertIn("topic(3) AS device_id", sql)
                self.assertNotIn("device_id,", sql.split(" FROM ")[0].replace("topic(3) AS device_id,", ""))

    def test_alert_handler_reads_fields_the_alert_rule_sends(self):
        sql = next(s for s, _, _ in rule_selects() if "WHERE damage_found = true" in s)
        sent = set(re.findall(r"(\w+)(?:,| FROM)", sql.split(" FROM ")[0] + ",")) | {"device_id"}
        needed = {"device_id", "seq", "ts", "schema_version", "platform", "damage_found", "damage_pos_m", "damage_loss", "damage_z"}
        self.assertLessEqual(needed, sent | {"damage_found"})   # damage_found is in the WHERE and the SELECT

    def test_message_fields_are_documented(self):
        doc = (ROOT / "docs" / "CLOUD.md").read_text()
        for key in emit_keys_in_source():
            self.assertTrue(key in doc, f"{key} is emitted but not described in docs/CLOUD.md")


if __name__ == "__main__":
    unittest.main()
