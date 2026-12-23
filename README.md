# GeoEdge: from fiber strain to a live 3D structural mesh

A software-only C++17 system. Simulated strain from four optical fibers on a rod
is turned into the rod's 3D shape, and local stiffness damage is located, live.
It is applied to two aircraft-style structures (a CFRP drone arm with motor vibration and a
tapered, swept wing), compared with a small neural detector, given error bars and a load filter,
run as a two-thread streaming pipeline, and used to project remaining life.
The C++ core has no third-party libraries and no heap allocation in the per-frame path.
Python (PyTorch) is used only to train the neural detector and to analyse results.
Everything above is simulation except the one real-data analysis described under "Real data".

**Live demo: <https://ritik7nehra.github.io/GeoEdge/>**: the same C++ compiled to WebAssembly, running in your browser, simulated data
(`docs/HOSTING.md`).

![viewer](docs/viewer.png)

## Run it (macOS or Linux)

```sh
xcode-select --install      # macOS, once, if you have no compiler
make                        # builds build/geoedge and build/tests
make test
./build/geoedge serve       # then open http://127.0.0.1:8080
```

| command | what it does |
|---|---|
| `geoedge serve [port]` | live 3D viewer and dashboard: load, damage, noise, geometry-error controls, health banner, telemetry, alerts, and sensor-fault injection (`docs/DASHBOARD.md`) |
| `geoedge compare` | effect of each geometry error, saved to `results/` |
| `geoedge sweep` | where damage detection works and fails, saved to `results/` |
| `geoedge bench` | latency, allocations, memory, memory layout, saved to `results/` |
| `geoedge aero` | drone arm and tapered swept wing: geometry errors, detection sweeps, limits of the known-stiffness assumption (`results/aero.md`) |
| `geoedge loadkf` | tip-pose error bars checked by Monte Carlo, and a Kalman filter on the applied load (`results/load_filter.md`) |
| `geoedge pipeline [s] [model]` | producer + consumer threads with a lock-free ring buffer: latency and jitter at 500 Hz (`results/pipeline.md`) |
| `geoedge emit [options]` | one simulated device writing JSON telemetry lines; the building block of the cloud layer (`docs/CLOUD.md`) |
| `geoedge dataset ...`, `geoedge fatigue ...`, `geoedge nn ...` | simulated training data, simulated damage growth, and the exported network run in C++ float32 / int8 |
| `geoedge record \| geoedge stream` | the pipeline fed by CSV, with no simulator behind it |
| `geoedge export beam.obj` | the reconstructed mesh |

`make sensor-guard`, `make guard-stream` (about 10 minutes), `make heldout-eval` (about 40 s) and `make analytics` regenerate `results/sensor_guard.md`,
`results/guard_stream.md`, `results/heldout_eval.md` and `results/analytics.{md,html}`; `make cloud-test` and `make ml-test` run the Python tests.
`make sanitize` runs the tests under AddressSanitizer and UBSan. `make fast` builds `build/geoedge_fast` with `-O3`
(optionally `ARCH="-march=native"`) and `make fast-bench` benchmarks it.

Python side (needs `torch`, `numpy`, `pandas`): `ml/train.py` trains the networks, `ml/export_nn.py` writes
`models/*.gemodel`, `ml/compare_models.py` compares four network variants, `ml/remaining_life.py` fits damage growth, `ml/real_fbg.py` runs the Mendeley FBG impact analysis.

## The chain

```
strain (64 segments x 4 fibers)
  -> 4x4 solve per segment       common strain, bend x, bend y, twist
  -> product of SE(3) steps      position and orientation along the rod
  -> tube mesh                   1040 vertices, 2048 triangles
  -> robust load fit (6 unknowns) -> healthy curvature prediction
  -> measured / predicted        stiffness loss and its location
```

### Fibers
Three straight fibers at offset (x, y) read `c + kx*y - ky*x`. Straight fibers do
not see twist to first order, so a fourth fiber is wound as a helix (one turn per
100 mm) and reads `c + (kx*y(s) - ky*x(s) + r^2*alpha*kz) / (1 + (r*alpha)^2)`.
The common term `c` is treated as temperature. Each gauge averages over its
segment, which matters for the helix.

### Shape on SO(3)
Orientations are rotations, and rotations do not commute, so they cannot be added
like vectors. Each segment has constant curvature and twist, which gives an exact step:

