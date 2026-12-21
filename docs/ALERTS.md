# Alert lifecycle (design)

Written before the Lambda code, from one measured fact: a damaged simulated device reports damage in **every** message
(`geoedge emit --loss 0.35` printed `alert` in 20 of 20 messages, from the first). A path that sends one notification per
damaging message would send 20. Run `python3 scripts/drills/alert_storm.py` to see it.

## Rules

1. **One open alert per device.** The first damaging message opens it and sends one notification; later ones only count.
2. **Redelivery is harmless.** SQS delivers at least once and not in order. A message changes the counters only if its `seq` is
   higher than the last one counted.
3. **A notification is never silently lost.** If publishing fails after the alert was written, the message fails, SQS redelivers
   it, and the retry notifies (once). The alert row says `notified: false` until then. (At-least-once: a crash between the SNS
   publish and the `notified` write can send the same e-mail twice.)
4. **Acknowledging closes it and mutes it for a window.** `POST /alerts/{id}/ack` sets `status = acked`. A device that is still
   damaged does not re-open an alert for `ack_suppress_seconds` (default 3600); after that, if it is still damaged, a new alert
   opens and notifies again. There is no automatic "healthy again" close: the IoT rule forwards only damaging messages, so the
   handler never sees recovery. An alert that nobody acknowledges stays open until its TTL (default 30 days).
5. **Bad messages go to a dead-letter queue, not into the table.** Malformed JSON, a bad device id, a negative `seq`, or a
   `schema_version` other than 1 raises; SQS retries three times, then moves the message to the DLQ, and the DLQ alarm fires.

## Data (one DynamoDB table, `<name>-alerts`)

| Item | `device_id` | `sk` | Important attributes |
|---|---|---|---|
| Alert | device | `A#<opened_ts, 13 digits>` | `alert_id` (`<device>.<opened_ts>`), `status` (`open`/`acked`), `opened_ts`, `device_ts`, `ingest_ts_ms`, `opened_seq`, `last_seq`, `hits`, `damage_*`, `notified`, `acked_ts`, `acked_by`, `expires_at` |
| Pointer | device | `OPEN` | `pstate` (`open`/`acked`), `alert_sk`, `opened_seq`, `last_seq`, `suppress_until_ms`, `expires_at` |

The pointer is what makes "one open alert per device" enforceable: DynamoDB cannot say "only one item with `status = open`
per device" over a changing sort key, but it can say "put this pointer only if none exists". Only alert items carry `status`
and `opened_ts`, so the secondary index `status-opened` (partition `status`, sort `opened_ts`) lists alerts and never pointers.
Access patterns: all open alerts newest first (index query), one device's alerts (query on `device_id`, `sk` begins with `A#`),
latest state of every device (the separate `device_state` table). Fleet history and hourly aggregates belong to Athena.

## Algorithm for one message (`cloud/lambda/common/alertstore.py`)

```
validate                      bad -> raise (retry, then DLQ)        no damage -> ignore
try open:  transaction { put alert  if no such item;
                         put pointer if none, or (acked and suppress window over) }
    ok                        -> notify (publish, then notified = true)            => "opened"
    pointer condition failed  -> an alert exists (or is muted):
        read pointer
        seq == opened_seq     -> if not notified: notify now                        => "opened"/"duplicate"
        else transaction { pointer.last_seq = seq  if last_seq < seq ;  alert.hits += 1 }
                ok  => "updated"      condition failed => "duplicate" (same or older seq)
    pointer gone (TTL)        -> try open again (at most three rounds)
```

## Limits, stated plainly

- Two writes per damaging message (a transaction), roughly 8,600 a day for one device at one message every 10 s. On-demand
  pricing makes that cents; a large fleet would count in batches instead.
- One partition (`status = open`) in the index. Fine for tens of devices; shard the key for thousands.
- The Lambda runs at most two copies at once, so two messages of one device can race; the loser's transaction conflicts and
  SQS retries it. That is correct but shows up as a retried message.
- A device reporting `damage_found` for one frame of noise would still open an alert. The detector's own robustness, not this
  code, decides what counts as damage.
- The condition and update expressions were run against a small emulation in `cloud/tests/fakes.py` that evaluates the real
  expression strings, **not against DynamoDB**. Run the same tests against DynamoDB Local or moto before trusting them.

## Measuring alert latency

Each alert stores `device_ts` (the device clock), `ingest_ts_ms` (IoT Core's clock) and `opened_ts` (the handler's clock).
The handler also emits `AlertLatencyMs = opened_ts - device ts` as a CloudWatch embedded metric. That number is meaningful only
when the fleet runs with `--realtime` (otherwise timestamps are simulated and may lie in the future, see
`scripts/drills/clock_skew.py`). No latency has been measured on AWS, so no target is set: measure first, then choose one.
