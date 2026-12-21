# GeoEdge: review and plan for cloud, DevOps and data-engineering roles

> **Status note (written after the implementation).** This is the review as it stood at commit `2d5fb2a`; the "Missing" and
> "Documented, not verified" tags below describe that commit. Phases 1 to 4, the data-engineering option of Phase 5 and a
> section-level fifth-fiber study have since been written in this repository. What of that was run, and what was only written,
> is in the status table of `README.md`, in `docs/CLOUD.md` and in `docs/evidence/local-checks.md`. **Still nothing has run on
> AWS, Docker or Kubernetes.** Not done from this plan: the end-to-end fifth-fiber pipeline (about 14 files), any AWS evidence
> (plan, apply, spoof test, destroy), the ML-reproducibility option of Phase 5, and making CI run (the workflows are in
> `geoedge/.github/workflows/` and need GeoEdge to be its own repository, or a copy at a repository root).

Written after reading the files in this folder and running them (see "What I ran"). Every statement is tagged:

- **Implemented**: code exists and I ran it, or the test suite covers it.
- **Documented, not verified**: written down, but nothing here has run it.
- **Missing**: no file in the repository contains it (I searched; see section 3).
- **Recommended**: a suggestion, not something that exists.

All sensor data in this project is simulated. The only real data is the Mendeley FBG impact analysis (`ml/real_fbg.py`).

## What I ran (all on a Mac, Apple clang, Python 3.x)

| Check | Result |
|---|---|
| `make` + `./build/tests` | 6807 checks, 0 failed |
| `make sanitize` (AddressSanitizer + UBSan) | 6807 checks, 0 failed |
| `python3 -m unittest discover -s cloud/tests` | 20 tests OK (19 original + 1 IAM-boundary test) |
| `make fleet-demo` | 20 devices, 5 damaged: 5 found, 0 false alarms, median position error 0.8 mm (simulated, one seed) |
| `tofu fmt` and `tofu validate` on `cloud/terraform` and `cloud/terraform/bootstrap` | pass (OpenTofu 1.13, AWS provider 5.x). This checks syntax, types and resource arguments only |
| **Not run** | `plan`/`apply` against AWS, `docker build`, `docker compose`, MQTT to a real broker, any GitHub workflow, Firehose Parquet conversion, Athena queries, clang/Linux builds |

---

## 1. Current architecture

**What it is.** A C++17 library and CLI (`src/`, `include/geoedge/`, no third-party dependencies) that simulates a rod with four optical strain fibers (three straight, one helical, `include/geoedge/fiber.hpp`), reconstructs its 3D shape (`reconstruct.hpp`, SE(3) integration), fits the unknown tip load and reports a local stiffness loss (`damage.hpp`). Two simulated structures: a 0.30 m drone arm and a 1.2 m wing (`aero.hpp`). Python (`ml/`) trains small neural detectors, fits remaining life and analyses one real FBG dataset.

**Data flow (local).** `sim.hpp` (truth + noise) → strain per fiber per segment → `Reconstructor` (4×4 solve per segment, shape) → `DamageDetector` (robust load fit, stiffness ratio) → `Detection{found, position, loss, z}`. Run as a two-thread lock-free pipeline (`spsc.hpp`, `src/pipeline_cmd.cpp`), a 3D viewer (`src/server.cpp`, `web/index.html`, listens on 127.0.0.1 only), or per-message telemetry (`src/emit_cmd.cpp`).

**Data flow (cloud, as written).**

```
geoedge emit (one process per device)  ->  cloud/fleet/fleet.py  ->  MQTT QoS 1, TLS, one cert per device
  -> AWS IoT Core (policy: own client id + own topic)  -> topic rule adds thing + ingest_ts_ms
  -> Firehose (JSON to Parquet, 64 MB / 5 min buffer)  -> S3 telemetry/dt=<arrival date>/
  -> Glue table (partition projection)  -> Athena workgroup (1 GB scan cap)
  CloudWatch alarms + Budget -> SNS e-mail
```

**Build and test setup.**

| Area | Where | Status |
|---|---|---|
| Build | `Makefile` (`make`, `fast`, `sanitize`, `cloud-test`, `fleet-demo`) | Implemented |
| C++ tests | `tests/test_main.cpp`, 6807 checks against analytic answers (beam theory, elastica, Monte Carlo, zero allocations) | Implemented, I ran plain + sanitizers |
| Python tests | `cloud/tests/` (emit schema, fleet scoring, provisioning against a fake IoT client, static Terraform checks) | Implemented |
| ML scripts | `ml/*.py` | **No tests** (README says so) |
| Container | `Dockerfile` (multi-stage, non-root, static libstdc++), `docker-compose.yml` (Mosquitto + fleet, read-only fs, caps dropped) | Documented, not verified: never built |
| Terraform | `cloud/terraform/` (IoT, Firehose, S3, Glue, Athena, IAM, Budget, alarms), `bootstrap/` (state bucket, OIDC role, permissions boundary) | fmt + validate pass; never planned or applied |
| CI | `.github/workflows/ci.yml`, `terraform-deploy.yml`, `release-image.yml` | Documented, not verified: never executed. **In this repository they sit in `geoedge/.github/`, so GitHub will not run them** (it reads only the repository root) |

