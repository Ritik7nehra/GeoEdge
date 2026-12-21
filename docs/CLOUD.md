# Cloud layer: a fleet of simulated GeoEdge devices on AWS

What this adds: the C++ edge code now runs as many *virtual devices* that send telemetry to the cloud, where it is
stored as a queryable data lake, with the infrastructure written as code, built and checked in CI, and guarded by cost
and health alarms. The devices are simulated (the "sensors" are the same simulator as before). Nothing here has been
deployed to a real AWS account by the author of this code, see "What has and has not been checked" below.

```mermaid
flowchart LR
  subgraph Edge["Edge (C++ / container)"]
    E1["geoedge emit<br/>reconstruct + detect"]
  end
  F["fleet.py<br/>N virtual devices"] --> E1
  E1 -- "MQTT, TLS, cert per device<br/>geoedge/v1/&lt;id&gt;/telemetry" --> IOT["AWS IoT Core<br/>policy: own topic only"]
  IOT -- "topic rule<br/>adds thing + ingest time" --> FH["Kinesis Data Firehose<br/>JSON to Parquet"]
  FH --> S3[("S3 lake<br/>telemetry/dt=.../")]
  S3 --> GL["Glue table<br/>partition projection"] --> ATH["Athena workgroup<br/>1 GB scan cap"]
  IOT -. "errors" .-> S3
  CW["CloudWatch alarms + Budget"] -. "e-mail" .-> ME(("you"))
```

## Pieces

| Path | What it is |
|---|---|
| `src/emit_cmd.cpp` (`geoedge emit`) | One device: simulates sensor bursts, runs the real reconstruction and damage detection, prints one JSON line per message |
| `cloud/fleet/fleet.py` | Starts N devices (some with injected damage), sends to stdout, a folder laid out like the lake, or MQTT. Scores its own alerts against the damage it injected |
| `cloud/scripts/provision_devices.py` | Makes one certificate per device and attaches it, so private keys never enter Terraform state; `destroy` removes them |
| `cloud/terraform/` | IoT things, least-privilege device policy, topic rule, Firehose, S3, Glue, Athena, IAM roles, budget, alarms |
| `cloud/terraform/bootstrap/` | One-time: state bucket and a GitHub OIDC role (no stored AWS keys) |
| `Dockerfile`, `docker-compose.yml` | Image with the binary and the simulator; compose runs it against a local MQTT broker |
| `.github/workflows/` | `ci.yml` (build, tests, sanitizers, fleet smoke test, `terraform fmt/validate`, image build and scan), `terraform-deploy.yml` (manual plan/apply with approval), `release-image.yml` (push the image on a tag) |
| `cloud/athena/queries.sql` | Fleet health queries, including a spoofing check |
| `cloud/tests/` | 19 Python tests (device output, fleet, provisioning, static Terraform checks) |

## Try it without AWS

```sh
make                                  # builds build/geoedge
make cloud-test                       # 19 Python tests
make fleet-demo                       # 20 devices, 5 with injected damage, summary on stderr
docker compose up --build             # needs Docker: broker + 10 devices publishing over MQTT
docker compose exec broker mosquitto_sub -t 'geoedge/v1/+/telemetry' -C 5
```

Measured here (cloud VM, 2 vCPU): 20 devices x 30 messages with 5 damaged devices: all 5 found, 0 false alarms,
median position error 0.8 mm; about 250 messages per second when not paced in real time. Simulated data only.

## Deploy to AWS (your account, your cost)

Use a separate account or one with billing alerts you trust. The stack is small (IoT Core, Firehose, S3, Athena, a few
alarms) but is not free of charge: IoT Core bills per message and connection minute, Firehose per GB, Athena per TB
scanned. At 10 devices sending 1 message per second the traffic is about 26 million messages a month, so check the
current IoT Core price list before leaving a fleet running; the budget alarm only warns, it does not stop anything.

Run `cloud/terraform/bootstrap` once first (`terraform init && terraform apply -var github_repo=OWNER/REPO`), even if
you deploy from your own machine: it creates the permissions boundary policy that the stack's two IAM roles refer to, and
`terraform apply` of the main stack fails without it.