```
R[k+1] = R[k] exp(phi)           phi = h * (kx, ky, kz)
p[k+1] = p[k] + h R[k] J(phi) e3   J = left Jacobian of SO(3)
```

### Damage, without a healthy recording
With a force F and moment M at the tip, the internal moment at p is
`M + (p_tip - p) x F`. A healthy section therefore has
`kappa = K0^-1 R^T [M + (p_tip - p) x F]`, linear in (F, M). These six numbers are
fitted by reweighted least squares. Segments that bend more than predicted have
lost stiffness. Evidence is accumulated across frames and load directions.

## Results

Full tables are in `results/`. All numbers are **simulation**, and the timing was
measured on a shared cloud Linux x86 machine. Run `make results` to get your own. `make bench-local` re-measures the
benchmark and the 500 Hz pipeline on the machine you are on and writes `docs/evidence/benchmarks-local.md` without touching
`results/`; the figures there (a laptop with 12 hardware threads, one run) differ a lot from the cloud-VM ones below, mostly in
the tails, so quote the file that matches the machine you name.

- **Correct geometry:** tip error about 0.05 mm on a 1 m rod at 5 microstrain noise;
  30 % stiffness loss located within a few mm.
- **A confident detector does not prove a correct shape.** With two fibers swapped
  the tip is about 155 mm wrong on average, yet damage is still reported 3 mm from
  the true place. Errors that are uniform along the rod are largely absorbed by the
  fitted load.
- **Curved space, honestly:** adding rotations as flat vectors costs nothing for
  planar bending, about 1 mm at 5 Nm of torque and 8 mm at 30 Nm.
- **Twist earns its fiber near the free end.** At 200 microstrain noise, damage at
  930 mm is found in 40/40 trials with tip torque and 2/40 with bending only.
- **Weak point:** a fiber reading wrong over a short length is either unnoticed or,
  when it reads high, sometimes reported as damage (up to 20/40).
- **Timing:** typically 40 to 55 microseconds per frame, worst case near 1 ms on a
  general-purpose OS, zero heap allocations.
- **Memory layout depends on the compiler.** At `-O2` array-of-structs is faster
  (GCC vectorizes neither loop). At `-O3` struct-of-arrays wins at small sizes.
  Try `make clean && make CXXFLAGS=-O3 && ./build/geoedge bench`.

### Drone arm and wing (all simulation; `results/aero.md`, `results/learned_vs_physics_arm.*`, `results/load_filter.md`, `results/remaining_life_sim.*`, `results/pipeline.md`)

- **Platforms.** Arm: 0.30 m hollow CFRP tube, 55 Hz first mode, 100 Hz motor imbalance, thrust steps and gusts.
  Wing: 1.2 m, stiffness tapering to 35 % (EI) and 45 % (GJ), bend-twist coupling, elliptical lift and a
  moving load factor. Quasi-static physics, a round spar section; not a certified aeroelastic model.
- **Wing detector needs three things:** the stiffness profile, the bend-twist coupling and a distributed-load
  model. With the true profile: 0/20 false alarms, 20/20 found. Without the distributed-load model: 8/20 false
  alarms. With a flat stiffness profile: 16/20 false alarms. A 15 % error in the taper was tolerated (0/20).
- **Swapped fibers break everything.** On the arm, swapped fibers move the damage estimate 157 mm and give
  5/5 false alarms with the physics detector, and neither trained network detects damage either (AUC 0.49 and 0.55).
- **Learned vs physics (arm).** On the nominal layout: AUC physics 1.000, curvature net 0.999, raw-strain net 0.994.
  With one fiber's angle off by 10 degrees or a 10 % radius error (a whole bundle clocked by 10 degrees hurt none of them), the physics detector's fixed alarm threshold gives
  69 % and 36 % false alarms, while the nets stay at 2.5 to 4 %. Both were trained and tested on the same simulator,
  so this says the nets are less sensitive to *these* simulated layout errors, not that they would be on hardware.
- **C++ inference.** float32 matches PyTorch to about 1e-5. int8 changes AUC by at most 0.002 and is **not faster** here
  (it is 4x smaller). About 30 microseconds per frame at `-O2`, about 10 (float32) and 23 (int8) at `-O3 -march=native`
  on the build machine's cloud CPU.
