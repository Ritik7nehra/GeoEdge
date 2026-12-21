# Data engineering: quality checks, models and compaction

Phase 5 of `docs/PORTFOLIO_PLAN.md` (option A). What was run, and what was only written:

| Piece | Where | Status |
|---|---|---|
| Data-quality checker for the lake layout | `data/dq/check_lake.py`, `make data-quality` | **Run** on a fresh 20-device fleet lake (600 rows, passes) and by `cloud/tests/test_data_quality.py` (14 tests, each defect injected) |
| dbt project: staging, two marts, tests | `data/dbt/` | **Written, not run** (dbt is not installed, no AWS). Checked against the Glue schema by `cloud/tests/test_dbt_static.py` |
| Iceberg compaction (create, merge, optimize, vacuum, retention) | `cloud/athena/compaction.sql` | **Written, not run.** Column lists checked by `test_dbt_static.py` |
| Saved Athena queries | `cloud/terraform/athena_queries.tf` | Validated and plan-tested with a mocked provider; not applied |
| S3 expiry per prefix, not bucket-wide | `cloud/terraform/lake.tf` | Plan-tested (`tofu test`): no rule covers `iceberg/` |
| Scan bytes before and after compaction | | **Not measured.** It needs a lake with real files; the protocol is below |

## Data-quality checks

```
make data-quality                                 # fleet into build/lake_dq, then the checks
python3 data/dq/check_lake.py build/lake_dq --json
```

The checks: every line is a JSON object; required columns present and non-null; types match the Glue table (a boolean is not a
number); no unknown columns; array lengths (`tip_mm`, `force_n`, `moment_nm` have 3 values); known `schema_version`; `status` is
`ok` or `alert` and agrees with `damage_found`; `damage_loss` in 0..1; `thing` equals `device_id` when present (the spoofing
check of Athena query 5); no repeated `(device_id, seq)`; no missing sequence numbers. Warnings, which do not fail the run: a
delivery delay above `--max-delay-ms` (late data) and a negative delay (a device clock that runs ahead, or a backfill;
`docs/postmortems/query4-negative-delay.md`).

One thing it found about the project itself: the directory sink **appends**. Running `make fleet-demo` twice into the same
folder doubles every row, and `no_duplicate_device_seq` fails (1800 rows, 1200 flagged, after three runs). The same would happen on
S3 if a backfill is re-run or Firehose redelivers. That is why `stg_telemetry` and the compaction merge both deduplicate on
`(device_id, seq)`, and why `make data-quality` starts from an empty folder.

## dbt

`stg_telemetry` (view): one row per `(device_id, seq)`, the last copy to arrive, only the last `lookback_days` arrival days (the
`dt` filter must always be there: the Glue table uses partition projection and without it Athena scans everything).
`device_latest` (table): newest state per device. `fleet_health_hourly` (Iceberg table): messages, devices, alert share and
delivery delay per hour. Tests: `not_null`, `unique`, `accepted_values` (checked against what `emit` can produce), and four
singular tests (duplicates, status against `damage_found`, payload against authenticated thing, loss range).

To run it (not done): `pip install dbt-athena-community`, copy `data/dbt/profiles.yml.example` to `~/.dbt/profiles.yml`, fill in the
bucket, `cd data/dbt && dbt build`. The test keys use the pre-1.8 `tests:` spelling, which newer dbt versions accept with a
deprecation warning. The models are Trino SQL as Athena runs it; they have never been parsed by Athena.

## Compaction

Firehose flushes every 5 minutes or 64 MB, so a day becomes hundreds of small Parquet files and Athena pays per file.
`cloud/athena/compaction.sql` builds `telemetry_compacted`: Iceberg, partitioned by day of `event_time`, filled by an idempotent
`MERGE` per finished arrival day, then `OPTIMIZE ... REWRITE DATA USING BIN_PACK` and `VACUUM`. It lives under `iceberg/` in the
lake bucket. The S3 lifecycle rule used to cover the whole bucket; an age-based expiry can delete a data file that a table
snapshot still lists, so expiry is now per prefix and `iceberg/` has none. Retention for the compacted table is the `DELETE` plus
`VACUUM` in the file.

To measure it once there is a lake (not done): run the two queries at the end of `compaction.sql`, read `DataScannedInBytes` of
each (`aws athena get-query-execution --query-execution-id ...`), count the objects under `telemetry/dt=<day>/` and
`iceberg/telemetry_compacted/data/`, and put both numbers, the date range and the row count in `docs/evidence/`. A claim like
"scan bytes fell by X" is only allowed with those numbers; on a demo-sized lake the difference may be small or the other way.
