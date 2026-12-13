# Study guide: be able to defend every part

## Reading order (about 3 to 4 hours)
1. `so3.hpp`: rotations, exp map, left Jacobian.
2. `fiber.hpp`: how strain relates to bending and twist.
3. `reconstruct.hpp`: the integration loop. It is short; rewrite it from memory.
4. `damage.hpp`: load fit and stiffness ratio.
5. `sim.hpp`: how the "truth" is produced.
6. `tests/test_main.cpp`: what has actually been checked.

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
