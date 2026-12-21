# The five queries in cloud/athena/queries.sql as saved Athena queries, so they appear in the console's Saved queries list
# for this workgroup. The file stays the single source: it is split on ";" and "<db>" is replaced by the Glue database.

locals {
  athena_statements = [for s in split(";", file("${path.module}/../athena/queries.sql")) : trimspace(s) if length(regexall("SELECT", s)) > 0]
}

resource "aws_athena_named_query" "lake" {
  for_each    = { for i, q in local.athena_statements : format("q%d", i + 1) => replace(q, "<db>", aws_glue_catalog_database.lake.name) }
  name        = "${local.name}-${each.key}"
  description = "cloud/athena/queries.sql, query ${trimprefix(each.key, "q")}"
  workgroup   = aws_athena_workgroup.analytics.id
  database    = aws_glue_catalog_database.lake.name
  query       = each.value
}