- **Error bars.** First-order tip-pose standard deviations agree with 3000-repeat Monte Carlo on the arm and for
  position on the wing. They **underestimate** the wing's twist-axis orientation (0.30 vs 0.44 mrad).
- **Load Kalman filter (arm).** Without vibration it roughly halves the load error (e.g. force y 0.38 to 0.13 N) but its
  error bars under-cover force y (63 % inside a nominal 95 %). With 100 Hz motor vibration its RMSE still improves (force y 0.38 to 0.19 N, after I retuned the process noise on this same
  simulation) but the force y bars cover only 44 %. The per-frame fit's bars
  are better calibrated (97 to 98 %). Use the filter for smoothing, not for error bars.
- **Remaining life (simulated arms, exponential damage growth).** After 100 flight hours the median error in remaining
  life is 0.9 h on 40 h left. A model that treats the detector's errors as independent gives intervals that are far too
  narrow; modelling a shared per-arm bias fixes most of that (90 % intervals contain the truth for 96 % of 68 arms at 100 h,
  92 % of 26 arms at 150 h, and are very wide at 50 h). The growth law is the one used to generate the data, so this
  checks the statistics, not the physics of real fatigue.
- **Better models? Not really (`results/model_comparison.md`).** A 3x wider net and training on mixed layout errors
  left nominal AUC at 0.998 to 0.999 for all four variants; the one-fibre-off case improved a little (small net 0.9964 to
  0.9998), nominal false alarms did not. Swapped fibers stay undetected by all four (AUC 0.48 to 0.55, 0 % detected).
  The shipped net stays the small one. The fix for swapped fibers is a fifth fiber or a consistency check, not capacity.
- **Faster, not different.** Detection is about 30 % cheaper per frame because each segment's normal-equation terms
  are formed once per frame and only re-weighted in the six IRLS passes (same answers: the 6807 checks still pass).
  Single thread, 64 segments, p50 on the build VM: whole frame 52 to 43 us at `-O2`, 39 us at `-O3`
  (`make fast`; `results/benchmark.md`, `results/benchmark_O3.md`). `make fast ARCH="-march=native"` is an option on
  your own machine (on Apple silicon `ARCH="-mcpu=native"`); measure before trusting it.
  The edge pipeline now also reports consumer CPU: a spinning consumer takes one core (0.99); with a short backoff
  it takes 0.31 core and the median latency rises from about 65 to about 180 us.
- **Pipeline (2 vCPU shared cloud VM).** At 500 Hz, no frame dropped, no heap allocation, median work 66 to 80 microseconds
  per frame including the network, p99 latency about 0.25 to 0.4 ms, but p99.9 about 1.8 to 2.5 ms and a maximum near 5 ms
  from the scheduler. A consumer thread that spins takes a full core. Run it on your own machine.

## Cloud layer (simulated fleet on AWS; `docs/CLOUD.md`)

A fleet simulator starts many virtual devices (the same C++ reconstruction and detection) and publishes their telemetry over
MQTT. Terraform describes the AWS side: IoT Core with a per-device policy; a cold path (Firehose to Parquet in S3, Glue,
Athena); a hot path (IoT rule, SQS with a dead-letter queue, a Lambda that keeps one open alert per device in DynamoDB, an
IAM-authorised HTTP API); IAM with a permissions boundary; a budget, alarms and a dashboard. Prometheus and Grafana for the
fleet, Kubernetes manifests for `kind`, and GitHub Actions workflows (`.github/workflows/`)
complete it. The devices are simulated; **nothing has been deployed to AWS**.

