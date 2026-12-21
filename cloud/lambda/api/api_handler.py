"""HTTP API (API Gateway, IAM authorisation) in front of the device and alert tables. Routes:

  GET  /devices?limit=N                latest state of each device
  GET  /alerts?status=open|acked&limit=N   newest first
  POST /alerts/{alert_id}/ack          acknowledge an open alert (suppresses re-opening for ACK_SUPPRESS_SECONDS)

Environment: ALERTS_TABLE, STATE_TABLE, ACK_SUPPRESS_SECONDS, ALERT_TTL_DAYS. Contract: docs/API.md."""
import json
import os

import alertstore


def respond(status, payload):
    return {"statusCode": status, "headers": {"content-type": "application/json"}, "body": json.dumps(payload)}


def _limit(params, default, maximum):
    raw = (params or {}).get("limit")
    if raw is None:
        return default
    if not raw.isdigit() or not 1 <= int(raw) <= maximum:
        raise ValueError(f"limit must be 1..{maximum}")
    return int(raw)


def handle(event, store, dynamo, state_table):
    route, params = event.get("routeKey"), event.get("queryStringParameters")
    try:
        if route == "GET /devices":
            items, truncated = alertstore.list_devices(dynamo, state_table, _limit(params, 200, 200))
            return respond(200, {"devices": items, "truncated": truncated})
        if route == "GET /alerts":
            status = (params or {}).get("status", alertstore.OPEN)
            if status not in (alertstore.OPEN, alertstore.ACKED):
                raise ValueError("status must be open or acked")
            return respond(200, {"alerts": store.list_alerts(status, _limit(params, 50, 200))})
        if route == "POST /alerts/{alert_id}/ack":
            who = (((event.get("requestContext") or {}).get("authorizer") or {}).get("iam") or {}).get("userArn", "")
            outcome, alert = store.ack((event.get("pathParameters") or {}).get("alert_id"), by=who)
            if outcome == "not_found":
                return respond(404, {"error": "no such alert"})
            if outcome == "conflict":
                return respond(409, {"error": "alert is not open", "alert": alert})
            return respond(200, {"alert": alert})
    except ValueError as exc:
        return respond(400, {"error": str(exc)})
    return respond(404, {"error": f"no route {route}"})


_state = {}


def lambda_handler(event, context):
    if not _state:
        import boto3
        _state["dynamo"] = boto3.client("dynamodb")
        _state["store"] = alertstore.AlertStore(
            _state["dynamo"], os.environ["ALERTS_TABLE"], suppress_s=int(os.environ.get("ACK_SUPPRESS_SECONDS", "3600")),
            alert_ttl_s=int(os.environ.get("ALERT_TTL_DAYS", "30")) * 86400)
    return handle(event, _state["store"], _state["dynamo"], os.environ["STATE_TABLE"])
