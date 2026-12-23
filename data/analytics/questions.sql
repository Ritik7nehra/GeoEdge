-- Analyst questions over the dbt models (SQLite dialect; the Athena versions of the first queries are in cloud/athena/queries.sql).
-- Each block starts with "-- Q<n>: <question>" and ends at the next one. Run by data/analytics/report.py.

-- Q1: Which devices are alerting right now, since when, and how bad is it?
with first_alert as (
    select device_id, min(event_time) as first_alert_time from stg_telemetry where status = 'alert' group by device_id
)
select d.device_id, round(d.damage_loss, 3) as loss, round(d.damage_pos_m, 3) as position_m, f.first_alert_time, d.alert_messages
from device_latest d
join first_alert f using (device_id)
where d.status = 'alert'
order by f.first_alert_time;

-- Q2: How fast is the damage growing on each alerting device (stiffness loss per day)?
select device_id,
       round(min(damage_loss), 3) as first_loss,
       round(max(damage_loss), 3) as last_loss,
       round((max(damage_loss) - min(damage_loss)) / (julianday(max(event_time)) - julianday(min(event_time))), 3) as loss_per_day
from stg_telemetry
where status = 'alert'
group by device_id
having count(*) > 10
order by loss_per_day desc;

-- Q3: Alert share per day and platform
select substr(event_time, 1, 10) as day, platform, count(*) as messages, count_if(status = 'alert') as alerts,
       round(1.0 * count_if(status = 'alert') / count(*), 4) as alert_share
from stg_telemetry
group by 1, 2
order by 1, 2;

-- Q4: Which devices have the worst delivery delay (cloud arrival minus device clock)?
select device_id,
       approx_percentile(delivery_delay_ms, 0.5) as p50_ms,
       approx_percentile(delivery_delay_ms, 0.99) as p99_ms,
       max(delivery_delay_ms) as max_ms
from stg_telemetry
group by device_id
order by p99_ms desc
limit 5;

-- Q5: Which devices have a clock that disagrees with the cloud's (a message that arrived before it was sent)?
select device_id, count_if(delivery_delay_ms < 0) as negative_delays, min(delivery_delay_ms) as min_delay_ms, count(*) as messages
from stg_telemetry
group by device_id
having negative_delays > 0;

-- Q6: Where is the data not clean? (duplicate deliveries, missing sequence numbers, payloads claiming to be another device)
select device_id,
       count(*) as rows_delivered,
       count(*) - count(distinct seq) as duplicate_deliveries,
       max(seq) - min(seq) + 1 - count(distinct seq) as missing_seq,
       sum(thing <> device_id) as claims_to_be_another_device
from lake_telemetry
group by device_id
having duplicate_deliveries > 0 or missing_seq > 0 or claims_to_be_another_device > 0
order by duplicate_deliveries + missing_seq + claims_to_be_another_device desc
limit 6;

-- Q7: Which hours had bad delivery (the 99th percentile of the delay above one minute)?
select hour, messages, delay_p50_ms, delay_p99_ms
from fleet_health_hourly
where delay_p99_ms > 60000
order by hour;

-- Q8: Did any device go quiet for more than 30 minutes in event time (the device's own clock)?
select device_id, prev_time as quiet_from, event_time as quiet_until,
       round((julianday(event_time) - julianday(prev_time)) * 24, 2) as hours_quiet
from (
    select device_id, event_time, lag(event_time) over (partition by device_id order by event_time) as prev_time
    from stg_telemetry
)
where prev_time is not null and (julianday(event_time) - julianday(prev_time)) * 24 > 0.5
order by hours_quiet desc;

-- Q9: And in arrival time (the cloud's clock)? A link outage shows here and not in Q8, because the device kept measuring.
select device_id, prev_arrival as silent_from, ingest_time as silent_until,
       round((julianday(ingest_time) - julianday(prev_arrival)) * 24, 2) as hours_silent
from (
    select device_id, ingest_time, lag(ingest_time) over (partition by device_id order by ingest_time) as prev_arrival
    from stg_telemetry
)
where prev_arrival is not null and (julianday(ingest_time) - julianday(prev_arrival)) * 24 > 2
order by hours_silent desc;
