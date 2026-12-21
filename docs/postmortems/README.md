# Findings

Short write-ups of failures found by reviewing or running this project: symptom, how it was found, the layer it was in, the fix,
and what now prevents it. None of them is an outage of a deployed system, because nothing here has been deployed; they are
written in postmortem form so the habit of writing them is exercised on real findings, not invented ones.

| Finding | Layer | Prevented by |
|---|---|---|
| [One alert per message](alert-storm.md) | application design | `cloud/tests/test_alertstore.py`, `scripts/drills/alert_storm.py` |
| [The deploy role could mint an administrator](deploy-role-escalation.md) | IAM | `cloud/tests/test_terraform_static.py` |
| [Query 4 reports negative delays for backfills](query4-negative-delay.md) | data semantics | documented; `scripts/drills/clock_skew.py` |
