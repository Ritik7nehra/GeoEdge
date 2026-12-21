#!/usr/bin/env python3
"""Drill: a malformed message and a message from a newer schema, among good ones. Replays what SQS does with the Lambda's
batchItemFailures and maxReceiveCount = 3 (cloud/terraform/alerts.tf). The replay is a model of SQS, not SQS."""
import json

import _common
import alert_handler
from alertstore import AlertStore
from fakes import Clock, FakeSns, make_tables

good = {"device_id": "arm-0003", "ts": 1_800_000_000_000, "seq": 0, "schema_version": 1, "platform": "arm", "damage_found": True,
        "damage_pos_m": 0.15, "damage_loss": 0.33, "damage_z": 1.0}
queue = [{"messageId": "good-1", "body": json.dumps(good)},
         {"messageId": "poison-json", "body": "{not json"},
         {"messageId": "poison-schema", "body": json.dumps({**good, "seq": 1, "schema_version": 2})},
         {"messageId": "good-2", "body": json.dumps({**good, "seq": 2})}]
store = AlertStore(make_tables(), "alerts", clock=Clock())
sns, receives, dlq = FakeSns(), {}, []
rnd = 0
import contextlib
import io
while queue:
    rnd += 1
    batch, queue = queue, []
    with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
        out = alert_handler.process_event({"Records": batch}, store, sns.publish)
    failed = {f["itemIdentifier"] for f in out["batchItemFailures"]}
    for rec in batch:
        receives[rec["messageId"]] = receives.get(rec["messageId"], 0) + 1
    for rec in batch:
        if rec["messageId"] in failed:
            (dlq if receives[rec["messageId"]] >= 3 else queue).append(rec)
    print(f"receive round {rnd}: {len(batch)} messages in, {len(failed)} failed -> {sorted(failed) or '-'}")
print(f"dead-letter queue: {[m['messageId'] for m in dlq]}  (receives: { {m['messageId']: receives[m['messageId']] for m in dlq} })")
print(f"good messages were processed once each; e-mails sent: {len(sns.sent)}")
assert sorted(m["messageId"] for m in dlq) == ["poison-json", "poison-schema"]
