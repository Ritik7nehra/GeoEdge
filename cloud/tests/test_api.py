import json
import unittest

import helpers  # noqa: F401
import alertstore
import api_handler
from alertstore import AlertStore, marshal_item
from fakes import Clock, make_tables


def event(route, params=None, path=None, user="arn:aws:iam::123456789012:user/ritik"):
    return {"routeKey": route, "queryStringParameters": params, "pathParameters": path,
            "requestContext": {"authorizer": {"iam": {"userArn": user}}}}


class ApiTests(unittest.TestCase):
    def setUp(self):
        self.db, self.clock = make_tables(), Clock()
        self.store = AlertStore(self.db, "alerts", clock=self.clock, suppress_s=600)
        for dev in ("wing-0002", "arm-0001"):
            self.db.put_item("state", marshal_item({"device_id": dev, "seq": 5, "status": "ok", "ingest_ts_ms": self.clock.now}))

    def call(self, *a, **kw):
        out = api_handler.handle(event(*a, **kw), self.store, self.db, "state")
        return out["statusCode"], json.loads(out["body"])

    def open_alert(self, device="arm-0001"):
        self.clock.advance(10)
        self.store.process({"device_id": device, "ts": 1_799_999_999_000, "seq": 0, "damage_found": True, "damage_pos_m": 0.15,
                            "damage_loss": 0.33, "damage_z": 1.0, "platform": "arm"}, lambda s, t: None)
        return self.store.list_alerts("open", 10)[0]["alert_id"]

    def test_devices_sorted_and_truncation_flag(self):
        code, body = self.call("GET /devices")
        self.assertEqual((code, [d["device_id"] for d in body["devices"]], body["truncated"]), (200, ["arm-0001", "wing-0002"], False))
        code, body = self.call("GET /devices", {"limit": "1"})
        self.assertEqual((len(body["devices"]), body["truncated"]), (1, True))

    def test_alert_list_and_ack_flow(self):
        alert_id = self.open_alert()
        code, body = self.call("GET /alerts")
        self.assertEqual((code, [a["alert_id"] for a in body["alerts"]]), (200, [alert_id]))
        code, body = self.call("POST /alerts/{alert_id}/ack", path={"alert_id": alert_id})
        self.assertEqual((code, body["alert"]["status"], body["alert"]["acked_by"]), (200, "acked", "arn:aws:iam::123456789012:user/ritik"))
        self.assertEqual(self.call("GET /alerts")[1]["alerts"], [])
        self.assertEqual(self.call("GET /alerts", {"status": "acked"})[1]["alerts"][0]["alert_id"], alert_id)
        code, body = self.call("POST /alerts/{alert_id}/ack", path={"alert_id": alert_id})
        self.assertEqual((code, body["error"]), (409, "alert is not open"))

    def test_errors(self):
        self.assertEqual(self.call("POST /alerts/{alert_id}/ack", path={"alert_id": "arm-0009.1800000000000"})[0], 404)
        self.assertEqual(self.call("POST /alerts/{alert_id}/ack", path={"alert_id": "../etc"})[0], 400)
        self.assertEqual(self.call("POST /alerts/{alert_id}/ack", path=None)[0], 400)
        self.assertEqual(self.call("GET /alerts", {"status": "deleted"})[0], 400)
        for bad in ("0", "201", "x", "-1"):
            self.assertEqual(self.call("GET /alerts", {"limit": bad})[0], 400, bad)
        self.assertEqual(self.call("DELETE /devices")[0], 404)

    def test_responses_are_json_with_content_type(self):
        out = api_handler.handle(event("GET /devices"), self.store, self.db, "state")
        self.assertEqual(out["headers"]["content-type"], "application/json")


if __name__ == "__main__":
    unittest.main()
