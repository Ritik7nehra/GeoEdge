# Query 4 reports negative delays for backfills

**Found:** while writing the clock-skew drill. `cloud/athena/queries.sql` query 4 reports `ingest_ts_ms - ts`, "delivery delay".
Without `--realtime`, `fleet.py` stamps message *n* at `t0 + n x period` (simulated time) while the cloud stamps arrival with the
real clock, so a fast backfill has timestamps in the future and the "delay" is negative. A device with a clock that runs ahead
looks the same.

**Layer:** data semantics (a metric whose meaning depends on how the data was produced), not infrastructure.

**Fix / prevention:** documented here and in `docs/ALERTS.md`: read query 4 and `AlertLatencyMs` only for `--realtime` runs.
`scripts/drills/clock_skew.py` reproduces the three readings (normal, behind, ahead). Partitions are by arrival date, not `ts`,
so negative values do not misplace data.
