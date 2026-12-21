"""Static checks of the Kubernetes manifests (not a cluster: the kind job in CI does the real apply). They enforce the
properties the docs claim: probes, limits, non-root, read-only filesystem, no capabilities, no service-account token."""
import unittest

import helpers  # noqa: F401
from helpers import ROOT, load_yaml_docs

BASE = ROOT / "k8s" / "base"


def workloads():
    out = []
    for path in sorted(BASE.glob("*.yaml")):
        docs = load_yaml_docs(path)
        if docs is None:
            raise unittest.SkipTest("needs PyYAML or ruby")
        out += [(path.name, d) for d in docs if d.get("kind") in ("Deployment", "Job")]
    return out


def containers(doc):
    return doc["spec"]["template"]["spec"]["containers"]


class K8sStatic(unittest.TestCase):
    def test_the_expected_workloads_exist(self):
        self.assertEqual(sorted(d["metadata"]["name"] for _, d in workloads()), ["backfill", "broker", "fleet"])

    def test_every_container_is_locked_down_and_bounded(self):
        for fname, doc in workloads():
            pod = doc["spec"]["template"]["spec"]
            self.assertIs(pod["automountServiceAccountToken"], False, fname)
            self.assertIs(pod["securityContext"]["runAsNonRoot"], True, fname)
            self.assertEqual(pod["securityContext"]["seccompProfile"]["type"], "RuntimeDefault", fname)
            for c in pod["containers"]:
                sc = c["securityContext"]
                self.assertIs(sc["allowPrivilegeEscalation"], False, fname)
                self.assertIs(sc["readOnlyRootFilesystem"], True, fname)
                self.assertEqual(sc["capabilities"]["drop"], ["ALL"], fname)
                for kind in ("requests", "limits"):
                    self.assertIn("cpu", c["resources"][kind], fname)
                    self.assertIn("memory", c["resources"][kind], fname)
                self.assertNotIn(":latest", c["image"], fname)

    def test_long_running_workloads_have_probes(self):
        for fname, doc in workloads():
            if doc["kind"] != "Deployment":
                continue
            for c in containers(doc):
                self.assertIn("readinessProbe", c, fname)
                self.assertIn("livenessProbe", c, fname)
        fleet = next(d for _, d in workloads() if d["metadata"]["name"] == "fleet")
        self.assertEqual(containers(fleet)[0]["livenessProbe"]["httpGet"]["path"], "/healthz")

    def test_fleet_points_at_the_broker_service_and_serves_metrics(self):
        fleet = next(d for _, d in workloads() if d["metadata"]["name"] == "fleet")
        args = containers(fleet)[0]["args"]
        self.assertIn("--endpoint=broker", args)
        self.assertIn("--metrics-port=9100", args)
        self.assertIn("--metrics-host=0.0.0.0", args)
        service = [d for d in load_yaml_docs(BASE / "broker.yaml") if d["kind"] == "Service"][0]
        self.assertEqual(service["metadata"]["name"], "broker")
        self.assertEqual(service["spec"]["ports"][0]["port"], 1883)

    def test_namespace_enforces_the_restricted_standard_and_policies_default_deny(self):
        ns = load_yaml_docs(BASE / "namespace.yaml")[0]
        self.assertEqual(ns["metadata"]["labels"]["pod-security.kubernetes.io/enforce"], "restricted")
        policies = load_yaml_docs(BASE / "networkpolicy.yaml")
        deny = next(p for p in policies if p["metadata"]["name"] == "default-deny-ingress")
        self.assertEqual(deny["spec"]["podSelector"], {})
        self.assertNotIn("ingress", deny["spec"])

    def test_kustomizations_list_real_files_and_overlays_do_not_ship_real_ids(self):
        kust = load_yaml_docs(BASE / "kustomization.yaml")[0]
        for r in kust["resources"]:
            self.assertTrue((BASE / r).exists(), r)
        aws = (ROOT / "k8s" / "overlays" / "aws" / "kustomization.yaml").read_text()
        self.assertIn("ACCOUNT_ID", aws)               # a placeholder, not somebody's account number
        self.assertNotRegex(aws, r"\b\d{12}\b")

    def test_the_broker_config_comes_from_the_configmap_mounted_where_the_image_looks(self):
        # the image starts `mosquitto -c /mosquitto/config/mosquitto.conf`; the ConfigMap must provide exactly that file
        broker = next(d for _, d in workloads() if d["metadata"]["name"] == "broker")
        c = broker["spec"]["template"]["spec"]["containers"][0]
        self.assertNotIn("command", c)
        mounts = {m["name"]: m for m in c["volumeMounts"]}
        self.assertEqual(mounts["config"]["mountPath"], "/mosquitto/config")
        self.assertTrue(mounts["config"]["readOnly"])
        cm = next(d for d in load_yaml_docs(BASE / "broker.yaml") if d and d.get("kind") == "ConfigMap")
        self.assertEqual(set(cm["data"]), {"mosquitto.conf"})
        self.assertIn("listener 1883", cm["data"]["mosquitto.conf"])

    def test_the_broker_image_is_pinned_to_a_version_that_was_checked(self):
        # not the floating `:2`, so a run is repeatable (2.0.23 and 2.1.4 behaved the same in kind: see docs/KUBERNETES.md)
        broker = next(d for _, d in workloads() if d["metadata"]["name"] == "broker")
        image = broker["spec"]["template"]["spec"]["containers"][0]["image"]
        self.assertRegex(image, r"^eclipse-mosquitto:2\.0\.\d+$")
        self.assertIn(image, (ROOT / "docker-compose.yml").read_text())


if __name__ == "__main__":
    unittest.main()
