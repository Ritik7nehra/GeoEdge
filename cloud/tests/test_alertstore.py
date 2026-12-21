import json
import unittest

import helpers  # noqa: F401 - puts cloud/lambda on sys.path
import alert_handler
import alertstore
from alertstore import AlertStore
from fakes import Clock, FakeClientError, FakeSns, make_tables


def telemetry(device="arm-0003", seq=0, found=True, ts=None, **extra):
    msg = {"device_id": device, "ts": ts if ts is not None else 1_799_999_999_000 + 1000 * seq, "seq": seq, "schema_version": 1,
           "platform": "arm", "damage_found": found, "damage_pos_m": 0.1505 if found else 0.0,
           "damage_loss": 0.3274 if found else 0.0, "damage_z": 1091.6, "ingest_ts_ms": 1_799_999_999_500}
    msg.update(extra)
    return msg


class Rig:
    def __init__(self, suppress_s=3600):
        self.db, self.sns, self.clock = make_tables(), FakeSns(), Clock()
        self.store = AlertStore(self.db, "alerts", clock=self.clock, suppress_s=suppress_s)

    def send(self, msg):
        return self.store.process(msg, self.sns.publish)

    def alerts(self):
        return [alertstore.unmarshal_item(i) for i in self.db._items("alerts").values() if i["sk"]["S"].startswith("A#")]


class AlertLifecycle(unittest.TestCase):
    def test_twenty_damage_messages_make_one_alert_and_one_notification(self):
        """The behaviour found in `geoedge emit --loss 0.35`: 20 alerts in 20 messages."""
        r = Rig()
        outcomes = [r.send(telemetry(seq=i)) for i in range(20)]
        self.assertEqual(outcomes, ["opened"] + ["updated"] * 19)
        self.assertEqual(len(r.sns.sent), 1)
        self.assertEqual(r.sns.sent[0][1], "device arm-0003: damage at 0.15 m, estimated 33 % stiffness loss")
        (alert,) = r.alerts()
        self.assertEqual((alert["status"], alert["hits"], alert["opened_seq"], alert["last_seq"], alert["notified"]),
                         ("open", 20, 0, 19, True))
        self.assertEqual(alert["alert_id"], f"arm-0003.{r.clock.now}")

    def test_redelivery_and_out_of_order_messages_change_nothing(self):
        r = Rig()
        for i in range(5):
            r.send(telemetry(seq=i))
        before = r.alerts()[0]
        self.assertEqual(r.send(telemetry(seq=4)), "duplicate")   # SQS delivers at least once
        self.assertEqual(r.send(telemetry(seq=2)), "duplicate")   # and not in order
        self.assertEqual(r.send(telemetry(seq=0)), "duplicate")   # the message that opened it, again
        self.assertEqual(r.alerts()[0], before)
        self.assertEqual(len(r.sns.sent), 1)

    def test_devices_have_separate_alerts(self):
        r = Rig()
        r.send(telemetry("arm-0001"))
        r.clock.advance(5)
        r.send(telemetry("wing-0002", platform="wing"))
        self.assertEqual(len(r.alerts()), 2)
        self.assertEqual(len(r.sns.sent), 2)

    def test_healthy_message_is_ignored(self):
        r = Rig()
        self.assertEqual(r.send(telemetry(found=False)), "ignored")
        self.assertEqual(r.alerts(), [])

    def test_failed_notification_is_retried_exactly_once(self):
        r = Rig()
        r.sns.fail_next = 1
        with self.assertRaises(RuntimeError):
            r.send(telemetry(seq=7))
        self.assertEqual(r.sns.sent, [])
        self.assertFalse(r.alerts()[0]["notified"])
        self.assertEqual(r.send(telemetry(seq=7)), "opened")      # SQS redelivers the same message
        self.assertEqual(len(r.sns.sent), 1)
        self.assertEqual(r.send(telemetry(seq=7)), "duplicate")   # and a third delivery does nothing
        self.assertEqual(len(r.sns.sent), 1)
        self.assertTrue(r.alerts()[0]["notified"])

    def test_ack_closes_the_alert_and_suppresses_reopening_for_the_window(self):
        r = Rig(suppress_s=600)
        for i in range(3):
            r.send(telemetry(seq=i))
        alert_id = r.alerts()[0]["alert_id"]
        r.clock.advance(1000)
        outcome, alert = r.store.ack(alert_id, by="arn:aws:iam::123456789012:user/ritik")
        self.assertEqual((outcome, alert["status"], alert["acked_by"]), ("acked", "acked", "arn:aws:iam::123456789012:user/ritik"))
        self.assertEqual(r.store.ack(alert_id)[0], "conflict")     # second ack
        r.clock.advance(60_000)
        self.assertEqual(r.send(telemetry(seq=3)), "updated")      # still damaged, inside the window: no new alert
        self.assertEqual(len(r.alerts()), 1)
        r.clock.advance(600_000)
        self.assertEqual(r.send(telemetry(seq=4)), "opened")       # window over, still damaged: a new alert, a new e-mail
        self.assertEqual(len(r.alerts()), 2)
        self.assertEqual(len(r.sns.sent), 2)
        self.assertEqual(sorted(a["status"] for a in r.alerts()), ["acked", "open"])

    def test_ack_unknown_and_malformed_ids(self):
        r = Rig()
        self.assertEqual(r.store.ack("arm-0001.1800000000000")[0], "not_found")
        for bad in ("", "nonsense", "arm/1.123", "arm-1.12"):
            with self.assertRaises(ValueError, msg=bad):
                r.store.ack(bad)

    def test_list_alerts_by_status_newest_first(self):
        r = Rig()
        for n, dev in enumerate(("arm-0001", "arm-0002", "arm-0003")):
            r.clock.advance(10)
            r.send(telemetry(dev))
        first = r.alerts()
        r.store.ack(next(a["alert_id"] for a in first if a["device_id"] == "arm-0002"))
        open_ids = [a["device_id"] for a in r.store.list_alerts("open", 10)]
        self.assertEqual(open_ids, ["arm-0003", "arm-0001"])
        self.assertEqual([a["device_id"] for a in r.store.list_alerts("acked", 10)], ["arm-0002"])
        self.assertEqual(len(r.store.list_alerts("open", 1)), 1)
        self.assertNotIn("sk", r.store.list_alerts("open", 1)[0])

    def test_invalid_messages_raise(self):
        r = Rig()
        for bad in (None, [], {}, telemetry(device="a/b"), telemetry(device=""), telemetry(seq=-1), telemetry(seq=True),
                    telemetry(ts=0), telemetry(schema_version=2), telemetry(damage_loss=float("nan")), telemetry(damage_pos_m="x")):
            with self.assertRaises(ValueError, msg=repr(bad)):
                r.send(bad)
        self.assertEqual(r.alerts(), [])

    def test_message_without_schema_version_is_accepted(self):
        r = Rig()
        msg = telemetry()
        del msg["schema_version"]
        self.assertEqual(r.send(msg), "opened")

    def test_unexpected_transaction_error_is_not_swallowed(self):
        r = Rig()
        original = r.db.transact_write_items

        def throttled(**kw):
            raise FakeClientError("TransactionCanceledException", [{"Code": "ThrottlingError"}, {"Code": "None"}])

        r.db.transact_write_items = throttled
        with self.assertRaises(FakeClientError):
            r.send(telemetry())
        r.db.transact_write_items = original
        self.assertEqual(r.send(telemetry()), "opened")


