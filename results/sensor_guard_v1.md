# Sensor guard, version 1: kept for the record (superseded)

**This is the result of the first design of the guard, before it was repaired. It failed G1 and G2.** The code that produced it is not in
the repository any more (it is replaced by the version in `include/geoedge/sensorguard.hpp`, whose results are in `results/sensor_guard.md`).
What differed in v1: no per-section handling of local effects (so the two edges of a damaged stretch looked like a sensor fault), a fixed
3-sigma goodness-of-fit gate (so correct culprits were reported as `unexplained`), and cleaning by dropping the culprit fiber for offset and
gain faults. See the deviation log in `docs/SENSOR_GUARD.md`. Seeds started at 1 here; v2 uses seeds from 10,000,001 up.

# Sensor guard: results

Protocol and hypotheses: `docs/SENSOR_GUARD.md` (written before this ran). Simulation only: Gaussian noise of 5 microstrain on
every gauge, the guard is told that figure, no real strain data. 90 frames per run, scale factor 1.00 on the run counts.
Rates are shown as `value (95% Wilson interval) n=runs`.

## Which faults can be seen at all

Swaps whose effect on the residual is exactly zero (n_a = n_b at every section) cannot be seen by any consistency check:

- fibers 3 and 4 swapped: **invisible**
- an offset on fiber 3 looks exactly like an offset on fiber 4 (same residual pattern): only a tie can be reported

## Calibration

