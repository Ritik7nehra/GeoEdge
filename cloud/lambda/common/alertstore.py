"""Alert lifecycle on DynamoDB: one open alert per device, however many messages arrive. Design: docs/ALERTS.md.

One table, partition key `device_id`, sort key `sk`:
  sk "A#<opened_ts, 13 digits>"  one item per alert: status (open | acked), hits, damage_*, notified, ...
  sk "OPEN"                      one item per device: points at the device's current alert and holds the dedup state

A damaged simulated device reports damage in every message (20 of 20 in `geoedge emit --loss 0.35`), so "one message, one
alert" would page 20 times. Here the first message opens an alert (a transaction creates the alert item and the pointer
only if no live pointer exists) and later messages only bump counters on it. Redelivery of the same message is harmless
because counters change only when `last_seq` goes up. Acknowledging an alert keeps the pointer in the "acked" state for a
suppression window, so a still-damaged device does not re-open the alert at its next message.

The condition and update expressions below were checked against a small in-repo emulation (cloud/tests/fakes.py), not
against DynamoDB itself.
"""
import math
import re
import time

DEVICE_RE = re.compile(r"^[A-Za-z0-9_-]{1,64}$")
ALERT_ID_RE = re.compile(r"^([A-Za-z0-9_-]{1,64})\.(\d{10,16})$")
SUPPORTED_SCHEMA = 1
OPEN, ACKED = "open", "acked"
POINTER_SK = "OPEN"
STATUS_INDEX = "status-opened"


# ---- DynamoDB attribute values (low-level client format), without needing boto3 ----

def marshal(value):
    if value is None:
        return {"NULL": True}
    if isinstance(value, bool):
        return {"BOOL": value}
    if isinstance(value, (int, float)):
        if isinstance(value, float) and not math.isfinite(value):
            raise ValueError("DynamoDB cannot store NaN or infinity")
        return {"N": repr(value)}
    if isinstance(value, str):
        return {"S": value}
    if isinstance(value, (list, tuple)):
        return {"L": [marshal(v) for v in value]}
    if isinstance(value, dict):
        return {"M": {k: marshal(v) for k, v in value.items()}}
    raise TypeError(f"cannot store {type(value).__name__}")


def unmarshal(av):
    (kind, val), = av.items()
    if kind == "N":
        return int(val) if re.fullmatch(r"-?\d+", val) else float(val)
    if kind == "L":
        return [unmarshal(v) for v in val]
    if kind == "M":
        return {k: unmarshal(v) for k, v in val.items()}
    if kind == "NULL":
        return None
    return val  # S, BOOL


def marshal_item(item):
    return {k: marshal(v) for k, v in item.items()}


def unmarshal_item(item):
    return {k: unmarshal(v) for k, v in item.items()}


def _cancel_codes(exc):
    return [r.get("Code") for r in getattr(exc, "response", {}).get("CancellationReasons", [])]


def _error_code(exc):
    return getattr(exc, "response", {}).get("Error", {}).get("Code")


def now_ms():
    return int(time.time() * 1000)


# ---- message validation ----

def _is_int(v):
    return isinstance(v, int) and not isinstance(v, bool)


def _num(msg, key):
    v = msg.get(key, 0)
    if isinstance(v, bool) or not isinstance(v, (int, float)) or not math.isfinite(v):
        raise ValueError(f"{key} must be a finite number")
    return float(v)


def validate(msg):
    """Return the fields the store needs, None if the message reports no damage, or raise ValueError."""
    if not isinstance(msg, dict):
        raise ValueError("message is not a JSON object")
    device = msg.get("device_id")
    if not isinstance(device, str) or not DEVICE_RE.match(device):
        raise ValueError("bad device_id")
    if not _is_int(msg.get("seq")) or msg["seq"] < 0:
        raise ValueError("seq must be a non-negative integer")
    if not _is_int(msg.get("ts")) or msg["ts"] <= 0:
        raise ValueError("ts must be a positive integer (Unix ms)")
    version = msg.get("schema_version", 1)  # devices older than the field do not send it
    if version != SUPPORTED_SCHEMA:
        raise ValueError(f"unsupported schema_version {version!r}")
    if msg.get("damage_found") is not True:
        return None
    ingest = msg.get("ingest_ts_ms")
    return dict(device_id=device, seq=msg["seq"], ts=msg["ts"],
                platform=msg.get("platform") if isinstance(msg.get("platform"), str) else "",
                damage_pos_m=_num(msg, "damage_pos_m"), damage_loss=_num(msg, "damage_loss"), damage_z=_num(msg, "damage_z"),
                ingest_ts_ms=ingest if _is_int(ingest) else None)


