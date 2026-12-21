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


if __name__ == "__main__":
    unittest.main()
