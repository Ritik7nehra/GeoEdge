# Plan-time tests with a mocked AWS provider: no credentials, no AWS calls. They check the variables' validation and a few
# values that are easy to get wrong (kill switch, SQL text, retention). Run with `terraform test` (or `tofu test`) in this folder.

# A mocked provider invents random strings for computed values, and the real provider schema then rejects them (an ARN
# that is not an ARN), so every computed value the configuration passes on gets a realistic one here.
mock_provider "aws" {
  mock_data "aws_caller_identity" {
    defaults = { account_id = "123456789012", arn = "arn:aws:iam::123456789012:user/test", user_id = "AIDATEST" }
  }
  mock_data "aws_partition" {
    defaults = { partition = "aws" }
  }
  mock_data "aws_iot_endpoint" {
    defaults = { endpoint_address = "example-ats.iot.us-east-2.amazonaws.com" }
  }
  mock_data "aws_iam_policy_document" {
    defaults = { json = "{\"Version\":\"2012-10-17\",\"Statement\":[]}" }
  }
  mock_resource "aws_s3_bucket" {
    defaults = { arn = "arn:aws:s3:::geoedge-dev-lake-123456789012" }
  }
  mock_resource "aws_sns_topic" {
    defaults = { arn = "arn:aws:sns:us-east-2:123456789012:geoedge-dev-topic" }
  }
  mock_resource "aws_sqs_queue" {
    defaults = {
      arn = "arn:aws:sqs:us-east-2:123456789012:geoedge-dev-queue"
      id  = "https://sqs.us-east-2.amazonaws.com/123456789012/geoedge-dev-queue"
      url = "https://sqs.us-east-2.amazonaws.com/123456789012/geoedge-dev-queue"
    }
  }
  mock_resource "aws_dynamodb_table" {
    defaults = { arn = "arn:aws:dynamodb:us-east-2:123456789012:table/geoedge-dev-table" }
  }
  mock_resource "aws_iam_role" {
    defaults = { arn = "arn:aws:iam::123456789012:role/geoedge-dev-role" }
  }
  mock_resource "aws_lambda_function" {
    defaults = {
      arn        = "arn:aws:lambda:us-east-2:123456789012:function:geoedge-dev-fn"
      invoke_arn = "arn:aws:apigateway:us-east-2:lambda:path/2015-03-31/functions/arn:aws:lambda:us-east-2:123456789012:function:geoedge-dev-fn/invocations"
    }
  }
  mock_resource "aws_cloudwatch_log_group" {
    defaults = { arn = "arn:aws:logs:us-east-2:123456789012:log-group:/aws/geoedge-dev" }
  }
  mock_resource "aws_kinesis_firehose_delivery_stream" {
    defaults = { arn = "arn:aws:firehose:us-east-2:123456789012:deliverystream/geoedge-dev-telemetry" }
  }
  mock_resource "aws_athena_workgroup" {
    defaults = { id = "geoedge-dev-analytics" }
  }
  mock_resource "aws_glue_catalog_database" {
    defaults = { arn = "arn:aws:glue:us-east-2:123456789012:database/geoedge_dev_lake" }
  }
  mock_resource "aws_glue_catalog_table" {
    defaults = { arn = "arn:aws:glue:us-east-2:123456789012:table/geoedge_dev_lake/telemetry" }
  }
  mock_resource "aws_apigatewayv2_api" {
    defaults = {
      id            = "abc123"
      execution_arn = "arn:aws:execute-api:us-east-2:123456789012:abc123"
      api_endpoint  = "https://abc123.execute-api.us-east-2.amazonaws.com"
    }
  }
}

variables {
  budget_email = "ops@example.com"
  device_ids   = ["arm-0001", "arm-0002"]
}

run "defaults" {
  command = plan

  assert {
    condition     = aws_iot_topic_rule.alerts.enabled && aws_iot_topic_rule.device_state.enabled && aws_iot_topic_rule.telemetry.enabled
    error_message = "all three IoT rules should be enabled by default"
  }
  assert {
    condition     = length(aws_iot_thing.device) == 2
    error_message = "one IoT thing per device id"
  }
  assert {
    condition     = can(regex("WHERE damage_found = true$", aws_iot_topic_rule.alerts.sql))
    error_message = "only damage reports may reach the alert queue"
  }
  assert {
    condition     = can(regex("topic\\(3\\) AS device_id", aws_iot_topic_rule.alerts.sql)) && can(regex("topic\\(3\\) AS device_id", aws_iot_topic_rule.device_state.sql))
    error_message = "device_id must come from the topic, not the payload"
  }
  assert {
    condition     = aws_sqs_queue.alerts.visibility_timeout_seconds >= 6 * aws_lambda_function.alert_handler.timeout
    error_message = "queue visibility timeout must be at least 6 x the function timeout"
  }
}

run "lake_lifecycle_never_expires_the_iceberg_prefix" {
  command = plan

  assert {
    condition     = length(aws_s3_bucket_lifecycle_configuration.lake.rule) == 4
    error_message = "one expiry rule per prefix the stack writes under"
  }
  assert {
    condition     = alltrue([for r in aws_s3_bucket_lifecycle_configuration.lake.rule : length([for f in r.filter : f.prefix if f.prefix == "iceberg/" || f.prefix == ""]) == 0])
    error_message = "no expiry rule may cover iceberg/ or the whole bucket"
  }
}

run "saved_athena_queries_come_from_the_sql_file" {
  command = plan

  assert {
    condition     = length(aws_athena_named_query.lake) == 5
    error_message = "queries.sql has five queries"
  }
  assert {
    condition     = alltrue([for q in aws_athena_named_query.lake : !can(regex("<db>", q.query))])
    error_message = "the <db> placeholder must be replaced"
  }
}

run "kill_switch_turns_every_rule_off" {
  command = plan

  variables {
    rules_enabled = false
  }

  assert {
    condition     = !aws_iot_topic_rule.alerts.enabled && !aws_iot_topic_rule.device_state.enabled && !aws_iot_topic_rule.telemetry.enabled
    error_message = "rules_enabled = false must disable all rules"
  }
}

run "device_state_ttl_reaches_the_sql" {
  command = plan

  variables {
    device_state_ttl_days = 2
  }

  assert {
    condition     = can(regex("\\+ 172800 AS expires_at", aws_iot_topic_rule.device_state.sql))
    error_message = "two days is 172800 seconds"
  }
}

run "rejects_a_device_id_that_would_break_the_topic" {
  command = plan

  variables {
    device_ids = ["arm/0001"]
  }

  expect_failures = [var.device_ids]
}

run "rejects_a_negative_ack_window" {
  command = plan

  variables {
    ack_suppress_seconds = -1
  }

  expect_failures = [var.ack_suppress_seconds]
}

run "rejects_an_unknown_environment" {
  command = plan

  variables {
    environment = "staging"
  }

  expect_failures = [var.environment]
}
