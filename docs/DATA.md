# Data engineering: quality checks, models and compaction

Phase 5 of `docs/PORTFOLIO_PLAN.md` (option A). What was run, and what was only written:

| Piece | Where | Status |
|---|---|---|
| Data-quality checker for the lake layout | `data/dq/check_lake.py`, `make data-quality` | **Run** on a fresh 20-device fleet lake (600 rows, passes) and by `cloud/tests/test_data_quality.py` (14 tests, each defect injected) |
| dbt project: staging, two marts, tests | `data/dbt/` | **dbt itself: written, not run** (dbt is not installed, no AWS); checked against the Glue schema by `cloud/tests/test_dbt_static.py`. **The same SQL: run on SQLite** against a reproducible sample, see "Analytics on a sample" below |
| Sample dataset, analyst queries, results page | `data/analytics/`, `results/analytics.md` / `.html`, `make analytics` | **Run.** Synthetic data with six injected problems; 13 cross-checks, 15 dbt tests, 9 questions; 21 tests in `cloud/tests/test_analytics.py` |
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

## Analytics on a sample

`dbt` and Athena are not available here, so the claim "the models work" had never been tested. `data/analytics/` closes the part of that
gap that can be closed without them.

```
python3 data/analytics/make_sample.py build/analytics/lake --check    # 24 devices, 3 days, byte-identical on every machine (sha256 in sample_manifest.json)
python3 data/analytics/run_models.py build/analytics/lake             # the dbt models and tests, on SQLite
make analytics                                                        # everything, and rewrites results/analytics.md and .html
```

* `make_sample.py` writes a lake in the S3 layout (`dt=YYYY-MM-DD/<device>.jsonl`) from a seeded integer generator, with problems
  injected at known places: five devices that develop damage (at different rates), 3 % duplicate deliveries, a 3-hour link outage on two
  devices, a device whose clock is 45 s fast, 12 missing sequence numbers, and a certificate that publishes 6 messages claiming to be
  another device. `--clean` leaves out everything except the damage. **The physics columns are random numbers**: only ids, times,
  status and damage fields are meaningful.
* `run_models.py` reads the SQL files of `data/dbt` (models, singular tests, the generic tests in `schema.yml`), resolves the few Jinja
  calls (`source`, `ref`, `var`, `config`), replaces `current_date` by a fixed date, and runs the SQL on SQLite with the Athena
  functions it uses supplied as small functions. It is **not dbt**: no compilation, no adapter, no `dbt build`, and a generic test
  other than `not_null`/`unique`/`accepted_values` would be refused, not run.
* `oracle.py` recomputes the three models and the data-quality counts in plain Python from the raw lines. `report.py` compares the two,
  and compares both with what the generator injected (the alerting devices are the damaged ones, the loss growth per day is within 3 %
  of the injected rate, the 12 missing sequence numbers, the 6 spoofed messages, the fast-clock device, the outage devices).
* `questions.sql` holds nine analyst questions; `results/analytics.md` (and `.html`, standalone) shows each query with its answer.

What it found: the `assert_payload_matches_authenticated_thing` test fails on the sample, as it should (6 spoofed messages), while the
duplicate test passes because staging removes duplicates first; pointed at the raw table it returns 276 pairs. A mutation test removes
the de-duplication from staging and checks that the tests and cross-checks notice. And one weakness in the models: "keep the copy that
arrived last" makes `delivery_delay_ms` measure the redelivery, not the first arrival (the page quantifies it on the sample's assumed
redelivery timing; nothing was changed in the models).

What it does not show: that Athena accepts the models (Trino SQL, never parsed here), that dbt resolves them, what scan bytes cost, or
anything about real telemetry. SQLite computes exact percentiles where Athena's `approx_percentile` is approximate.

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
