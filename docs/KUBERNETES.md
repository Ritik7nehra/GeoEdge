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
image loads an enforced AppArmor profile named `mosquitto` for `/usr/sbin/mosquitto`, and AppArmor applies it to the process inside
the pod. There is no file for it under `/etc/apparmor.d/` on the runner, so what it allows is known only from what was measured.
The workflow therefore unloads that one profile on the throwaway runner before creating the cluster. That weakens one AppArmor
profile on a runner that is discarded after the job; it is not something to copy onto a real node.

**What a real node does (tested on k3s, not guessed).** A second probe ran the same pod on k3s, a real containerd node on the same
Ubuntu 26.04 image with the host profile still loaded. A pod with no AppArmor setting is already confined by containerd's default
profile: `/proc/1/attr/current` read `cri-containerd.apparmor.d//&unconfined (enforce)`, the same with and without
`appArmorProfile: RuntimeDefault`, so setting it changes nothing. Mosquitto still could not open its config with no setting, with
`RuntimeDefault` and with `Unconfined`, and the kernel log named `profile="mosquitto"`. It also could not open it when the same
ConfigMap was mounted under `/etc/mosquitto`. **So `RuntimeDefault` is not a fix for a real cluster; an earlier version of this page
said it might be, and that was wrong.** Not tried: a custom `Localhost` profile for the container, running a copy of the binary from
another path (the host profile attaches by path), or unloading the host profile on the nodes. Until one of those is tested, treat an
Ubuntu 26.04 node with that profile loaded as unable to run this broker image unmodified.

Still a guess: the probe timings.

An OOM-kill drill is in `docs/TROUBLESHOOTING.md` (h).