400 healthy runs (seeds 1 to 400). The largest value of the statistic reached in each run: median 4.84, 99th percentile 8.54, maximum 9.28.
Alarm threshold used everywhere below: **T = 8.54** (the guard's default before calibration was 6).

## A and B: nothing wrong, and damage without a sensor fault

| scenario | guard raises a flag | damage alarm (healthy rod) or damage found within 50 mm (damaged rod), unguarded | same, guarded | mean tip error unguarded / guarded [mm] |
|---|---|---|---|---|
| A healthy rod | 1.5% (1 to 4) n=200 | false damage alarm 0.0% (0 to 2) n=200 | false damage alarm 0.0% (0 to 2) n=200 | 0.048 / 0.045 |
| B 30% loss at 350 mm | 88.0% (83 to 92) n=200 | 100.0% (98 to 100) n=200 | 100.0% (98 to 100) n=200 | 0.048 / 0.046 |

## C: one sensor fault on a healthy rod (40 runs per row)

"Right fiber named" means: flagged, status `identified`, and the best hypothesis is exactly the injected fault.

| injected fault | flag raised | right culprit named (of flagged) | median frames to flag | tip error mm: unguarded / guarded / healthy |
|---|---|---|---|---|
| fibers 0 and 1 swapped | 100.0% (91 to 100) n=40 | 40.0% (26 to 55) n=40 | 2 | 145.45 / 50.54 / 0.05 |
| fibers 0 and 2 swapped | 100.0% (91 to 100) n=40 | 32.5% (20 to 48) n=40 | 2 | 144.92 / 45.92 / 0.05 |
| fibers 0 and 3 swapped | 100.0% (91 to 100) n=40 | 50.0% (35 to 65) n=40 | 2 | 52.68 / 22.21 / 0.05 |
| fibers 0 and 4 swapped | 100.0% (91 to 100) n=40 | 47.5% (33 to 63) n=40 | 2 | 56.82 / 22.83 / 0.05 |
| fibers 1 and 2 swapped | 100.0% (91 to 100) n=40 | 37.5% (24 to 53) n=40 | 2 | 140.71 / 56.38 / 0.05 |
| fibers 1 and 3 swapped | 100.0% (91 to 100) n=40 | 47.5% (33 to 63) n=40 | 2 | 46.16 / 20.55 / 0.05 |
| fibers 1 and 4 swapped | 100.0% (91 to 100) n=40 | 47.5% (33 to 63) n=40 | 2 | 45.14 / 23.85 / 0.05 |
| fibers 2 and 3 swapped | 100.0% (91 to 100) n=40 | 35.0% (22 to 50) n=40 | 2 | 52.16 / 22.18 / 0.05 |
| fibers 2 and 4 swapped | 100.0% (91 to 100) n=40 | 45.0% (31 to 60) n=40 | 2 | 52.18 / 18.72 / 0.05 |
| fibers 3 and 4 swapped | 0.0% (0 to 9) n=40 | n/a | nan | 6.31 / 6.31 / 0.05 |
| fiber 0 dead | 100.0% (91 to 100) n=40 | 100.0% (91 to 100) n=40 | 2 | 55.12 / 1.41 / 0.05 |
| fiber 1 dead | 100.0% (91 to 100) n=40 | 100.0% (91 to 100) n=40 | 2 | 45.16 / 2.83 / 0.05 |
| fiber 2 dead | 100.0% (91 to 100) n=40 | 100.0% (91 to 100) n=40 | 2 | 48.45 / 1.39 / 0.05 |
| fiber 3 dead | 100.0% (91 to 100) n=40 | 100.0% (91 to 100) n=40 | 2 | 3.14 / 0.19 / 0.05 |
| fiber 4 dead | 100.0% (91 to 100) n=40 | 100.0% (91 to 100) n=40 | 2 | 0.05 / 0.18 / 0.05 |
| fiber 0 offset +20 sigma | 100.0% (91 to 100) n=40 | 37.5% (24 to 53) n=40 | 2 | 4.16 / 2.05 / 0.05 |
| fiber 1 offset +20 sigma | 100.0% (91 to 100) n=40 | 50.0% (35 to 65) n=40 | 2 | 3.99 / 1.69 / 0.05 |
| fiber 2 offset +20 sigma | 100.0% (91 to 100) n=40 | 42.5% (29 to 58) n=40 | 2 | 4.34 / 1.76 / 0.05 |
| fiber 3 offset +20 sigma | 100.0% (91 to 100) n=40 | 0.0% (0 to 9) n=40 | 2 | 0.89 / 0.44 / 0.05 |
| fiber 4 offset +20 sigma | 100.0% (91 to 100) n=40 | 0.0% (0 to 9) n=40 | 2 | 0.05 / 0.45 / 0.05 |
| fiber 0 gain 0.8 | 100.0% (91 to 100) n=40 | 100.0% (91 to 100) n=40 | 2 | 11.05 / 0.36 / 0.05 |
| fiber 1 gain 0.8 | 100.0% (91 to 100) n=40 | 100.0% (91 to 100) n=40 | 2 | 8.95 / 0.58 / 0.05 |
| fiber 2 gain 0.8 | 100.0% (91 to 100) n=40 | 100.0% (91 to 100) n=40 | 2 | 9.76 / 0.67 / 0.05 |
| fiber 3 gain 0.8 | 100.0% (91 to 100) n=40 | 100.0% (91 to 100) n=40 | 2 | 0.64 / 0.07 / 0.05 |
| fiber 4 gain 0.8 | 100.0% (91 to 100) n=40 | 100.0% (91 to 100) n=40 | 2 | 0.05 / 0.07 / 0.05 |

Pooled: visible swaps (9 pairs) flagged in 100.0% (99 to 100) n=360, pair named in 42.5% (37 to 48) n=360 of the flagged.
The invisible swap (fibers 3 and 4) was flagged in 0.0% (0 to 9) n=40.
Single-fiber faults, culprit named in: offsets 26.0% (20 to 32) n=200; dead 100.0% (98 to 100) n=200; gain 100.0% (98 to 100) n=200; all three pooled 75.3% (72 to 79) n=600.
The section-level study (`results/fifth_fiber.md`, H3) named the fiber in 21 to 44 % of the cases it flagged; chance is 20 %.

### Is the confidence honest? (C, flagged runs)

| confidence bin | runs | mean confidence | fraction right |
|---|---|---|---|
| 0.5 to 0.6 | 80 | 0.500 | 0.512 |
| 0.9 to 1.0 | 880 | 0.996 | 1.000 |

Expected calibration error (10 bins): **0.005** over 960 flagged runs.

## D: a sensor fault and damage together (100 runs per row)

With damage: damage found within 50 mm of 350 mm. On a healthy rod: any damage alarm is false. Three pipelines on the same data.

| scenario | flag raised | unguarded | guarded | healthy-data reference | tip error mm: unguarded / guarded / healthy |
|---|---|---|---|---|---|
| fibers 0 and 1 swapped, 30% damage | 100.0% (96 to 100) n=100 | 100.0% (96 to 100) n=100 | 100.0% (96 to 100) n=100 | 100.0% (96 to 100) n=100 | 150.91 / 125.41 / 0.05 |
| fibers 0 and 1 swapped, healthy rod | 100.0% (96 to 100) n=100 | 3.0% (1 to 8) n=100 | 0.0% (0 to 4) n=100 | 0.0% (0 to 4) n=100 | 146.00 / 58.19 / 0.05 |
| fiber 2 dead, 30% damage | 100.0% (96 to 100) n=100 | 100.0% (96 to 100) n=100 | 100.0% (96 to 100) n=100 | 100.0% (96 to 100) n=100 | 50.10 / 1.45 / 0.05 |
| fiber 2 offset +20 sigma, 30% damage | 100.0% (96 to 100) n=100 | 100.0% (96 to 100) n=100 | 100.0% (96 to 100) n=100 | 100.0% (96 to 100) n=100 | 4.35 / 3.31 / 0.05 |
| fiber 2 gain 0.8, 30% damage | 100.0% (96 to 100) n=100 | 100.0% (96 to 100) n=100 | 100.0% (96 to 100) n=100 | 100.0% (96 to 100) n=100 | 10.12 / 0.67 / 0.05 |
| fiber 2 dead, healthy rod | 100.0% (96 to 100) n=100 | 12.0% (7 to 20) n=100 | 0.0% (0 to 4) n=100 | 0.0% (0 to 4) n=100 | 48.40 / 1.36 / 0.05 |
| fiber 2 gain 0.8, healthy rod | 100.0% (96 to 100) n=100 | 0.0% (0 to 4) n=100 | 0.0% (0 to 4) n=100 | 0.0% (0 to 4) n=100 | 9.65 / 0.68 / 0.05 |

## E: faults that are not in the hypothesis set (40 runs per fiber and kind, 5 fibers)

Nothing here has a right answer in the guard's vocabulary. What matters is whether it admits that. `identified` is a confident culprit and is wrong by construction.

| fault | flag raised | status at the end: identified | ambiguous | unexplained | healthy |
|---|---|---|---|---|---|
| noise x10 | 100.0% (98 to 100) n=200 | 0.0% (0 to 2) n=200 | 0.0% (0 to 2) n=200 | 100.0% (98 to 100) n=200 | 0.0% (0 to 2) n=200 |
| drift to +20 sigma at the tip | 100.0% (98 to 100) n=200 | 0.0% (0 to 2) n=200 | 0.0% (0 to 2) n=200 | 100.0% (98 to 100) n=200 | 0.0% (0 to 2) n=200 |
| gain 0.8 over 300 to 380 mm | 100.0% (98 to 100) n=200 | 0.0% (0 to 2) n=200 | 0.0% (0 to 2) n=200 | 100.0% (98 to 100) n=200 | 0.0% (0 to 2) n=200 |

Of all flagged runs in E, a confident (wrong) culprit was named in 0.0% (0 to 1) n=600.

## F: the sensors are fine but the believed geometry is wrong (30% damage, 100 runs per row)

| believed geometry | flag raised | status at the end (identified / ambiguous / unexplained) | damage found: unguarded | guarded | tip error mm: unguarded / guarded |
|---|---|---|---|---|---|
| bundle clocked +10 deg | 95.0% (89 to 98) n=100 | 0% / 0% / 68% | 100.0% (96 to 100) n=100 | 100.0% (96 to 100) n=100 | 20.87 / 20.87 |
| one fiber off +10 deg | 100.0% (96 to 100) n=100 | 0% / 0% / 100% | 100.0% (96 to 100) n=100 | 100.0% (96 to 100) n=100 | 8.06 / 7.45 |
| fiber radius +10% | 100.0% (96 to 100) n=100 | 0% / 0% / 100% | 100.0% (96 to 100) n=100 | 100.0% (96 to 100) n=100 | 10.95 / 10.62 |

## Cost

The guard (update plus cleaning, 64 sections) took 1 microseconds per frame on average over 3400 runs on this machine (-O2, one thread, includes timer overhead).

## Verdicts (computed from the rules in the protocol)

| hypothesis | verdict | numbers |
|---|---|---|
| G1 | **not supported** | damage alone raised the flag in 88.0% (83 to 92) n=200; limit 2%: NOT met |
| G6 | supported | healthy tip error guarded 0.045 mm vs unguarded 0.048 mm; damage found guarded 100.0% vs unguarded 100.0% (allowed: guarded >= unguarded - 5 points) |
| G2 | **not supported** | nine visible swaps flagged 100.0% (need 90), pair named 42.5% of flagged (need 80); the invisible swap (3,4) flagged 0.0% |
| G3 | supported | culprit named in 75.3% of flagged single-fiber faults (need 60); offsets 26.0%, dead 100.0%, gain 100.0% |
| G4 | supported | expected calibration error 0.005 over 960 runs (limit 0.10) |
| G5 | supported | swap + damage: guarded finds it in 100.0% (need 80; unguarded 100.0%); swap + healthy rod: guarded false alarm 0.0% (limit 10; unguarded 3.0%) |
| G7 | reported | reported above (E and F): not pass or fail. In E a confident culprit was named in 0.0% (0 to 1) n=600 of the flagged runs |

## Limits

- The simulator and the guard share the same physics, noise model and the same noise figure; real strain data would have neither a perfect model nor Gaussian noise. These numbers are an upper bound.
- One fault at a time. Two simultaneous faults are outside the hypothesis set.
- The threshold was calibrated on 400 healthy runs; its own uncertainty is roughly the 1 % false-alarm rate times the width of the tail, and is not propagated.
- Fibers 3 and 4: a swap of the two is invisible and offsets on them cannot be told apart (see the top of this file).
