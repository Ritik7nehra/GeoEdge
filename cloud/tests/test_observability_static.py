"""Prometheus rules, scrape config and the Grafana dashboard against the metrics the fleet really exports. This does not
replace `promtool check rules` (the CI workflow runs that in a container); it catches the common drift: a dashboard or
rule that asks for a metric nobody exports."""
import json
import re
import unittest

import helpers  # noqa: F401
import fleet
from helpers import ROOT, load_yaml_docs

OBS = ROOT / "observability"


def exported_names():
    m = fleet.Metrics(devices=1)
    m.record_publish("arm-0001", 0.001, alert=True)
    return {line.split("{")[0].split(" ")[0] for line in m.render().splitlines() if line and not line.startswith("#")}


def base(name):
    return re.sub(r"_(bucket|sum|count)$", "", name)


class ObservabilityStatic(unittest.TestCase):
    def used_names(self, text):
        return set(re.findall(r"geoedge_fleet_\w+", text))

    def test_rules_use_only_exported_metrics(self):
        text = (OBS / "prometheus" / "alerts.yml").read_text()
        exported = {base(n) for n in exported_names()}
        used = {base(n) for n in self.used_names(text)}
        self.assertTrue(used)
        self.assertLessEqual(used, exported)

    def test_dashboard_uses_only_exported_metrics_and_is_valid_json(self):
        dash = json.loads((OBS / "grafana" / "dashboards" / "geoedge-fleet.json").read_text())
        exported = {base(n) for n in exported_names()}
        exprs = [t["expr"] for p in dash["panels"] for t in p["targets"]]
        self.assertTrue(exprs)
        for expr in exprs:
            self.assertLessEqual({base(n) for n in self.used_names(expr)}, exported, expr)
        ids = [p["id"] for p in dash["panels"]]
        self.assertEqual(len(ids), len(set(ids)))
        self.assertEqual(dash["uid"], "geoedge-fleet")
        for p in dash["panels"]:
            self.assertEqual(p["datasource"]["uid"], "prometheus")      # matches the provisioned data source

    def test_alert_rules_are_complete(self):
        docs = load_yaml_docs(OBS / "prometheus" / "alerts.yml")
        if docs is None:
            self.skipTest("needs PyYAML or ruby")
        rules = [r for g in docs[0]["groups"] for r in g["rules"]]
        self.assertGreaterEqual(len(rules), 4)
        names = [r["alert"] for r in rules]
        self.assertEqual(len(names), len(set(names)))
        for r in rules:
            self.assertTrue(r["expr"].strip(), r["alert"])
            self.assertIn(r["labels"]["severity"], ("page", "warning"), r["alert"])
            self.assertTrue(r["annotations"]["summary"] and r["annotations"]["description"], r["alert"])
            self.assertIn("for", r, f"{r['alert']} would fire on a single bad sample")

    def test_prometheus_scrapes_the_fleet_port_and_loads_the_rules(self):
        docs = load_yaml_docs(OBS / "prometheus" / "prometheus.yml")
        if docs is None:
            self.skipTest("needs PyYAML or ruby")
        cfg = docs[0]
        self.assertIn("/etc/prometheus/alerts.yml", cfg["rule_files"])
        self.assertEqual(cfg["scrape_configs"][0]["static_configs"][0]["targets"], ["fleet:9100"])
        compose = load_yaml_docs(OBS / "docker-compose.obs.yml")[0]
        mounts = " ".join(compose["services"]["prometheus"]["volumes"])
        self.assertIn(":/etc/prometheus/alerts.yml", mounts)
        main = load_yaml_docs(ROOT / "docker-compose.yml")[0]
        self.assertIn("--metrics-port 9100", main["services"]["fleet"]["command"])

    def test_nothing_is_published_beyond_localhost_and_grafana_needs_a_password(self):
        compose = load_yaml_docs(OBS / "docker-compose.obs.yml")
        if compose is None:
            self.skipTest("needs PyYAML or ruby")
        services = compose[0]["services"]
        for name, svc in services.items():
            for port in svc.get("ports", []):
                self.assertTrue(str(port).startswith("127.0.0.1:"), f"{name} publishes {port} on every interface")
        self.assertIn(":?", services["grafana"]["environment"]["GF_SECURITY_ADMIN_PASSWORD"])


if __name__ == "__main__":
    unittest.main()
