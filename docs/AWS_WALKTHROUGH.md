# Deploying GeoEdge to AWS, step by step (written for someone new to AWS)

Status: **nothing in this guide has been run against AWS yet.** It was written from this repository's Terraform and from AWS's own
documentation (linked where a claim comes from AWS). `docs/CLOUD.md` explains what the stack is and what has been checked. Expect the
first `plan` to find problems; reading them is part of learning.

## 0. Find out which kind of AWS account you have

AWS now has two sign-up styles, and they behave differently:

| | "Sign up for AWS (new)" | "Sign up for AWS (advanced)" |
|---|---|---|
| The console shows | a **project** (for example "New Project"), a Free Tier plan and a Paid Plan | the classic console |
| Who signs in | you, through AWS **account access manager** (an IAM role such as `AccountFullAccessRole`); there are no IAM users | root user, IAM users or IAM Identity Center |
| Services | only the services AWS lists as supported | all services |

If your console home page says "Console Home | New Project" you have the first kind. Two consequences matter for this project:

- **The IAM username form is the wrong sign-in.** There is no IAM user to find. Use the browser session you already have.
- **Amazon Data Firehose is on the Paid Plan list**, not the Free Tier list ([supported services](https://docs.aws.amazon.com/accounts/latest/reference/supported-services-sign-up-new.html)).
  GeoEdge's cold path (IoT rule, Firehose, S3 Parquet, Glue, Athena) needs it, and `cloud/terraform/lake.tf` has no switch to turn it
  off. The other services the stack uses (IoT Core, Lambda, DynamoDB, S3, Glue, Athena, SQS, SNS, API Gateway, CloudWatch, ECR,
  KMS, Budgets, IAM) are on the Free Tier list. On a Free Tier project a `terraform apply` is expected to stop at the Firehose
  resource. On one such account a read-only `ListDeliveryStreams` call was denied by an organization policy (a service control policy); creating a stream was not tried.

Your options, in order of effort: upgrade the project to the Paid Plan in AWS Settings (this can cost real money: decide it yourself and
create a spend limit first); or change the stack so the cold path does not use Firehose (for example an IoT rule that writes
straight to S3). Neither has been done.

## 1. Words you need

- **Account, Region**: your account holds everything; this project uses `us-east-2`.
- **IAM role and policy**: a role is a temporary identity; a policy lists what it may do.
- **OpenTofu / Terraform, `plan`, `apply`, state**: you describe resources in `.tf` files; `plan` shows what would change and changes
  nothing; `apply` does it; state is the tool's record of what it made. `tofu` and `terraform` take the same commands here.
- **Budget alarm**: an email when spending passes a limit. It only warns; it does not stop spending.

## 2. Log in from your terminal (no access keys)

Use `aws login` (AWS CLI 2.36 or newer; check with `aws --version`). The commands `aws configure sso` and `aws sso login` do not work with
account access manager ([AWS documentation](https://docs.aws.amazon.com/IAM/latest/UserGuide/aam-user-access-to-aws-accounts.html)).

1. Sign in to the console in your browser and keep that tab open.
2. Run `aws login --region us-east-2`.
3. A browser tab opens with "AWS sign-ins". Click the tile of your project (not the X, which signs that session out).
4. The terminal prints that the profile was updated. If it then asks whether to "Configure AWS skills and the AWS MCP server for your
   AI coding agent(s)", answer `n`; you do not need it for this guide.
5. Check: `aws sts get-caller-identity` should show `assumed-role/...`, not `root`.

Credentials last at most 12 hours and are rotated by the CLI; `aws logout` ends them. Nothing long-lived is written to disk.

**If it says "The pending authorization ... has expired":** in AWS CLI 2.44.5 the terminal waits **10 minutes** for the browser to call back
to a temporary address on your own computer (`127.0.0.1`, source: `awscli/customizations/sso/utils.py`), and ignores a click from an
older tab, because every attempt has its own one-time `state`. So: close old AWS sign-in tabs, run the command, and use only the tab it opens.
If the browser's reply cannot reach the terminal, use `aws login --remote --region us-east-2`: it prints a URL, you open it in the
browser where you are signed in, pick your project tile, and paste the authorization code that the page shows back into the terminal.
If both fail, open **CloudShell** (bottom-left of the console): it is already signed in as the same role.

## 3. Put a budget in place first

In the console open Billing and Cost Management, then Budgets, and make a monthly cost budget (for example 20 USD) with your email.
Projects in the new experience can also set a spend limit in AWS Settings. The stack makes its own budget later
(`cloud/terraform/monitoring.tf`), but a limit before you build anything is a good habit.

## 4. Bootstrap (once)

Creates the Terraform state bucket, the GitHub OIDC provider, a deploy role and the permissions-boundary policy that the main stack's
IAM roles refer to. It needs no Firehose.

```sh
cd cloud/terraform/bootstrap
tofu init
tofu plan -var github_repo=Ritik7nehra/GeoEdge
tofu apply -var github_repo=Ritik7nehra/GeoEdge
```

Read every resource in the plan before you apply. Whether the account allows creating the OIDC provider and the roles has not been tested.
(One account can have only one GitHub OIDC provider: pass `-var create_oidc_provider=false` if it already exists.)

## 5. The main stack (needs Firehose, see section 0)

```sh
cd ../../..                                   # repository root
make lambda-zip
cd cloud/terraform
cp backend.tf.example backend.tf              # put the bootstrap output state_bucket into it
cp envs/dev.tfvars.example envs/dev.tfvars    # set budget_email and device_ids
tofu init
tofu plan  -var-file=envs/dev.tfvars
tofu apply -var-file=envs/dev.tfvars
```

Confirm **both** SNS emails afterwards (alarms, damage alerts); until you do, nothing reaches you.

## 6. Devices, traffic and checking

```sh
cd ../..
python3 -m venv .venv && . .venv/bin/activate && pip install -r cloud/fleet/requirements.txt
python3 cloud/scripts/provision_devices.py create --policy geoedge-dev-device --from-terraform cloud/terraform --out certs --fetch-root-ca
python3 cloud/fleet/fleet.py --devices 5 --realtime --messages 300 --sink mqtt \
  --endpoint "$(tofu -chdir=cloud/terraform output -raw iot_endpoint)" --certs certs
```

Then look, service by service: IoT Core (MQTT test client, topic `geoedge/v1/#`), DynamoDB (`device_state`, alerts), SQS and the Lambda
logs (one alert per damaged device), your email, S3 and Athena (wait about 5 minutes for Firehose; queries in `cloud/athena/queries.sql`),
CloudWatch.

## 7. Tear everything down

```sh
python3 cloud/scripts/provision_devices.py destroy --from-terraform cloud/terraform
tofu -chdir=cloud/terraform destroy -var-file=envs/dev.tfvars
```

If spending looks wrong before you can destroy, `-var rules_enabled=false` on an apply switches every IoT rule off without deleting anything.
The bootstrap resources are cheap or free; destroy them last, if at all.

## 8. Later: deploy from GitHub without keys

Set the repository variables `AWS_ROLE_ARN`, `TF_STATE_BUCKET`, `BUDGET_EMAIL` (optional: `AWS_REGION`, `DEVICE_IDS`), create the `dev`
environment with yourself as required reviewer, then run **geoedge-terraform-deploy** as plan-only (see the header of
`.github/workflows/terraform-deploy.yml`).

## A way to learn each service

For each service, make one tiny thing by hand in the console first (an S3 bucket, a DynamoDB table), then find the matching block in the
`.tf` files (`aws_s3_bucket` in `lake.tf`, `aws_dynamodb_table` in `dynamodb.tf`) and compare. The "Design choices" section of
`docs/CLOUD.md` says why each service was chosen.
