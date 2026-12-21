"""Small stand-ins for AWS services, so the Lambda code can be tested without AWS, boto3 or moto.

FakeDynamo interprets the subset of DynamoDB that cloud/lambda/common/alertstore.py uses: get/put/update item,
transactions with condition expressions, a query on one global secondary index, and a scan. It evaluates the REAL
expression strings, so a typo in one is caught here, but it is written from the documentation, not taken from DynamoDB:
treat a pass as "the logic is right", not "DynamoDB accepts it" (run against DynamoDB Local or moto for that).
"""
import re


class FakeClientError(Exception):
    """Looks like botocore's ClientError: carries `.response`."""

    def __init__(self, code, reasons=None):
        super().__init__(code)
        self.response = {"Error": {"Code": code}}
        if reasons is not None:
            self.response["CancellationReasons"] = reasons


TOKEN = re.compile(r"\s*(<>|<=|>=|=|<|>|\(|\)|,|[#:]?[A-Za-z_][A-Za-z_0-9]*)")


def _tokens(text):
    out, pos = [], 0
    text = text.strip()
    while pos < len(text):
        m = TOKEN.match(text, pos)
        if not m:
            raise ValueError(f"cannot parse expression at {text[pos:]!r}")
        out.append(m.group(1))
        pos = m.end()
    return out


class _Cond:
    """Recursive-descent evaluator for: OR, AND, NOT, parentheses, attribute_exists/_not_exists, comparisons."""

    def __init__(self, text, item, names, values):
        self.t, self.i, self.item, self.names, self.values = _tokens(text), 0, item or {}, names or {}, values or {}

    def peek(self):
        return self.t[self.i] if self.i < len(self.t) else None

    def take(self, expect=None):
        tok = self.peek()
        if tok is None or (expect is not None and tok != expect):
            raise ValueError(f"expected {expect!r}, got {tok!r}")
        self.i += 1
        return tok

    def run(self):
        value = self.or_()
        if self.peek() is not None:
            raise ValueError(f"trailing tokens {self.t[self.i:]}")
        return value

    def or_(self):
        value = self.and_()
        while self.peek() == "OR":
            self.take()
            value = self.and_() or value
        return value

    def and_(self):
        value = self.not_()
        while self.peek() == "AND":
            self.take()
            value = self.not_() and value
        return value

    def not_(self):
        if self.peek() == "NOT":
            self.take()
            return not self.not_()
        return self.primary()

    def primary(self):
        tok = self.peek()
        if tok == "(":
            self.take()
            value = self.or_()
            self.take(")")
            return value
        if tok in ("attribute_exists", "attribute_not_exists"):
            self.take()
            self.take("(")
            name = self.name(self.take())
            self.take(")")
            return (name in self.item) == (tok == "attribute_exists")
        left = self.operand()
        op = self.take()
        if op not in ("=", "<>", "<", "<=", ">", ">="):
            raise ValueError(f"unknown operator {op!r}")
        right = self.operand()
        if left is None or right is None:
            return op == "<>"                      # a missing attribute is never equal or ordered
        (lt, lv), (rt, rv) = next(iter(left.items())), next(iter(right.items()))
        if lt != rt:
            return op == "<>"
        if lt == "N":
            lv, rv = float(lv), float(rv)
        return {"=": lv == rv, "<>": lv != rv, "<": lv < rv, "<=": lv <= rv, ">": lv > rv, ">=": lv >= rv}[op]

    def name(self, tok):
        return self.names[tok] if tok.startswith("#") else tok

    def operand(self):
        tok = self.take()
        if tok.startswith(":"):
            return self.values[tok]
        return self.item.get(self.name(tok))


def _condition_holds(expr, item, names, values):
    return True if not expr else _Cond(expr, item, names, values).run()


def _apply_update(item, expr, names, values):
    assert expr.upper().startswith("SET "), "only SET is supported"
    for clause in expr[4:].split(","):
        target, rhs = (p.strip() for p in clause.split("=", 1))
        target = names.get(target, target)
        m = re.fullmatch(r"(\S+)\s*\+\s*(\S+)", rhs)
        if m:
            base = item.get(names.get(m.group(1), m.group(1)))
            if base is None:
                raise FakeClientError("ValidationException")
            total = float(base["N"]) + float(values[m.group(2)]["N"])
            item[target] = {"N": str(int(total)) if total == int(total) else repr(total)}
        else:
            item[target] = values[rhs]


