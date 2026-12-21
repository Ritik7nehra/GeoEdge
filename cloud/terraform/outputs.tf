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
    1. python3 cloud/scripts/provision_devices.py create --policy ${aws_iot_policy.device.name} --from-terraform cloud/terraform --out certs --fetch-root-ca --region ${var.region}
    2. python3 cloud/fleet/fleet.py --devices ${length(var.device_ids)} --sink mqtt --endpoint ${data.aws_iot_endpoint.data.endpoint_address} --certs certs --realtime
    3. Wait about 5 minutes, then query Athena workgroup ${aws_athena_workgroup.analytics.name}, database ${aws_glue_catalog_database.lake.name} (cloud/athena/queries.sql)
    4. When finished: provision_devices.py destroy ..., then terraform destroy
  EOT
}
