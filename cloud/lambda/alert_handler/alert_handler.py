"""SQS -> alert lifecycle. Triggered with batches of IoT telemetry messages that report damage (see the `alerts` topic
rule in cloud/terraform/iot.tf). Failed messages are returned as batch item failures, so SQS retries only those and moves
them to the dead-letter queue after three receives.

Environment: ALERTS_TABLE, TOPIC_ARN, ACK_SUPPRESS_SECONDS, ALERT_TTL_DAYS."""
import json
import os
import sys
import time

import alertstore


def log(level, msg, **fields):
    print(json.dumps({"level": level, "msg": msg, **fields}), file=sys.stderr if level == "error" else sys.stdout, flush=True)


def emf(function, **metrics):
    """One CloudWatch Embedded Metric Format line: CloudWatch turns it into metrics without any API call."""
    units = {"AlertLatencyMs": "Milliseconds"}
    print(json.dumps({"_aws": {"Timestamp": int(time.time() * 1000), "CloudWatchMetrics": [{
        "Namespace": "GeoEdge", "Dimensions": [["Function"]],
        "Metrics": [{"Name": k, "Unit": units.get(k, "Count")} for k in metrics]}]}, "Function": function, **metrics}), flush=True)


def process_event(event, store, publish):
    failures, counts, latencies = [], {"opened": 0, "updated": 0, "duplicate": 0, "ignored": 0}, []
    for record in event.get("Records", []):
        try:
            msg = json.loads(record["body"])
            outcome = store.process(msg, publish)
            counts[outcome] += 1
            if outcome == "opened":
                latencies.append(store.clock() - msg["ts"])
        except Exception as exc:  # noqa: BLE001 - any failure: report this message only
            log("error", "message failed", message_id=record.get("messageId"), error=f"{type(exc).__name__}: {exc}")
            failures.append({"itemIdentifier": record["messageId"]})
    metrics = dict(AlertsOpened=counts["opened"], AlertUpdates=counts["updated"], DuplicatesIgnored=counts["duplicate"],
                   MessagesFailed=len(failures))
    if latencies:
        metrics["AlertLatencyMs"] = max(latencies)
    emf("alert_handler", **metrics)
    return {"batchItemFailures": failures}


_state = {}


def lambda_handler(event, context):
    if not _state:  # created once per container; boto3 is part of the Lambda Python runtime
        import boto3
        topic = os.environ["TOPIC_ARN"]
        sns = boto3.client("sns")
        _state["publish"] = lambda subject, text: sns.publish(TopicArn=topic, Subject=subject[:100], Message=text)
        _state["store"] = alertstore.AlertStore(
            boto3.client("dynamodb"), os.environ["ALERTS_TABLE"],
            alert_ttl_s=int(os.environ.get("ALERT_TTL_DAYS", "30")) * 86400, suppress_s=int(os.environ.get("ACK_SUPPRESS_SECONDS", "3600")))
    return process_event(event, _state["store"], _state["publish"])
