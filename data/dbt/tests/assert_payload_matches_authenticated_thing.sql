-- The same rule as Athena query 5: a payload must not claim to be a device other than the one whose certificate sent it.
select device_id, thing, count(*) as messages
from {{ ref('stg_telemetry') }}
where thing is not null and thing <> device_id
group by device_id, thing
