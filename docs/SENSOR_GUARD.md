# Sensor guard: protocol (written before the experiment was run)

Question: can a fifth fiber, plus reasoning along the rod and over time, **detect** that the sensor readings are inconsistent,
say **which** fiber (or which pair of fibers) is at fault, say **how sure it is**, and let the damage detector keep working
anyway? This is the "next step" that `docs/FIFTH_FIBER.md` left open. That study found at one cross-section that a fifth fiber
detects many single-fiber faults but cannot name the culprit (hypothesis H3 failed: 21 to 44 %, chance is 20 %). Here the
same readings are used across all 64 sections and many frames, where the fiber that is wrong stays wrong while damage stays local.

Everything here is **simulation** with the same simulator as the rest of the repository. It does not use real strain data.

## The pipeline

```
 5 readings per section (4 fibers + a fifth)  ->  SensorGuard  ->  4 cleaned readings  ->  Reconstructor  ->  DamageDetector
                                                       |
                                                       +-> health: healthy / fault identified / inconsistent but unexplained,
                                                           which fiber or pair, confidence, how many frames it took
```

- **Fifth fiber.** The layout called 5B in `docs/FIFTH_FIBER.md`: a second helix of opposite handedness, same radius, starting
  at 11 degrees (chosen there for conditioning). Five readings for four unknowns leave one residual per section,
  `r = n . y`, where `n` is the unit vector orthogonal to the columns of the 5x4 measurement matrix.
- **Hypotheses.** Healthy; for each of the five fibers: dead (reads 0), constant offset, gain error; for each of the ten pairs:
  the two readings are swapped. That is 1 + 15 + 10 = 26 hypotheses. Each is scored by how well it explains the residuals of
  **all sections and recent frames** (exponential memory, 0.97 per frame, like the damage detector): the sum of squared residuals
  after undoing the hypothesised fault, with a penalty of half the log of the effective sample count per fitted parameter (offset
  and gain have one, the others none). Because the helical fibers rotate, the fault of each fiber leaves a different pattern along the
  rod, which is what one section alone cannot see.
- **Confidence.** The posterior probability of the reported hypothesis among the 26 (prior 0.5 on healthy, the rest shared equally). It is
  only a probability *within the set*. A separate **goodness-of-fit** check asks whether the best hypothesis explains the residuals
  as noise; if not, the status is "inconsistent, unexplained" and no culprit is claimed.
- **Cleaning.** (As finally built; the first plan was different, see the deviation log.) For a swap, the readings are swapped back
  and all five are fitted. For an offset or a gain error the fiber is corrected with the fitted value and all five are fitted. A dead
  fiber is left out and the state is solved exactly from the other four. If the guard does not know the culprit (ambiguous, unexplained
  or nothing flagged) all five readings are fitted by least squares. The result is turned back into four readings with the nominal
  four-fiber matrix, so `Reconstructor` and `DamageDetector` are unchanged.
- **Local effects (added in v2).** A sharp change of stiffness puts a jump of curvature inside one gauge, which the straight-gauge model
  cannot represent; the sections that contain the edges of a damaged stretch therefore carry residual that is not a sensor fault.
  Sections whose own misfit is above 4 sigma are set aside when there are at most 12 of them; with more, the fault is taken to be global.
  Any fault confined to 12 sections (190 mm) or fewer is therefore not seen.
- **Detection.** The statistic is the normalised excess of the healthy hypothesis' squared residual over its expectation. Its
  threshold `T` is the 99th percentile, over healthy calibration runs, of the largest value reached in a run, so a healthy run
  raises a flag with probability about 1 %. The same `T` is used everywhere.

## Experiment

Arm scene (`Scene` defaults: 1 m rod, 64 segments, 5 microstrain noise), moving load, 90 frames at 30 Hz per run, a random start time
per run. Damage, when present: 30 % stiffness loss over 80 mm centred at 350 mm. Seeds fixed and printed. Rates with 95 % Wilson intervals.
Calibration runs (healthy, seeds 1 to 400) are separate from test runs. Faults are injected into the readings after the simulator's noise.

| Scenario | What is injected | Runs per cell |
|---|---|---|
| A healthy | nothing (calibration 400, plus 200 test runs) | 200 |
| B damage only | 30 % loss at 350 mm | 200 |
| C swap | each of the 10 pairs | 40 |
| C single fiber | dead, offset +20 sigma, gain 0.8, on each of the 5 fibers | 40 |
| D fault plus damage | swap of fibers 0 and 1 (the case in the README), dead, offset and gain on fiber 2, each with damage | 100 |
| E not in the hypothesis set | noise x10, a slow drift (ramp to +20 sigma at the tip), and a partial-length gain 0.8 over 300 to 380 mm, on each fiber | 40 |
| F geometry errors | the believed layout is wrong (bundle clocked, one fiber off, radius +10 %, gauges shifted), with the damage | 100 |

