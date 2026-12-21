locals {
  name       = "${var.project}-${var.environment}"
  account_id = data.aws_caller_identity.current.account_id
  partition  = data.aws_partition.current.partition
  topic_root = "geoedge/v1"

  # Every prefix the stack writes under, except iceberg/ (see the lifecycle rule in lake.tf).
  expiring_prefixes = toset(["telemetry/", "firehose-errors/", "iot-errors/", "athena-results/"])

  # Created by bootstrap/. The deploy role can only create roles that carry it.
  role_boundary_arn = "arn:${local.partition}:iam::${local.account_id}:policy/geoedge-stack-role-boundary"
}
