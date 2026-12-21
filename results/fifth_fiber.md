# Fifth fiber: section-level study (simulation)

Protocol and hypotheses were written first: `docs/FIFTH_FIBER.md`. One cross-section, Gaussian noise of 5 microstrain per gauge, 2000 runs per cell, 20000 healthy calibration runs per layout. Seeds: calibration 1001, runs 2002. Rates with 95 % Wilson intervals. **Simulation only; this is not an end-to-end damage-detection result.**

## Layouts and conditioning

| Layout | Extra fiber | Mean condition number (64 positions) |
|---|---|---|
| 4F | none | 824.4 |
| 5A | straight at 146 degrees | 886.3 |
| 5B | opposite-handed helix, start 11 degrees | 586.2 |

## H1: noise averaging (healthy, no fault): RMS error of the estimated state

| Layout | common strain [microstrain] | kx [1/m] | ky [1/m] | kz twist [rad/m] |
|---|---|---|---|---|
| 4F | 2.97 | 0.00051 | 0.00052 | 0.00206 |
| 5A | 2.68 | 0.00049 | 0.00045 | 0.00199 |
| 5B | 2.40 | 0.00051 | 0.00047 | 0.00132 |

## Detection at an equal 1 % false-alarm budget (H2, H4) and isolation (H3)

Threshold on the squared residual = the 99th percentile of 20000 healthy runs (theory for one redundant channel: chi-square with 1 degree of freedom, 6.63 sigma^2 = 1.65875e-10). Measured: 5A 1.65028e-10, 5B 1.62432e-10. The **4F** system has no residual: it has no consistency test, so there is nothing to compare; its false-alarm and detection rates for these faults are not defined (a faulty reading is a valid state).

| Fault on one random fiber | 5A detected | 5B detected | 5A culprit = largest abs(n_j) | 5B culprit = largest abs(n_j) |
|---|---|---|---|---|
| *none (healthy: false alarms)* | 1.2 % (0.8 to 1.8) | 1.2 % (0.8 to 1.8) | - | - |
| dead (reads 0) | 73.9 % (71.9 to 75.8) | 87.8 % (86.3 to 89.2) | 24.8 % (22.6 to 27.0) | 21.6 % (19.7 to 23.6) |
| offset +5 sigma | 34.2 % (32.2 to 36.3) | 36.3 % (34.2 to 38.4) | 44.3 % (40.6 to 48.0) | 37.6 % (34.2 to 41.2) |
| offset +20 sigma | 79.2 % (77.4 to 81.0) | 87.5 % (85.9 to 88.8) | 24.2 % (22.1 to 26.3) | 22.9 % (21.0 to 25.0) |
| gain 0.8 | 54.9 % (52.8 to 57.1) | 60.7 % (58.5 to 62.8) | 28.2 % (25.6 to 30.9) | 25.5 % (23.1 to 28.0) |
| noise x10 | 42.2 % (40.1 to 44.4) | 45.4 % (43.2 to 47.5) | 31.9 % (28.8 to 35.1) | 26.9 % (24.1 to 29.9) |
| spike +100 sigma | 79.7 % (77.8 to 81.4) | 97.2 % (96.4 to 97.9) | 24.0 % (22.0 to 26.2) | 20.6 % (18.9 to 22.5) |

The culprit columns are among **detected** runs only. Chance level is 20 % (one fiber in five).

## Verdicts on the hypotheses (rules fixed in advance; point estimates)

- **H1** (every state component has a lower RMS error with 5 fibers than with 4, for 5A and 5B): supported.
- **H2** 5A: +20 sigma detected in 79.2 % (need >= 90 %): NO; +5 sigma in 34.2 % (need < 50 %): yes.
- **H2** 5B: +20 sigma detected in 87.5 % (need >= 90 %): NO; +5 sigma in 36.3 % (need < 50 %): yes.
- **H3** 5A (culprit identified in at most 30 % of detected runs, for every fault; chance is 20 %): highest rate 44.3 %: NOT supported.
- **H3** 5B (culprit identified in at most 30 % of detected runs, for every fault; chance is 20 %): highest rate 37.6 %: NOT supported.
- **H4** 5A (dead fiber and gain 0.8 are detected less often than +20 sigma): dead 73.9 %, gain 54.9 %, +20 sigma 79.2 %: supported.
- **H4** 5B (dead fiber and gain 0.8 are detected less often than +20 sigma): dead 87.8 %, gain 60.7 %, +20 sigma 87.5 %: NOT supported.

## What this does and does not show

- It shows the algebra of one redundant channel at realistic noise: how much averaging helps (H1), how often a consistency test sees a single-fiber fault at a fixed false-alarm rate (H2, H4) and how little it says about which fiber (H3).
- It does **not** show end-to-end damage detection, the confusion between damage and sensor fault, time to detect, or behaviour along the rod (drift, dropout, debonding over a length). Those need the full pipeline.
- The state distribution, the fault sizes and the 1 % budget are choices made in `docs/FIFTH_FIBER.md`; other choices give other numbers.
