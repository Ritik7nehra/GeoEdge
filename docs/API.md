# HTTP API

API Gateway HTTP API in front of one Lambda (`cloud/lambda/api/api_handler.py`). Every route uses **IAM authorisation**: callers
sign requests with SigV4 and need `execute-api:Invoke` on the API. There is no unauthenticated route. Stage `$default` is
throttled to 5 requests per second (burst 10). **Not deployed**: the responses below come from the handler run against the
in-repo DynamoDB emulation (`cloud/tests/fakes.py`), with the account id and times made up.

```sh
awscurl --service execute-api --region us-east-2 "$(terraform -chdir=cloud/terraform output -raw api_url)/alerts?status=open"
```

| Route | Query / path | Success | Errors |
|---|---|---|---|
| `GET /devices` | `limit` 1..200 (default 200) | 200 `{"devices": [...], "truncated": bool}` sorted by `device_id` | 400 bad `limit` |
| `GET /alerts` | `status` = `open` (default) or `acked`; `limit` 1..200 (default 50) | 200 `{"alerts": [...]}` newest first | 400 bad `status` or `limit` |
| `POST /alerts/{alert_id}/ack` | `alert_id` = `<device_id>.<opened_ts>` | 200 `{"alert": {... "status": "acked", "acked_by": <caller ARN>}}` | 400 malformed id, 404 no such alert, 409 not open |
| anything else | | | 404 |

`GET /devices` (the `device_state` table, written by an IoT rule for every message; items expire 7 days after the last message):

```json
{"devices": [{"device_id": "arm-0003", "ts": 1799999999000, "seq": 19, "schema_version": 1, "platform": "arm", "fw": "geoedge-0.3",
              "damage_found": true, "damage_pos_m": 0.1505, "damage_loss": 0.3274, "damage_z": 1091.6, "status": "alert",
              "ingest_ts_ms": 1800000000500, "expires_at": 1800604800}],
 "truncated": false}
```

`GET /alerts?status=open`:

```json
{"alerts": [{"device_id": "arm-0003", "alert_id": "arm-0003.1800000000000", "status": "open", "opened_ts": 1800000000000,
             "device_ts": 1799999998000, "opened_seq": 0, "last_seq": 0, "last_ts": 1799999998000, "hits": 1, "platform": "arm",
             "damage_pos_m": 0.1505, "damage_loss": 0.3274, "damage_z": 1091.6, "notified": true, "ingest_ts_ms": 1799999998500}]}
```

`hits` counts the damaging messages seen so far for that alert, `damage_*` are from the message that opened it. Acknowledging
adds `acked_ts` and `acked_by`. See `docs/ALERTS.md` for what acknowledging does to later messages.

Units and caveats: `damage_pos_m` is a position along the rod in metres, `damage_loss` a stiffness-loss fraction, `damage_z` the
detector's score. All values are simulated.
