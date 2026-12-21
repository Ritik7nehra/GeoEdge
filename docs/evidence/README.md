# Evidence

Only things that were actually run belong here, with the output they produced.

- `local-checks.md` is written by `make evidence` (`scripts/collect_evidence.sh`): tool versions, the date, the git commit, and the
  real output of the C++ tests, the sanitizer run, the Python tests, the drills, the Lambda build, `terraform fmt`, `validate` and
  `test`. Re-run it on your own machine and commit your output; do not edit it by hand.
- `benchmarks-local.md` is written by `make bench-local` (`scripts/measure_local.sh`): the benchmark and the 500 Hz pipeline on
  the machine named in the file, one run each. The numbers in `results/` and the README timing paragraph are from a cloud VM.
- Nothing from AWS, Docker or Kubernetes is here, because none of it has been run. When it is, add one file per run (plan output,
  `apply` log, an Athena result, the denied-publish log line, a workflow run URL) and update the status table in `docs/CLOUD.md`
  in the same change. Blur AWS account ids in screenshots.
