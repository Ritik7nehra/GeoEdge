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
  description = "Address that receives budget, alarm and damage-alert notices. Required: a stack without a budget alarm should not be created."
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

variable "rules_enabled" {
  description = "Kill switch: false disables every IoT topic rule (telemetry stops reaching the lake, queue and tables) without destroying anything."
  type        = bool
  default     = true
}

variable "ack_suppress_seconds" {
  description = "After an alert is acknowledged, a device that is still damaged does not open a new alert for this long."
  type        = number
  default     = 3600

  validation {
    condition     = var.ack_suppress_seconds >= 0 && var.ack_suppress_seconds <= 604800
    error_message = "ack_suppress_seconds must be between 0 and 604800 (7 days)."
  }
}

variable "device_state_ttl_days" {
  description = "Days after its last message before a device's latest-state item expires."
  type        = number
  default     = 7

  validation {
    condition     = var.device_state_ttl_days >= 1 && var.device_state_ttl_days <= 365
    error_message = "device_state_ttl_days must be between 1 and 365."
  }
}

variable "alert_retention_days" {
  description = "Days an alert item is kept (DynamoDB TTL)."
  type        = number
  default     = 30

  validation {
    condition     = var.alert_retention_days >= 1 && var.alert_retention_days <= 365
    error_message = "alert_retention_days must be between 1 and 365."
  }
}
