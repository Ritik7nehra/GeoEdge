#!/bin/sh
# Smoke test for the local overlay on a cluster that already has it applied (see .github/workflows/k8s.yml).
# Checks that the broker and the fleet become ready, that the fleet really publishes (its own counter goes up), that
# it does so without new publish errors, that the 20-device backfill job finishes, and that the Prometheus endpoint answers.
# Errors from before the broker was ready are expected (the fleet pod can start first) and are only reported: what must be
# zero is the number of NEW errors while both are up. Exits non-zero on the first failure.
set -eu
NS=geoedge
kubectl -n "$NS" rollout status deployment/broker --timeout=120s
kubectl -n "$NS" rollout status deployment/fleet --timeout=180s
kubectl -n "$NS" wait --for=condition=complete job/backfill --timeout=180s

# the value of one counter from the fleet's own Prometheus endpoint
metric() {
  kubectl -n "$NS" exec deploy/fleet -- python3 -c "
import urllib.request
for line in urllib.request.urlopen('http://127.0.0.1:9100/metrics').read().decode().splitlines():
    if line.startswith('$1 '):
        print(int(float(line.split()[1])))
"
}
sent1=$(metric geoedge_fleet_messages_published_total)
err1=$(metric geoedge_fleet_publish_errors_total)
sleep 6
sent2=$(metric geoedge_fleet_messages_published_total)
err2=$(metric geoedge_fleet_publish_errors_total)
echo "messages published: $sent1 -> $sent2"
echo "publish errors:     $err1 -> $err2 (those before the first reading happened while the broker was starting)"
[ "$sent2" -gt "$sent1" ] || { echo "the fleet is not publishing"; exit 1; }
[ "$err2" -eq "$err1" ] || { echo "the fleet had new publish errors while the broker was up"; exit 1; }
echo "smoke test passed"
