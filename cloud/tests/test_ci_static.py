"""Guards for the three things that broke the first CI runs (the runs themselves cannot be reproduced here: no Docker, no
kind). Each test states the failure it prevents."""
import re
import unittest

import helpers  # noqa: F401
from helpers import ROOT

WF = ROOT / ".github" / "workflows"


def read(path):
    return path.read_text()


class CiStatic(unittest.TestCase):
    def test_trivy_is_pinned_to_a_commit_that_exists_not_to_a_tag(self):
        # `aquasecurity/trivy-action@0.28.0` stopped resolving after Aqua removed its compromised unprefixed tags; a tag can
        # also be moved, so every use is pinned to a full commit SHA.
        uses = [(f.name, m) for f in WF.glob("*.yml") for m in re.findall(r"uses:\s*(aquasecurity/\S+)", read(f))]
        self.assertGreaterEqual(len(uses), 2)
        for name, ref in uses:
            self.assertRegex(ref, r"@[0-9a-f]{40}$", f"{name}: {ref}")

    def test_promtool_sees_the_rule_file_where_prometheus_yml_says_it_is(self):
        # prometheus.yml lists /etc/prometheus/alerts.yml; mounting the folder elsewhere gives "does not point to an existing file".
        rule_file = re.search(r"rule_files:\s*\n\s*-\s*(\S+)", read(ROOT / "observability/prometheus/prometheus.yml")).group(1)
        folder = rule_file.rsplit("/", 1)[0]
        ci = read(WF / "ci.yml")
        mounts = re.findall(r'-v "\$PWD/observability/prometheus:(\S+?):ro"', ci)
        self.assertGreaterEqual(len(mounts), 2)
        self.assertEqual(set(mounts), {folder})
        self.assertIn(f"check rules {rule_file}", ci)

    def test_the_terraform_matrix_reports_both_directories(self):
        self.assertIn("fail-fast: false", read(WF / "ci.yml").split("terraform checks")[1].split("steps:")[0])

    def test_the_kind_job_creates_the_namespace_before_the_server_side_dry_run(self):
        # a server-side dry run of objects in namespace "geoedge" fails with NotFound until the namespace exists
        wf = read(WF / "k8s.yml")
        ns = wf.index("kubectl apply -f k8s/base/namespace.yaml")
        dry = wf.index("--dry-run=server")
        self.assertLess(ns, dry)
        self.assertIn("name: geoedge", read(ROOT / "k8s/base/namespace.yaml"))

    def test_the_kind_job_removes_the_runners_apparmor_profile_for_mosquitto_before_the_cluster_starts(self):
        # Ubuntu 26.04 runners enforce a "mosquitto" AppArmor profile that denies reading any config outside /etc/mosquitto,
        # so the broker pod died with "Unable to open config file" (kernel log: apparmor="DENIED" profile="mosquitto")
        wf = read(WF / "k8s.yml")
        remove = wf.index("/sys/kernel/security/apparmor/.remove")
        self.assertLess(remove, wf.index("helm/kind-action"))
        self.assertLess(remove, wf.index("kubectl apply -k k8s/overlays/local"))


if __name__ == "__main__":
    unittest.main()