class LambdaHandler(unittest.TestCase):
    def setUp(self):
        import contextlib
        import io
        self._quiet = contextlib.redirect_stdout(io.StringIO())
        self._quiet_err = contextlib.redirect_stderr(io.StringIO())
        self._quiet.__enter__()
        self._quiet_err.__enter__()
        self.addCleanup(self._quiet_err.__exit__, None, None, None)
        self.addCleanup(self._quiet.__exit__, None, None, None)

    def record(self, body, mid):
        return {"messageId": mid, "body": body if isinstance(body, str) else json.dumps(body)}

    def test_batch_reports_only_the_poison_message(self):
        r = Rig()
        event = {"Records": [self.record(telemetry(seq=0), "m1"), self.record("{not json", "m2"),
                             self.record(telemetry(seq=1), "m3"), self.record(telemetry(schema_version=9), "m4")]}
        out = alert_handler.process_event(event, r.store, r.sns.publish)
        self.assertEqual(out, {"batchItemFailures": [{"itemIdentifier": "m2"}, {"itemIdentifier": "m4"}]})
        self.assertEqual(r.alerts()[0]["hits"], 2)

    def test_poison_message_goes_to_the_dead_letter_queue_after_three_receives(self):
        """What SQS does with batchItemFailures and maxReceiveCount = 3, replayed here (not run on SQS)."""
        r = Rig()
        queue, dlq = [self.record("{not json", "poison")], []
        receives = {}
        while queue:
            rec = queue.pop(0)
            receives[rec["messageId"]] = receives.get(rec["messageId"], 0) + 1
            out = alert_handler.process_event({"Records": [rec]}, r.store, r.sns.publish)
            if out["batchItemFailures"]:
                (dlq if receives[rec["messageId"]] >= 3 else queue).append(rec)
        self.assertEqual([m["messageId"] for m in dlq], ["poison"])
        self.assertEqual(receives["poison"], 3)

    def test_latency_metric_is_emitted(self):
        import contextlib
        import io
        r = Rig()
        r.clock.now = 1_800_000_000_000
        buf = io.StringIO()
        with contextlib.redirect_stdout(buf):  # nested inside the quiet setUp one
            alert_handler.process_event({"Records": [self.record(telemetry(seq=0, ts=1_799_999_998_000), "m1")]}, r.store, r.sns.publish)
        lines = [json.loads(line) for line in buf.getvalue().splitlines() if line.startswith("{")]
        emf = next(line for line in lines if "_aws" in line)
        self.assertEqual(emf["AlertLatencyMs"], 2000)
        self.assertEqual(emf["AlertsOpened"], 1)
        names = [m["Name"] for m in emf["_aws"]["CloudWatchMetrics"][0]["Metrics"]]
        self.assertEqual(sorted(names), sorted(k for k in emf if k not in ("_aws", "Function")))


if __name__ == "__main__":
    unittest.main()