| Component | Status | Evidence |
|---|---|---|
| C++ code (9387 checks), sanitizers, warnings as errors | **Verified** (run) | `docs/evidence/local-checks.md` |
| Hostile input: the model-file loader and the viewer query parser, against broken and randomly damaged input under ASan/UBSan. Found and fixed a buffer overflow and an integer overflow | **Verified** (run on the Mac, not yet in CI) | `docs/HARDENING.md` |
| Telemetry schema contract (emit, Glue, IoT rules) | **Verified** (test) | `cloud/tests/test_contract.py` |
| Alert lifecycle: 20 damaging messages give 1 alert and 1 e-mail | **Verified against fakes**; not DynamoDB, not AWS | `cloud/tests/test_alertstore.py`, `scripts/drills/alert_storm.py`, `docs/ALERTS.md` |
| Terraform: fmt, validate, plan-time tests | **Verified** locally (OpenTofu, mocked provider) | `docs/evidence/local-checks.md` |
| Terraform plan / apply, IoT, Firehose, Lambda, API on AWS | **Not run** | `docs/CLOUD.md` status table |
| Docker image, kind, compose, Grafana | **Run in GitHub Actions, not on this Mac**: the image builds and runs, and the broker, the fleet and a 20-device backfill start on a throwaway kind cluster and pass the smoke test. `docker compose` with Prometheus and Grafana runs in CI too (`geoedge-compose`): telemetry reaches the broker, Prometheus scrapes the fleet and loads all 4 alerts, Grafana provisions the dashboard and runs all 7 panel queries, and `DeviceReportsDamage` fires while the three failure alerts stay quiet. Prometheus rules are also checked with `promtool` | `Dockerfile`, `observability/`, `k8s/` |
| GitHub Actions workflows | **Run:** `geoedge-ci`, `geoedge-k8s`, `geoedge-compose` and `pages` pass on the latest commit (see the Actions tab). The first runs failed four ways, all fixed (`docs/KUBERNETES.md`). The deploy workflow is manual and has **not** run | `.github/workflows/*.yml` |
| Data-quality checks (`make data-quality`) | **Verified** on the local lake layout | `docs/DATA.md`, `cloud/tests/test_data_quality.py` |
| dbt models on a reproducible sample (24 devices, 3 days, injected duplicates, an outage, a fast clock, dropped and spoofed messages): 4 singular and the generic tests, 9 analyst questions, 13 cross-checks against an independent recomputation and the injected truth | **Run on SQLite, not on dbt or Athena**: the SQL is the same text, the engine is not; dbt and DuckDB are not installed here. Found that "keep the last arrival" makes the delivery delay measure the redelivery (p99 25 s against 2.7 s) | `docs/DATA.md`, `results/analytics.md`, `results/analytics.html`, `data/analytics/` |
| Iceberg compaction | **Written, not run** | `cloud/athena/compaction.sql` |
| Sensor guard: five fibers, one parity residual, 26 hypotheses; names the faulty fiber (dead, offset, gain, swap) with a confidence, corrects the readings, and says what it cannot see (a swap of the two helices) | **Simulation.** 24 of 24 visible faults named within 2 frames of a mid-stream onset; 0.02 % of 95,840 healthy moving-load frames flagged. Found and fixed an onset gap and a threshold that fails on streams (`docs/SENSOR_GUARD.md`) | `docs/SENSOR_GUARD.md`, `results/sensor_guard.md`, `results/guard_stream.md`, `tests/test_main.cpp` |
| ML held out of its training conditions, against the physics detector: precision, recall, false-alarm rate, calibration, inference time | **Run** (the numpy / PyTorch checks need those libraries, which are not installed on this Mac, so 3 of 34 ML tests skip here); simulated data only | `docs/ML_EVALUATION.md`, `results/heldout_eval.md`, `ml/tests/` |
| Dashboard: health banner, telemetry, alerts, 3D shape, fault injection, both backends | **Run** in a browser pane (native server and WebAssembly) and in 5 headless screenshots; not on a phone | `docs/DASHBOARD.md`, `docs/evidence/dashboard-session.md`, `docs/evidence/dashboard-*.png` |

Locally, `make fleet-demo` runs 20 devices, 5 with injected damage: all 5 found, no false alarm, median position error 0.8 mm
(simulation, one seed). Fault drills and what they showed: `docs/TROUBLESHOOTING.md`. A review of the cloud layer and a roadmap
toward cloud and DevOps roles: `docs/PORTFOLIO_PLAN.md`.

## Real data (Mendeley FBG impact data, run once)

`python3 ml/real_fbg.py 9gv36gk59k-1.zip real_fbg` (needs numpy, pandas, scipy). Outputs: `results/real_fbg_*.csv`, `results/real_fbg_index.png`.

The archive holds raw optical spectra (not the dataset's own damage index): five specimens (three flat panels with about 60 FBGs
each, two stringers with 12), a pristine recording and one to three recordings after successive impacts, 58 to 89 scans each.
The script finds each FBG peak, removes the wavelength shift common to all sensors, and takes the RMS of what is left.

