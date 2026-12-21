# Drill scripts

Re-runnable; each prints what it shows. They need `make` first (they use the real `build/geoedge`) and nothing else: no AWS,
Docker, boto3 or paho-mqtt. Which drills are reproduced, modelled or only written down: `docs/TROUBLESHOOTING.md`.

```sh
python3 scripts/drills/alert_storm.py      # 20 damaging messages: 20 notifications naively, 1 with the alert store
python3 scripts/drills/clock_skew.py       # ingest_ts_ms - ts for a normal, slow and fast device clock
python3 scripts/drills/poison_message.py   # malformed and newer-schema messages reach the dead-letter queue after 3 receives
python3 scripts/drills/broker_down.py      # the fleet counts failures, stays alive, exits with code 3
```