def describe(device, pos_m, loss):
    return f"device {device}: damage at {pos_m:.2f} m, estimated {100 * loss:.0f} % stiffness loss"


def public_alert(item):
    return {k: v for k, v in item.items() if k not in ("sk", "expires_at")}


# ---- the store ----

class AlertStore:
    def __init__(self, dynamo, table, clock=now_ms, alert_ttl_s=30 * 86400, suppress_s=3600):
        self.dynamo, self.table, self.clock = dynamo, table, clock
        self.alert_ttl_s, self.suppress_s = alert_ttl_s, suppress_s

    def _key(self, device, sk):
        return {"device_id": {"S": device}, "sk": {"S": sk}}

    def get(self, device, sk):
        r = self.dynamo.get_item(TableName=self.table, Key=self._key(device, sk), ConsistentRead=True)
        return unmarshal_item(r["Item"]) if "Item" in r else None

    # -- messages from devices --

    def process(self, msg, publish):
        """Handle one telemetry message. Returns "opened", "updated", "duplicate" or "ignored".
        `publish(subject, text)` sends the notification; if it raises, the message must be retried."""
        m = validate(msg)
        if m is None:
            return "ignored"
        for _ in range(3):
            outcome = self._try_open(m, publish) or self._update_existing(m, publish)
            if outcome:
                return outcome
        raise RuntimeError("alert state kept changing under us; retry the message")

    def _try_open(self, m, publish):
        now = self.clock()
        device, alert_sk = m["device_id"], f"A#{now:013d}"
        expires = now // 1000 + self.alert_ttl_s
        alert = dict(device_id=device, sk=alert_sk, alert_id=f"{device}.{now}", status=OPEN, opened_ts=now, device_ts=m["ts"],
                     opened_seq=m["seq"], last_seq=m["seq"], last_ts=m["ts"], hits=1, platform=m["platform"],
                     damage_pos_m=m["damage_pos_m"], damage_loss=m["damage_loss"], damage_z=m["damage_z"],
                     notified=False, expires_at=expires)
        if m["ingest_ts_ms"] is not None:
            alert["ingest_ts_ms"] = m["ingest_ts_ms"]
        pointer = dict(device_id=device, sk=POINTER_SK, pstate=OPEN, alert_sk=alert_sk, alert_id=alert["alert_id"],
                       opened_seq=m["seq"], last_seq=m["seq"], suppress_until_ms=0, expires_at=expires)
        try:
            self.dynamo.transact_write_items(TransactItems=[
                {"Put": {"TableName": self.table, "Item": marshal_item(alert), "ConditionExpression": "attribute_not_exists(device_id)"}},
                {"Put": {"TableName": self.table, "Item": marshal_item(pointer),
                         "ConditionExpression": "attribute_not_exists(device_id) OR (pstate = :acked AND suppress_until_ms < :now)",
                         "ExpressionAttributeValues": {":acked": marshal(ACKED), ":now": marshal(now)}}},
            ])
        except Exception as exc:  # noqa: BLE001 - boto3's ClientError, or the fake's
            if "ConditionalCheckFailed" in _cancel_codes(exc):
                return None  # an alert is already open (or acknowledged and still suppressed)
            raise
        self._notify(device, alert_sk, m["damage_pos_m"], m["damage_loss"], publish)
        return "opened"

    def _update_existing(self, m, publish):
        device = m["device_id"]
        pointer = self.get(device, POINTER_SK)
        if pointer is None:
            return None  # it expired between our attempts: open again
        if m["seq"] == pointer.get("opened_seq"):
            # The message that opened the alert, seen again. If we crashed before notifying, notify now.
            alert = self.get(device, pointer["alert_sk"])
            if alert is not None and not alert.get("notified"):
                self._notify(device, pointer["alert_sk"], alert["damage_pos_m"], alert["damage_loss"], publish)
                return "opened"
            return "duplicate"
        values = {":seq": marshal(m["seq"]), ":ts": marshal(m["ts"])}
        try:
            self.dynamo.transact_write_items(TransactItems=[
                {"Update": {"TableName": self.table, "Key": self._key(device, POINTER_SK),
                            "UpdateExpression": "SET last_seq = :seq, last_ts = :ts", "ConditionExpression": "last_seq < :seq",
                            "ExpressionAttributeValues": values}},
                {"Update": {"TableName": self.table, "Key": self._key(device, pointer["alert_sk"]),
                            "UpdateExpression": "SET last_seq = :seq, last_ts = :ts, hits = hits + :one",
                            "ConditionExpression": "attribute_exists(device_id)",
                            "ExpressionAttributeValues": {**values, ":one": marshal(1)}}},
            ])
        except Exception as exc:  # noqa: BLE001
            codes = _cancel_codes(exc)
            if codes[:1] == ["ConditionalCheckFailed"]:
                return "duplicate"  # same or older seq: already counted
            raise
        return "updated"

    def _notify(self, device, alert_sk, pos_m, loss, publish):
        publish(f"GeoEdge damage alert: {device}", describe(device, pos_m, loss))
        self.dynamo.update_item(TableName=self.table, Key=self._key(device, alert_sk), UpdateExpression="SET notified = :t",
                                ExpressionAttributeValues={":t": marshal(True)})

    # -- operator actions and reads --

    def ack(self, alert_id, by=""):
        """Acknowledge an open alert. Returns (outcome, alert) with outcome "acked", "not_found" or "conflict"."""
        match = ALERT_ID_RE.match(alert_id or "")
        if not match:
            raise ValueError("bad alert id")
        device, sk = match.group(1), f"A#{int(match.group(2)):013d}"
        alert = self.get(device, sk)
        if alert is None:
            return "not_found", None
        if alert.get("status") != OPEN:
            return "conflict", public_alert(alert)
        now = self.clock()
        try:
            self.dynamo.transact_write_items(TransactItems=[
                {"Update": {"TableName": self.table, "Key": self._key(device, sk),
                            "UpdateExpression": "SET #st = :acked, acked_ts = :now, acked_by = :by",
                            "ConditionExpression": "#st = :open", "ExpressionAttributeNames": {"#st": "status"},
                            "ExpressionAttributeValues": {":acked": marshal(ACKED), ":open": marshal(OPEN), ":now": marshal(now), ":by": marshal(by or "unknown")}}},
                {"Update": {"TableName": self.table, "Key": self._key(device, POINTER_SK),
                            "UpdateExpression": "SET pstate = :acked, suppress_until_ms = :until",
                            "ConditionExpression": "alert_sk = :sk AND pstate = :open",
                            "ExpressionAttributeValues": {":acked": marshal(ACKED), ":open": marshal(OPEN), ":sk": marshal(sk),
                                                          ":until": marshal(now + 1000 * self.suppress_s)}}},
            ])
        except Exception as exc:  # noqa: BLE001
            if "ConditionalCheckFailed" in _cancel_codes(exc):
                return "conflict", public_alert(alert)
            raise
        return "acked", public_alert(self.get(device, sk))

    def list_alerts(self, status, limit):
        r = self.dynamo.query(TableName=self.table, IndexName=STATUS_INDEX, KeyConditionExpression="#st = :s",
                              ExpressionAttributeNames={"#st": "status"}, ExpressionAttributeValues={":s": marshal(status)},
                              ScanIndexForward=False, Limit=limit)
        return [public_alert(unmarshal_item(i)) for i in r.get("Items", [])]


def list_devices(dynamo, table, limit):
    """Latest state of up to `limit` devices (the device_state table, written by the IoT rule). Returns (items, truncated)."""
    r = dynamo.scan(TableName=table, Limit=limit)
    items = sorted((unmarshal_item(i) for i in r.get("Items", [])), key=lambda i: i.get("device_id", ""))
    return items, "LastEvaluatedKey" in r
