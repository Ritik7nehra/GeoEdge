# Hosting the viewer, free and permanently

**https://ritik7nehra.github.io/GeoEdge/** is the 3D viewer running live. There is no server behind it: the C++ simulation
(`include/geoedge/viewer_world.hpp`, the same code `geoedge serve` runs) is compiled to WebAssembly, and each visitor's browser
runs its own copy. So it cannot go to sleep, costs nothing, and one visitor's controls never affect another's. It is simulated
data, like everything else here except the one real-data analysis.

## How it is built

| Piece | File |
|---|---|
| The simulation behind the viewer, shared by both builds | `include/geoedge/viewer_world.hpp` |
| Local server (`geoedge serve`), unchanged behaviour, loopback only | `src/server.cpp` |
| Entry points for the browser (`geoedge_mesh`, `geoedge_set`, `geoedge_step`) | `src/wasm_viewer.cpp` |
| Browser backend: calls the entry points 30 times a second | `web/geoedge-wasm.js` |
| The page, with a choice of backend (server by default, WebAssembly when `geoedge-wasm.js` is loaded) | `web/index.html` |
| Build: `em++`, the page with the two scripts inserted | `scripts/build_site.sh`, `make site` |
| Publish: GitHub Pages from Actions | `.github/workflows/pages.yml` |

Build and try it on your machine (needs Emscripten, `brew install emscripten`):

```sh
make site
python3 -m http.server 8000 -b 127.0.0.1 -d build/site     # then open http://127.0.0.1:8000
```

The page is static files (a 10 kB loader, an 82 kB `.wasm`, the page). `geoedge serve` still works as before for a local run.

## What was checked

- The WebAssembly frames equal the native ones: the same `World` stepped from a fresh start, native and in the browser, gave
  identical output for the first frame and for frame 90 (tip error, shape RMS, detected position 0.3504 m, loss 0.298, load).
  Checked once by hand with a throwaway program; not in the test suite (it needs a browser).
- In a browser: the page runs, the detector reports the damage, and each control changes the simulation (swapping two fibers
  gives a 185 mm tip error, moving the damage to 0.70 m is found at 0.697 m, a manual load switches auto-load off).
- `cloud/tests/test_site.py` checks that the names shared by the C++ entry points, the link line, the JavaScript and the page's
  controls agree. The native build and all earlier tests are unchanged: 6807 checks pass.

- The deployed site: the `pages` workflow's first run (commit `6d0458c`) succeeded, `geoedge.wasm` is served as `application/wasm`,
  and in a browser the live page runs with no console errors; swapping two fibers there gave a 235 mm tip error and restoring the
  geometry brought it back to 0.07 mm.

Not checked: other browsers than the one used here, and phones.

## Limits worth knowing

- The "pipeline, µs" number is the time your browser took, measured with a coarse browser clock. It is not comparable with the
  benchmark in `results/`.
- Free GitHub Pages has size and traffic limits (about 1 GB site, 100 GB per month at the time of writing) and needs the repository
  to stay public (a public repository is free; check GitHub's current terms). If the repository is deleted or made private, the
  site goes away.
- **What this does not host:** the AWS cloud layer. An always-on IoT Core, Firehose and Lambda stack costs money every month and
  has never been deployed; it is built to be applied for a demonstration and destroyed (`docs/CLOUD.md`). Hosting it live "for
  always" is possible only on a paid account with budget alarms and a plan for what a public endpoint may do.
- A public copy of the C++ *server* is deliberately not offered: it listens on loopback only, checks the `Host` header, and keeps
  one shared world for everyone who connects.

## One-time setup (done for the repository above)

Settings > Pages > Source: "GitHub Actions" (or `gh api -X POST repos/<owner>/<repo>/pages -f build_type=workflow`). The
workflow `pages.yml` then deploys on every push to `main` that touches the viewer, and can be started by hand
(`gh workflow run pages.yml`). To use another account, change the URL in `README.md` and this file.

## What the page does now (added 2026-12-22)

The page is the dashboard described in `docs/DASHBOARD.md`: health banner, telemetry, alerts and the reconstructed shape, with buttons that
inject a sensor fault. In the WebAssembly build, `World::step` returns the same JSON as the server's `/events`, and the controls go through
`geoedge_set` instead of `/set`. Nothing else changed in how it is hosted; the build is still `scripts/build_site.sh` and `cloud/tests/test_site.py`
still checks the page against the World's fields before anything is published.

A link can start the page in a given state, which is how the screenshots in `docs/evidence/` were made:
`https://ritik7nehra.github.io/GeoEdge/#fault=1&fiber_a=1&fiber_b=2&guard=0&severity=0`.
