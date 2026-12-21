#!/usr/bin/env python3
"""Drill: a damaged device alerts in every message. What does a one-message-one-alert path do, and what does the alert store do?
Runs the real `geoedge emit` and the real alert code against a fake DynamoDB and SNS (no AWS)."""
import json
import subprocess

import _common
from alertstore import AlertStore
from fakes import Clock, FakeSns, make_tables

out = subprocess.run([str(_common.BINARY), "emit", "--device", "arm-0003", "--loss", "0.35", "--pos", "0.5", "--seed", "3", "--messages", "20"],
                     capture_output=True, text=True, check=True).stdout
msgs = [json.loads(line) for line in out.splitlines()]
naive = [m for m in msgs if m["damage_found"]]
print(f"messages from the device: {len(msgs)}; messages with damage_found = true: {len(naive)}")
print(f"naive path (one notification per damaging message): {len(naive)} e-mails")

db, sns, clock = make_tables(), FakeSns(), Clock()
store = AlertStore(db, "alerts", clock=clock)
outcomes = [store.process(m, sns.publish) for m in naive]
print(f"alert store: outcomes {outcomes.count('opened')} opened, {outcomes.count('updated')} updated; {len(sns.sent)} e-mail")
print(f"  e-mail text: {sns.sent[0][1]!r}")
alert = store.list_alerts("open", 5)[0]
print(f"  alert row: status={alert['status']} hits={alert['hits']} opened_seq={alert['opened_seq']} last_seq={alert['last_seq']}")
assert len(sns.sent) == 1 and alert["hits"] == len(naive)
