select device_id, seq, status, damage_found
from {{ ref('stg_telemetry') }}
where (status = 'alert') <> damage_found
