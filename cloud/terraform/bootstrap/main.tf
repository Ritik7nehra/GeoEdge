# One-time setup per AWS account: a bucket for Terraform state and a role that GitHub Actions can assume through OIDC
# (no long-lived AWS keys in GitHub). Run once with local state:  terraform init && terraform apply -var github_repo=OWNER/REPO

terraform {
  required_version = ">= 1.6"
  required_providers {
    aws = {
      source  = "hashicorp/aws"
      version = "~> 5.0"
    }
  }
}

variable "region" {
  type    = string
  default = "us-east-2"
}

variable "github_repo" {
  description = "OWNER/REPO that may assume the deploy role."
  type        = string

  validation {
    condition     = can(regex("^[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+$", var.github_repo))
    error_message = "github_repo must look like OWNER/REPO."
  }
}

variable "github_environment" {
  description = "GitHub Actions environment whose jobs may assume the role (set required reviewers on it)."
  type        = string
  default     = "dev"
}

variable "create_oidc_provider" {
  description = "Set false if the account already has the GitHub OIDC provider (only one is allowed per account)."
  type        = bool
  default     = true
}

provider "aws" {
  region = var.region
}

data "aws_caller_identity" "current" {}

locals {
  account_id = data.aws_caller_identity.current.account_id
}

resource "aws_s3_bucket" "state" {
  bucket = "geoedge-tfstate-${local.account_id}"
}

resource "aws_s3_bucket_versioning" "state" {
  bucket = aws_s3_bucket.state.id
  versioning_configuration {
    status = "Enabled"
  }
}

resource "aws_s3_bucket_public_access_block" "state" {
  bucket                  = aws_s3_bucket.state.id
  block_public_acls       = true
  block_public_policy     = true
  ignore_public_acls      = true
  restrict_public_buckets = true
}

resource "aws_s3_bucket_server_side_encryption_configuration" "state" {
  bucket = aws_s3_bucket.state.id
  rule {
    apply_server_side_encryption_by_default {
      sse_algorithm = "AES256"
    }
  }
}

resource "aws_iam_openid_connect_provider" "github" {
  count          = var.create_oidc_provider ? 1 : 0
  url            = "https://token.actions.githubusercontent.com"
  client_id_list = ["sts.amazonaws.com"]
}

locals {
  oidc_arn = var.create_oidc_provider ? aws_iam_openid_connect_provider.github[0].arn : "arn:aws:iam::${local.account_id}:oidc-provider/token.actions.githubusercontent.com"
}

data "aws_iam_policy_document" "trust" {
  statement {
    actions = ["sts:AssumeRoleWithWebIdentity"]
    principals {
      type        = "Federated"
      identifiers = [local.oidc_arn]
    }
    condition {
      test     = "StringEquals"
      variable = "token.actions.githubusercontent.com:aud"
      values   = ["sts.amazonaws.com"]
    }
    # Only jobs of this repository running in this GitHub environment (so required reviewers apply).
    condition {
      test     = "StringEquals"
      variable = "token.actions.githubusercontent.com:sub"
      values   = ["repo:${var.github_repo}:environment:${var.github_environment}"]
    }
  }
}

resource "aws_iam_role" "deploy" {
  name                 = "geoedge-github-deploy-${var.github_environment}"
  assume_role_policy   = data.aws_iam_policy_document.trust.json
  max_session_duration = 3600
}

# Permissions boundary for every role the stack creates (the Firehose, IoT rule and two Lambda roles). The deploy role may
# create or change roles only if they carry this boundary, so it cannot mint a role more powerful than the boundary
# (for example an administrator role) and then assume it. The boundary lists what the stack's roles need, nothing more:
# if you add a service to the stack that needs a new role permission, add it here too.
locals {
  boundary_name = "geoedge-stack-role-boundary"
  boundary_arn  = "arn:aws:iam::${local.account_id}:policy/geoedge-stack-role-boundary"
}

