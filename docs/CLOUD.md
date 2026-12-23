# Cloud layer: a fleet of simulated GeoEdge devices on AWS

What this adds: the C++ edge code runs as many *virtual devices* that send telemetry to the cloud. A **cold path** stores it as
a queryable data lake; a **hot path** turns damage reports into one alert per device and serves them over an API. The
infrastructure is written as code, built and checked in CI, and guarded by cost and health alarms. The devices are simulated (the
"sensors" are the same simulator as before). **Nothing here has been deployed to a real AWS account**: see "What has and has not
been checked" below, which is the authority on what you may claim.

```mermaid
flowchart LR
  F["fleet.py<br/>N virtual devices<br/>(geoedge emit)"] -- "MQTT, TLS, cert per device<br/>geoedge/v1/&lt;id&gt;/telemetry" --> IOT["AWS IoT Core<br/>policy: own topic only"]
  IOT -- "rule: all messages<br/>+ thing, ingest time" --> FH["Firehose<br/>JSON to Parquet"] --> S3[("S3 lake")] --> ATH["Glue + Athena<br/>1 GB scan cap"]
  IOT -- "rule: all messages" --> DS[("DynamoDB<br/>device_state")]
  IOT -- "rule: damage_found = true" --> Q["SQS alerts<br/>+ dead-letter queue"] --> L["Lambda<br/>alert-handler"] --> AT[("DynamoDB<br/>alerts")]
  L --> SNS["SNS e-mail<br/>once per alert"]
  API["API Gateway<br/>HTTP API, IAM auth"] --> L2["Lambda api"] --> AT
  L2 --> DS
  CW["CloudWatch dashboard,<br/>alarms, Budget"] -. "e-mail" .-> ME(("you"))
  F -. "/metrics" .-> PROM["Prometheus + Grafana<br/>(local, Compose)"]
```

## The message (the contract)

One JSON object per message, written by `geoedge emit` (`src/emit_cmd.cpp`), stored by the Glue table (`cloud/terraform/lake.tf`)
and selected by the IoT rules (`cloud/terraform/iot.tf`, `alerts.tf`). `cloud/tests/test_contract.py` fails if the three disagree.

| Field | Type | Meaning |
|---|---|---|
| `device_id` | string | the device's name (also the MQTT client id); the rules take it from the topic, not from this field |
| `ts` | bigint | device time, Unix ms (simulated unless `--realtime`) |
| `seq` | bigint | message counter, from 0; with `device_id` it is the idempotency key |
| `platform` | string | `arm` or `wing` |
| `fw` | string | firmware label |
| `schema_version` | int | 1. Change it when a field is removed, renamed or changes meaning; the alert handler rejects other values |
| `tip_mm` | array of 3 doubles | reconstructed tip position |
| `force_n`, `moment_nm` | array of 3 doubles | fitted tip load (axial `force_n[2]` is barely observed) |
| `damage_found` | boolean | the detector's verdict |
| `damage_pos_m`, `damage_loss`, `damage_z` | double | where along the rod, fraction of stiffness lost, detector score (0 when nothing is found, except `damage_z`) |
| `status` | string | `ok` or `alert` |
| `warn` | string, optional | `solver_not_converged`, present only then |

