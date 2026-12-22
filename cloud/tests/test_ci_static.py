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

    def test_every_action_is_pinned_to_a_commit_sha_with_its_version_in_a_comment(self):
        # A tag can be moved after the fact (that is how the Trivy action was compromised); a commit SHA cannot. The comment
        # keeps the version readable. Local actions (./...) have no SHA and are not covered.
        seen = 0
        for f in sorted(WF.glob("*.yml")):
            for lineno, line in enumerate(read(f).splitlines(), 1):
                m = re.match(r"\s*-?\s*uses:\s*(\S+)(.*)$", line)
                if not m or m.group(1).startswith("./"):
                    continue
                seen += 1
                self.assertRegex(m.group(1), r"^[\w.-]+/[\w./-]+@[0-9a-f]{40}$", f"{f.name}:{lineno} is not pinned: {line.strip()}")
                self.assertRegex(m.group(2), r"^\s+#\s*v?\d", f"{f.name}:{lineno} has no version comment: {line.strip()}")
        self.assertGreaterEqual(seen, 25)  # the check really looked at the workflows

    def test_the_compose_workflow_starts_the_documented_stack_and_runs_the_smoke_script(self):
        wf = read(WF / "compose.yml")
        # the same two files the docs tell a person to start
        self.assertIn("-f docker-compose.yml -f observability/docker-compose.obs.yml", wf)
        for doc in ("docker-compose.yml", "observability/docker-compose.obs.yml"):
            self.assertIn("-f docker-compose.yml -f observability/docker-compose.obs.yml", read(ROOT / doc))
        start, check = "run: docker compose ${COMPOSE_FILES} up -d --build", "run: scripts/compose_smoke.sh"
        self.assertIn(start, wf)
        self.assertIn(check, wf)
        self.assertLess(wf.index(start), wf.index(check))  # the stack is started before it is checked
        self.assertIn("down -v", wf)
        self.assertEqual(wf.count('"scripts/compose_smoke.sh"'), 2)  # a change to the script re-runs it (push and PR)
        script = ROOT / "scripts" / "compose_smoke.sh"
        self.assertTrue(script.stat().st_mode & 0o111, "scripts/compose_smoke.sh is not executable")

    def test_the_compose_workflow_generates_its_grafana_password_instead_of_storing_one(self):
        wf = read(WF / "compose.yml")
        self.assertIn("openssl rand", wf)
        self.assertIn("::add-mask::", wf)
        self.assertNotRegex(wf, r"GRAFANA_ADMIN_PASSWORD:\s*\S")  # no literal value in an env block
        self.assertNotIn("secrets.", wf)

    def test_the_compose_smoke_script_reads_what_the_repo_defines_not_a_copy_of_it(self):
        # the alert names and panel count come from alerts.yml and the dashboard file, so adding a rule or a panel cannot
        # leave the check stale; the queries it sends are the dashboard's own.
        sh = read(ROOT / "scripts" / "compose_smoke.sh")
        self.assertIn("observability/prometheus/alerts.yml", sh)
        self.assertIn("observability/grafana/dashboards/geoedge-fleet.json", sh)
        self.assertIn("/api/ds/query", sh)
        self.assertIn("DeviceReportsDamage", sh)  # the one alert that is expected to fire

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
