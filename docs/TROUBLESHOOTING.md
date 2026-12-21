# Troubleshooting and fault drills

A drill is a fault with a reproduction command, the symptom, the signal that shows it, the fix, and what prevents it. Status says
how far each one has really been taken. **No drill has been run on AWS.**

| # | Drill | Layer | Status | Run it |
|---|---|---|---|---|
| a | A damaged device alerts in every message | application | **Reproduced locally** (real `emit`, fake AWS) | `python3 scripts/drills/alert_storm.py` |
| b | A device publishes to another device's topic | IAM / IoT policy | Runbook only (needs AWS) | below |
| c | The broker refuses connections | network / broker | **Modelled locally**: failing sink, real fleet metrics. Real MQTT not run (no broker, no paho-mqtt here) | `python3 scripts/drills/broker_down.py` |
| d | A device's clock is wrong | data | **Reproduced locally** | `python3 scripts/drills/clock_skew.py` |
| e | A poison message in the alert queue | event processing | **Modelled locally**: a replay of SQS retry and redrive, not SQS | `python3 scripts/drills/poison_message.py` |
| f | Firehose cannot convert a record (schema drift) | data pipeline | Prevented by `test_contract.py`; the AWS symptom is **not reproduced** | below |
| g | CPU limit too small | container | Runbook only (needs Docker) | below |
| h | Memory limit too small (OOM kill) | container / Kubernetes | Runbook only (needs Docker or kind) | below |
| i | Expired or wrong device certificate | TLS / IoT | Runbook only (needs AWS) | below |

Findings from review and runs (not outages) are in [postmortems/](postmortems/README.md).

## Diagnose one layer at a time

Start at the application and work down; stop when a layer explains the symptom. Commands marked (not run) have never been run
against this project.

| Layer | Question | Commands |
|---|---|---|
| Application | Is the device producing sane messages? | `./build/geoedge emit --device arm-1 --messages 3`; `python3 cloud/fleet/fleet.py ... 2>&1 \| tail`; the fleet's own `/metrics` (`curl -s 127.0.0.1:9100/metrics`) |
| OS | Is the process starved or limited? | `top -o cpu`, `ps -o pid,rss,etime,command -p <pid>`, `ulimit -a`; in a container `docker stats`, `docker inspect --format '{{.State.OOMKilled}} {{.State.ExitCode}}' <c>` (not run) |
| Network | Can it reach the broker, and does TLS work? | `nc -vz <host> 1883` or `8883`; `openssl s_client -connect <iot-endpoint>:8883 -cert certs/<id>/cert.pem -key certs/<id>/key.pem -CAfile certs/AmazonRootCA1.pem`; `sudo tcpdump -i lo0 port 1883` (not run) |
| Infrastructure | Did AWS accept and route it? | CloudWatch alarms and the dashboard (`terraform output dashboard`), IoT rule metrics (`Success`/`Failure`), `aws sqs get-queue-attributes` on the DLQ, `aws logs tail /aws/lambda/geoedge-dev-alert-handler`, S3 `iot-errors/` and `firehose-errors/` prefixes (not run) |

## Runbooks for drills that need more than this machine

**b. Spoofed topic (needs AWS).** With device A's certificate, publish to `geoedge/v1/<B>/telemetry` and connect with client id B.
Expected: IoT Core refuses (the device policy allows `iot:Connect` only for a client id equal to the thing name and `iot:Publish`
only on the own topic); with IoT logging enabled the log shows an authorisation failure; Athena query 5 stays empty. Fix if it
publishes: the policy resource ARNs. Prevent: keep the `$${iot:Connection.Thing.ThingName}` count test in
`test_terraform_static.py`. Not run.

**f. Schema drift.** Rename a field in `emit_cmd.cpp` without changing `lake.tf`. `test_contract.py` fails in CI. On AWS the symptom
would be records under `firehose-errors/` and an alarm on `DeliveryToS3.Success`; not reproduced.

**g. CPU limit.** `docker compose run --cpus 0.2 fleet ...` then watch `geoedge_fleet_publish_duration_seconds` and
`docker stats`. Expected: higher latency and scheduler tails like the p99.9 findings in `results/pipeline.md`. Not run.

**h. OOM kill.** `kubectl -n geoedge set resources deploy/fleet --limits=memory=12Mi`, then `kubectl -n geoedge describe pod -l app=fleet`:
look for `Last State: Terminated, Reason: OOMKilled, Exit Code: 137` and the rising restart count. Fix: raise the limit (the
manifest uses 256Mi). Prevent: requests and limits are asserted in `test_k8s_static.py`. Not run.

**i. Certificate.** Delete or corrupt `certs/<id>/cert.pem`, or use a certificate that is not attached to the thing or is inactive.
`openssl s_client` shows the handshake failure; IoT logs show the rejected connection; the fleet's `publish_errors_total` rises.
Not run.

## Observability

What exists and what does not is in [OBSERVABILITY.md](OBSERVABILITY.md).
