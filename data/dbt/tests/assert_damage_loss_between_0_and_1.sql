select device_id, seq, damage_loss
from {{ ref('stg_telemetry') }}
where damage_loss < 0 or damage_loss > 1
