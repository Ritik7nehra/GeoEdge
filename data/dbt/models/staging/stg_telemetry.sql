-- One row per (device_id, seq). Firehose delivers at least once and a re-run backfill repeats sequence numbers, so keep the
-- copy that arrived last. Reads only the last `lookback_days` arrival days, so the partition filter always applies.
select
    device_id,
    seq,
    platform,
    fw,
    schema_version,
    from_unixtime(ts / 1000) as event_time,
    from_unixtime(ingest_ts_ms / 1000) as ingest_time,
    ingest_ts_ms - ts as delivery_delay_ms,
    damage_found,
    damage_pos_m,
    damage_loss,
    damage_z,
    status,
    warn,
    thing,
    dt
from (
    select
        *,
        row_number() over (partition by device_id, seq order by ingest_ts_ms desc) as rn
    from {{ source('lake', 'telemetry') }}
    where dt >= cast(date_add('day', -{{ var('lookback_days') }}, current_date) as varchar)
)
where rn = 1
