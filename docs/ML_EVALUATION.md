# Held-out evaluation of the learned detectors

Question: the two shipped networks (`models/arm_curv.gemodel`, `models/arm_raw.gemodel`, 2,945 and 3,025 parameters) and the physics detector
all score about 0.99 AUC on the simulator's nominal arm. What happens on conditions **none of them was tuned on**, and how honest is
the score as a probability? Results: [`results/heldout_eval.md`](../results/heldout_eval.md). Code: `ml/evaluate_heldout.py` (standard
library only), tests: `ml/tests/` (`make ml-test`). Regenerate: `make build/geoedge && make heldout-eval` (about 40 seconds).

**Status of this study: exploratory.** Unlike `docs/FIFTH_FIBER.md` and `docs/SENSOR_GUARD.md`, hypotheses were *not* written down before
the run. What was fixed before looking at any test set is the protocol below (thresholds and calibration on one validation set, nothing
re-tuned afterwards). A 60-run smoke run was seen before the full run; the full-run seeds are different from it.

## Protocol

- **Validation** (fixes every decision rule, then is never used again): 600 arm runs, correct layout, noise 5/25/50 microstrain (the training mixture), half healthy.
- **Decision rules.** Networks: alarm if the run score exceeds the 95th percentile of its healthy validation scores. Physics: two rules, its own
  alarm (z >= 6 and loss >= 10 %), and a threshold on its largest z matched to 5 % false alarms on the same validation set.
  Calibration: Platt scaling fitted on the validation scores only.
- **Held-out conditions** (300 runs each, 40 frames, half healthy; seeds disjoint from validation and from each other):

  | group | conditions | why it counts as held out |
  |---|---|---|
  | noise | 2, 10, 75, 100 microstrain | the networks saw 5, 25, 50; 2 is below, 10 is between, 75 and 100 are above |
  | installed geometry | bundle clocked +10 deg, one fiber +10 deg, two fibers swapped, radius +10 % | the shipped networks were trained on the nominal layout only (`ml/compare_models.py`) |
  | sensor placement | gauges 10 mm from where the software believes | not in training; `geoedge dataset ... 5` now really applies it (it was a silent no-op for flaws 5 to 9 before) |
  | structure | the 1.2 m tapered swept wing | the networks were trained on the 0.30 m arm; the wing has different stiffness, taper, coupling and loads |

- **Metrics.** AUC; false-alarm rate (healthy runs alarmed) and recall (damaged runs alarmed) with 95 % Wilson intervals; precision at the 50/50
  class balance of these sets; expected calibration error (10 equal-width bins) and Brier score of the Platt-scaled score; inference time of
  the networks in C++ (float32 and int8, `geoedge nn`) and whether int8 changes decisions.
- **Baseline.** The physics detector, kept as is. It is told the true stiffness profile of the structure it watches, which the networks never are.

## What the numbers say (see the results file for every cell)

1. **Held-out noise: the networks fail upward, not downward.** At 2 and 10 microstrain both networks are perfect (0 % false alarms, 97-100 % recall).
   At 75 and 100 microstrain (above anything they saw) their false alarms at the validation threshold rise to 21-23 % (curvature net) and 59-79 %
   (raw-strain net), while recall stays 93-100 %. The physics detector keeps 0 % false alarms with its own rule at both levels (its recall drops
   to 79-82 %); matched to the same 5 % threshold it holds at 5-6 %. A threshold that is right for the noise a network was trained on is wrong for
   more noise, and the network has no way to say so.
2. **Installed layout errors: the networks are more robust than the physics alarm rule, except for a swap.** Bundle clocked, one fiber off,
   radius +10 %: networks 2-6 % false alarms and 97-100 % recall. Physics with a threshold matched on the nominal set: 4 %, **71 %**, **45 %** false
   alarms (its own alarm rule stays at 0 %, but misses 11-17 % of damage). That agrees with the README. **Two fibers swapped: AUC 0.46 and 0.48 for the
   networks (0 % alarms, 0 % recall); the physics detector alarms on everything (100 % false alarms, 100 % recall, AUC 0.68).** Neither says that the readings are inconsistent. That is
   what `docs/SENSOR_GUARD.md` is for.
