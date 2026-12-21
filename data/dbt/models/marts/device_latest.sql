-- The newest state of every device in the lookback window: the "fleet status board".
select
    device_id,
    max_by(status, event_time) as status,
    max_by(damage_loss, event_time) as damage_loss,
    max_by(damage_pos_m, event_time) as damage_pos_m,
    max(event_time) as last_event_time,
    count(*) as messages,
    count_if(status = 'alert') as alert_messages
from {{ ref('stg_telemetry') }}
group by device_id
