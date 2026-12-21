# The deploy role could create an administrator

**Found:** in review of the first version of the cloud layer, reading `cloud/terraform/bootstrap/main.tf`.

**Symptom (potential):** the GitHub deploy role was allowed `iam:CreateRole` and `iam:PutRolePolicy` on roles named `geoedge-*`
with no condition. A workflow run could create `geoedge-x`, give it `*:*`, and assume it: the documentation claimed the role was
"not administrator" but it could make one.

**Layer:** IAM.

**Fix:** a permissions boundary policy (`geoedge-stack-role-boundary`, made by the bootstrap module). The deploy role may create
or change a role only if it carries that boundary (`iam:PermissionsBoundary` condition), may pass roles only to the services the
stack uses, and is denied from removing the boundary or editing the policy. Every role in the stack sets the boundary.

**Prevention:** `cloud/tests/test_terraform_static.py` fails if a stack role lacks the boundary, if a role-writing action loses its
condition, or if a role is granted an action the boundary does not allow (`test_boundary_covers_what_each_stack_role_is_granted`;
checked by temporarily granting an extra action, which made it fail). It was **not** tested against IAM: the policy
simulator or a real apply would confirm the condition semantics. The deploy role is still broad inside the services it may use
(for example `s3:*` on every bucket in the account), so use a dedicated account.