- Held-out pristine scans give 0.4 to 0.8 pm RMS. Impact recordings give 14, 16 and 33 pm (FP1, impacts 1 to 3), 14 pm (FP2),
  8.5, 27 and 55 pm (FP3, impacts 2, 4, 6) and 3.5, 19, 17 pm (S1) and 1.4, 62, 63 pm (S2). Every impact recording is separable from
  held-out pristine scans (AUC 0.999 to 1.000, all detected at the 95th percentile of the pristine scans), so the ROC is saturated and
  uninformative about margins. The effect grows with impact number on FP1 and FP3, which is what accumulating damage would do.
- The first impact on S1 (3.5 pm) and S2 (1.4 pm) is barely above the pristine scatter: those would be the cases to worry about.
- **Caveats.** Pristine and post-impact files are different sessions (re-connection, tension and temperature may differ), and
  there is no undamaged control session, so the index mixes damage with anything that changed between sessions. Impact positions
  are not given, so localisation is untested. FP3 after impact 6 needed wavelength offsets of 1.7 and 0.76 nm (the other recordings
  needed 0.02 to 0.15 nm), so its peak matching is less certain. This tests damage *detection* on real sensors; these are not
  four-fiber shape-sensing data, so the shape reconstruction is still untested on real data. No classifier was trained on them
  (the index already separates everything, and one would only learn the session).
- Not run: the NASA CFRP fatigue data for remaining life (not attached). `ml/remaining_life.py` runs on simulated histories only.

## What the tests check

Answers that do not come from this code: a constant-curvature circle, `FL^3/3EI`,
`wL^4/8EI`, published large-deflection (elastica) values, second-order convergence,
zero allocations per frame, a beam-theory integral for the elliptical lift, the stiffness taper and coupling, the lock-free
ring buffer across two threads, the C++ network against PyTorch's output (float32 and int8), the heap-free forward pass, tip error
bars against Monte Carlo, the Kalman filter, and the arm and wing platforms (healthy: no alarm; 30 % loss: found in the right place;
wing: false alarms appear without the right profile), the sensor guard (healthy and faulty streams, the invisible swap, the onset restart) and the viewer's JSON for every fault and
hostile setting. 9387 checks pass plain, under ASan/UBSan, and with `-Werror`. The networks are checked only on the arm. The Python
scripts have tests (`make cloud-test`: 129, `make ml-test`: 34, 3 of which need numpy and PyTorch and skip on a Mac without them).

## Limitations

- Nothing here has touched real hardware. The simulator is finer than the
  reconstructor and uses the exact fiber length, but both assume the same kind of
  rod, so real accuracy would be far worse.
- The arm sees loads at the tip; the wing detector also fits a uniform and a linear distributed load. Self-weight is in
  the simulator but not in the arm detector.
- The healthy structure's stiffness profile (taper, coupling) must be known well; the wing results show what happens if not.
- The neural detectors were trained on one simulator. `docs/ML_EVALUATION.md` tests them on conditions held out of training (still the
  same simulator), not on other physics, other structures, or real data. The wing has no trained network.
- Damage growth uses an assumed exponential law; the Kalman filter is overconfident under vibration; int8 gives no speed-up.
- Latency and jitter were measured on a shared 2-vCPU Linux VM. ARM and float-only builds were not tried (no cross compiler).
- One damage region is reported. Losses under 10 % are ignored by design.
- Four fibers for four unknowns: no redundancy to expose a bad sensor. A fifth fiber gives one parity check, and the sensor guard
  (`docs/SENSOR_GUARD.md`) turns it into a named, corrected fault in simulation. What it cannot do: it is blind to a swap of the two
  helices and cannot tell a helix offset from the other helix's (both are structural, not tuning), a common temperature change is
  invisible to it, faults under about 10 microstrain are caught late or not at all, and a clocking of the whole bundle is a change of
  coordinates no consistency check sees. The unguarded detectors still miss or mis-locate damage when two fibers are swapped, and say nothing.
- The ROC numbers use the largest per-run score; the production alarm rule (z >= 6 and loss >= 10 %) is stricter, and the Python
  scoring averages 40 frames where the C++ `LearnedDetector` uses exponential pooling (0.95). Neither changes the ranking, but neither is the same number.
- Not hard real time, and nothing runs on neuromorphic hardware.
