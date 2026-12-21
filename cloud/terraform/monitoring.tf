# Cost and health alarms. The budget covers the whole account's spend (no tag filter: a tag filter only works after the
# tag is activated in the Billing console, and until then it would silently show zero spend).
# Notices go to one e-mail address; the SNS subscription must be confirmed from the e-mail.

resource "aws_budgets_budget" "monthly" {
  name         = "${local.name}-monthly"
  budget_type  = "COST"
  limit_amount = tostring(var.monthly_budget_usd)
  limit_unit   = "USD"
  time_unit    = "MONTHLY"

  notification {
    comparison_operator        = "GREATER_THAN"
    threshold                  = 50
    threshold_type             = "PERCENTAGE"
    notification_type          = "ACTUAL"
    subscriber_email_addresses = [var.budget_email]
  }
  notification {
    comparison_operator        = "GREATER_THAN"
    threshold                  = 80
    threshold_type             = "PERCENTAGE"
    notification_type          = "ACTUAL"
    subscriber_email_addresses = [var.budget_email]
  }
  notification {
    comparison_operator        = "GREATER_THAN"
    threshold                  = 100
    threshold_type             = "PERCENTAGE"
    notification_type          = "FORECASTED"
    subscriber_email_addresses = [var.budget_email]
  }
}

resource "aws_sns_topic" "alarms" {
  name = "${local.name}-alarms"
}

resource "aws_sns_topic_subscription" "email" {
  topic_arn = aws_sns_topic.alarms.arn
  protocol  = "email"
  endpoint  = var.budget_email
}

# Any failed rule action means telemetry is being lost on the way to the lake.
resource "aws_cloudwatch_metric_alarm" "iot_rule_failure" {
  alarm_name          = "${local.name}-iot-rule-failure"
  namespace           = "AWS/IoT"
  metric_name         = "Failure"
  dimensions          = { RuleName = aws_iot_topic_rule.telemetry.name, ActionType = "Firehose" }
  statistic           = "Sum"
  period              = 300
  evaluation_periods  = 1
  threshold           = 0
  comparison_operator = "GreaterThanThreshold"
  treat_missing_data  = "notBreaching"
  alarm_actions       = [aws_sns_topic.alarms.arn]
}

# Firehose delivery to S3 should succeed every time it is attempted.
resource "aws_cloudwatch_metric_alarm" "firehose_delivery" {
  alarm_name          = "${local.name}-firehose-delivery"
  namespace           = "AWS/Firehose"
  metric_name         = "DeliveryToS3.Success"
  dimensions          = { DeliveryStreamName = aws_kinesis_firehose_delivery_stream.telemetry.name }
  statistic           = "Average"
  period              = 900
  evaluation_periods  = 1
  threshold           = 1
  comparison_operator = "LessThanThreshold"
  treat_missing_data  = "notBreaching"
  alarm_actions       = [aws_sns_topic.alarms.arn]
}
