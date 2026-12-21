{{ config(table_type='iceberg', format='parquet') }}
-- Fleet health per hour. delivery_delay_ms is only meaningful for --realtime runs (docs/postmortems/query4-negative-delay.md).
select
    date_trunc('hour', event_time) as hour,
    count(*) as messages,
    count(distinct device_id) as devices,
    count_if(status = 'alert') as alert_messages,
    cast(count_if(status = 'alert') as double) / count(*) as alert_share,
    approx_percentile(delivery_delay_ms, 0.5) as delay_p50_ms,
    approx_percentile(delivery_delay_ms, 0.99) as delay_p99_ms
from {{ ref('stg_telemetry') }}
group by 1