**Existing measured results worth keeping in view** (simulation unless stated): `results/pipeline.md` (500 Hz, 0 dropped, p99.9 latency milliseconds on a shared VM), `results/aero.md`, `results/model_comparison.md`, `results/real_fbg_*.csv` (real data, detection only). The README is unusually honest about limits; keep that tone.

---

## 2. Assessment of the cloud layer

### What is solid
- Device identity: one X.509 cert per device, IoT policy ties client id and topic to the thing name (`iot.tf`), and the rule takes `thing` from the topic, so a payload cannot claim to be another device. Athena query 5 (`cloud/athena/queries.sql`) checks it.
- Private keys never enter Terraform state (`cloud/scripts/provision_devices.py` creates certs; tested against a fake client).
- Cost and safety basics: budget alarm, 1 GB Athena scan cap, 90-day lifecycle, `force_destroy` for dev, S3 public access blocked, TLS-only bucket policy.
- GitHub OIDC instead of stored AWS keys; `sub` pinned to repo + environment; deploy role limited by a permissions boundary (added in this review).
- Honest documentation of what was not run (`docs/CLOUD.md`).

### Gaps and risks (concrete)

| # | Finding | Evidence | Risk / what to do |
|---|---|---|---|
| 1 | Nothing has run on AWS or Docker | `docs/CLOUD.md` status table | Do not say "deployed". Phase 1 produces the evidence |
| 2 | **No live alert path.** Alerts exist only as rows in S3; the SNS topic carries infrastructure alarms only | `monitoring.tf`, `lake.tf` | Alert latency is "next Athena query after the 5-minute Firehose flush". That is a data lake, not alerting |
| 3 | A damaged device alerts on **every** message. My run of `geoedge emit --loss 0.35` printed `"alert"` in 20 of 20 messages, from the first | emit output | A naive alert path will page once per message. Needs open/ack/close semantics, dedup and an idempotency key (`device_id`, `seq`) |
| 4 | Telemetry schema is hand-synced with Glue | `lake.tf` column list vs `emit_cmd.cpp` | I checked they match today. No test enforces it. Add a contract test; add a `schema` version field |
| 5 | Cost surprise | Budget only warns | `--realtime` at 1 msg/s per device is ~2.6 million messages per device per month. IoT Core and Firehose both bill in 5 KB increments and these messages are ~0.3 KB (5852 bytes for 20 messages), so you pay for ~17× the bytes you send. Run demos for minutes at 1 message per 10 s, not months. Check current prices |
| 6 | Small-file problem | Firehose 5 min buffer, partition by arrival date | Hundreds of tiny Parquet files per day; Athena slows. Fine for a demo; document it, later compact (Phase 5) |
| 7 | Deploy role is still broad inside the allowed services (`iot:*`, `s3:*`, `logs:*` on `*`) | `bootstrap/main.tf` | Use a dedicated account; tighten after the first apply with IAM Access Analyzer. The new boundary only stops IAM escalation |
| 8 | Supply chain | Actions pinned by tag, base images by tag, Trivy IaC scan non-blocking, no SBOM/signing | Pin by SHA/digest; make Trivy blocking once exceptions are written down |
| 9 | Workflow detail | `terraform-deploy.yml` hardcodes `us-east-2`, interpolates repo variables into a shell heredoc | Pass values as `env`, read the region from a variable |
| 10 | Firehose Parquet conversion untested | `lake.tf` | Most likely first failure on a real apply (array types, field-name case). Errors land in `firehose-errors/` |
| 11 | IoT rule has one action and no alarm on delivery lag | `iot.tf`, `monitoring.tf` | Add an end-to-end latency metric (`ingest_ts_ms - ts` already exists) |
| 12 | `-Werror` on the macOS runner and the image Trivy gate (HIGH, exit 1) can break CI for reasons unrelated to your change | `ci.yml` | Expect to fix CI on first run |
| 13 | Timing numbers in the README come from a shared cloud VM, not your machine | README "Results" | Re-measure on your machine and quote only those |
| 14 | `fleet.py` runs one OS process per device and is a single asyncio loop | `fleet.py` | Fine for tens of devices; say "tens", not "thousands" (the 5000 limit is an argument bound, not a tested scale) |

### Before you may say "deployed" or "production-ready"
You may say **"simulated device fleet with an AWS stack written as code"** today. Earn each of these separately, with a screenshot or log in `docs/evidence/`:

