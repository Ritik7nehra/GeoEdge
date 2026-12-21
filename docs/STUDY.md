# Study guide: be able to defend every part

## Reading order (about 3 to 4 hours)
1. `so3.hpp`: rotations, exp map, left Jacobian.
2. `fiber.hpp`: how strain relates to bending and twist.
3. `reconstruct.hpp`: the integration loop. It is short; rewrite it from memory.
4. `damage.hpp`: load fit and stiffness ratio.
5. `sim.hpp`: how the "truth" is produced.
6. `tests/test_main.cpp`: what has actually been checked.

## Added later (arm, wing, learned detector, filter, pipeline)
7. `aero.hpp`, then `results/aero.md`: what the arm and wing are and where the physics detector fails.
8. `nn.hpp` and `ml/train.py`: the 3k-parameter convolutional net and its C++ float32 / int8 forward pass.
9. `loadfilter.hpp`, `reconstruct.hpp::tip_uncertainty`: error bars and a filter, and where they are overconfident.
10. `spsc.hpp`, `src/pipeline_cmd.cpp`: the ring buffer and the two-thread pipeline.
11. `ml/remaining_life.py`: the Bayesian growth fit and why independent-noise intervals are too narrow.
12. `ml/compare_models.py`, `results/model_comparison.md`: why a bigger net did not help, and why swapped fibers need hardware redundancy.
13. `damage.hpp::fit_load`: the per-frame normal-equation terms are computed once and only re-weighted in the IRLS passes.

## Say it in 30 seconds
"Four strain fibers on a rod. Per segment I solve a 4x4 system for bending and twist,
chain SE(3) exponentials to get the 3D shape, then fit the unknown tip load and look
for places that bend more than a healthy rod would. It is simulation only."

## Three derivations to do on paper
1. **Helical fiber strain.** Start from `q(s) = p(s) + R(s) d(s)`, differentiate,
   take the length, linearise.
2. **Segment step.** Show that the integral of `exp(s [kappa])` over a segment gives
   the left Jacobian.
3. **Load fit.** Write `kappa = H(s) theta` and the weighted normal equations.

## More questions to expect
**Why does the wing detector need a stiffness profile?** The detector compares measured bending with what a healthy structure
would do; with the wrong profile every taper looks like damage (16/20 false alarms with a flat profile, 0/20 with the true one).
It is a stated limit, not a solved problem.

**Does the neural net beat the physics?** On two simulated layout errors it raised fewer false alarms at a fixed threshold; on
swapped fibers both fail. Same simulator for training and testing, so do not claim it generalises.

**Why is int8 not faster?** The network is tiny (about 3k weights, 64 positions); the int8 path adds conversion work and the float
loop already vectorises. The benefit here is a 4x smaller weight file.

**Are the Kalman error bars right?** No: they under-cover force y, and under 100 Hz vibration they are worse. The per-frame
fit's bars are the calibrated ones. A random-walk filter cannot follow an oscillation, it smooths it away.

**Why was the remaining-life model first overconfident?** The detector's error is mostly the same for every flight of one arm
(a per-arm bias, 0.0049 vs 0.0022 per flight), so 10 reports are not 10 independent measurements.

**Why a lock-free ring buffer?** One producer, one consumer: each index has one writer, so acquire/release atomics are enough and
no frame ever waits on a mutex. Cost: the consumer spins and uses a core.

## Questions to expect
**Why a helical fiber?** Parallel fibers change length under twist only at second order.

**Why helix pitch 100 mm?** A tighter helix senses twist better but turns more inside
one gauge, which blurs the bending signal. It is a trade-off, not an optimum: I did not
optimise it.

**What is non-Euclidean here?** Orientation lives on SO(3). Order of rotations matters.
The flat version is exact in a plane and wrong once bending and twist mix.

**Why did the detector work while the shape was wrong?** A global geometry error looks
like a different tip load, and the fit absorbs it. Damage is a local change.

**Is the detector's noise weighting correct?** It is generalised least squares using
the covariance of the 4x4 solve. The z-score assumes independent noise per gauge and
ignores the uncertainty of the load fit, so treat it as a score, not a probability.

**Where is the robust fit weak?** Wide damage can be partly absorbed by the load, and a
rod that is damaged almost everywhere has no healthy reference at all.

**Is it real time?** No. Median tens of microseconds, but the worst case is set by the OS.

**What breaks on real hardware?** Strain transfer through glue, fiber placement
tolerance, temperature that varies along the rod, self-weight and side loads,
interrogator dropouts, and vibration (this model is static).

## Real data, what to say
The real FBG files show that impact recordings differ from pristine ones by tens of picometres once the common shift is removed. Say that it is a detection check on separate recording sessions with no undamaged control session, not a shape result.

## Make it yours (pick at least two, commit them yourself)
1. Add a fifth fiber and use the residual to flag a bad sensor. This fixes the worst
   weakness in the results.
2. Run `make results` on your Mac and write down what differs and why.
3. Make the pipeline work in `float`; measure the change in speed and accuracy.
4. Add self-weight to the load fit as a seventh unknown.
5. Add one Gauss-Newton step for the nonlinear part of the fiber strain.
6. Run it on a Raspberry Pi and report latency and jitter.

## For Greg's two questions, after you have run and understood it
- **Geometry:** the swapped-fiber result. Say what you saw, and that the project is new.
- **Latency and memory:** only numbers from your own machine, with the compiler flags.
