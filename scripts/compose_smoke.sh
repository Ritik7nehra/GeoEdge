#!/usr/bin/env bash
# End-to-end check of the local stack, which must already be running:
#
#   export GRAFANA_ADMIN_PASSWORD=<any password>
#   docker compose -f docker-compose.yml -f observability/docker-compose.obs.yml up -d --build
#   scripts/compose_smoke.sh
#
# Checks, in order: telemetry reaches the broker; Prometheus is up, scrapes the fleet, and loaded every alert rule in
# alerts.yml; the fleet metrics are moving; Grafana is healthy, has the Prometheus datasource, provisioned the dashboard,
# and can run every panel's query; and DeviceReportsDamage fires (30 % of the devices are damaged) while the three
# "something is broken" alerts stay quiet. Everything is on 127.0.0.1. Needs docker, curl and jq.
set -euo pipefail
cd "$(dirname "$0")/.."

: "${GRAFANA_ADMIN_PASSWORD:?set GRAFANA_ADMIN_PASSWORD to the password the stack was started with}"
PROM=${PROM:-http://127.0.0.1:9090}
GRAFANA=${GRAFANA:-http://127.0.0.1:3000}
COMPOSE=(docker compose -f docker-compose.yml -f observability/docker-compose.obs.yml)
DASHBOARD=observability/grafana/dashboards/geoedge-fleet.json
ALERTS=observability/prometheus/alerts.yml
fail=0

ok()  { echo "ok    $*"; }
bad() { echo "FAIL  $*"; fail=1; }

# wait_for SECONDS WHAT COMMAND...: run the command every POLL seconds (3) until it succeeds or the time is up. A failure
# is recorded and the next check still runs, so one run lists everything that is wrong. WAIT_MAX caps SECONDS (for tests).
wait_for() {
  local limit=$1 what=$2; shift 2
  if [ -n "${WAIT_MAX:-}" ] && [ "$limit" -gt "$WAIT_MAX" ]; then limit=$WAIT_MAX; fi
  local end=$((SECONDS + limit))
  until "$@" >/dev/null 2>&1; do
    if (( SECONDS >= end )); then bad "$what (not true after ${limit}s)"; return 0; fi
    sleep "${POLL:-3}"
  done
  ok "$what"
}

# The Grafana password goes to curl through a config file descriptor, not onto its command line.
gcurl() { curl -fsS --max-time 20 --config <(printf 'user = "admin:%s"\n' "$GRAFANA_ADMIN_PASSWORD") "$@"; }
pcurl() { curl -fsS --max-time 20 "$@"; }
prom_value() { pcurl --get --data-urlencode "query=$1" "$PROM/api/v1/query" | jq -r '.data.result[0].value[1] // "none"'; }

alert_names=$(grep -oE 'alert: *[A-Za-z]+' "$ALERTS" | awk '{print $2}' | sort | jq -R . | jq -s -c .)
panel_count=$(jq '.panels | length' "$DASHBOARD")

broker_has_telemetry() { [ "$("${COMPOSE[@]}" exec -T broker mosquitto_sub -t 'geoedge/v1/+/telemetry' -C 3 -W 20 | wc -l)" -ge 3 ]; }
prometheus_ready()     { pcurl "$PROM/-/ready"; }
fleet_target_up()      { pcurl "$PROM/api/v1/targets" | jq -e '[.data.activeTargets[] | select(.labels.job=="geoedge-fleet" and .health=="up")] | length == 1'; }
every_rule_loaded()    { pcurl "$PROM/api/v1/rules" | jq -e --argjson want "$alert_names" '[.data.groups[].rules[] | select(.type=="alerting") | .name] | sort == $want'; }
messages_are_counted() { [ "$(prom_value 'sum(geoedge_fleet_messages_published_total)' | cut -d. -f1)" -gt 0 ]; }
ten_devices()          { [ "$(prom_value 'geoedge_fleet_devices')" = "10" ]; }
messages_keep_coming() { [ "$(prom_value 'sum(rate(geoedge_fleet_messages_published_total[30s])) > bool 0')" = "1" ]; }
grafana_healthy()      { pcurl "$GRAFANA/api/health" | jq -e '.database == "ok"'; }
datasource_works()     { gcurl "$GRAFANA/api/datasources/uid/prometheus/health" | jq -e '.status == "OK"'; }
dashboard_provisioned(){ gcurl "$GRAFANA/api/dashboards/uid/geoedge-fleet" | jq -e --argjson n "$panel_count" '.dashboard.panels | length == $n'; }

# Every target of every panel, sent through Grafana to Prometheus the way the browser would; refIds made unique.
panel_queries_body() {
  jq -c '[.panels[] | .targets[]?] | to_entries
         | {queries: map({refId: ("q" + (.key | tostring)), datasource: .value.datasource, expr: .value.expr,
                          range: true, instant: false, intervalMs: 15000, maxDataPoints: 500}),
            from: "now-5m", to: "now"}' "$DASHBOARD"
}
every_panel_query_runs() {
  local want got
  want=$(panel_queries_body | jq '.queries | length')
  got=$(panel_queries_body | gcurl -X POST -H 'Content-Type: application/json' --data-binary @- "$GRAFANA/api/ds/query" \
        | jq '[.results[] | select(.error == null and .status == 200)] | length')
  [ "$want" -gt 0 ] && [ "$got" -eq "$want" ]
}

firing() { pcurl "$PROM/api/v1/alerts" | jq -r '[.data.alerts[] | select(.state == "firing") | .labels.alertname] | unique | join(" ")'; }
damage_alert_fires() { [[ " $(firing) " == *" DeviceReportsDamage "* ]]; }

wait_for 60  "the broker receives telemetry from the fleet" broker_has_telemetry
wait_for 90  "Prometheus is ready" prometheus_ready
wait_for 60  "Prometheus scrapes the fleet (target up)" fleet_target_up
wait_for 30  "Prometheus loaded every alert in alerts.yml ($alert_names)" every_rule_loaded
wait_for 60  "the fleet reports 10 devices" ten_devices
wait_for 60  "published messages are counted" messages_are_counted
wait_for 60  "messages keep coming (rate over 30 s is above zero)" messages_keep_coming
wait_for 90  "Grafana is healthy" grafana_healthy
wait_for 60  "Grafana's Prometheus datasource passes its own health check" datasource_works
wait_for 60  "the dashboard was provisioned with all $panel_count panels" dashboard_provisioned
wait_for 60  "every panel's query runs through Grafana without an error" every_panel_query_runs
wait_for 240 "DeviceReportsDamage fires for the damaged devices" damage_alert_fires

others=$(firing | tr ' ' '\n' | grep -vx 'DeviceReportsDamage' | grep -v '^$' || true)
if [ -z "$others" ]; then ok "no failure alert is firing (only DeviceReportsDamage, which is expected)"; else bad "unexpected alerts firing: $others"; fi

if [ "$fail" -ne 0 ]; then echo "compose smoke test FAILED"; exit 1; fi
echo "compose smoke test passed"