For every run three pipelines see the same data: **unguarded** (the existing four-fiber pipeline on the four original fibers),
**guarded** (the pipeline above), and **oracle** (the true fault undone, an upper bound).

## Structural limits found before the experiment (see the deviation log)

Twist is seen only by the two helical fibers (3 and 4), so the twist column of the measurement matrix is `[0 0 0 w -w]`. The residual
direction `n` has to be orthogonal to every column, hence `n_3 = n_4` **exactly, at every section**. Two consequences, true for any
layout that adds an opposite-handed helix (5B):

1. **Swapping fibers 3 and 4 cannot be seen** by a consistency check. The residual is unchanged, because the swapped readings are
   still consistent with some other state (the twist sign flips and the bending changes). The guard says so (`swap_visible`) instead
   of pretending, and leaves that hypothesis out of the posterior.
2. **An offset on fiber 3 and an offset on fiber 4 leave identical residual patterns.** The guard can report the tie (confidence about
   0.5 each), not break it. Faults that depend on the reading itself (dead, gain) are not affected.

The other layout, 5A (an extra straight fiber), has a different weakness: only fiber 3 carries twist, so `n_3 = 0` and no fault of
fiber 3 can ever be seen. The guard is built for 5B because its blind spot is one narrow case instead of one whole fiber.

## Hypotheses (fixed before running)

- **G1, damage is not a sensor fault.** In scenario B the guard raises a flag in at most 2 % of runs.
- **G2, swaps.** In scenario C, each of the nine pairs that are visible (every pair except fibers 3 and 4) is detected in at least
  90 % of runs, and the right pair is named in at least 80 % of the detected runs (pooled over those nine). The swap of fibers 3 and 4
  is expected to be detected in about the false-alarm rate of runs (it is invisible); it is reported on its own line and not counted
  towards this hypothesis.
- **G3, single fibers.** Pooled over the three fault types and five fibers (scenario C), the right fiber is named in at least 60 % of
  detected runs, **counting a tie between fibers 3 and 4 on an offset as wrong**. The section-level study got 21 to 44 %.
  Also reported by fault type, because I expect offsets on fibers 3 and 4 to bring the offset figure down.
- **G4, calibration.** Over detected runs of scenario C whose true fault is in the hypothesis set, the expected calibration error of the
  confidence (ten equal-width bins) is at most 0.10.
- **G5, the end-to-end case.** With fibers 0 and 1 swapped and 30 % damage (scenario D), the guarded pipeline reports the damage within
  50 mm of its true position in at least 80 % of runs. The unguarded rate is reported beside it. With the same swap and a healthy rod,
  the guarded pipeline gives a false damage alarm in at most 10 % of runs; the unguarded rate is reported beside it.
- **G6, the guard must not cost anything when nothing is wrong.** On healthy runs the guarded tip error is not larger than the
  unguarded one (averaging five readings, H1 of the earlier study), and with damage and no fault the guarded pipeline finds the damage
  in at least the unguarded rate minus 5 percentage points.
- **G7, limits (reported, not pass or fail).** For scenario E and F: how often a flag is raised, and how often the status is
  "unexplained" rather than a confident wrong culprit. A confident wrong culprit on a fault that is not in the set is a failure
  worth showing.

The verdicts are computed by the program from these rules. If a hypothesis fails, that is reported as it is.

## Results (full scale, `results/sensor_guard.md`; v1 in `results/sensor_guard_v1.md`)

Computed by the program from the rules above, v2, seeds from 10,000,001 up:

| | verdict | what was measured |
|---|---|---|
| G1 damage is not a sensor fault | **not supported (narrowly)** | damage alone raised the flag in 5 of 200 runs = 2.5 % (95 % interval 1 to 6 %); the limit was 2 %. A healthy rod was flagged in 4 of 200 (2.0 %), so damage added nothing measurable, but the threshold (99th percentile of 400 runs, meant to give 1 %) came out a little low. v1 was 88 %. |
| G2 swaps | supported | the nine visible swaps: flagged 100 %, pair named 100 % of flagged (v1: 42.5 %). The swap of fibers 3 and 4 was flagged 2.5 % of the time: invisible, as derived |
| G3 single fibers | supported | right fiber named in 86.7 % of flagged runs (section-level study: 21 to 44 %); dead 100 %, gain 100 %, offset 60 % (offsets on fibers 3 and 4 are an exact tie) |
| G4 calibration | supported | expected calibration error 0.004. Confidence is almost always 1.0 (right every time) or 0.5 (the 3/4 tie, right 55 %), so this says the confidence is honest about the tie, not that it is finely graded |
| G5 end to end | supported, with a caveat | swap plus damage: guarded 100 %, **unguarded already 100 %** (the damage detector copes with a swap); what changes is the shape: tip error 152 mm unguarded, 3.1 mm guarded. Dead fiber 2 on a healthy rod: false damage alarms 16 % unguarded, 0 % guarded |
| G6 no cost | supported | healthy tip error 0.045 mm guarded vs 0.048 unguarded; damage found 100 % vs 100 % |
| G7 limits | reported | see below |

