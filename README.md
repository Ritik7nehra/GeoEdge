# GeoEdge: from fiber strain to a live 3D structural mesh

A software-only C++17 system. Simulated strain from four optical fibers on a rod
is turned into the rod's 3D shape, and local stiffness damage is located, live.
No third-party libraries. No heap allocation in the per-frame path.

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
| `geoedge serve [port]` | live 3D viewer with load, damage, noise and geometry-error controls |
| `geoedge compare` | effect of each geometry error, saved to `results/` |
| `geoedge sweep` | where damage detection works and fails, saved to `results/` |
| `geoedge bench` | latency, allocations, memory, memory layout, saved to `results/` |
| `geoedge record \| geoedge stream` | the pipeline fed by CSV, with no simulator behind it |
| `geoedge export beam.obj` | the reconstructed mesh |

`make sanitize` runs the tests under AddressSanitizer and UBSan.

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

Full tables are in `results/`. All numbers are **simulation**. The timing table in
`results/benchmark.md` was measured on an Apple M6 (macOS, Apple clang 21, `-O2`).
Run `make results` to get your own.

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
- **Timing:** on the M6, a median of about 11 microseconds per frame and a worst case
  of about 30 over 50,000 back-to-back frames. The live viewer, which runs a frame
  every 33 ms, showed about 37 to 73 in spot readings. On a shared cloud Linux x86
  machine it was typically 40 to 55, worst case near 1 ms. Zero heap allocations.
  Neither OS gives a real-time guarantee.
- **Memory layout depends on the compiler and machine.** On the M6 with Apple clang,
  struct-of-arrays is only about 4 % faster at 64 segments, and array-of-structs is
  clearly faster at 4096 and 262144, at both `-O2` and `-O3`. On Linux with GCC,
  array-of-structs was faster at `-O2` (GCC vectorizes neither loop) and
  struct-of-arrays won at small sizes at `-O3`.
  Try `make clean && make CXXFLAGS=-O3 && ./build/geoedge bench`.

## What the tests check

Answers that do not come from this code: a constant-curvature circle, `FL^3/3EI`,
`wL^4/8EI`, published large-deflection (elastica) values, second-order convergence,
and zero allocations per frame.

## Limitations

- Nothing here has touched real hardware. The simulator is finer than the
  reconstructor and uses the exact fiber length, but both assume the same kind of
  rod, so real accuracy would be far worse.
- Loads at the tip only; self-weight is not modelled (it caused no false alarms up
  to 120 N/m in these tests, which is not a guarantee).
- The healthy rod must be uniform, with a known ratio EI/GJ.
- One damage region is reported. Losses under 10 % are ignored by design.
- Four fibers for four unknowns: no redundancy to expose a bad sensor.
- Not hard real time, and nothing runs on neuromorphic hardware.

## How this was built

Written with AI assistance (Claude). Edit this section to say what you have since
changed, measured and verified yourself.
