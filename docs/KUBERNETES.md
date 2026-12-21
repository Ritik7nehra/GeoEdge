# Kubernetes

The fleet and a local broker as plain manifests with Kustomize (`k8s/`), checked on a throwaway `kind` cluster in CI. **No cluster
has been created on this machine. The `geoedge-k8s` workflow has run on GitHub: its first run failed at the server-side dry run
(namespace missing, fixed) and then the broker crash-looped (below, fixed); whether the run after those fixes passes is recorded
in the repository's Actions tab, not here.** EKS is deliberately not used: the control plane is billed
per hour (check the current price) and the workload is a simulator that needs no autoscaled orchestration; everything worth
learning here runs on kind for free.

| File | What |
|---|---|
| `k8s/base/namespace.yaml` | namespace `geoedge`, enforcing the `restricted` Pod Security Standard |
| `k8s/base/broker.yaml` | Mosquitto (ConfigMap, Deployment, Service), anonymous and plain text: local only |
| `k8s/base/fleet.yaml` | the fleet Deployment: 5 devices, real time, metrics on 9100, probes on `/healthz`, requests and limits, non-root, read-only filesystem, no capabilities, no service-account token |
| `k8s/base/backfill-job.yaml` | a finite Job: 20 devices x 30 messages to stdout |
| `k8s/base/networkpolicy.yaml` | default-deny ingress; the broker accepts only the fleet; metrics only from a `monitoring` namespace. kind's default network plugin does not enforce NetworkPolicy |
| `k8s/overlays/local` | image `geoedge-fleet:ci`, loaded into kind |
| `k8s/overlays/aws` | ECR image **placeholders**; still uses the local broker (IoT Core needs per-device certificates as secrets, not written) |

```sh
docker build -t geoedge-fleet:ci .
kind create cluster --name geoedge && kind load docker-image geoedge-fleet:ci --name geoedge
kubectl apply -k k8s/overlays/local
sh scripts/k8s_smoke.sh      # rollout, job completion, the fleet's message counter rises, no publish errors
```

`cloud/tests/test_k8s_static.py` asserts the security and probe properties above (it needs PyYAML, or Ruby as a fallback). It is not
a cluster: only the kind job proves the manifests apply. kind has already shown one of the two guesses wrong: the broker
crash-looped with "Unable to open config file" when the ConfigMap was mounted over `/mosquitto/config`, and again as a single
`subPath` file. My first explanation (Mosquitto 2.1 refuses symbolic links) was wrong for the config file: its source opens it with a
plain `fopen`. The cause is not known yet. The broker now copies the file to an `emptyDir` it can write and reads the copy, and
prints its uid and the listing of the mount, so the next kind run's log says what is wrong if this does not fix it (the copy would
fail with the real error). Still a guess: the probe timings.

An OOM-kill drill is in `docs/TROUBLESHOOTING.md` (h).