What the guard does **not** do (all measured, in `results/sensor_guard.md`):

- **A fault confined to a stretch of the rod is not seen.** A 20 % gain error on one fiber over 80 mm was flagged in 1 % of runs: five sections
  look like a damage edge, so they are set aside. That is the price of fixing G1.
- **Noise x10 and slow drift** (not in the hypothesis set) are flagged in 100 % of runs and reported as `unexplained`, never as a confident
  wrong culprit (0 of 402 flagged runs).
- **A wrong believed geometry** (one fiber off, radius +10 %) is flagged 100 % of the time and reported as `unexplained`. A bundle clocked as a whole
  (all five fibers rotated alike) is flagged 2 % of the time: it is only a change of coordinates, so the readings stay consistent. Nothing here corrects it.
- **Swapping fibers 3 and 4, and telling an offset on 3 from an offset on 4,** cannot be done from consistency; a physical prior on the
  twist (for example its sign under a known load) would be needed. That is not built.
- **Dropping a dead straight fiber (1 or 2)** leaves noisy sections (up to 135 times gain). The guarded tip error is still 2.1 mm and 1.4 mm against 45 to 48 mm unguarded.
- Cost: 5 microseconds per frame for the update and the cleaning (64 sections, one thread, this machine).

## Not covered

- Real strain data. The noise is Gaussian, the same on every gauge, and the guard is told its standard deviation.
- More than one fault at a time. Two faults would be outside the hypothesis set.
- A fifth fiber in hardware: the mass, the cost and the fact that it has to be wrong independently of the others.
- Drift over hours, and calibration against temperature.
- A second fault that starts while the guard is already "unexplained" (the onset restart is not applied then).

## Live streams (added 2026-12-22, after the dashboard exposed two gaps; protocol written before the full run of `build/guard_stream`)

Everything above ran 40 to 90 frames per run, with the fault already present in the first frame. The dashboard (`web/index.html`, the
same `World` as `geoedge serve`) runs the guard for as long as the page is open and lets a user switch a fault on in the middle of a
stream. Two things the experiment could not tell followed, and a first look with the dashboard's own code (a few single runs; see the
deviation log) already suggested the answer to both. They are written down here as hypotheses anyway, and the full run decides them.

* **Onset.** The guard's memory is an exponential forgetting (0.97) of squared residuals. A strain of 1000 microstrain is 200 sigma, so
  after a fault starts, the frames from before it still outweigh the noise for several hundred frames: the guard flags at once but cannot
  name the culprit. **Change (v3, `GuardConfig::onset_sections`):** if the trusted hypothesis (healthy, or the identified culprit)
  explained the memory until now and then leaves more than 24 sections unexplained at 4 sigma in two frames in a row, the memory is
  restarted from those two frames. Not applied while the guard is already "unexplained"; at most once per 20 frames. A fault present from
  the first frame never triggers it (the memory is not settled), so the results above are unchanged by it, and `make sensor-guard` is
  re-run to confirm that.
* **Threshold.** T = 7.8 was calibrated on 40-frame runs. A live stream is long, loads can be steady, and the residual that the
  straight-gauge model leaves grows with the strain. The viewer therefore uses a threshold of 40, never assumes less than 5 microstrain
  of noise, and shows a sensor alarm only after 30 flagged frames in a row (1 s). These are settings for a demonstration, chosen from
  the healthy-stream table of this section, and they make the guard blind to faults smaller than a few tens of microstrain.

Method: the viewer's `World` is stepped at 30 frames per second of simulated time. **A.** 16 healthy conditions (moving and steady loads,
damage 0 to 70 % at three positions, noise 1 to 100 microstrain, temperature, unmodelled self-weight), 4 start times each, at least 2000
frames per start (6000 at scale 1). **B.** each of the 25 faults of the guard's set that are visible to a consistency check (the swap of
fibers 3 and 4 is shown too, as the invisible case), switched on after 120 frames, followed for 240, with the onset restart on and off.