1. `tofu plan` reviewed and `apply` succeeded; `tofu destroy` left no resources (check with the console or `aws resourcegroupstaggingapi`).
2. A device connected over TLS with its cert and a message reached S3 as Parquet; an Athena query returned it.
3. The spoofing test (device A publishes on device B's topic) is **denied**, with the IoT log line.
4. The workflows ran green on GitHub, including the image scan.
5. "Production-ready" additionally needs: remote state with locking, alarms that were tested by causing the failure, a runbook, restore/teardown tested, and security exceptions written down. For a student project, say "production-style practices", not "production-ready".

---

## 3. Skills mapped to GeoEdge

Search evidence: I searched the whole folder (excluding `results/`) for each technology. Matches for Kubernetes, EKS, Grafana and OpenTelemetry are only the "next steps" list in `docs/CLOUD.md`. Nothing matched Lambda (the hits are the Python keyword / λ symbol), API Gateway, DynamoDB, RDS, SQS, ECR, CloudFront, Prometheus, Helm, kubectl, Jenkins, Ansible, CloudFormation, Iceberg, dbt, Airflow, Snowflake, EMR, MongoDB, Elasticsearch or Datadog.

| Skill | Current evidence | Gap | Recommended change | How to demonstrate it |
|---|---|---|---|---|
| Troubleshooting distributed systems (app / OS / network / infra) | `results/pipeline.md` (jitter, scheduler tails), Athena Q4/Q5, README limits | No fault injection, no runbook, no incident write-ups | Phase 3: 6 injected faults, each with symptom → layer-by-layer diagnosis → fix (`docs/TROUBLESHOOTING.md`) | Short postmortems with timeline, command output, screenshots; tell one in an interview |
| Docker | `Dockerfile` (multi-stage, non-root), `docker-compose.yml` | Never built; no healthcheck; tags not digests | Phase 1: build and run; add healthcheck, digest pins | CI log of build + `docker run`; image size and scan result |
| Kubernetes | none | all | Phase 4: manifests on `kind`, Kustomize overlays, probes, limits, a CI job that applies them | `k8s/` folder, CI job, `kubectl describe` of a deliberately OOM-killed pod |
| NoSQL | none | all | Phase 2: DynamoDB tables for device state and alerts | Table design doc with access patterns; single-table vs two-table reasoning |
| CI/CD: GitHub Actions | 3 workflows, never run, wrong location for this repo | Never executed | Phase 1: put them at the repo root (or make `geoedge` its own repo), fix first failures | Green badge, run history, a failing run you fixed |
| CI/CD: Jenkins | none | all | **Do not add.** Say "same concepts: pipeline file, agents, credentials, approvals" | Interview explanation only |
| Lambda | none | all | Phase 2: `alert-handler` and `api` functions (Python) | Code, unit tests with fake events, deployed logs |
| API Gateway | none | all | Phase 2: HTTP API with IAM auth: `GET /devices`, `GET /alerts`, `POST /alerts/{id}/ack` | `curl`/`awscurl` transcript, OpenAPI file |
| RDS | none | all | **Do not add.** Explain why DynamoDB fits (section 4) | Written trade-off |
| EKS | none | all | **Not recommended** (control plane billed hourly, nothing here needs it). Optional: plan-only Terraform module | `tofu plan` output; never claim it ran unless you applied it |
| ECR | GHCR push in `release-image.yml` | no ECR | Phase 4: ECR repo with scan-on-push and lifecycle policy, CI pushes via OIDC | Repo screenshot, scan findings |
| CloudFront | none | all | **Do not add** (no public static site) | n/a |
| SQS | none | all | Phase 2: queue as the Lambda's input buffer with a dead-letter queue | DLQ alarm firing in a drill (Phase 3) |
| IAM | device policy, OIDC role, permissions boundary, boundary test | Not exercised on AWS; deploy role still broad | Phase 1: prove the spoof is denied; Phase 2: least-privilege Lambda roles | Denied-publish log line, policy documents, Access Analyzer output |
| IaC | Terraform/OpenTofu, validated; bootstrap module; static tests | Not planned/applied; no remote-state use; no `tofu test` | Phase 1 plan/apply/destroy; Phase 2 modules; add `tofu test` with mock provider, tflint, blocking Trivy | Plan output in PRs, destroy log |
| CloudFormation, Ansible | none | all | Not added; optional tiny Ansible playbook that runs the fleet as a systemd service on one VM, only if a job needs it | n/a |
| Monitoring: CloudWatch | alarms on IoT rule failure and Firehose delivery | not exercised; no dashboard | Phase 3: CloudWatch dashboard in Terraform, Lambda structured logs, DLQ and latency alarms | Dashboard screenshot while the fleet runs |
| Monitoring: Prometheus, Grafana, OpenTelemetry | listed as next steps only | all | Phase 3: fleet metrics via OpenTelemetry → Collector → Prometheus → Grafana in Compose | Dashboard screenshot, dashboard JSON in repo |
| Logging: ELK, Datadog | none | all | Not added; use CloudWatch Logs Insights and say the concepts transfer | Saved Logs Insights queries |
| Data: S3, Parquet, Glue, Athena | Written (`lake.tf`), queries in `queries.sql` | Never run | Phase 1 run + Phase 5 compaction and data-quality checks | Athena result screenshots, scan bytes |
| Iceberg, EMR, Snowflake, dbt, Airflow | none | all | Optional Phase 5: Athena Iceberg table + dbt-athena models. Skip EMR, Snowflake, Airflow | dbt docs lineage page, test results |
| ML tools | PyTorch training, int8 export, remaining-life fit, honest model comparison | no tests, no model versioning | Phase 5: model artifact with metadata (git SHA, seed, metrics) in S3; tests for `ml/` | Model card in README |

---

## 4. Target architecture

Design rule: **one hot path and one cold path, both fed by the same devices, nothing else.**

```mermaid
flowchart LR
  subgraph Sim["Simulated edge"]
    E["geoedge emit<br/>(C++ reconstruction + detection)"] --> F["fleet.py<br/>N devices"]
  end
  F -- "MQTT + TLS<br/>1 cert per device" --> IOT["AWS IoT Core"]
  IOT -- "rule: all messages" --> FH["Firehose<br/>JSON to Parquet"] --> S3[("S3 lake")] --> ATH["Glue + Athena"]
  IOT -- "rule: all messages<br/>(DynamoDB action)" --> DS[("DynamoDB<br/>device_state")]
  IOT -- "rule: damage_found = true" --> Q["SQS alerts<br/>+ dead-letter queue"] --> L1["Lambda alert-handler"]
  L1 --> AL[("DynamoDB<br/>alerts")]
  L1 --> SNS["SNS e-mail"]
  APIGW["API Gateway (HTTP API, IAM auth)"] --> L2["Lambda api"] --> DS
  L2 --> AL
  F -. "OTLP metrics" .-> OC["OTel Collector"] --> PR["Prometheus"] --> GR["Grafana"]
  L1 -. "logs + EMF metrics" .-> CW["CloudWatch dashboard + alarms"]
```

### Add / do not add

| Add | Why | Do not add (yet) | Why not |
|---|---|---|---|
| IoT rule → SQS → Lambda | Buffers bursts, retries, dead-letter queue. A real, small distributed-systems pattern | EKS | control plane billed per cluster-hour (about $0.10 at the time of writing; check the current price) plus nodes; the workload is a simulator, not a service that needs autoscaled orchestration |
| DynamoDB (2 tables) | Key lookups, no idle cost on on-demand, no VPC needed | RDS | Instance runs and bills all hours; needs VPC and connection handling from Lambda; joins and ad hoc SQL are already covered by Athena |
| HTTP API + Lambda | Gives "live" read access and an ack action | CloudFront | There is no public static site to cache |
| OpenTelemetry + Prometheus + Grafana in Compose | Free locally; shows metrics, dashboards, alert rules | ELK, Datadog | Same ideas, big operational cost; CloudWatch Logs Insights covers logs |
| `kind` Kubernetes in CI | Free; proves manifests work | Jenkins, CloudFormation, Ansible | Duplicates what you already have in another syntax |
| ECR | Pennies; shows IAM + OIDC + image scanning | EMR, Snowflake, Airflow | No data volume that needs them; Athena + dbt is enough |

### DynamoDB or RDS?

Access patterns decide:
1. "Latest state of device X", "all devices": key lookup and a small scan → DynamoDB.
2. "Open alerts, newest first", "alerts for device X": query on a key or index → DynamoDB.
3. "Fleet health per hour for 7 days": aggregation over history → **not** either; that is Athena on S3.

Proposed tables: `device_state` (partition key `device_id`; attributes `last_ts`, `seq`, `status`, `damage_*`; TTL attribute so stale demo devices vanish) and `alerts` (partition key `device_id`, sort key `opened_ts#alert_id`; secondary index on `status` + `opened_ts` for "all open alerts"). Alert lifecycle: opened with a conditional write when none is open for the device (dedups the 20-in-a-row storm), `last_seen` updated afterwards, closed by `POST /alerts/{id}/ack` or by TTL. Idempotency: a conditional write on (`device_id`, `seq`) so SQS redelivery is harmless. RDS would be the better answer if you needed multi-row transactions or ad hoc relational reporting on the hot data; say so in the README.

### Kubernetes: justified or not?
EKS is **not justified**. What Kubernetes concepts would you actually use? A stateless Deployment (fleet), a Job (backfill), resource limits, probes, config and secrets. All of that runs on `kind` or `k3d` for free, in CI too. Optional: write the EKS Terraform module and only `plan` it (clearly labelled "plan only"). If you ever apply it, time-box to one session, screenshot, destroy, and say exactly that.

### Observability design
- **Metrics (local, free):** `fleet.py` exposes counters and histograms through OpenTelemetry: `messages_published`, `publish_errors`, `publish_latency_ms`, `devices_alerting`. Collector → Prometheus → Grafana, with dashboard JSON and 2 alert rules committed.
- **Cloud:** Lambda structured JSON logs, CloudWatch embedded metrics (alert handling latency, DLQ depth), one dashboard and 4 alarms (DLQ depth > 0, IoT rule failure, Firehose delivery, API 5xx) defined in Terraform.
- **End-to-end SLO:** device `ts` → `ingest_ts_ms` → alert row `created_ts`. Pick a target after measuring (do not invent one).
- **Traces:** keep to the fleet process and Lambda; propagating a trace through MQTT is possible but not worth the complexity here.

### Security and deployment
Keep the per-device certs and topic-scoped policy. Lambda roles: one per function, only the table/queue it uses. API: IAM auth (SigV4) so there is no public endpoint. Secrets: none needed (no passwords in Terraform). GitHub OIDC with a protected environment and required reviewer (already designed); add `tofu plan` as a PR comment and make apply manual.

### Affordability and teardown
- Demo cadence: 5 devices × 1 message per 10 s, run for an hour, not a month. Keep `--messages` bounded.
- Kill switch documented and tested: `provision_devices.py destroy`, disable the IoT rule (`enabled = false` variable), `tofu destroy`.
- Budget alarm is a warning, not a stop: set AWS Budgets billing alerts to your phone and check the console after every session.
- Use on-demand DynamoDB, no NAT gateway, no VPC, no EKS, no RDS, no Timestream, no Grafana Cloud. These are the usual surprise costs.
- Tag everything (`default_tags` exists) and check "resources left" after destroy.

---

## 5. Phased roadmap

Do the phases in order. Stop after any phase and you still have a coherent project.

### Phase 1: validate and document what already works (about 1 week)

| Item | Detail |
|---|---|
| Files | `.github/workflows/*.yml` (move to repo root or split `geoedge` into its own repo), `docs/CLOUD.md`, `docs/evidence/` (new), `README.md`, `cloud/tests/test_contract.py` (new), `Dockerfile`, `cloud/terraform/*` |
| Tasks | 1. Decide repo layout and make CI run; fix first failures (`-Werror` on macOS, Trivy gate). 2. Build the image; `docker compose up`; capture `mosquitto_sub` output. 3. Contract test: every key of an `emit` message equals the Glue column list (parse `lake.tf`). 4. Add `schema` field to messages. 5. In a sandbox AWS account: `plan`, review, `apply`, provision 3 devices, run 3 devices for 5 minutes at 1 message / 10 s, query Athena, run the spoof test, `destroy`, verify nothing is left. 6. Re-measure the benchmarks on your machine, replace cloud-VM numbers in the README. |
| Acceptance | Green CI on the default branch; `docs/evidence/` holds logs/screenshots for steps 2 and 5; spoof publish is denied; destroy leaves zero tagged resources; README says exactly what ran |
| Tests | contract test, existing 20 Python tests, 6807 C++ checks, `tofu validate` in CI |
| Skills | Docker, GitHub Actions, IaC apply/destroy, IAM verification, Athena/Glue/Firehose |

### Phase 2: live alert and API path with a NoSQL store (about 2 weeks)

| Item | Detail |
|---|---|
| Files | `cloud/terraform/alerts.tf`, `api.tf`, `dynamodb.tf` (new); `cloud/lambda/alert_handler/`, `cloud/lambda/api/` (new Python, with `tests/`); `iot.tf` (new rules); `monitoring.tf` (DLQ alarm); `docs/API.md`; `cloud/tests/test_lambda_*.py` |
| Tasks | 1. Rule `WHERE damage_found = true` → SQS (+ DLQ, redrive after 3 tries). 2. `alert_handler`: batch, conditional-write dedup, idempotency on (`device_id`, `seq`), publish SNS on a new open alert only. 3. Rule → DynamoDB `device_state` action. 4. `api` Lambda behind an HTTP API with IAM auth: list devices, list open alerts, ack. 5. Least-privilege role per Lambda. 6. Unit tests with fake SQS events (moto or hand-made); `tofu test` for variable validation. |
| Acceptance | A damaged simulated device produces **one** open alert and one e-mail, not 20; acking closes it; a poison message lands in the DLQ and triggers an alarm; measured alert latency (device `ts` → alert row) recorded with the number of runs; `GET /devices` returns the fleet |
| Tests | Lambda unit tests (dedup, idempotency, malformed event), contract test for the API response, integration run with 5 devices, DLQ drill |
| Skills | Lambda, API Gateway, SQS, DynamoDB design, IAM least privilege, event-driven design, idempotency |

### Phase 3: observability and distributed-system troubleshooting evidence (about 2 weeks)

| Item | Detail |
|---|---|
| Files | `cloud/fleet/fleet.py` (OTel metrics), `observability/` (new: `docker-compose.obs.yml`, `otel-collector.yml`, `prometheus.yml`, `alerts.yml`, `grafana/dashboard.json`), `cloud/terraform/dashboard.tf`, `docs/TROUBLESHOOTING.md`, `docs/postmortems/` (new) |
| Tasks | 1. Instrument fleet. 2. Compose stack with Prometheus and Grafana. 3. CloudWatch dashboard and 4 alarms. 4. Fault drills, each written up with symptom, hypotheses, commands per layer (app logs; OS: `top`, `ps`, `ulimit`, `strace`; network: `ss -tnp`, `tcpdump -i lo port 1883`, `openssl s_client`; infra: IoT logs, CloudWatch, Terraform diff). 5. Add Toxiproxy (or `tc`) in front of the local broker for latency/loss. |
| Fault drills | (a) expired or wrong cert → TLS failure; (b) device publishes to another device's topic → denied; (c) broker unreachable / 30 % packet loss → publish retries, QoS 1 behaviour; (d) clock skew on a device → Athena Q4 shows negative delay; (e) Lambda poison message → DLQ alarm; (f) Firehose schema mismatch → records in `firehose-errors/`; (g) container CPU limit of 0.2 → higher latency, ties to the p99 findings in `results/pipeline.md`; (h) memory limit → OOM kill (exit 137) |
| Acceptance | For each drill: a reproduction command, the observed symptom, the signal that revealed it (metric/log), the fix, and a prevention (alert or test). The Grafana dashboard shows a drill live. Alert rules fire in the drill, not just exist |
| Tests | Drill scripts in `scripts/drills/` that are re-runnable; a check that alert rules parse (`promtool check rules`) in CI |
| Skills | Troubleshooting across layers, OpenTelemetry, Prometheus, Grafana, CloudWatch, alerting, incident writing |

### Phase 4: container orchestration, low cost (about 1 week)

| Item | Detail |
|---|---|
| Files | `k8s/base/` (Deployment for the fleet, Job for backfill, ConfigMap, Mosquitto Deployment), `k8s/overlays/{local,aws}/`, `.github/workflows/k8s.yml`, `cloud/terraform/ecr.tf`, `docs/KUBERNETES.md` |
| Tasks | 1. Add a `/healthz` and `/metrics` endpoint to the fleet (small HTTP thread). 2. Manifests with resource requests/limits, readiness and liveness probes, non-root, read-only filesystem. 3. CI job: create a `kind` cluster, load the image, apply, wait for ready, run a smoke test, collect logs on failure. 4. ECR repo (scan on push, lifecycle policy), CI pushes via OIDC. 5. Optional: EKS module, `plan` only. |
| Acceptance | `kubectl apply -k k8s/overlays/local` brings up broker + fleet; CI proves it on every push; a deliberately small memory limit shows an OOM kill and you can explain `kubectl describe pod` output |
| Tests | `kubeconform`/`kubectl --dry-run=server` in CI, smoke test |
| Skills | Kubernetes, Docker, ECR, IAM with OIDC, CI for clusters |

### Phase 5 (optional): data engineering or ML depth (about 2 weeks, pick one)

| Item | Detail |
|---|---|
| Option A: data | `data/dbt/` (dbt-athena models: `device_latest`, `fleet_health_hourly`; tests `not_null`, `accepted_values` on `status`), compaction job writing an Athena Iceberg table (`CREATE TABLE ... TBLPROPERTIES ('table_type'='ICEBERG')`), named queries in Terraform, data-quality checks (schema, null rate, late data). Acceptance: scan bytes before/after compaction recorded; dbt tests pass in CI |
| Option B: ML | `ml/tests/`, a model artifact in S3 with metadata (git SHA, data seed, AUC on the held-out set), a CI job that retrains a tiny model and fails below a threshold, a model card. Acceptance: reproducible model from one command and a recorded metric |
| Skills | Iceberg, dbt, Glue/Athena optimisation, data quality; or ML reproducibility |
| Skip | EMR, Snowflake, Airflow: there is no volume or orchestration problem here. A scheduled GitHub Action is enough, and the honest sentence is "I used a scheduled workflow because Airflow would have been unnecessary" |

---

## 6. A fifth fiber

### Why it could help
With four fibers and four unknowns per segment (common strain, two bending curvatures, twist) the 4×4 solve (`invert4` in `fiber.hpp`) has **zero redundancy**: any four numbers produce a valid state, so a bad reading is silently turned into a different shape. That is already measured in this repo: swapped fibers give 157 mm damage-position error and 5/5 false alarms on the arm, and neither learned model detects it (`results/model_comparison.md`, AUC 0.48 to 0.55).

A fifth fiber gives five readings for four unknowns, so one **consistency residual** per segment exists: the part of the readings that no physical state can explain. Real damage changes curvature, which all fibers see consistently, so it leaves the residual near zero. A faulty sensor generally leaves a residual. That is the idea; whether it works is an experiment.

### Limits to state up front
- One redundant channel **detects** many single-fiber faults but cannot by itself say **which** fiber is bad (leave-one-out leaves exactly four equations again). Isolating a fiber needs a sixth fiber, or temporal and spatial reasoning (a fiber fault persists along that fiber and across frames, damage is local).
- Some faults are invisible to the residual: a fault vector that happens to lie in the span of the model (for example a pure common-mode shift, which is already treated as temperature).
- Averaging five readings also **lowers noise**, so an accuracy gain may come from averaging, not from fault detection. The comparison must separate these.
- It touches about 14 files (`kFibers`: 8 uses, `Strain4`: 27, `Mat4`: 15, plus the neural-net input channels and the dataset format). Keep the 4-fiber path and its 6807 checks unchanged; build the 5-fiber variant behind a compile-time switch or a separate namespace.

### Where to place it
Two candidates to compare: a **fourth straight fiber** at a new angle (simplest, strong on bending faults), and a **second helix of opposite handedness** (adds a second twist observation). The choice is itself a result; measure both. Check the 5×4 matrix conditioning for each layout first (`measurement_matrix` extended; report the condition number).

### Failure modes to simulate (add to `Flaw` in `experiment.hpp` and per-fiber fault injection in `sim.hpp`)
Already present: swapped fibers, one fiber angle off, bundle clocked, radius wrong, gauges shifted, temperature treated as stretch. Missing and needed:
1. Dead fiber: reading stuck at zero or last value.
2. Offset or drift: slowly growing bias on one fiber.
3. Gain error on one fiber (strain transfer loss).
4. Spikes: occasional large outliers.
5. Extra noise on one fiber.
6. Debonding over a short length (the README's "weak point": up to 20 of 40 runs reported damage when a fiber read high over a short length).
7. Dropout: missing frames from one interrogator channel.
8. Real damage, so the system must say "damage, sensors fine" versus "sensor fault".

### Fair comparison
- **Paired runs:** the same loads, damage, noise seeds and fault for the 4- and 5-fiber systems; only the layout differs.
- **Same false-alarm budget:** set each system's alarm threshold on healthy data to the same false-alarm rate (for example 1 % per run), then compare detection. Never compare at each system's default threshold.
- **Separate effects:** report (a) 5 fibers used for the fit with no residual test (shows the noise-averaging effect), (b) 4 fibers plus the residual test using the fifth only as a check, (c) the full system.
- **Metrics:** damage detection rate and false-alarm rate; localisation error (mm); **sensor-fault detection rate and false "sensor fault" rate on healthy and on damaged runs**; confusion matrix of {healthy, damage, sensor fault}; time to detect (frames).
- **Statistics:** at least 200 runs per cell, report counts with confidence intervals (Wilson interval for rates, bootstrap for medians). State the hypotheses in `docs/FIFTH_FIBER.md` before running.
- **Output:** `results/fifth_fiber.md` with all numbers and the seeds; label everything "simulation".
- **Keep it separate from cloud claims.** If it works, a `sensor_health` field can be added to the telemetry later; until then do not mention it in cloud documents or résumé lines.

Do not claim an improvement until `results/fifth_fiber.md` shows it with intervals that exclude "no difference".

---

## 7. Minimal portfolio demo

**One-sentence story:** "A simulated fleet of structural-health devices reports damage over MQTT to AWS; one damaged device produces exactly one alert within N seconds, I can query it through an API, watch it on a dashboard, and trace a failure I injected."

```mermaid
flowchart LR
  D["5 simulated devices<br/>(1 damaged)"] -- "MQTT/TLS" --> IOT["IoT Core"]
  IOT --> Q["SQS + DLQ"] --> L["Lambda"] --> DB[("DynamoDB")]
  L --> M["E-mail alert"]
  IOT --> FH["Firehose"] --> S3[("S3 Parquet")] --> A["Athena"]
  API["API Gateway"] --> L2["Lambda"] --> DB
  D -. "OTel metrics" .-> G["Grafana"]
```

**Sample telemetry event** (a real `geoedge emit --device arm-0003 --loss 0.35 --pos 0.5 --seed 3` line; simulated; damage injected at 0.15 m of a 0.30 m arm):

```json
{"device_id":"arm-0003","ts":1797800019000,"seq":19,"platform":"arm","fw":"geoedge-0.3","tip_mm":[0.324,1.446,299.996],"force_n":[1.7345,14.7983,39.8121],"moment_nm":[0.01026,0.30946,0.43829],"damage_found":true,"damage_pos_m":0.1505,"damage_loss":0.3274,"damage_z":1091.60,"status":"alert"}
```

**User-visible outcome:** the e-mail "device arm-0003: damage at 0.15 m, estimated 33 % stiffness loss" once; `GET /alerts?status=open` shows it; `POST /alerts/{id}/ack` closes it; the Grafana panel shows publish rate and the damaged device.

**What to collect**

| Metric / evidence | Label |
|---|---|
| Injected vs estimated damage position and loss over N runs (here: 0.150 vs 0.1505 m, 0.35 vs 0.327 loss, one run) | simulated, measured by you |
| Healthy devices: false alarms over N messages | simulated, measured |
| Alert latency: device `ts` → alert row, median and p99, with N | measured on AWS, simulated clock source |
| Messages per second, publish error rate, DLQ depth | measured |
| Athena scan bytes for the fleet-health query before/after compaction (Phase 5) | measured |
| Screenshots: Terraform plan, IoT console connected things, Athena result, Grafana dashboard, CloudWatch dashboard, alert e-mail, API response, `kubectl get pods`, the denied-publish log | evidence |
| Cost: AWS Cost Explorer for the demo days | measured |

Label every number **simulated** or **measured on AWS**. Simulated physics results do not become real-world accuracy claims.

---

## 8. GitHub profile and README

**README structure** (top to bottom): 1. one-paragraph purpose and an honest scope line ("software-only simulation"); 2. architecture diagram (the Mermaid above, only the parts that exist); 3. a status table with columns *Component / Status (verified, documented-not-run, planned) / Evidence link*; 4. quick start in three commands that work from a fresh clone; 5. test commands with expected output ("6807 checks, 0 failed"); 6. deployment guide with the cost estimate and teardown first; 7. security notes (device identity, OIDC, boundary, what is not hardened); 8. cost controls; 9. troubleshooting table linking `docs/TROUBLESHOOTING.md`; 10. screenshots; 11. results with simulated/measured labels; 12. limitations (keep the existing excellent list); 13. "How this was built" updated with what **you** changed and measured. The README already says AI assistance was used; keep that and fill in your own contributions.

**Repository hygiene:** a pinned repository with a short description and topics; CI badge once green; `docs/evidence/` for screenshots; a `LICENSE`; no AWS account ids in screenshots (blur them); releases tagged.

**Profile:** pin this repo and one other; a profile README listing 3 skills with a link to the exact evidence file for each.

**Résumé lines.** Write only what is true after you have done it. Template at the end of this document. Never write: "deployed to AWS" before Phase 1 step 5; "production"; "real-time 500 Hz telemetry" (devices send one burst per simulated second); "improved accuracy" for the fifth fiber before measured; any latency number from the README's cloud VM.

---

## 9. Conclusions

### Best next improvement
**Make what exists run and prove it (Phase 1), then add the live alert path (Phase 2).** One verified deployment plus one alert that appears once is worth more than five services that were never run.

### First five tasks, in order
1. Decide where the workflows live (move `geoedge/.github/workflows/*` to the repo root with paths adjusted, or give GeoEdge its own repository) and get CI green.
2. Build the Docker image and run `docker compose up`; save the output as the first evidence file.
3. Add the telemetry schema contract test and a `schema` field.
4. In a sandbox AWS account: plan, apply, run 3 devices briefly, query Athena, run the spoof test, destroy, confirm nothing remains. Update `docs/CLOUD.md` status table with only what happened.
5. Write the alert-lifecycle design (open, dedup, ack, close; idempotency key) as `docs/ALERTS.md` **before** writing any Lambda code, and review it against the "20 alerts in 20 messages" behaviour.

### Cloud skills this project can credibly demonstrate (priority order)
1. IAM and identity (device certs, topic-scoped policy, OIDC, permissions boundary), **once the denied-publish test is shown**.
2. Infrastructure as code with Terraform/OpenTofu, including plan/apply/destroy and tests.
3. CI/CD with GitHub Actions (OIDC deploy, image scan, kind-based tests).
4. Event-driven serverless: IoT Core → SQS → Lambda → DynamoDB, API Gateway.
5. Observability and troubleshooting (OpenTelemetry, Prometheus, Grafana, CloudWatch, drill write-ups).
6. Docker, and Kubernetes on `kind`, with ECR.
7. Data lake basics: S3, Parquet, Glue, Athena (and optionally Iceberg, dbt).

### Résumé bullet template (fill in only after you measure)
- Built a simulated structural-health-monitoring fleet (C++17 edge code, [N] devices) publishing over MQTT/TLS to AWS IoT Core with per-device certificates and topic-scoped IAM policies; infrastructure defined in Terraform/OpenTofu and deployed through GitHub Actions with OIDC, no stored AWS keys. *(Only after Phase 1.)*
- Implemented an event-driven alert path (IoT rule → SQS → Lambda → DynamoDB, HTTP API) that turns repeated detections into one deduplicated alert; measured [median] / [p99] ms from device timestamp to alert over [N] runs. *(Only after Phase 2.)*
- Added OpenTelemetry metrics, a Grafana dashboard and CloudWatch alarms; reproduced and documented [N] injected failures (for example [fault]) with root cause and prevention. *(Only after Phase 3.)*
- Ran the fleet on a local Kubernetes cluster in CI with resource limits and probes; image scanned and pushed to ECR. *(Only after Phase 4.)*
- Kept a data lake in S3 (Parquet, Glue, Athena); reduced scanned bytes by [X] % through [partitioning/compaction]. *(Only after measuring.)*
