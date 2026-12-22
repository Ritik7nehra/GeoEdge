# Observability

**Locally (run in CI by `geoedge-compose`, not on the author's Mac):** `fleet.py --metrics-port 9100` serves Prometheus text metrics and a liveness check, Prometheus
scrapes it, rules fire on it, Grafana shows a provisioned dashboard. **On AWS (written, not applied):** a CloudWatch dashboard and
alarms, Lambda log lines in JSON, CloudWatch embedded metrics from the alert handler.

OpenTelemetry is **not** used. The fleet exports the Prometheus format directly with the standard library; an OpenTelemetry
Collector in front is a drop-in later, and adding the SDK would add a dependency this project does not otherwise need.

## Fleet metrics (`cloud/fleet/fleet.py`, class `Metrics`)

| Metric | Type | Meaning |
|---|---|---|
| `geoedge_fleet_messages_published_total` | counter | messages handed to the sink |
| `geoedge_fleet_publish_errors_total` | counter | messages the sink refused (the run continues; exit code 3 at the end) |
| `geoedge_fleet_devices`, `geoedge_fleet_devices_alerting` | gauge | devices in the fleet, and those whose latest message is an alert |
| `geoedge_fleet_device_alert{device=...}` | gauge | 1 if that device's latest message is an alert |
| `geoedge_fleet_publish_duration_seconds` | histogram | time `publish()` took (for MQTT: queueing, not the broker's acknowledgement) |
| `geoedge_fleet_last_publish_timestamp_seconds`, `..._uptime_seconds` | gauge | progress |

`/healthz` is 200 while the run has not started, has finished, or has published within the last 120 seconds, else 503.

## Rules and dashboard

`observability/prometheus/alerts.yml`: `FleetTargetDown`, `FleetPublishErrors`, `FleetStalled`, `DeviceReportsDamage`.
`observability/grafana/dashboards/geoedge-fleet.json`: rate, errors, devices alerting, publish duration p50 and p99, age of last
message, which devices report damage. `cloud/tests/test_observability_static.py` fails if a rule or panel uses a metric the fleet
does not export. CI runs `promtool check rules` and `check config` in a container. The rules have **not** been evaluated by a
running Prometheus.

## AWS (`cloud/terraform/dashboard.tf`, `monitoring.tf`)

Alarms to the SNS alarm topic: DLQ not empty, alert handler errors, IoT rule failure for the alert and device-state rules, API 5xx,
(existing) IoT lake-rule failure, Firehose delivery. Dashboard `<name>-fleet`: alerts opened / duplicates / failures, alert latency
(median and p99), queue depths, IoT rule success and failure, API requests and 5xx, Lambda errors and duration. The alert
handler's embedded metrics (`GeoEdge` namespace) are `AlertsOpened`, `AlertUpdates`, `DuplicatesIgnored`, `MessagesFailed`,
`AlertLatencyMs`.

No service-level objective is set. Pick one after measuring alert latency on AWS with a real-time fleet; a number chosen before is a guess.