3. **Gauge placement 10 mm off:** the networks cope (curvature net AUC 0.963, raw-strain net 0.998) where the physics detector does not (AUC 0.851; 42 % false alarms
   with its own rule, 100 % with the matched threshold).
4. **A different structure: the networks do not transfer.** On the wing the curvature net has AUC 0.596 (recall 24 %), the raw-strain net 0.728
   (recall 70 %, false alarms 42 %); the physics detector, which is given the wing's stiffness profile, has AUC 1.000. int8 and float32 reach different
   alarm decisions on 283 of 600 scored runs there (largest score gap 1.0) against at most 11 of 600 elsewhere: quantisation scales were set from arm
   activations, and the wing's are outside them. This is a statement about *these* networks (trained on one arm), not about learned detectors.
5. **Calibration:** in distribution the Platt-scaled scores are well calibrated (ECE 0.007 to 0.012 for the networks, Brier 0.004 to 0.012). Under shift they stop being:
   ECE 0.099 (raw net, 75 microstrain), 0.157 (raw net, 100), 0.069 (curvature net, gauge shift), 0.36 and 0.22 (wing), 0.47 (swapped).
   Calibration fitted on one nominal set does not survive these shifts, and the score does not warn.
6. **Inference time:** 5 to 7 microseconds per frame (p50) and under 9 at p99, float32 and int8 alike, in C++ at `-O2` on the Mac this was built on (the figure moves by a microsecond or two between runs while other jobs run); int8 is not faster, as the README says. The README's 30 microseconds comes from a different, shared cloud VM; the two are not comparable.

## What this does not show

- All of it is simulation from the same simulator that made the training data. Held-out here means *outside the training mixture of this simulator*, not real data.
- The noise is independent Gaussian on every gauge. Real noise is correlated and drifts.
- The training run's own seeds and recipe are not stored in the repository, so an accidental overlap with the test seeds is improbable (random run parameters, arbitrary seeds) but cannot be ruled out by construction.
- Only layout errors the simulator can install are tested as geometry errors (flaws 1 to 4); flaws 5 to 9 are errors in the software's belief and only flaw 5 (gauge shift) is evaluated here.
- The networks give a score, not a position. Localisation is not scored.
- The 5 % false-alarm target of the thresholds is the one `ml/compare_models.py` uses; at 5 % the in-distribution test set shows 3 to 9 % (interval 1 to 14 %). A different target would move every row.
- The numeric parts of the training scripts (`ml/train.py`, `ml/compare_models.py`, `ml/export_nn.py`, `ml/common.py`) need numpy and torch, which are not installed on the machine this was built on. They were **not run**. What was tested is what must stay in step with the C++: scaling constants, the dataset file layout, the network architecture against the shipped model files and `nn.hpp`'s limits (`ml/tests/test_contracts.py`, runs anywhere), plus three numeric checks that skip without numpy and torch (`ml/tests/test_numeric_needs_numpy_torch.py`, **not executed here**).

## Tests (`make ml-test`)

- `ml/tests/test_evaluate_heldout.py`: AUC (vs brute force), Wilson interval, percentile convention, confusion counts, ECE, Brier, Platt scaling (recovers a known calibration, improves an overconfident score, monotone, bounded,
  separable data, wrong-way score is not silently inverted), parsers, the list of conditions (held-out noise levels are outside the training mixture; seeds distinct), and two checks against the real binary:
  a tiny dataset has exactly the header, size and columns the reader expects, and flaws 1, 2 and 5 really change the data.
- `ml/tests/test_contracts.py`: see above.
- Mutation checks done by hand (each broke exactly the test meant for it, and was reverted): a changed `KAPPA_SCALE`, a shifted strain column in the reader, the flaw fix in `src/dataset.cpp` removed.
