"""Static checks of the Terraform files. This is NOT `terraform validate`: it only catches typos in references, unused
or undeclared variables, unbalanced braces and a few security mistakes, without needing Terraform or AWS."""
import re
import unittest

from helpers import ROOT

TF_DIRS = [ROOT / "cloud" / "terraform", ROOT / "cloud" / "terraform" / "bootstrap"]


def scan(text):
    """Split HCL into (code with strings emptied and comments removed, list of string literals). Heredocs are dropped."""
    text = re.sub(r"<<-?(\w+)\n.*?\n\s*\1\n", "\n", text, flags=re.S)
    code, strings, i, n = [], [], 0, len(text)
    while i < n:
        c = text[i]
        if c == '"':
            j = i + 1
            while j < n and text[j] != '"':
                j += 2 if text[j] == "\\" else 1
            strings.append(text[i + 1:j])
            code.append('""')
            i = j + 1
        elif c == "#" or text.startswith("//", i):
            while i < n and text[i] != "\n":
                i += 1
        else:
            code.append(c)
            i += 1
    return "".join(code), strings


def interpolations(strings):
    """Expressions inside ${...} of string literals (but not escaped $${...})."""
    out = []
    for s in strings:
        out += re.findall(r"(?<!\$)\$\{([^}]*)\}", s)
    return out


class TerraformStatic(unittest.TestCase):
    def files(self, d):
        return sorted(d.glob("*.tf"))

    def test_braces_and_brackets_balance(self):
        for d in TF_DIRS:
            for f in self.files(d):
                code, _ = scan(f.read_text())
                for a, b in ("{}", "[]", "()"):
                    self.assertEqual(code.count(a), code.count(b), f"{f.name}: unbalanced {a}{b}")

    def test_references_point_at_declared_things(self):
        for d in TF_DIRS:
            raw = "\n".join(f.read_text() for f in self.files(d))
            code, strings = "", []
            for f in self.files(d):
                c, st = scan(f.read_text())
                code += c + "\n"
                strings += st
            declared_res = set(re.findall(r'^resource\s+"(\w+)"\s+"(\w+)"', raw, flags=re.M))
            declared_data = set(re.findall(r'^data\s+"(\w+)"\s+"(\w+)"', raw, flags=re.M))
            declared_var = set(re.findall(r'^variable\s+"(\w+)"', raw, flags=re.M))
            declared_local = set()
            for block in re.findall(r"^locals\s*\{(.*?)^\}", raw, flags=re.M | re.S):
                declared_local |= set(re.findall(r"^\s*(\w+)\s*=", block, flags=re.M))
            exprs = code + "\n" + "\n".join(interpolations(strings))
            for typ, name in re.findall(r"(?<![\w.\"])(aws_\w+)\.(\w+)", exprs):
                self.assertIn((typ, name), declared_res, f"{d.name}: unknown resource {typ}.{name}")
            for typ, name in re.findall(r"\bdata\.(aws_\w+)\.(\w+)", exprs):
                self.assertIn((typ, name), declared_data, f"{d.name}: unknown data source {typ}.{name}")
            used_var = set(re.findall(r"\bvar\.(\w+)", exprs))
            self.assertLessEqual(used_var, declared_var, f"{d.name}: undeclared variables {used_var - declared_var}")
            self.assertLessEqual(declared_var - used_var, set(), f"{d.name}: unused variables {declared_var - used_var}")
            used_local = set(re.findall(r"\blocal\.(\w+)", exprs))
            self.assertLessEqual(used_local, declared_local, f"{d.name}: undeclared locals {used_local - declared_local}")

    def test_outputs_and_providers_present(self):
        main = "\n".join(f.read_text() for f in self.files(TF_DIRS[0]))
        for needle in ('output "iot_endpoint"', 'output "thing_names"', 'required_providers', 'default_tags'):
            self.assertIn(needle, main)

    def test_security_basics(self):
        for d in TF_DIRS:
            for f in self.files(d):
                text = f.read_text()
                self.assertNotRegex(text, r"AKIA[0-9A-Z]{16}", f.name)
                self.assertNotIn("0.0.0.0/0", text, f.name)
                self.assertNotRegex(text, r'Action\s*=\s*"\*"', f.name)
                self.assertNotRegex(text, r'Resource\s*=\s*"\*"', f.name)
        iot = (TF_DIRS[0] / "iot.tf").read_text()
        # The device policy must tie connect and publish to the device's own thing name, escaped for Terraform.
        self.assertEqual(iot.count("$${iot:Connection.Thing.ThingName}"), 2)
        self.assertNotIn("topic/*", iot)
        lake = (TF_DIRS[0] / "lake.tf").read_text()
        for needle in ("block_public_acls", "restrict_public_buckets", "aws:SecureTransport", "sse_algorithm"):
            self.assertIn(needle, lake)

    def test_deploy_role_cannot_create_unbounded_roles(self):
        """The deploy role may create or change roles only with the permissions boundary, and the stack's roles carry it."""
        boot = (TF_DIRS[1] / "main.tf").read_text()
        self.assertIn('resource "aws_iam_policy" "boundary"', boot)
        self.assertIn("iam:PermissionsBoundary", boot)
        self.assertIn("iam:PutRolePermissionsBoundary", boot)
        # No statement may allow role-writing IAM actions without the condition: they sit in the one conditioned statement.
        for action in ("iam:CreateRole", "iam:PutRolePolicy", "iam:UpdateAssumeRolePolicy", "iam:AttachRolePolicy"):
            if action == "iam:AttachRolePolicy":
                self.assertNotIn(action, boot)
            else:
                self.assertEqual(boot.count(f'"{action}"'), 1, action)
        self.assertNotRegex(boot, r'"iam:\*"')
        for name in ("iot.tf", "lake.tf"):
            text = (TF_DIRS[0] / name).read_text()
            self.assertEqual(text.count("permissions_boundary = local.role_boundary_arn"), text.count('resource "aws_iam_role"'), name)
        self.assertIn("geoedge-stack-role-boundary", (TF_DIRS[0] / "locals.tf").read_text())

    def test_no_state_or_secrets_committed(self):
        for pattern in ("*.tfstate", "*.tfstate.*", "*.pem", "*.tfvars"):
            self.assertEqual(list((ROOT / "cloud").rglob(pattern)), [], pattern)


if __name__ == "__main__":
    unittest.main()