```sh
cd cloud/terraform
cp envs/dev.tfvars.example envs/dev.tfvars      # set budget_email and device_ids
terraform init && terraform plan  -var-file=envs/dev.tfvars
terraform apply -var-file=envs/dev.tfvars       # confirm the SNS e-mail subscription afterwards
cd ../..
python3 cloud/scripts/provision_devices.py create --policy geoedge-dev-device --from-terraform cloud/terraform --out certs --fetch-root-ca
python3 cloud/fleet/fleet.py --devices 5 --realtime --messages 300 --sink mqtt --endpoint $(terraform -chdir=cloud/terraform output -raw iot_endpoint) --certs certs
# wait about 5 minutes (Firehose buffers), then run cloud/athena/queries.sql in the Athena workgroup
python3 cloud/scripts/provision_devices.py destroy --from-terraform cloud/terraform
terraform -chdir=cloud/terraform destroy -var-file=envs/dev.tfvars
```

`terraform fmt -recursive` once before your first push: the CI format check is strict and the files were written
without running Terraform.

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
- **Hot vs cold path.** Only the cold path (lake) is built. A hot path for live dashboards (IoT Core to Timestream for
  InfluxDB and Grafana) is the next step; it has an hourly instance cost, so it was left out of a default stack.
- **Parquet, partitioned by arrival date.** Firehose names partitions by the date it receives a record, not the device
  timestamp `ts`; backfilled old data therefore lands in today's partition.
- **Burst sampling.** A device processes 20 frames (40 ms at 500 Hz) per message and reports once per simulated second; the
  frames in between are not simulated. This is what lets a laptop run dozens of devices. It is not a 500 Hz stream.
- **Axial force.** `force_n[2]` is the axial component, which the strain model barely observes (see
  `load_covariance`); do not chart it as a measurement.

## What has and has not been checked

| Item | Status |
|---|---|
| C++ `emit`, fleet simulator, provisioning logic (against a fake IoT client), static Terraform checks | Run: 19 tests pass; the static Terraform checks were shown to catch a deliberately broken reference and variable |
| Static Terraform checks | Catch bad references, undeclared or unused variables, unbalanced braces, wildcard IAM and committed secrets. **They are not `terraform validate`.** |
| `terraform fmt`, `validate` | Run with OpenTofu 1.13 and the AWS provider 5.x on both directories: formatted, and valid. This checks syntax, types and resource arguments, not IAM semantics or what AWS accepts. |
| `terraform plan`, `apply` | **Not run.** No AWS account was used; IAM conditions, Firehose Parquet conversion and Athena queries are untested against AWS. |
| Docker image and `docker compose` | **Not run.** There was no Docker daemon. The image's build command was run directly (`make build/geoedge CXXFLAGS="-O2 -static-libstdc++ -static-libgcc"`) and the binary needs only libc and libm. |
| MQTT publishing to a real broker or IoT Core | **Not run.** The MQTT sink was tested with a fake client (topic, QoS, one client per device). |
| GitHub Actions workflows | YAML parses; **never executed**. Action versions are pinned by tag; pin by commit SHA for production use. |
| Parquet conversion, Glue table, Athena queries | **Not run.** Check that the Glue column list matches the message fields if you change `emit`. |
| Trivy IaC scan | Set to report only: it rates SSE-S3 encryption and an unencrypted SNS topic as HIGH. Those are deliberate here (a customer-managed KMS key adds cost and key-policy work). |

## Next steps (not built)

1. Hot path: IoT Core rule to Timestream for InfluxDB, Grafana dashboard with an alert on `damage_found`.
2. Kubernetes: run the fleet as a Deployment on kind (free) or EKS, deploy with Argo CD.
3. OpenTelemetry in the fleet simulator and a collector; an SLO on end-to-end latency (device `ts` to `ingest_ts_ms`).
4. A model service (the detector and remaining-life estimate) reading from the lake, with a versioned model registry.
5. KMS customer-managed keys, S3 access logs and a VPC endpoint for Athena, then make the Trivy scan blocking.
