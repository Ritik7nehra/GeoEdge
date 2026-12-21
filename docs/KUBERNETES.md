# Kubernetes

The fleet and a local broker as plain manifests with Kustomize (`k8s/`), checked on a throwaway `kind` cluster in CI. **No cluster
has been created on this machine. The `geoedge-k8s` workflow has run on GitHub; its first runs failed four ways (below), and
the Actions tab, not this file, says whether the latest run passes.** EKS is deliberately not used: the control plane is billed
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
a cluster: only the kind job proves the manifests apply. The first kind runs found four faults, none of which
a static test could have: the Trivy action tag `0.28.0` no longer exists (Aqua removed its compromised unprefixed tags), promtool was
given the rule file at a path `prometheus.yml` does not name, the server-side dry run needs the namespace to exist first, and the
broker crash-looped with `Unable to open config file` for every `-c` path.

The broker one took five runs to understand. It was not permissions, symbolic links, a ConfigMap mount, the Mosquitto version (2.1.4
and 2.0.23 behaved the same) or seccomp. `strace` in a kind pod showed `open("/tmp/m.conf", O_RDONLY) = -1 EACCES` even as root,
and the host kernel log said `apparmor="DENIED" operation="open" profile="mosquitto" name="/tmp/m.conf"`: the Ubuntu 26.04 runner
image loads an enforced AppArmor profile for `/usr/sbin/mosquitto` that allows reading only under `/etc/mosquitto`, and AppArmor
applies it to the process inside the pod (Mosquitto issue 3012 describes the same on a desktop). `appArmorProfile: Unconfined`
does not help (an unconfined process still transitions into the profile on exec) and `RuntimeDefault` does not start in kind. The
workflow therefore unloads that one profile on the throwaway runner before creating the cluster.

On a real cluster whose nodes run Ubuntu 26.04 the same thing would bite: set `securityContext.appArmorProfile.type: RuntimeDefault`
(or a `Localhost` profile) on the broker so the container is already confined when it executes Mosquitto, or run it from a
different path. That was not tried here (kind cannot load the runtime-default profile). Still a guess: the probe timings.

An OOM-kill drill is in `docs/TROUBLESHOOTING.md` (h).
