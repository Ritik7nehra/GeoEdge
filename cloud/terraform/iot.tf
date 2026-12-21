# Device side of the cloud layer: things, a least-privilege policy, and a rule that forwards telemetry to Firehose.
# The rules for the alert queue and the device-state table are in alerts.tf; they share this rule's role.
# Certificates are NOT created here (their private keys would end up in the state file):
# use cloud/scripts/provision_devices.py.

data "aws_iot_endpoint" "data" {
  endpoint_type = "iot:Data-ATS"
}

resource "aws_iot_thing" "device" {
  for_each = toset(var.device_ids)
  name     = each.value
}

# A device may connect only with a client id equal to its own thing name, and publish only to its own topic.
# "$${...}" is a literal ${...}: an IoT policy variable, filled in by IoT Core, not by Terraform.
resource "aws_iot_policy" "device" {
  name = "${local.name}-device"

  policy = jsonencode({
    Version = "2012-10-17"
    Statement = [
      {
        Effect   = "Allow"
        Action   = "iot:Connect"
        Resource = "arn:${local.partition}:iot:${var.region}:${local.account_id}:client/$${iot:Connection.Thing.ThingName}"
      },
      {
        Effect   = "Allow"
        Action   = "iot:Publish"
        Resource = "arn:${local.partition}:iot:${var.region}:${local.account_id}:topic/${local.topic_root}/$${iot:Connection.Thing.ThingName}/telemetry"
      }
    ]
  })
}

data "aws_iam_policy_document" "iot_trust" {
  statement {
    actions = ["sts:AssumeRole"]
    principals {
      type        = "Service"
      identifiers = ["iot.amazonaws.com"]
    }
    condition {
      test     = "StringEquals"
      variable = "aws:SourceAccount"
      values   = [local.account_id]
    }
  }
}

resource "aws_iam_role" "iot_rule" {
  name                 = "${local.name}-iot-rule"
  assume_role_policy   = data.aws_iam_policy_document.iot_trust.json
  permissions_boundary = local.role_boundary_arn
}

data "aws_iam_policy_document" "iot_rule" {
  statement {
    actions   = ["firehose:PutRecord", "firehose:PutRecordBatch"]
    resources = [aws_kinesis_firehose_delivery_stream.telemetry.arn]
  }
  statement {
    actions   = ["s3:PutObject"]
    resources = ["${aws_s3_bucket.lake.arn}/iot-errors/*"]
  }
  statement {
    actions   = ["sqs:SendMessage"]
    resources = [aws_sqs_queue.alerts.arn]
  }
  statement {
    actions   = ["dynamodb:PutItem"]
    resources = [aws_dynamodb_table.device_state.arn]
  }
}

resource "aws_iam_role_policy" "iot_rule" {
  name   = "forward-telemetry"
  role   = aws_iam_role.iot_rule.id
  policy = data.aws_iam_policy_document.iot_rule.json
}

# `thing` comes from the topic, which the policy ties to the authenticated device, so it cannot be spoofed by the
# payload's own device_id field.
resource "aws_iot_topic_rule" "telemetry" {
  name        = replace("${local.name}_telemetry", "-", "_")
  description = "Forward device telemetry to the data lake"
  enabled     = var.rules_enabled
  sql         = "SELECT *, topic(3) AS thing, timestamp() AS ingest_ts_ms FROM '${local.topic_root}/+/telemetry'"
  sql_version = "2016-03-23"

  firehose {
    delivery_stream_name = aws_kinesis_firehose_delivery_stream.telemetry.name
    role_arn             = aws_iam_role.iot_rule.arn
    separator            = "\n"
  }

  error_action {
    s3 {
      bucket_name = aws_s3_bucket.lake.bucket
      key         = "iot-errors/$${timestamp()}-$${newuuid()}"
      role_arn    = aws_iam_role.iot_rule.arn
    }
  }

  depends_on = [aws_iam_role_policy.iot_rule]
}
