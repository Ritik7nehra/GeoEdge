variable "project" {
  description = "Name prefix for every resource."
  type        = string
  default     = "geoedge"
}

variable "environment" {
  description = "dev or prod. Resources are named <project>-<environment>-..."
  type        = string
  default     = "dev"

  validation {
    condition     = contains(["dev", "prod"], var.environment)
    error_message = "environment must be dev or prod."
  }
}

variable "region" {
  description = "AWS region for everything."
  type        = string
  default     = "us-east-2"
}

variable "device_ids" {
  description = "Names of the IoT things (virtual or real devices). Letters, digits, - and _ only: the name is also the MQTT client id and part of the topic."
  type        = list(string)
  default     = []

  validation {
    condition     = alltrue([for d in var.device_ids : can(regex("^[A-Za-z0-9_-]{1,64}$", d))])
    error_message = "Each device id must be 1-64 characters of letters, digits, - or _."
  }
}

variable "budget_email" {
  description = "Address that receives budget and alarm notices. Required: a stack without a budget alarm should not be created."
  type        = string
}

variable "monthly_budget_usd" {
  description = "Monthly cost budget for the whole AWS account (alerts at 50 % and 80 % actual, 100 % forecast)."
  type        = number
  default     = 20
}

variable "raw_retention_days" {
  description = "Days before lake objects expire."
  type        = number
  default     = 90
}

variable "lake_start_date" {
  description = "First date of the Athena partition projection range (yyyy-MM-dd)."
  type        = string
  default     = "2026-01-01"
}

variable "force_destroy" {
  description = "Let terraform destroy delete a non-empty lake bucket. Keep true for dev, false for prod."
  type        = bool
  default     = true
}
