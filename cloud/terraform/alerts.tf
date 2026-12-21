# Hot path: telemetry that reports damage goes IoT rule -> SQS (with a dead-letter queue) -> Lambda -> DynamoDB -> SNS e-mail.
# The Lambda keeps ONE open alert per device however many messages arrive (docs/ALERTS.md). A second IoT rule keeps the
# latest state of every device in DynamoDB. Both rules are switched off together by var.rules_enabled.
#
# The Lambda zips are built outside Terraform:  make lambda-zip  (build/lambda/*.zip, deterministic).

locals {
  lambda_dir = "${path.module}/../../build/lambda"
}

# ---- queue ----

resource "aws_sqs_queue" "alerts_dlq" {
  name                      = "${local.name}-alerts-dlq"
  message_retention_seconds = 1209600 # 14 days, so a poison message can be looked at
  sqs_managed_sse_enabled   = true
}

resource "aws_sqs_queue" "alerts" {
  name                       = "${local.name}-alerts"
  visibility_timeout_seconds = 60 # at least 6 x the function timeout
  message_retention_seconds  = 86400
  sqs_managed_sse_enabled    = true

  redrive_policy = jsonencode({
    deadLetterTargetArn = aws_sqs_queue.alerts_dlq.arn
    maxReceiveCount     = 3
  })
}

resource "aws_sqs_queue_redrive_allow_policy" "alerts_dlq" {
  queue_url = aws_sqs_queue.alerts_dlq.id

  redrive_allow_policy = jsonencode({
    redrivePermission = "byQueue"
    sourceQueueArns   = [aws_sqs_queue.alerts.arn]
  })
}

# ---- IoT rules ----

# Only messages that report damage. device_id comes from the topic (tied to the authenticated device by the device
# policy), never from the payload, and the fields are listed so that nothing else a device sends is forwarded.
resource "aws_iot_topic_rule" "alerts" {
  name        = replace("${local.name}_alerts", "-", "_")
  description = "Damage reports to the alert queue"
  enabled     = var.rules_enabled
  sql         = "SELECT topic(3) AS device_id, ts, seq, schema_version, platform, damage_found, damage_pos_m, damage_loss, damage_z, timestamp() AS ingest_ts_ms FROM '${local.topic_root}/+/telemetry' WHERE damage_found = true"
  sql_version = "2016-03-23"

  sqs {
    queue_url  = aws_sqs_queue.alerts.url
    role_arn   = aws_iam_role.iot_rule.arn
    use_base64 = false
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

# Every message, to the latest-state table (an IoT DynamoDBv2 action writes one attribute per JSON field).
resource "aws_iot_topic_rule" "device_state" {
  name        = replace("${local.name}_device_state", "-", "_")
  description = "Latest state of every device"
  enabled     = var.rules_enabled
  sql         = "SELECT topic(3) AS device_id, ts, seq, schema_version, platform, fw, tip_mm, force_n, moment_nm, damage_found, damage_pos_m, damage_loss, damage_z, status, timestamp() AS ingest_ts_ms, floor(timestamp() / 1000) + ${var.device_state_ttl_days * 86400} AS expires_at FROM '${local.topic_root}/+/telemetry'"
  sql_version = "2016-03-23"

  dynamodbv2 {
    role_arn = aws_iam_role.iot_rule.arn
    put_item {
      table_name = aws_dynamodb_table.device_state.name
    }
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

# ---- notifications ----

resource "aws_sns_topic" "damage_alerts" {
  name = "${local.name}-damage-alerts"
}

resource "aws_sns_topic_subscription" "damage_alerts_email" {
  topic_arn = aws_sns_topic.damage_alerts.arn
  protocol  = "email"
  endpoint  = var.budget_email
}

# ---- Lambda: alert handler ----

data "aws_iam_policy_document" "lambda_trust" {
  statement {
    actions = ["sts:AssumeRole"]
    principals {
      type        = "Service"
      identifiers = ["lambda.amazonaws.com"]
    }
    condition {
      test     = "StringEquals"
      variable = "aws:SourceAccount"
      values   = [local.account_id]
    }
  }
}

resource "aws_cloudwatch_log_group" "alert_handler" {
  name              = "/aws/lambda/${local.name}-alert-handler"
  retention_in_days = 14
}

resource "aws_iam_role" "alert_handler" {
  name                 = "${local.name}-alert-handler"
  assume_role_policy   = data.aws_iam_policy_document.lambda_trust.json
  permissions_boundary = local.role_boundary_arn
}

data "aws_iam_policy_document" "alert_handler" {
  statement {
    actions   = ["logs:CreateLogStream", "logs:PutLogEvents"]
    resources = ["${aws_cloudwatch_log_group.alert_handler.arn}:*"]
  }
  statement {
    actions   = ["sqs:ReceiveMessage", "sqs:DeleteMessage", "sqs:GetQueueAttributes", "sqs:ChangeMessageVisibility"]
    resources = [aws_sqs_queue.alerts.arn]
  }
  statement {
    actions   = ["dynamodb:GetItem", "dynamodb:PutItem", "dynamodb:UpdateItem"]
    resources = [aws_dynamodb_table.alerts.arn]
  }
  statement {
    actions   = ["sns:Publish"]
    resources = [aws_sns_topic.damage_alerts.arn]
  }
}

resource "aws_iam_role_policy" "alert_handler" {
  name   = "alert-handler"
  role   = aws_iam_role.alert_handler.id
  policy = data.aws_iam_policy_document.alert_handler.json
}

resource "aws_lambda_function" "alert_handler" {
  function_name    = "${local.name}-alert-handler"
  role             = aws_iam_role.alert_handler.arn
  runtime          = "python3.12"
  architectures    = ["arm64"]
  handler          = "alert_handler.lambda_handler"
  filename         = "${local.lambda_dir}/alert_handler.zip"
  source_code_hash = try(filebase64sha256("${local.lambda_dir}/alert_handler.zip"), null)
  timeout          = 10
  memory_size      = 128

  environment {
    variables = {
      ALERTS_TABLE         = aws_dynamodb_table.alerts.name
      TOPIC_ARN            = aws_sns_topic.damage_alerts.arn
      ACK_SUPPRESS_SECONDS = tostring(var.ack_suppress_seconds)
      ALERT_TTL_DAYS       = tostring(var.alert_retention_days)
    }
  }

  depends_on = [aws_cloudwatch_log_group.alert_handler, aws_iam_role_policy.alert_handler]
}

# Reports failed messages one by one (the handler returns batchItemFailures); at most two copies run at once, which
# also bounds the DynamoDB and SNS traffic a flood of messages can cause.
resource "aws_lambda_event_source_mapping" "alerts" {
  event_source_arn        = aws_sqs_queue.alerts.arn
  function_name           = aws_lambda_function.alert_handler.arn
  batch_size              = 10
  function_response_types = ["ReportBatchItemFailures"]

  scaling_config {
    maximum_concurrency = 2
  }
}