class FakeDynamo:
    def __init__(self):
        self.tables = {}  # name -> {"keys": (hash, range|None), "items": {key tuple: item}, "gsi": {index: (hash, range)}}
        self.calls = []

    def create_table(self, name, hash_key, range_key=None, gsi=None):
        self.tables[name] = {"keys": (hash_key, range_key), "items": {}, "gsi": gsi or {}}

    def _key_of(self, table, item):
        return tuple(item[k]["S"] for k in self.tables[table]["keys"] if k)

    def _items(self, table):
        return self.tables[table]["items"]

    def get_item(self, TableName, Key, ConsistentRead=False):
        self.calls.append(("get_item", TableName))
        item = self._items(TableName).get(self._key_of(TableName, Key))
        return {"Item": dict(item)} if item else {}

    def put_item(self, TableName, Item, ConditionExpression=None, ExpressionAttributeNames=None, ExpressionAttributeValues=None):
        self.calls.append(("put_item", TableName))
        key = self._key_of(TableName, Item)
        if not _condition_holds(ConditionExpression, self._items(TableName).get(key), ExpressionAttributeNames, ExpressionAttributeValues):
            raise FakeClientError("ConditionalCheckFailedException")
        self._items(TableName)[key] = dict(Item)

    def update_item(self, TableName, Key, UpdateExpression, ConditionExpression=None, ExpressionAttributeNames=None,
                    ExpressionAttributeValues=None):
        self.calls.append(("update_item", TableName))
        key = self._key_of(TableName, Key)
        current = self._items(TableName).get(key)
        if not _condition_holds(ConditionExpression, current, ExpressionAttributeNames, ExpressionAttributeValues):
            raise FakeClientError("ConditionalCheckFailedException")
        item = dict(current) if current else dict(Key)
        _apply_update(item, UpdateExpression, ExpressionAttributeNames or {}, ExpressionAttributeValues or {})
        self._items(TableName)[key] = item

    def transact_write_items(self, TransactItems):
        self.calls.append(("transact_write_items", len(TransactItems)))
        seen, reasons, ops = set(), [], []
        for entry in TransactItems:
            (kind, op), = entry.items()
            key = self._key_of(op["TableName"], op.get("Item") or op["Key"])
            if (op["TableName"], key) in seen:
                raise FakeClientError("ValidationException")  # DynamoDB rejects two operations on one item
            seen.add((op["TableName"], key))
            current = self._items(op["TableName"]).get(key)
            ok = _condition_holds(op.get("ConditionExpression"), current, op.get("ExpressionAttributeNames"), op.get("ExpressionAttributeValues"))
            reasons.append({"Code": "None"} if ok else {"Code": "ConditionalCheckFailed"})
            ops.append((kind, op, key, current))
        if any(r["Code"] != "None" for r in reasons):
            raise FakeClientError("TransactionCanceledException", reasons)
        for kind, op, key, current in ops:
            if kind == "Put":
                self._items(op["TableName"])[key] = dict(op["Item"])
            elif kind == "Update":
                item = dict(current) if current else dict(op["Key"])
                _apply_update(item, op["UpdateExpression"], op.get("ExpressionAttributeNames") or {}, op.get("ExpressionAttributeValues") or {})
                self._items(op["TableName"])[key] = item
            else:
                raise AssertionError(f"unsupported transact operation {kind}")

    def query(self, TableName, IndexName, KeyConditionExpression, ExpressionAttributeNames, ExpressionAttributeValues,
              ScanIndexForward=True, Limit=None):
        self.calls.append(("query", TableName))
        hash_attr, range_attr = self.tables[TableName]["gsi"][IndexName]
        m = re.fullmatch(r"(#?\w+) = (:\w+)", KeyConditionExpression.strip())
        assert m, "only 'hash = :value' key conditions are supported"
        attr = ExpressionAttributeNames.get(m.group(1), m.group(1))
        assert attr == hash_attr, f"{attr} is not the index hash key {hash_attr}"
        wanted = ExpressionAttributeValues[m.group(2)]
        rows = [i for i in self._items(TableName).values() if i.get(hash_attr) == wanted and range_attr in i]  # sparse index
        rows.sort(key=lambda i: float(i[range_attr]["N"]), reverse=not ScanIndexForward)
        return {"Items": [dict(i) for i in rows[:Limit]]}

    def scan(self, TableName, Limit=None):
        self.calls.append(("scan", TableName))
        rows = list(self._items(TableName).values())
        out = {"Items": [dict(i) for i in rows[:Limit]]}
        if Limit is not None and len(rows) > Limit:
            out["LastEvaluatedKey"] = {"marker": {"S": "more"}}
        return out


class FakeSns:
    def __init__(self):
        self.sent, self.fail_next = [], 0

    def publish(self, subject, text):
        if self.fail_next:
            self.fail_next -= 1
            raise RuntimeError("SNS unavailable")
        self.sent.append((subject, text))


class Clock:
    def __init__(self, now=1_800_000_000_000):
        self.now = now

    def __call__(self):
        return self.now

    def advance(self, ms):
        self.now += ms


def make_tables():
    db = FakeDynamo()
    db.create_table("alerts", "device_id", "sk", gsi={"status-opened": ("status", "opened_ts")})
    db.create_table("state", "device_id")
    return db
