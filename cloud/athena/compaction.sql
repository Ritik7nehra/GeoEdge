-- Compaction of the telemetry lake into an Iceberg table. NOT RUN: written from the Athena documentation and checked only by
-- cloud/tests/test_dbt_static.py (column names). Run it statement by statement in the workgroup from `terraform output`.
-- Replace <db> with the Glue database and <bucket> with the lake bucket. See docs/DATA.md for why and how to measure it.
--
-- Why: Firehose writes a Parquet file every 5 minutes (or 64 MB), so a day is hundreds of small files, and Athena pays per
-- file. This table holds the same rows deduplicated on (device_id, seq), one partition per day, and is rewritten into
-- larger files by OPTIMIZE. The raw `telemetry` table stays as the source of truth.

-- 1. Once. The location is outside the prefixes that S3 lifecycle rules expire (cloud/terraform/lake.tf).
CREATE TABLE <db>.telemetry_compacted (
  device_id string,
  ts bigint,
  seq bigint,
  platform string,
  fw string,
  schema_version int,
  tip_mm array<double>,
  force_n array<double>,
  moment_nm array<double>,
  damage_found boolean,
  damage_pos_m double,
  damage_loss double,
  damage_z double,
  status string,
  warn string,
  thing string,
  ingest_ts_ms bigint,
  event_time timestamp
)
PARTITIONED BY (day(event_time))
LOCATION 's3://<bucket>/iceberg/telemetry_compacted/'
TBLPROPERTIES ('table_type' = 'ICEBERG', 'format' = 'parquet');

-- 2. Daily, for one finished arrival day (replace 2026-01-31). Safe to run twice: rows already present are not inserted again.
MERGE INTO <db>.telemetry_compacted AS t
USING (
  SELECT device_id, ts, seq, platform, fw, schema_version, tip_mm, force_n, moment_nm, damage_found, damage_pos_m,
         damage_loss, damage_z, status, warn, thing, ingest_ts_ms, from_unixtime(ts / 1000) AS event_time
  FROM (
    SELECT *, row_number() OVER (PARTITION BY device_id, seq ORDER BY ingest_ts_ms DESC) AS rn
    FROM <db>.telemetry
    WHERE dt = '2026-01-31'
  )
  WHERE rn = 1
) AS s
ON t.device_id = s.device_id AND t.seq = s.seq
WHEN NOT MATCHED THEN INSERT (
  device_id, ts, seq, platform, fw, schema_version, tip_mm, force_n, moment_nm, damage_found, damage_pos_m,
  damage_loss, damage_z, status, warn, thing, ingest_ts_ms, event_time
) VALUES (
  s.device_id, s.ts, s.seq, s.platform, s.fw, s.schema_version, s.tip_mm, s.force_n, s.moment_nm, s.damage_found, s.damage_pos_m,
  s.damage_loss, s.damage_z, s.status, s.warn, s.thing, s.ingest_ts_ms, s.event_time
);

-- 3. After the daily merge: rewrite small files into larger ones, then delete files no snapshot needs any more.
OPTIMIZE <db>.telemetry_compacted REWRITE DATA USING BIN_PACK;
VACUUM <db>.telemetry_compacted;

-- 4. Retention for this table (S3 lifecycle rules must not touch iceberg/). Run, then VACUUM again.
DELETE FROM <db>.telemetry_compacted WHERE event_time < current_timestamp - interval '90' day;

-- 5. Same question against both tables, to compare "Data scanned" in the Athena console (or QueryExecution.Statistics.
--    DataScannedInBytes from `aws athena get-query-execution`). Record both numbers in docs/evidence/ with the file counts.
SELECT date_trunc('hour', from_unixtime(ts / 1000)) AS hour, count(*) AS messages
FROM <db>.telemetry
WHERE dt >= cast(current_date - interval '7' day AS varchar)
GROUP BY 1 ORDER BY 1;

SELECT date_trunc('hour', event_time) AS hour, count(*) AS messages
FROM <db>.telemetry_compacted
WHERE event_time >= current_timestamp - interval '7' day
GROUP BY 1 ORDER BY 1;
