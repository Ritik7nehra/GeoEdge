-- Athena queries for the GeoEdge lake. Run in the workgroup and database printed by `terraform output`.
-- Replace <db> with the Glue database (e.g. geoedge_dev_lake). `dt` is the date Firehose received the record.

-- 1. Latest message of every device, with its damage status
SELECT device_id, max_by(status, ts) AS status, max_by(damage_loss, ts) AS loss, max_by(damage_pos_m, ts) AS position_m, max(ts) AS last_ts
FROM <db>.telemetry
WHERE dt >= cast(current_date - interval '1' day AS varchar)
GROUP BY device_id
ORDER BY last_ts DESC;

-- 2. Devices that have raised an alert, how long ago it first happened and how many messages since
SELECT device_id, min(from_unixtime(ts / 1000)) AS first_alert, count(*) AS alert_messages, avg(damage_loss) AS mean_loss
FROM <db>.telemetry
WHERE status = 'alert' AND dt >= cast(current_date - interval '7' day AS varchar)
GROUP BY device_id
ORDER BY first_alert;

-- 3. Fleet health per hour: share of messages with an alert
SELECT date_trunc('hour', from_unixtime(ts / 1000)) AS hour,
       count(*) AS messages,
       avg(CASE WHEN status = 'alert' THEN 1.0 ELSE 0.0 END) AS alert_share
FROM <db>.telemetry
WHERE dt >= cast(current_date - interval '7' day AS varchar)
GROUP BY 1
ORDER BY 1;

-- 4. Delivery delay from device clock to cloud (device ts vs IoT Core's ingest time); large values mean a slow link or clock drift
SELECT approx_percentile(ingest_ts_ms - ts, 0.5) AS p50_ms, approx_percentile(ingest_ts_ms - ts, 0.99) AS p99_ms
FROM <db>.telemetry
WHERE dt >= cast(current_date - interval '1' day AS varchar);

-- 5. Spoofing check: payload device_id must equal the authenticated topic name (thing)
SELECT thing, device_id, count(*) AS messages
FROM <db>.telemetry
WHERE thing <> device_id
GROUP BY thing, device_id;
