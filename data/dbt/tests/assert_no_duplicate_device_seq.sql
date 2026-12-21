-- Returns the rows that break the rule; the test passes when there are none.
select device_id, seq, count(*) as copies
from {{ ref('stg_telemetry') }}
group by device_id, seq
having count(*) > 1
