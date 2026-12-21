# Alarms for the hot path and one CloudWatch dashboard. Every alarm goes to the same SNS topic as the infrastructure alarms
# in monitoring.tf. They were never fired on AWS: docs/TROUBLESHOOTING.md lists the drills that would do it.

# A message in the dead-letter queue is a message the alert handler could not process three times: it needs a person.
resource "aws_cloudwatch_metric_alarm" "alerts_dlq" {
  alarm_name          = "${local.name}-alerts-dlq-not-empty"
  namespace           = "AWS/SQS"
  metric_name         = "ApproximateNumberOfMessagesVisible"
  dimensions          = { QueueName = aws_sqs_queue.alerts_dlq.name }
  statistic           = "Maximum"
  period              = 60
  evaluation_periods  = 1
  threshold           = 0
  comparison_operator = "GreaterThanThreshold"
  treat_missing_data  = "notBreaching"
  alarm_actions       = [aws_sns_topic.alarms.arn]
}

resource "aws_cloudwatch_metric_alarm" "alert_handler_errors" {
  alarm_name          = "${local.name}-alert-handler-errors"
  namespace           = "AWS/Lambda"
  metric_name         = "Errors"
  dimensions          = { FunctionName = aws_lambda_function.alert_handler.function_name }
  statistic           = "Sum"
  period              = 300
  evaluation_periods  = 1
  threshold           = 0
  comparison_operator = "GreaterThanThreshold"
  treat_missing_data  = "notBreaching"
  alarm_actions       = [aws_sns_topic.alarms.arn]
}

resource "aws_cloudwatch_metric_alarm" "iot_alert_rule_failure" {
  alarm_name          = "${local.name}-iot-alert-rule-failure"
  namespace           = "AWS/IoT"
  metric_name         = "Failure"
  dimensions          = { RuleName = aws_iot_topic_rule.alerts.name, ActionType = "Sqs" }
  statistic           = "Sum"
  period              = 300
  evaluation_periods  = 1
  threshold           = 0
  comparison_operator = "GreaterThanThreshold"
  treat_missing_data  = "notBreaching"
  alarm_actions       = [aws_sns_topic.alarms.arn]
}

resource "aws_cloudwatch_metric_alarm" "iot_state_rule_failure" {
  alarm_name          = "${local.name}-iot-state-rule-failure"
  namespace           = "AWS/IoT"
  metric_name         = "Failure"
  dimensions          = { RuleName = aws_iot_topic_rule.device_state.name, ActionType = "DynamoDBv2" }
  statistic           = "Sum"
  period              = 300
  evaluation_periods  = 1
  threshold           = 0
  comparison_operator = "GreaterThanThreshold"
  treat_missing_data  = "notBreaching"
  alarm_actions       = [aws_sns_topic.alarms.arn]
}

resource "aws_cloudwatch_metric_alarm" "api_5xx" {
  alarm_name          = "${local.name}-api-5xx"
  namespace           = "AWS/ApiGateway"
  metric_name         = "5xx"
  dimensions          = { ApiId = aws_apigatewayv2_api.api.id, Stage = aws_apigatewayv2_stage.default.name }
  statistic           = "Sum"
  period              = 300
  evaluation_periods  = 1
  threshold           = 0
  comparison_operator = "GreaterThanThreshold"
  treat_missing_data  = "notBreaching"
  alarm_actions       = [aws_sns_topic.alarms.arn]
}

resource "aws_cloudwatch_dashboard" "main" {
  dashboard_name = "${local.name}-fleet"

  dashboard_body = jsonencode({
    widgets = [
      {
        type = "metric", x = 0, y = 0, width = 12, height = 6
        properties = {
          title  = "Alert handler: opened, duplicates, failed (embedded metrics)"
          region = var.region
          stat   = "Sum"
          period = 60
          metrics = [
            ["GeoEdge", "AlertsOpened", "Function", "alert_handler"],
            ["GeoEdge", "DuplicatesIgnored", "Function", "alert_handler"],
            ["GeoEdge", "MessagesFailed", "Function", "alert_handler"],
          ]
        }
      },
      {
        type = "metric", x = 12, y = 0, width = 12, height = 6
        properties = {
          title  = "Alert latency: device ts to alert row (ms; meaningful only when the fleet runs in real time)"
          region = var.region
          period = 60
          metrics = [
            ["GeoEdge", "AlertLatencyMs", "Function", "alert_handler", { stat = "p50", label = "median" }],
            ["GeoEdge", "AlertLatencyMs", "Function", "alert_handler", { stat = "p99", label = "p99" }],
          ]
        }
      },
      {
        type = "metric", x = 0, y = 6, width = 12, height = 6
        properties = {
          title  = "Queue depth (dead-letter queue must stay at 0)"
          region = var.region
          stat   = "Maximum"
          period = 60
          metrics = [
            ["AWS/SQS", "ApproximateNumberOfMessagesVisible", "QueueName", aws_sqs_queue.alerts.name],
            ["AWS/SQS", "ApproximateNumberOfMessagesVisible", "QueueName", aws_sqs_queue.alerts_dlq.name],
          ]
        }
      },
      {
        type = "metric", x = 12, y = 6, width = 12, height = 6
        properties = {
          title  = "IoT rules: success and failure"
          region = var.region
          stat   = "Sum"
          period = 60
          metrics = [
            ["AWS/IoT", "Success", "RuleName", aws_iot_topic_rule.telemetry.name, "ActionType", "Firehose"],
            ["AWS/IoT", "Failure", "RuleName", aws_iot_topic_rule.telemetry.name, "ActionType", "Firehose"],
            ["AWS/IoT", "Success", "RuleName", aws_iot_topic_rule.alerts.name, "ActionType", "Sqs"],
            ["AWS/IoT", "Failure", "RuleName", aws_iot_topic_rule.alerts.name, "ActionType", "Sqs"],
            ["AWS/IoT", "Success", "RuleName", aws_iot_topic_rule.device_state.name, "ActionType", "DynamoDBv2"],
            ["AWS/IoT", "Failure", "RuleName", aws_iot_topic_rule.device_state.name, "ActionType", "DynamoDBv2"],
          ]
        }
      },
      {
        type = "metric", x = 0, y = 12, width = 12, height = 6
        properties = {
          title  = "API: requests and server errors"
          region = var.region
          stat   = "Sum"
          period = 60
          metrics = [
            ["AWS/ApiGateway", "Count", "ApiId", aws_apigatewayv2_api.api.id, "Stage", aws_apigatewayv2_stage.default.name],
            ["AWS/ApiGateway", "5xx", "ApiId", aws_apigatewayv2_api.api.id, "Stage", aws_apigatewayv2_stage.default.name],
          ]
        }
      },
      {
        type = "metric", x = 12, y = 12, width = 12, height = 6
        properties = {
          title  = "Lambda: errors and duration"
          region = var.region
          period = 60
          metrics = [
            ["AWS/Lambda", "Errors", "FunctionName", aws_lambda_function.alert_handler.function_name, { stat = "Sum" }],
            ["AWS/Lambda", "Duration", "FunctionName", aws_lambda_function.alert_handler.function_name, { stat = "p99", yAxis = "right" }],
          ]
        }
      },
    ]
  })
}