* **S1.** With the restart, the culprit is named (identified with the right fiber, or ambiguous with it among the two tied candidates)
  within 10 frames of the onset in at least 90 % of the visible faults. Without the restart, fewer than 50 % are named within 100 frames.
* **S2.** The fault is flagged within 10 frames in at least 90 % of the visible faults, and the guarded tip error (frames 30 to 120 after the
  onset) is lower than the raw one in at least 80 % of the faults whose raw error is above 2 mm.
* **S3.** On healthy rods under a moving load with damage up to 70 %, at most 0.2 % of frames are flagged at the viewer's threshold and no
  alarm episode (30 flagged frames in a row) occurs.
* **S4.** The experiment's threshold of 7.8 is not valid for a stream: in the default scene at least 1 % of frames are above it.

Run with `make guard-stream` (about 10 minutes; most of the time is the viewer's JSON, not the guard).

### Results of v3 (full scale, `results/guard_stream.md`)

* **The first experiment is unchanged.** `make sensor-guard` was re-run with the v3 guard: `results/sensor_guard.md` is byte-for-byte
  what it was before (faults that are present from the first frame never see the restart).
* **S1 supported.** With the restart, the culprit was named 2 frames after the onset in all 24 visible faults (dead, offset and gain on
  each of the five fibers, and 9 of the 10 swaps; for the helix offsets "named" is the expected tie). Without it, 0 of 24 within 100 frames
  (the two that were named at all took 224 and 239 frames; the other 22 were not named in 240). The restart is what makes the guard
  usable on a stream; before it, the guard flagged at once and then stayed "unexplained" for hundreds of frames.
* **S2 supported.** All 24 flagged in the first frame after the onset. The guarded tip error was lower than the raw one in all 20
  faults whose raw error was above 2 mm. The guarded error is not always small: 1.2 mm with straight fiber 1 dead and 0.5 mm with fiber 2
  dead (dropping a straight fiber amplifies noise, see the deviation log), and 3.7 mm for an offset on either helix (the two helices
  cannot be told apart, so all five are fitted). With the offset on the extra fiber 4, which the four-fiber pipeline does not read,
  *the guard makes things worse than ignoring it*: 3.8 mm against 0.05 mm raw.
* **The swap of the two helices stays invisible**: never flagged, tip error 5.0 mm with or without the guard (more on the dashboard,
  where the load differs, 10 to 12 mm).
* **S3 supported, at the viewer's threshold of 40**: 0.02 % of 95,840 frames flagged on healthy rods under a moving load with damage
  up to 70 %, no alarm episode. The flagged frames are brief spikes (z up to 2041 with 70 % damage at 0.5 m, 929 with 50 % damage
  at 0.05 m): a damage edge the local-effect mask cannot absorb for a few frames.
* **S4 supported**: 2.9 % of frames in the default scene are above the experiment's 7.8, and the table shows why 7.8 cannot be used
  on a stream: at a steady 90 N the statistic is about 22 on a healthy rod (99.9 % of frames above 7.8), at a steady 60 N with damage
  54 % of frames are above it and it gives 100 alarm episodes in 13 minutes. The residual the straight-gauge model leaves grows with
  the strain, which no noise level accounts for. Apart from those spikes the largest values seen on healthy rods are 35 (self-weight, unmodelled) and 32
  (steady 60 N with damage), so the margin to 40 is thin.
* **Not in the table, noticed on the way.** A common temperature change on all fibers does not change the statistic at all (the axial
  unknown absorbs it), so the guard cannot see it and does not mistake it for a fault. An assumed noise below the real one (here
  5 against 1 microstrain) makes the statistic negative and hides small faults; the viewer therefore never assumes less than 5.
  Sensitivity in single runs of the default scene (not in the full-scale table): an offset of 25 microstrain on fiber 0 was named after
  7 frames, 10 microstrain only after 174 frames and in a third of the frames; a gain error of 2 % after 6 frames, 1 % after 24 frames
  in 62 % of frames; a 5 % gain error is flagged in 1 frame but named only after 76, because the restart needs more than 24 sections
  off by 4 sigma and a small fault does not give that.

## Deviation log

- **2026-12-22, before any experiment run.** A synthetic check of the guard (random smooth states, no simulator) showed that the swap
  of fibers 3 and 4 was never flagged and that offsets on fibers 3 and 4 were confused with each other. The cause is the exact
  identity `n_3 = n_4` described above, confirmed numerically (|n_3 - n_4| < 1e-9 at all 64 sections). The structural-limits
  section, the wording of G2 and G3, and the `Ambiguous` status (confidence below 0.8: no fiber is dropped, all five are fitted) were
  added after this check and before the first run of `build/sensor_guard`. G1, G4 to G7 and the thresholds were not changed.
  No result of the experiment itself had been seen at that point.
- **2026-12-22, after a first small trial of the experiment (scale 0.1, so 8 to 40 runs per cell; v1 of the guard).** Two problems
  were seen, both diagnosed on separate diagnostic runs before any full-scale run of the changed guard:
  1. **G1 failed: damage alone raised the flag in 95 % of the 20 trial runs (88 % of 200 at full scale, v1).** Per-section residual energy showed why: in a healthy run it is
     about 1.0 everywhere (noise only); with damage, almost all of the excess sits in the two sections that contain the two edges of
     the damaged stretch (sections 19 and 24: 4.2 and 8.6 times noise). A jump of curvature inside one gauge is something the
     straight-gauge model cannot represent, and the helical fibers average different parts of it. A sensor fault, in contrast, touches
     the whole rod. **Change (v2):** per-section accumulators, and sections whose own misfit is above 4 sigma are set aside when there
     are at most 12 of them (more than 12 means the fault is global and nothing is set aside). The same rule is applied to the best
     hypothesis before judging its goodness of fit. Consequence, stated up front: **a sensor fault confined to 12 sections or fewer
     (about 190 mm) cannot be told from a damage edge by this test, and is set aside along with it.** Scenario E (partial-length gain)
     measures that.
  2. **The goodness-of-fit gate was too strict.** It was 3 sigma. In swap runs the best hypothesis was right 8 times out of 8 with
     confidence 1.000, but its leftover was 3 to 5 sigma, so the status said `unexplained`. The simulator has a small systematic
     misfit that grows with strain (curvature changes inside a gauge, nonlinear strain), which is also why a healthy rod's largest
     statistic has a median of about 4.8 and not 1. **Change (v2):** the gate is the same calibrated threshold T as the alarm.
  3. **Cleaning and gain scoring (after v1's full run, before v2's).** Dropping a *straight* fiber (1 or 2) from the four-fiber solve
     amplifies noise by 6 to 10 times on average and up to 135 times in some sections, because the helices line up with the remaining
     straight fibers there (measured: `tests/test_main.cpp`, `sensor_guard_dropping_a_straight_fiber`). So: for an offset or a gain error
     the fiber is **corrected** with the fitted parameter and all five fibers are fitted (noise is averaged, not amplified); only a
     **dead** fiber is dropped. For the same reason the gain hypothesis is scored by regressing the residual on the fiber's *own* reading
     (`r = kappa * n_j * y_j`, `kappa = (g-1)/g`) instead of on a prediction from the other four, which carried that amplification.
     A fault confined to the first three frames is not corrected (the guard may not flag before frame 3), which is why the guarded tip
     error with the fifth fiber dead is 0.20 mm and not 0.05 mm.
  The v1 guard's full-scale result (before these changes) is kept in `results/sensor_guard_v1.md`. **G1, G5 and the hypotheses G2 to G4 were written before v1 ran; v2 is a repaired design that was tuned after seeing v1's
  failure on one kind of data (the quick trial). Its numbers are for new seeds** (the full run below uses seeds that were never used in
  the trial), **but they are no longer clean predictions: they show that the repair works, not that the first design was right.**
- **2026-12-22, after the dashboard was built on this guard (deviation 4: onset and threshold).** Running the guard in the viewer's
  `World`, with a fault switched on after 60 healthy frames, showed that the guard flagged immediately but stayed "unexplained" for
  about 300 frames (the best hypothesis was already the right one; its goodness-of-fit statistic fell from 1.6e5 to 3.6e3 over 220 frames).
  The experiment had never injected a fault mid-stream, so v2's G2 and G3 said nothing about this. A healthy-stream scan with the same
  code (single runs, then `build/guard_stream`) showed that the calibrated T = 7.8 is exceeded by 3 % of frames in the default scene,
  by almost every frame at a steady 90 N, and by almost every frame when the assumed noise is below 5 microstrain. **Changes:** the onset
  restart (v3, above) and the viewer's settings (threshold 40, noise floor 5 microstrain, 30-frame debounce on the page). Both were
  decided after seeing single runs of the changed or unchanged code; S1 to S4 were written before the full run of `build/guard_stream`,
  with the direction of S1, S2 and S4 already visible in those single runs. S3 was not known in advance (the single runs showed a rare
  spike with 70 % damage near the clamp). `make sensor-guard` was re-run with v3 to check that the numbers of the first experiment did
  not move (see "Results of v3" below).
