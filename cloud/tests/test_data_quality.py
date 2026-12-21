"""The lake data-quality checker (data/dq/check_lake.py): it must pass real output and catch each defect it claims to."""
import contextlib
import copy
import io
import json
import subprocess
import tempfile
import unittest
from pathlib import Path

import helpers  # noqa: F401
from helpers import BINARY, ROOT

import check_lake
from test_contract import glue_columns


def real_messages(device="arm-0003", n=12, *extra):
    out = subprocess.run([str(BINARY), "emit", "--device", device, "--messages", str(n), "--t0", "1700000000000", *extra],
                         capture_output=True, text=True, timeout=60, check=True)
    return [json.loads(line) for line in out.stdout.splitlines()]


def records(msgs, partition="2023-11-14"):
    return [(partition, "dev.jsonl", i + 1, m, json.dumps(m)) for i, m in enumerate(msgs)]


def failed(report):
    return {c["check"] for c in report["checks"] if not c["ok"]}


@unittest.skipUnless(BINARY.exists(), f"build the binary first ({BINARY})")
class DataQuality(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.healthy = real_messages("arm-0001", 12, "--seed", "4")
        cls.damaged = real_messages("arm-0003", 12, "--loss", "0.35", "--pos", "0.5", "--seed", "3")

    def test_columns_equal_the_glue_table(self):
        self.assertEqual({n: t for n, t in glue_columns()}, {n: t for n, (t, _) in check_lake.COLUMNS.items()})

    def test_real_output_passes_every_check(self):
        report = check_lake.check(records(self.healthy + self.damaged))
        self.assertEqual(failed(report), set(), report)
        self.assertTrue(report["ok"])
        self.assertEqual(report["rows"], 24)
        self.assertEqual(report["devices"], 2)

    def test_a_duplicate_device_and_seq_is_caught(self):
        report = check_lake.check(records(self.healthy + [self.healthy[3]]))
        self.assertEqual(failed(report), {"no_duplicate_device_seq"})

    def test_a_missing_sequence_number_is_caught(self):
        report = check_lake.check(records(self.healthy[:5] + self.healthy[6:]))
        self.assertEqual(failed(report), {"sequence_gaps"})
        self.assertEqual(report["checks"][-1]["affected"], 1)

    def test_status_that_contradicts_damage_found_is_caught(self):
        bad = copy.deepcopy(self.damaged[-1])
        bad["status"] = "ok"
        self.assertEqual(failed(check_lake.check(records([bad]))), {"status_matches_damage_found"})

    def test_a_status_outside_the_two_values_is_caught(self):
        bad = copy.deepcopy(self.healthy[0])
        bad["status"] = "warning"
        self.assertEqual(failed(check_lake.check(records([bad]))), {"status_values"})

    def test_wrong_types_are_caught_and_a_bool_is_not_a_number(self):
        a, b = copy.deepcopy(self.healthy[0]), copy.deepcopy(self.healthy[1])
        a["ts"] = "1700000000000"
        b["damage_loss"] = True
        report = check_lake.check(records([a, b]))
        self.assertIn("column_types", failed(report))
        self.assertEqual(report["checks"][2]["affected"], 2)

    def test_a_missing_required_column_and_an_unknown_column_are_caught(self):
        a, b = copy.deepcopy(self.healthy[0]), copy.deepcopy(self.healthy[1])
        del a["fw"]
        b["extra"] = 1
        self.assertEqual(failed(check_lake.check(records([a, b]))), {"required_columns_present", "no_unknown_columns"})

    def test_array_length_loss_range_and_schema_version(self):
        a = copy.deepcopy(self.healthy[0])
        a["tip_mm"] = [1.0, 2.0]
        a["damage_loss"] = 1.5
        a["schema_version"] = 2
        self.assertEqual(failed(check_lake.check(records([a]))), {"array_lengths", "damage_loss_in_range", "known_schema_version"})

    def test_a_payload_that_claims_to_be_another_device_is_caught(self):
        a = copy.deepcopy(self.healthy[0])
        a["thing"] = "arm-0099"
        self.assertEqual(failed(check_lake.check(records([a]))), {"device_matches_authenticated_thing"})

    def test_a_line_that_is_not_json_is_caught(self):
        report = check_lake.check([("2023-11-14", "dev.jsonl", 1, None, "{oops")])
        self.assertEqual(failed(report), {"parseable_json"})

    def test_late_and_negative_delays_are_warnings_not_failures(self):
        late, ahead, fine = (copy.deepcopy(self.healthy[i]) for i in (0, 1, 2))
        late["ingest_ts_ms"] = late["ts"] + 2 * 3_600_000
        ahead["ingest_ts_ms"] = ahead["ts"] - 5000
        fine["ingest_ts_ms"] = fine["ts"] + 200
        report = check_lake.check(records([late, ahead, fine]))
        self.assertTrue(report["ok"])
        self.assertEqual({w["check"] for w in report["warnings"]}, {"late_data", "negative_delivery_delay"})

    def test_an_empty_lake_does_not_pass(self):
        self.assertFalse(check_lake.check([])["ok"])

    def test_the_command_line_reads_the_folder_layout_and_sets_the_exit_code(self):
        with tempfile.TemporaryDirectory() as d, contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
            part = Path(d) / "dt=2023-11-14"
            part.mkdir()
            (part / "arm-0001.jsonl").write_text("\n".join(json.dumps(m) for m in self.healthy) + "\n")
            self.assertEqual(check_lake.main([d]), 0)
            with open(part / "arm-0001.jsonl", "a") as f:
                f.write(json.dumps(self.healthy[2]) + "\n")      # the same message again, as a re-run backfill would
            self.assertEqual(check_lake.main([d]), 1)
            empty = Path(d) / "empty"
            empty.mkdir()
            self.assertEqual(check_lake.main([str(empty)]), 2)


if __name__ == "__main__":
    unittest.main()
