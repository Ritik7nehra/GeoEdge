# Fifth fiber: protocol (written before the experiment was run)

Question: does a fifth fiber help, and with what? Everything here is **simulation at the level of one cross-section**. It
does not run the full reconstruction and damage detector, so it makes no claim about end-to-end damage detection. It is
independent of the cloud layer; nothing about it belongs in cloud documents or résumé lines unless the results below show it.

## Why it might help

With four fibers and four unknowns per segment (common strain `c`, bending `kx`, `ky`, twist `kz`) the 4x4 solve
(`invert4` in `include/geoedge/fiber.hpp`) has **zero redundancy**: any four numbers give a valid state, so a faulty reading is
silently turned into a different shape. The repository already measures what that costs: two swapped fibers give a 157 mm
damage-position error and 5 of 5 false alarms on the arm, and neither learned model catches it (`results/model_comparison.md`).

Five readings for four unknowns leave one consistency residual per segment: the part of the readings no physical state can
explain. Damage changes the curvature, which every fiber sees consistently, so it leaves the residual unchanged. A faulty
sensor usually moves it.

## What one extra fiber cannot do (stated before measuring)

- It **detects** many single-fiber faults but cannot say **which** fiber is wrong: with one redundant channel the residual is
  one number, `r = n . y`, where `n` is the unit vector orthogonal to the columns of the 5x4 measurement matrix. A fault of size
  `d` on fiber `j` gives `r = n_j d`; the same `r` is explained by any other fiber with a different `d`. Isolating a fiber needs a
  sixth fiber, or reasoning over time and along the rod (a fiber fault persists along that fiber, damage is local).
- Some faults are invisible to the residual. A fault vector inside the span of the model (for example a pure common-mode shift)
  looks like a valid state.
- Averaging five readings lowers the noise of the state estimate, so an accuracy gain can come from averaging rather than from
  fault detection. They are reported separately.

## Layouts compared

| Name | Fibers |
|---|---|
| 4F (current) | 3 straight at 90, 210, 330 degrees + 1 helix (one turn per 100 mm) |
| 5A | 4F + a fourth straight fiber at the angle that gives the best average conditioning (scanned in 1 degree steps) |
| 5B | 4F + a second helix of opposite handedness, starting angle chosen the same way |

Conditioning (condition number of the measurement matrix, averaged over 64 positions along the rod) is reported for each; which
layout is better is itself a result, so no layout is assumed to win.

## Hypotheses (fixed before running `build/fifth_fiber`)

- **H1, noise averaging.** The five-fiber least-squares estimate has a lower RMS error than the four-fiber exact solve for every
  state component, for both 5A and 5B, even with no fault. (Linear algebra says so for any added row; the size is the question.)
- **H2, detection at equal false alarms.** With the alarm threshold set on healthy runs to a 1 % false-alarm rate, the residual
  test detects a +20 sigma offset on a single fiber in at least 90 % of runs, and a +5 sigma offset in fewer than 50 %, for both
  5A and 5B. The 4F system has no residual, so it has no test to set a threshold for: its detection rate for an undetectable
  fault is, by construction, not above its false-alarm rate.
- **H3, isolation.** Choosing the fiber with the largest `|n_j|` as the culprit identifies the faulty fiber in about one run of
  five (chance level), for both layouts.
- **H4, blind spots.** A gain loss to 0.8 on one fiber and a dead (stuck-at-zero) fiber are detected less reliably than a large
  offset, because their size depends on the reading and is zero when the reading is near zero.

If H1 to H4 do not hold, that is reported as it is.

## Design

- Per run: draw the section state `u` (`c` ~ N(0, 50 microstrain), `kx, ky` ~ N(0, 0.05 /m), `kz` ~ N(0, 0.05 rad/m)) and the position `s` along a 1 m rod
  uniformly, form the readings `y = A u` (gauge length 1/64 m, fiber radius 8 mm), add Gaussian noise of 5 microstrain per
  gauge (the `Scene` default), apply the fault, and estimate.
- Faults on one random fiber: dead (reads 0), offset +5 sigma, offset +20 sigma, gain 0.8, extra noise (10x), single spike +100 sigma.
  Drift, dropout and debonding along a length reduce to these at one section; the along-the-rod behaviour needs the full pipeline.
- Paired: for each run index the state, position, noise and fault are identical across layouts (the extra fiber's own noise aside);
  only the layout differs.
- Equal false-alarm budget: for each layout the threshold on `r^2` is the 99th percentile of 20,000 separate healthy runs.
- 2,000 runs per cell. Rates come with 95 % Wilson intervals. Seeds are fixed and printed.
- Section-level only. The "damage versus sensor fault" confusion matrix, time to detect, and localisation error need the full
  pipeline (`include/geoedge/experiment.hpp` `Flaw`, `sim.hpp`), which would change about 14 files; that is the next step if this
  study shows the fifth fiber is worth it.

Run it: `make fifth-fiber` (writes `results/fifth_fiber.md`). The 4-fiber code and its 6807 checks are not touched.

## Deviation log

- The first version of `src/fifth_fiber.cpp` put the fault only on one of the four original fibers, which contradicts "one random
  fiber" above. For layout 5A the culprit rule (largest `abs(n_j)`) always names the new fiber, so it scored 0.0 % by construction.
  I noticed this in the first output, before writing any conclusion, and changed the fault to land on any of the five fibers. Only
  the corrected run is reported in `results/fifth_fiber.md`. The hypotheses and the verdict rules were not changed after seeing
  numbers; the verdicts are now computed by the program from the rules written above.
- The "best conditioning" angle scan optimises the mean condition number, as the protocol says. The result shows that criterion does
  not give a condition number below the 4-fiber layout's; the state error still falls. Choosing the angle by estimation error
  instead would be a different, equally defensible protocol and was not tried.
