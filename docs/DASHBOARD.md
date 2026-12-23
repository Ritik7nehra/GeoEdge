# The dashboard: telemetry, health, alerts, shape, and a way to break a sensor

`web/index.html` is one page that runs in two ways: against `geoedge serve` on your machine, or as WebAssembly in the browser (the
public demo, `docs/HOSTING.md`). Both run the same C++ `World` (`include/geoedge/viewer_world.hpp`). Everything on it is simulated.

```
./build/geoedge serve                       # then open http://127.0.0.1:8080
sh scripts/build_site.sh && python3 -m http.server -d build/site 8000     # the browser build; needs Emscripten
```

A link can start the page with settings already applied, for example
`http://127.0.0.1:8080/#fault=1&fiber_a=1&fiber_b=2&guard=0&severity=0` (swap fibers 1 and 2, corrections off, healthy rod).

## What is on it

| Panel | What it shows | Where it comes from |
|---|---|---|
| 3D view | the reconstructed rod, coloured by estimated stiffness loss, the true shape as a ghost, the fibers (a fiber the guard blames is drawn thick and red) | `Reconstructor`, `DamageDetector` |
| Device health | one banner: healthy, sensor fault (corrected or not), damage alert, or both; five fiber chips, red for the fiber the guard blames, amber when it cannot choose between two | the sensor guard and the damage detector, after the page's alarm rules below |
| Damage detector | where the damage is and how much, and whether that is right (the page knows the truth, because it is a simulation) | `DamageDetector` |
| Reconstruction against ground truth | tip, angle and shape error of the shape being shown, and the tip error of the *other* choice (guard on or off) | `shape_errors` against the simulator |
| Telemetry | the fields of the cloud message the page can fill in (`device_id`, `seq`, `ts`, `status`, `tip_mm`, `damage_pos_m`, `damage_loss`), updated live | the same fields `geoedge emit` writes (`docs/CLOUD.md`); the page does not send them anywhere |
| Alerts | a timestamped list: damage alerts, sensor alarms with the guard's verdict and the time since you injected the fault, and your own actions | the page's alarm rules |
| Charts | stiffness loss along the rod; the four fiber strains | |
| Inject a sensor fault | six buttons (swap two fibers, kill a fiber, offset, gain error, swap the two helices, clear) and a custom form; a switch for whether the guard's diagnosis is acted on | `World::apply`, `inject_fault` |

The page's alarm rules, which are page logic and not the cloud's alert path (`docs/ALERTS.md`): a sensor alarm is raised after the guard has
flagged 30 frames in a row (1 s) and cleared after 60 quiet frames (2 s); a damage alert after 10 detections in a row and cleared after
30 without. That hold is why "detected 1.1 s after you injected it" includes a 1 s wait that is chosen, not measured.

## Try this

| Do this | What you should see |
|---|---|
| Click *Swap fibers 1 & 2* | about a second later: sensor fault, "fibers 1 and 2 swapped, confidence 100%", fibers 1 and 2 red, tip error 0.05 mm, and 165 to 283 mm for the same data without the guard |
| Untick *Act on the guard's diagnosis* | the same alarm, but "not corrected": the rod bends the wrong way, the tip error jumps to 100 to 270 mm |
| Set *Stiffness lost* to 0 (healthy rod), click *Fiber 1 gain* or *Fiber 2 dies*, guard off | the damage detector may raise a **false alarm** (a screenshot has one at 0.06 m); with the guard on it does not |
| Click *Swap the two helices* | **nothing is flagged**, the tip error is 10 mm or more, and the page says this swap is invisible to any consistency check (`docs/SENSOR_GUARD.md`, "structural limits") |
| Click *Fiber 0 offset* with the custom form set to fiber 3 | "fiber 3 offset or fiber 4 offset": a tie, which is the correct answer: the two helices cannot be told apart |
| Pick a geometry error under *Geometry the software believes* (single 30 s runs) | *One fiber off by 10 degrees* and *radius 10 % too large*: flagged, "cannot explain", tip error 9 to 12 mm. *Two fibers swapped*: flagged and "identified" as a swap of fibers 0 and 1, and corrected (0.05 mm against 195 mm): to the guard a believed swap and a real swap are the same thing. *Bundle clocked 10 degrees*: **not flagged**, tip error 22 mm (a clocking of all fibers is a change of coordinates; no consistency check sees it). The five errors in the software's model (gauge positions, connectivity, flat rotations, no twist, thermal axial): **not flagged**, tip error 0.05 to 4.6 mm |

## What was checked

- `tests/test_main.cpp`, `viewer_world_sensor_faults`: for five fault types, with the guard on and off, the culprit is named within 12
  frames and the corrected tip error is under 3 mm while the raw one is over 2 mm; the invisible swap is never flagged; the helix offset is a
  tie; every frame of every fault, fiber pair and hostile setting is strictly valid JSON (a hand-written checker, since the page calls
  `JSON.parse` on each frame). `sensor_guard_onset` covers the onset restart.
- `cloud/tests/test_site.py`: every element the script looks up exists in the page, every key the page reads is one the World writes, and every
  control is a field the World accepts. Mutation-checked by renaming a key and an id.
- Two scripted sessions in a real browser pane, one per backend, and five headless screenshots: `docs/evidence/dashboard-session.md`,
  `docs/evidence/dashboard-*.png`. No console errors.
- The guard on a stream, healthy and faulty: `results/guard_stream.md`, `docs/SENSOR_GUARD.md` ("Live streams").

## What it is not

- Not connected to a fleet, the API or AWS: the telemetry panel shows what a device would send, it does not read what the cloud received.
  The cloud message has no field for the guard's verdict yet.
- Not evidence about real sensors. The faults are the ones the guard was designed for, the noise is Gaussian, and the guard's threshold (40) was
  chosen from simulated healthy streams (`docs/SENSOR_GUARD.md`). Outside those conditions it can be blind (faults under about 10 microstrain,
  a fault confined to under 12 sections) or wrong (a steady 90 N load has the healthy statistic at about 22, so the margin to the threshold is
  not large).
- The timing boxes in the browser build use the browser's coarse clock.
