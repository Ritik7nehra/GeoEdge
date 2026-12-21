#!/bin/sh
# Smoke test for the local overlay on a cluster that already has it applied (see .github/workflows/k8s.yml).
# Checks that the broker and the fleet become ready, that the fleet really publishes (its own counter goes up), that
# the 20-device backfill job finishes, and that the Prometheus endpoint answers. Exits non-zero on the first failure.
set -eu
NS=geoedge
kubectl -n "$NS" rollout status deployment/broker --timeout=120s
kubectl -n "$NS" rollout status deployment/fleet --timeout=180s
kubectl -n "$NS" wait --for=condition=complete job/backfill --timeout=180s

count() {
  kubectl -n "$NS" exec deploy/fleet -- python3 -c "
import urllib.request
for line in urllib.request.urlopen('http://127.0.0.1:9100/metrics').read().decode().splitlines():
    if line.startswith('geoedge_fleet_messages_published_total '):
        print(int(float(line.split()[1])))
"
}
first=$(count)
sleep 6
second=$(count)
echo "messages published: $first -> $second"
[ "$second" -gt "$first" ] || { echo "the fleet is not publishing"; exit 1; }
errors=$(kubectl -n "$NS" exec deploy/fleet -- python3 -c "
import urllib.request
for line in urllib.request.urlopen('http://127.0.0.1:9100/metrics').read().decode().splitlines():
    if line.startswith('geoedge_fleet_publish_errors_total '):
        print(int(float(line.split()[1])))
")
[ "$errors" -eq 0 ] || { echo "publish errors: $errors"; exit 1; }
echo "smoke test passed"
