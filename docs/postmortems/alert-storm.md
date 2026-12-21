# One alert per message

**Found:** while planning the live alert path, by running `geoedge emit --device arm-0003 --loss 0.35 --pos 0.5 --seed 3
--messages 20` and counting `"status":"alert"` lines: 20 of 20, starting with the first message.

**Why it matters:** the obvious design (IoT rule on `damage_found = true`, Lambda sends an e-mail) would send one e-mail per
message, 20 for a 20-message run and one every 10 seconds for a damaged device left running. Real alerting needs to know whether
an alert is *new*.

**Layer:** application design, not infrastructure. Nothing in AWS would have shown a fault: every service would have behaved correctly.

**Diagnosis path:** application output first (the `emit` lines), not logs or metrics; no network or OS question arose.

**Fix:** an alert lifecycle with a per-device pointer item and conditional transactions (`docs/ALERTS.md`): one open alert per
device, counters on later messages, idempotent on `(device_id, seq)`, acknowledge with a mute window, dead-letter queue for bad
messages.

**Prevention:** `cloud/tests/test_alertstore.py` (20 messages give 1 alert and 1 notification; redelivery and out-of-order
messages change nothing; a failed notification is retried exactly once), `cloud/tests/test_alert_pipeline.py` (the same with real
`emit` output), `scripts/drills/alert_storm.py` (prints the comparison). Not yet checked against DynamoDB or SNS.
