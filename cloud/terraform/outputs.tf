output "iot_endpoint" {
  description = "MQTT endpoint for devices (port 8883, mutual TLS)."
  value       = data.aws_iot_endpoint.data.endpoint_address
}

output "thing_names" {
  description = "Names of the IoT things; give them to cloud/scripts/provision_devices.py."
  value       = sort(keys(aws_iot_thing.device))
}

output "device_policy" {
  value = aws_iot_policy.device.name
}

output "lake_bucket" {
  value = aws_s3_bucket.lake.bucket
}

output "glue_database" {
  value = aws_glue_catalog_database.lake.name
}

output "athena_workgroup" {
  value = aws_athena_workgroup.analytics.name
}

output "next_steps" {
  value = <<-EOT
    0. make lambda-zip      (builds the two Lambda packages Terraform deploys; run it BEFORE plan/apply)
    1. python3 cloud/scripts/provision_devices.py create --policy ${aws_iot_policy.device.name} --from-terraform cloud/terraform --out certs --fetch-root-ca --region ${var.region}
    2. python3 cloud/fleet/fleet.py --devices ${length(var.device_ids)} --sink mqtt --endpoint ${data.aws_iot_endpoint.data.endpoint_address} --certs certs --realtime
    3. Wait about 5 minutes, then query Athena workgroup ${aws_athena_workgroup.analytics.name}, database ${aws_glue_catalog_database.lake.name} (cloud/athena/queries.sql)
    4. Alerts: awscurl --service execute-api --region ${var.region} ${aws_apigatewayv2_api.api.api_endpoint}/alerts?status=open  (docs/API.md)
    5. When finished: provision_devices.py destroy ..., then terraform destroy
  EOT
}

output "api_url" {
  description = "HTTP API base URL (IAM authorisation: call it with SigV4, for example awscurl; see docs/API.md)."
  value       = aws_apigatewayv2_api.api.api_endpoint
}

output "alerts_queue_url" {
  value = aws_sqs_queue.alerts.url
}

output "alerts_dlq_url" {
  value = aws_sqs_queue.alerts_dlq.url
}

output "alerts_table" {
  value = aws_dynamodb_table.alerts.name
}

output "device_state_table" {
  value = aws_dynamodb_table.device_state.name
}

output "ecr_repository_url" {
  value = aws_ecr_repository.fleet.repository_url
}

output "dashboard" {
  value = aws_cloudwatch_dashboard.main.dashboard_name
}
