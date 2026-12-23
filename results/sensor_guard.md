# Sensor guard: results

Protocol and hypotheses: `docs/SENSOR_GUARD.md` (written before this ran). Simulation only: Gaussian noise of 5 microstrain on
every gauge, the guard is told that figure, no real strain data. 90 frames per run, scale factor 1.00 on the run counts.
Rates are shown as `value (95% Wilson interval) n=runs`.

## Which faults can be seen at all

Swaps whose effect on the residual is exactly zero (n_a = n_b at every section) cannot be seen by any consistency check:

- fibers 3 and 4 swapped: **invisible**
- an offset on fiber 3 looks exactly like an offset on fiber 4 (same residual pattern): only a tie can be reported

## Calibration

400 healthy runs (seeds 10000001 and up). The largest value of the statistic reached in each run: median 4.89, 99th percentile 7.80, maximum 8.61.
Alarm threshold used everywhere below: **T = 7.80** (the guard's default before calibration was 6).

## A and B: nothing wrong, and damage without a sensor fault

| scenario | guard raises a flag | damage alarm (healthy rod) or damage found within 50 mm (damaged rod), unguarded | same, guarded | mean tip error unguarded / guarded [mm] |
|---|---|---|---|---|
| A healthy rod | 2.0% (1 to 5) n=200 | false damage alarm 0.0% (0 to 2) n=200 | false damage alarm 0.0% (0 to 2) n=200 | 0.048 / 0.045 |
| B 30% loss at 350 mm | 2.5% (1 to 6) n=200 | 100.0% (98 to 100) n=200 | 100.0% (98 to 100) n=200 | 0.048 / 0.046 |

Sections set aside as a local effect at the end of a run (of 64): healthy rod 0.23 on average, damaged rod 2.35.

## C: one sensor fault on a healthy rod (40 runs per row)

"Right fiber named" means: flagged, status `identified`, and the best hypothesis is exactly the injected fault.

| injected fault | flag raised | right culprit named (of flagged) | median frames to flag | tip error mm: unguarded / guarded / healthy |
|---|---|---|---|---|
| fibers 0 and 1 swapped | 100.0% (91 to 100) n=40 | 100.0% (91 to 100) n=40 | 2 | 144.97 / 2.84 / 0.05 |
| fibers 0 and 2 swapped | 100.0% (91 to 100) n=40 | 100.0% (91 to 100) n=40 | 2 | 143.65 / 3.12 / 0.05 |
| fibers 0 and 3 swapped | 100.0% (91 to 100) n=40 | 100.0% (91 to 100) n=40 | 2 | 54.59 / 1.35 / 0.05 |
| fibers 0 and 4 swapped | 100.0% (91 to 100) n=40 | 100.0% (91 to 100) n=40 | 2 | 56.64 / 1.55 / 0.05 |
| fibers 1 and 2 swapped | 100.0% (91 to 100) n=40 | 100.0% (91 to 100) n=40 | 2 | 140.13 / 3.16 / 0.05 |
| fibers 1 and 3 swapped | 100.0% (91 to 100) n=40 | 100.0% (91 to 100) n=40 | 2 | 44.01 / 1.31 / 0.05 |
| fibers 1 and 4 swapped | 100.0% (91 to 100) n=40 | 100.0% (91 to 100) n=40 | 2 | 45.01 / 1.14 / 0.05 |
| fibers 2 and 3 swapped | 100.0% (91 to 100) n=40 | 100.0% (91 to 100) n=40 | 2 | 54.51 / 1.21 / 0.05 |
| fibers 2 and 4 swapped | 100.0% (91 to 100) n=40 | 100.0% (91 to 100) n=40 | 2 | 51.73 / 1.27 / 0.05 |
| fibers 3 and 4 swapped | 2.5% (0 to 13) n=40 | 0.0% (0 to 79) n=1 | 68 | 6.17 / 6.17 / 0.05 |
| fiber 0 dead | 100.0% (91 to 100) n=40 | 100.0% (91 to 100) n=40 | 2 | 55.17 / 1.28 / 0.05 |
| fiber 1 dead | 100.0% (91 to 100) n=40 | 100.0% (91 to 100) n=40 | 2 | 44.99 / 2.08 / 0.05 |
| fiber 2 dead | 100.0% (91 to 100) n=40 | 100.0% (91 to 100) n=40 | 2 | 48.11 / 1.36 / 0.05 |
| fiber 3 dead | 100.0% (91 to 100) n=40 | 100.0% (91 to 100) n=40 | 2 | 3.17 / 0.17 / 0.05 |
| fiber 4 dead | 100.0% (91 to 100) n=40 | 100.0% (91 to 100) n=40 | 2 | 0.05 / 0.20 / 0.05 |
| fiber 0 offset +20 sigma | 100.0% (91 to 100) n=40 | 100.0% (91 to 100) n=40 | 2 | 4.16 / 0.14 / 0.05 |
| fiber 1 offset +20 sigma | 100.0% (91 to 100) n=40 | 100.0% (91 to 100) n=40 | 2 | 3.99 / 0.12 / 0.05 |
| fiber 2 offset +20 sigma | 100.0% (91 to 100) n=40 | 100.0% (91 to 100) n=40 | 2 | 4.34 / 0.13 / 0.05 |
| fiber 3 offset +20 sigma | 100.0% (91 to 100) n=40 | 0.0% (0 to 9) n=40 | 2 | 0.89 / 0.44 / 0.05 |
| fiber 4 offset +20 sigma | 100.0% (91 to 100) n=40 | 0.0% (0 to 9) n=40 | 2 | 0.05 / 0.45 / 0.05 |
| fiber 0 gain 0.8 | 100.0% (91 to 100) n=40 | 100.0% (91 to 100) n=40 | 2 | 11.09 / 0.27 / 0.05 |
| fiber 1 gain 0.8 | 100.0% (91 to 100) n=40 | 100.0% (91 to 100) n=40 | 2 | 9.12 / 0.24 / 0.05 |
| fiber 2 gain 0.8 | 100.0% (91 to 100) n=40 | 100.0% (91 to 100) n=40 | 2 | 9.69 / 0.26 / 0.05 |
| fiber 3 gain 0.8 | 100.0% (91 to 100) n=40 | 100.0% (91 to 100) n=40 | 2 | 0.64 / 0.07 / 0.05 |
| fiber 4 gain 0.8 | 100.0% (91 to 100) n=40 | 100.0% (91 to 100) n=40 | 2 | 0.05 / 0.07 / 0.05 |

Pooled: visible swaps (9 pairs) flagged in 100.0% (99 to 100) n=360, pair named in 100.0% (99 to 100) n=360 of the flagged.
The invisible swap (fibers 3 and 4) was flagged in 2.5% (0 to 13) n=40.
Single-fiber faults, culprit named in: offsets 60.0% (53 to 67) n=200; dead 100.0% (98 to 100) n=200; gain 100.0% (98 to 100) n=200; all three pooled 86.7% (84 to 89) n=600.
The section-level study (`results/fifth_fiber.md`, H3) named the fiber in 21 to 44 % of the cases it flagged; chance is 20 %.

### Is the confidence honest? (C, flagged runs)

| confidence bin | runs | mean confidence | fraction right |
|---|---|---|---|
| 0.0 to 0.1 | 1 | 0.000 | 0.000 |
| 0.5 to 0.6 | 80 | 0.500 | 0.550 |
| 0.9 to 1.0 | 880 | 1.000 | 1.000 |

Expected calibration error (10 bins): **0.004** over 961 flagged runs.

## D: a sensor fault and damage together (100 runs per row)

With damage: damage found within 50 mm of 350 mm. On a healthy rod: any damage alarm is false. Three pipelines on the same data.

| scenario | flag raised | unguarded | guarded | healthy-data reference | tip error mm: unguarded / guarded / healthy |
|---|---|---|---|---|---|
| fibers 0 and 1 swapped, 30% damage | 100.0% (96 to 100) n=100 | 100.0% (96 to 100) n=100 | 100.0% (96 to 100) n=100 | 100.0% (96 to 100) n=100 | 151.81 / 3.05 / 0.05 |
| fibers 0 and 1 swapped, healthy rod | 100.0% (96 to 100) n=100 | 2.0% (1 to 7) n=100 | 0.0% (0 to 4) n=100 | 0.0% (0 to 4) n=100 | 145.33 / 3.41 / 0.05 |
| fiber 2 dead, 30% damage | 100.0% (96 to 100) n=100 | 100.0% (96 to 100) n=100 | 100.0% (96 to 100) n=100 | 100.0% (96 to 100) n=100 | 50.05 / 1.45 / 0.05 |
| fiber 2 offset +20 sigma, 30% damage | 100.0% (96 to 100) n=100 | 100.0% (96 to 100) n=100 | 100.0% (96 to 100) n=100 | 100.0% (96 to 100) n=100 | 4.35 / 0.13 / 0.05 |
| fiber 2 gain 0.8, 30% damage | 100.0% (96 to 100) n=100 | 100.0% (96 to 100) n=100 | 100.0% (96 to 100) n=100 | 100.0% (96 to 100) n=100 | 10.03 / 0.26 / 0.05 |
| fiber 2 dead, healthy rod | 100.0% (96 to 100) n=100 | 16.0% (10 to 24) n=100 | 0.0% (0 to 4) n=100 | 0.0% (0 to 4) n=100 | 48.15 / 1.48 / 0.05 |
| fiber 2 gain 0.8, healthy rod | 100.0% (96 to 100) n=100 | 0.0% (0 to 4) n=100 | 0.0% (0 to 4) n=100 | 0.0% (0 to 4) n=100 | 9.60 / 0.24 / 0.05 |

## E: faults that are not in the hypothesis set (40 runs per fiber and kind, 5 fibers)

Nothing here has a right answer in the guard's vocabulary. What matters is whether it admits that. `identified` is a confident culprit and is wrong by construction.

| fault | flag raised | status at the end: identified | ambiguous | unexplained | healthy |
|---|---|---|---|---|---|
| noise x10 | 100.0% (98 to 100) n=200 | 0.0% (0 to 2) n=200 | 0.0% (0 to 2) n=200 | 100.0% (98 to 100) n=200 | 0.0% (0 to 2) n=200 |
| drift to +20 sigma at the tip | 100.0% (98 to 100) n=200 | 0.0% (0 to 2) n=200 | 0.0% (0 to 2) n=200 | 100.0% (98 to 100) n=200 | 0.0% (0 to 2) n=200 |
| gain 0.8 over 300 to 380 mm | 1.0% (0 to 4) n=200 | 0.0% (0 to 2) n=200 | 0.0% (0 to 2) n=200 | 0.0% (0 to 2) n=200 | 100.0% (98 to 100) n=200 |

Of all flagged runs in E, a confident (wrong) culprit was named in 0.0% (0 to 1) n=402.

## F: the sensors are fine but the believed geometry is wrong (30% damage, 100 runs per row)

| believed geometry | flag raised | status at the end (identified / ambiguous / unexplained) | damage found: unguarded | guarded | tip error mm: unguarded / guarded |
|---|---|---|---|---|---|
| bundle clocked +10 deg | 2.0% (1 to 7) n=100 | 0% / 0% / 0% | 100.0% (96 to 100) n=100 | 100.0% (96 to 100) n=100 | 20.85 / 20.85 |
| one fiber off +10 deg | 100.0% (96 to 100) n=100 | 0% / 0% / 100% | 100.0% (96 to 100) n=100 | 100.0% (96 to 100) n=100 | 8.06 / 7.42 |
| fiber radius +10% | 100.0% (96 to 100) n=100 | 0% / 0% / 100% | 100.0% (96 to 100) n=100 | 100.0% (96 to 100) n=100 | 10.91 / 10.58 |

## Cost

The guard (update plus cleaning, 64 sections) took 5 microseconds per frame on average over 3400 runs on this machine (-O2, one thread, includes timer overhead).

## Verdicts (computed from the rules in the protocol)

| hypothesis | verdict | numbers |
|---|---|---|
| G1 | **not supported** | damage alone raised the flag in 2.5% (1 to 6) n=200; limit 2%: NOT met |
| G6 | supported | healthy tip error guarded 0.045 mm vs unguarded 0.048 mm; damage found guarded 100.0% vs unguarded 100.0% (allowed: guarded >= unguarded - 5 points) |
| G2 | supported | nine visible swaps flagged 100.0% (need 90), pair named 100.0% of flagged (need 80); the invisible swap (3,4) flagged 2.5% |
| G3 | supported | culprit named in 86.7% of flagged single-fiber faults (need 60); offsets 60.0%, dead 100.0%, gain 100.0% |
| G4 | supported | expected calibration error 0.004 over 961 runs (limit 0.10) |
| G5 | supported | swap + damage: guarded finds it in 100.0% (need 80; unguarded 100.0%); swap + healthy rod: guarded false alarm 0.0% (limit 10; unguarded 2.0%) |
| G7 | reported | reported above (E and F): not pass or fail. In E a confident culprit was named in 0.0% (0 to 1) n=402 of the flagged runs |

## Limits

- The simulator and the guard share the same physics, noise model and the same noise figure; real strain data would have neither a perfect model nor Gaussian noise. These numbers are an upper bound.
- One fault at a time. Two simultaneous faults are outside the hypothesis set.
- The threshold was calibrated on 400 healthy runs; its own uncertainty is roughly the 1 % false-alarm rate times the width of the tail, and is not propagated.
- Fibers 3 and 4: a swap of the two is invisible and offsets on them cannot be told apart (see the top of this file).
