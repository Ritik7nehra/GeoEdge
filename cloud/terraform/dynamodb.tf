# Hot path storage. Two on-demand tables (no idle cost, no VPC): the latest state of every device, and alerts.
# Access patterns and the alert lifecycle: docs/ALERTS.md. Fleet history belongs in the lake (Athena), not here.

# Written by the `device_state` IoT rule (last message wins). Items expire by TTL so retired demo devices disappear.
resource "aws_dynamodb_table" "device_state" {
  name         = "${local.name}-device-state"
  billing_mode = "PAY_PER_REQUEST"
  hash_key     = "device_id"

  attribute {
    name = "device_id"
    type = "S"
  }

  ttl {
    attribute_name = "expires_at"
    enabled        = true
  }
}

# One item per alert (sort key "A#<opened_ts>") and one "OPEN" pointer item per device that holds the dedup state.
# Only alert items carry `status`, so the index below lists alerts and never pointers.
resource "aws_dynamodb_table" "alerts" {
  name         = "${local.name}-alerts"
  billing_mode = "PAY_PER_REQUEST"
  hash_key     = "device_id"
  range_key    = "sk"

  attribute {
    name = "device_id"
    type = "S"
  }
  attribute {
    name = "sk"
    type = "S"
  }
  attribute {
    name = "status"
    type = "S"
  }
  attribute {
    name = "opened_ts"
    type = "N"
  }

  # "All open alerts, newest first". One partition per status is fine for a demo fleet; a large fleet would shard it.
  global_secondary_index {
    name            = "status-opened"
    hash_key        = "status"
    range_key       = "opened_ts"
    projection_type = "ALL"
  }

  ttl {
    attribute_name = "expires_at"
    enabled        = true
  }
}