Added in the cloud, not sent by devices: `thing` (device name from the topic) and `ingest_ts_ms` (IoT Core's clock), in the lake;
`device_id` from the topic, `ingest_ts_ms` and `expires_at` in DynamoDB.

## Pieces

| Path | What it is |
|---|---|
| `src/emit_cmd.cpp` (`geoedge emit`) | One device: simulates sensor bursts, runs the real reconstruction and damage detection, prints one JSON line per message |
| `cloud/fleet/fleet.py` | Starts N devices (some with injected damage), sends to stdout, a folder laid out like the lake, or MQTT. Scores its own alerts against the damage it injected. Serves `/metrics` and `/healthz` with `--metrics-port` |
| `cloud/scripts/provision_devices.py` | Makes one certificate per device and attaches it, so private keys never enter Terraform state; `destroy` removes them |
| `cloud/scripts/build_lambda.py` | Builds the two Lambda zips (`make lambda-zip`), byte-for-byte reproducible |
| `cloud/lambda/` | `common/alertstore.py` (alert lifecycle on DynamoDB), `alert_handler/` (SQS to alerts), `api/` (HTTP API) |
| `cloud/terraform/` | IoT things, device policy, three topic rules, Firehose, S3, Glue, Athena, SQS and DLQ, two DynamoDB tables, two Lambdas, HTTP API, ECR, CloudWatch dashboard and alarms, budget, IAM roles |
| `cloud/terraform/tests/` | plan-time tests with a mocked provider (`terraform test`, no AWS) |
| `cloud/terraform/bootstrap/` | One-time: state bucket, a GitHub OIDC role (no stored AWS keys) and the permissions boundary |
| `Dockerfile`, `docker-compose.yml`, `observability/` | The image, a local broker and fleet, and Prometheus and Grafana for them |
| `k8s/` | Manifests and Kustomize overlays for kind (`docs/KUBERNETES.md`) |
| `.github/workflows/` | CI (`ci.yml`), kind test (`k8s.yml`), compose check (`compose.yml`), manual plan/apply (`terraform-deploy.yml`), image release (`release-image.yml`). CI, the kind test and the image release run on pushes and pull requests; the deploy workflow is manual |
| `cloud/athena/queries.sql`, `compaction.sql` | Fleet health queries including a spoofing check (also saved in the workgroup by `athena_queries.tf`); Iceberg compaction, written not run |
| `data/` | Data-quality checker (`data/dq/`) and a dbt project (`data/dbt/`); see `docs/DATA.md` |
| `cloud/tests/` | Python tests: device output, the schema contract, fleet and metrics, alert store and API against fakes, provisioning, Terraform and Kubernetes and observability static checks |
| `scripts/drills/` | Re-runnable fault drills (`docs/TROUBLESHOOTING.md`) |
| `docs/ALERTS.md`, `API.md`, `OBSERVABILITY.md`, `KUBERNETES.md`, `TROUBLESHOOTING.md`, `DATA.md`, `FIFTH_FIBER.md`, `PORTFOLIO_PLAN.md`, `evidence/` | Design, contracts, runbooks and what was actually run |

## Try it without AWS

```sh
make                                  # builds build/geoedge
make cloud-test                       # the Python tests (a few need PyYAML or Ruby, see cloud/tests/requirements.txt)
make fleet-demo                       # 20 devices, 5 with injected damage, summary on stderr
make lambda-zip                       # the two Lambda packages
python3 scripts/drills/alert_storm.py # 20 damaging messages -> 1 alert
docker compose up --build             # needs Docker (run in CI, not on the author's Mac): broker + 10 devices publishing over MQTT
```

Fleet demo, run on the author's Mac (Apple clang, simulated data, one seed): 20 devices x 30 messages, 5 damaged: all 5 found,
0 false alarms, median position error 0.8 mm. `make evidence` records what a machine actually ran into `docs/evidence/local-checks.md`.

## Deploy to AWS (your account, your cost)

New to AWS? `docs/AWS_WALKTHROUGH.md` explains the account types (the Free Tier of the newer sign-up cannot create Firehose), the `aws login` step and each command below in order.

Use a separate account or one with billing alerts you trust. The stack is small (IoT Core, Firehose, S3, Athena, a few
alarms) but is not free of charge: IoT Core bills per message and connection minute, Firehose per GB, Athena per TB
scanned, and the hot path adds SQS, Lambda, DynamoDB (on demand), API Gateway and CloudWatch. At 10 devices sending 1 message per
second the traffic is about 26 million messages a month, and IoT Core and Firehose both bill in 5 KB steps while these messages
are about 0.3 KB, so you pay for roughly 17 times the bytes you send. Run demos for minutes at one message per 10 seconds, check the
current price lists, and remember the budget alarm only warns: the kill switch is `-var rules_enabled=false`, then `terraform destroy`.

Run `cloud/terraform/bootstrap` once first (`terraform init && terraform apply -var github_repo=OWNER/REPO`), even if
you deploy from your own machine: it creates the permissions boundary policy that the stack's four IAM roles refer to, and
`terraform apply` of the main stack fails without it.

```sh
make lambda-zip                                 # the Lambda packages Terraform deploys (build/lambda/*.zip)
cd cloud/terraform
cp envs/dev.tfvars.example envs/dev.tfvars      # set budget_email and device_ids
terraform init && terraform plan  -var-file=envs/dev.tfvars
terraform apply -var-file=envs/dev.tfvars       # confirm BOTH SNS e-mail subscriptions (alarms, damage alerts) afterwards
cd ../..
python3 cloud/scripts/provision_devices.py create --policy geoedge-dev-device --from-terraform cloud/terraform --out certs --fetch-root-ca
python3 cloud/fleet/fleet.py --devices 5 --realtime --messages 300 --sink mqtt --endpoint $(terraform -chdir=cloud/terraform output -raw iot_endpoint) --certs certs
# wait about 5 minutes (Firehose buffers), then run cloud/athena/queries.sql in the Athena workgroup
python3 cloud/scripts/provision_devices.py destroy --from-terraform cloud/terraform
terraform -chdir=cloud/terraform destroy -var-file=envs/dev.tfvars
```

`terraform fmt` and `validate` pass (see the status table), but `plan` has never run: expect to fix things on the first one.

## Design choices worth being able to defend

- **Identity.** A device may connect only with a client id equal to its thing name and publish only to its own topic
  (IoT policy variable). The rule takes `thing` from the topic, so a compromised device cannot pretend to be another
  device in the lake (query 5 checks this).
- **Keys outside state.** Certificates are created by a script; Terraform state never holds a private key.
- **CI without cloud keys.** GitHub assumes an AWS role through OIDC, limited to this repository and a protected
  GitHub environment. The role's policy is scoped by service, and it may create or change only IAM roles named `geoedge-*` that carry a
  permissions boundary (`geoedge-stack-role-boundary`, made by `bootstrap/`), so it cannot create a more powerful role and
  assume it. It still has broad rights inside the listed services (for example `s3:*` on every bucket in the account),
  so use a dedicated account and tighten it after the first apply.
- **Cost guards.** Budget alarm at 50 %, 80 % actual and 100 % forecast; Athena scan cap of 1 GB per query; lake objects
  expire after 90 days by default; one-command teardown.
- **Hot and cold path.** The cold path (S3, Athena) answers "what happened over the last week". The hot path answers "which devices
  are damaged right now, and has anyone looked": DynamoDB key lookups, one alert per device (`docs/ALERTS.md`), an HTTP API. DynamoDB
  rather than RDS because every hot-path question is a key or index lookup, there is no idle instance cost and no VPC; RDS
  would be the better answer for multi-row transactions or ad hoc relational reporting on the hot data, which Athena covers here.
  Kubernetes is run on `kind`, not EKS (`docs/KUBERNETES.md`).
- **Parquet, partitioned by arrival date.** Firehose names partitions by the date it receives a record, not the device
  timestamp `ts`; backfilled old data therefore lands in today's partition.
- **Burst sampling.** A device processes 20 frames (40 ms at 500 Hz) per message and reports once per simulated second; the
  frames in between are not simulated. This is what lets a laptop run dozens of devices. It is not a 500 Hz stream.
- **Axial force.** `force_n[2]` is the axial component, which the strain model barely observes (see
  `load_covariance`); do not chart it as a measurement.

## What has and has not been checked

"Run" means run on the author's Mac on the date in `docs/evidence/local-checks.md`, with nothing but local tools.

| Item | Status |
|---|---|
| C++ code, plain and with AddressSanitizer + UBSan | Run: 9387 checks, 0 failed |
| Python tests (device output, schema contract, fleet and metrics, alert store, API, Lambda, provisioning, Terraform / Kubernetes / observability static checks, the analytics sample, the page against the World's JSON) | Run: all pass (129 tests). The alert store and API run against an **in-repo emulation of DynamoDB** (`cloud/tests/fakes.py`) that evaluates the real expression strings; it is not DynamoDB |
| Alert behaviour: 20 damaging messages -> 1 alert, 1 notification | Run with the real `emit` output and fakes (`test_alert_pipeline.py`, `scripts/drills/alert_storm.py`). **Not run on AWS** |
| `terraform fmt`, `validate` (OpenTofu 1.13, AWS provider 5.x), both directories | Run: formatted and valid. Checks syntax, types and resource arguments, not IAM semantics or what AWS accepts |
| `terraform test` (plan-time, mocked provider) | Run: variable validation, the kill switch, rule SQL text, per-prefix lake expiry, saved queries. No AWS involved |
| `terraform plan`, `apply` | **Not run.** No AWS account was used. IAM conditions (boundary), IoT rule SQL, the DynamoDB IoT action, Firehose Parquet conversion, event source mapping and Athena queries are untested against AWS |
| Lambda packages | Built; byte-identical on a second build. **Not deployed**; the handlers were not run on the Lambda runtime |
| Docker image | Built and run in CI (3 devices, 5 messages), **not on this machine** (no Docker daemon) |
| `docker compose`, Prometheus server, Grafana | Run in CI (`geoedge-compose`, `scripts/compose_smoke.sh`), **not on this machine**: telemetry reaches the broker, Prometheus scrapes the fleet and loads all 4 alerts, Grafana provisions the dashboard and runs all 7 panel queries, and `DeviceReportsDamage` fires while the three failure alerts stay quiet. Not run: the Toxiproxy `drills` profile, Grafana in a browser |
| Kubernetes manifests | Static checks, and a throwaway kind cluster **in GitHub Actions** (the broker, the fleet and the backfill start; the fleet publishes with no new errors). Not on this machine. The first runs found the runner's AppArmor profile blocking Mosquitto: `docs/KUBERNETES.md` |
| MQTT publishing to a broker or IoT Core | **Not run.** The MQTT sink was tested with a fake client; paho-mqtt is not installed here |
| GitHub Actions workflows | `geoedge-ci` (C++ build and tests on Linux and macOS, sanitizers, fleet and Lambda tests, `terraform fmt`/`validate`/`test` with HashiCorp Terraform, image build and run, Trivy report-only, promtool), `geoedge-k8s`, `geoedge-compose` and `pages` pass. The manual deploy workflow has **not** run. Every Action is pinned to a commit SHA (a test fails if one is not); the SHAs were resolved from the tags on 2026-12-21 and the Action code was not audited |
| Alert latency, cost, throughput on AWS | **Not measured** |
| Data-quality checks on the local lake layout | Run: pass on a fresh 20-device lake; 14 tests inject each defect (`data/dq/check_lake.py`, `docs/DATA.md`) |
| dbt models | **The same SQL run on SQLite** against a reproducible sample (4 singular and the generic tests, 13 cross-checks, 9 analyst questions: `docs/DATA.md`, `results/analytics.md`). **Not run under dbt or on Athena** (neither is available here) |
| Iceberg compaction SQL | **Written, not run.** Only text checks against the Glue schema (`test_dbt_static.py`). Scan bytes before and after compaction are **not measured** |
| Fifth-fiber study | Run: section-level simulation only (`results/fifth_fiber.md`); not connected to the cloud layer |

Before claiming "deployed" you need, with evidence in `docs/evidence/`: a reviewed `plan`, a successful `apply`, a device message
that reached S3 and DynamoDB and an Athena row, one alert e-mail and one `GET /alerts` row for a damaged device, the denied spoof
publish, green workflow runs, and a `destroy` that left nothing behind.

## Next steps (not built)

1. A real sandbox deploy with the evidence list above; fix what the first `apply` finds (the Firehose Parquet conversion and the
   IoT DynamoDB action are the likeliest).
2. Run the alert-store tests against DynamoDB Local or moto, and the Lambda handlers on the Lambda runtime.
3. OpenTelemetry in front of the existing Prometheus metrics, and an alert-latency target chosen from measurements.
4. A client-side `sensor_health` field, only if the full-pipeline fifth-fiber study (`docs/FIFTH_FIBER.md`) shows it is worth it.
5. KMS customer-managed keys, S3 access logs, tighter deploy-role permissions from IAM Access Analyzer, then make the Trivy scan blocking.
6. Compaction of small Parquet files and an Iceberg table, if the lake grows.