data "aws_iam_policy_document" "boundary" {
  statement {
    sid = "LakeObjects"
    actions = [
      "s3:AbortMultipartUpload",
      "s3:GetBucketLocation",
      "s3:GetObject",
      "s3:ListBucket",
      "s3:ListBucketMultipartUploads",
      "s3:PutObject",
    ]
    resources = ["arn:aws:s3:::geoedge-*", "arn:aws:s3:::geoedge-*/*"]
  }
  statement {
    sid       = "FirehoseSchema"
    actions   = ["glue:GetDatabase", "glue:GetTable", "glue:GetTableVersion", "glue:GetTableVersions"]
    resources = ["arn:aws:glue:*:${local.account_id}:catalog", "arn:aws:glue:*:${local.account_id}:database/geoedge_*", "arn:aws:glue:*:${local.account_id}:table/geoedge_*/*"]
  }
  statement {
    sid       = "IotRuleToFirehose"
    actions   = ["firehose:PutRecord", "firehose:PutRecordBatch"]
    resources = ["arn:aws:firehose:*:${local.account_id}:deliverystream/geoedge-*"]
  }
  statement {
    sid       = "FirehoseLogs"
    actions   = ["logs:PutLogEvents"]
    resources = ["arn:aws:logs:*:${local.account_id}:log-group:/aws/kinesisfirehose/geoedge-*:*"]
  }
  statement {
    sid       = "LambdaLogs"
    actions   = ["logs:CreateLogStream", "logs:PutLogEvents"]
    resources = ["arn:aws:logs:*:${local.account_id}:log-group:/aws/lambda/geoedge-*:*"]
  }
  statement {
    sid       = "AlertTables"
    actions   = ["dynamodb:GetItem", "dynamodb:PutItem", "dynamodb:UpdateItem", "dynamodb:Query", "dynamodb:Scan"]
    resources = ["arn:aws:dynamodb:*:${local.account_id}:table/geoedge-*", "arn:aws:dynamodb:*:${local.account_id}:table/geoedge-*/index/*"]
  }
  statement {
    sid       = "AlertQueue"
    actions   = ["sqs:SendMessage", "sqs:ReceiveMessage", "sqs:DeleteMessage", "sqs:GetQueueAttributes", "sqs:ChangeMessageVisibility"]
    resources = ["arn:aws:sqs:*:${local.account_id}:geoedge-*"]
  }
  statement {
    sid       = "AlertNotifications"
    actions   = ["sns:Publish"]
    resources = ["arn:aws:sns:*:${local.account_id}:geoedge-*"]
  }
}

resource "aws_iam_policy" "boundary" {
  name   = local.boundary_name
  policy = data.aws_iam_policy_document.boundary.json
}

# Scoped to the services the stack uses. IAM is limited to roles named geoedge-* that carry the boundary above;
# the deploy role itself has no boundary, so it cannot change itself either.
# Tighten further with IAM Access Analyzer's policy generation after the first successful apply.
data "aws_iam_policy_document" "deploy" {
  statement {
    sid = "StackServices"
    actions = [
      "iot:*",
      "lambda:*",
      "apigateway:*",
      "sqs:*",
      "dynamodb:*",
      "ecr:*",
      "firehose:*",
      "glue:*",
      "athena:*",
      "s3:*",
      "sns:*",
      "cloudwatch:*",
      "logs:*",
      "budgets:*",
    ]
    resources = ["*"]
  }
  statement {
    sid = "ReadNamedRoles"
    actions = [
      "iam:GetRole", "iam:GetRolePolicy", "iam:ListRolePolicies", "iam:ListAttachedRolePolicies",
      "iam:ListInstanceProfilesForRole", "iam:ListRoleTags",
    ]
    resources = ["arn:aws:iam::${local.account_id}:role/geoedge-*"]
  }
  # Changes are allowed only on roles that already carry the boundary, or (CreateRole) that are created with it.
  statement {
    sid = "ChangeBoundedRolesOnly"
    actions = [
      "iam:CreateRole", "iam:DeleteRole", "iam:TagRole", "iam:UntagRole", "iam:PutRolePolicy",
      "iam:DeleteRolePolicy", "iam:UpdateAssumeRolePolicy",
    ]
    resources = ["arn:aws:iam::${local.account_id}:role/geoedge-*"]
    condition {
      test     = "StringEquals"
      variable = "iam:PermissionsBoundary"
      values   = [local.boundary_arn]
    }
  }
  # Only the services the stack's roles are for may be given a role.
  statement {
    sid       = "PassStackRoles"
    actions   = ["iam:PassRole"]
    resources = ["arn:aws:iam::${local.account_id}:role/geoedge-*"]
    condition {
      test     = "StringEquals"
      variable = "iam:PassedToService"
      values   = ["iot.amazonaws.com", "firehose.amazonaws.com", "lambda.amazonaws.com"]
    }
  }
  # The boundary cannot be removed or swapped, and the boundary policy cannot be edited, by the deploy role.
  statement {
    sid    = "ProtectBoundary"
    effect = "Deny"
    actions = [
      "iam:DeleteRolePermissionsBoundary", "iam:PutRolePermissionsBoundary", "iam:CreatePolicyVersion",
      "iam:DeletePolicy", "iam:DeletePolicyVersion", "iam:SetDefaultPolicyVersion",
    ]
    resources = ["*"]
  }
  statement {
    sid       = "ReadOnlyIdentity"
    actions   = ["sts:GetCallerIdentity"]
    resources = ["*"]
  }
}

resource "aws_iam_role_policy" "deploy" {
  name   = "deploy-stack"
  role   = aws_iam_role.deploy.id
  policy = data.aws_iam_policy_document.deploy.json
}

output "state_bucket" {
  value = aws_s3_bucket.state.bucket
}

output "deploy_role_arn" {
  description = "Put this in the GitHub repository variable AWS_ROLE_ARN."
  value       = aws_iam_role.deploy.arn
}
