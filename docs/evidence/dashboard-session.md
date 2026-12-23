# Dashboard: what was observed in a browser, 2026-12-22

Two scripted sessions in the Claude desktop app's built-in browser (a Chromium pane), one against `build/geoedge serve` on
`127.0.0.1:8099` (native C++ server, Server-Sent Events) and one against the WebAssembly build on `127.0.0.1:8098`
(`sh scripts/build_site.sh`, served by `python3 -m http.server`). A script clicked the page's own buttons and read the page's own text
after a wait, so what is below is what the page showed, not what the code was expected to show. Each row is one run: the simulation
is seeded, but the clicks were not timed to the frame, so another run gives slightly different numbers. Simulated data throughout.
No console errors were logged in either session. A short third check on the native server, after two fixes, opened the page with
`#fault=2&fiber_a=2&severity=0`, waited, clicked *Clear the fault* and sampled the banner every 0.3 s: it read "Sensor fault and damage alert",
then "Sensor fault clearing", then "Healthy" (before the fix it showed "cannot explain why" for the 2 s hold).

## Native server, default scene (moving load, 30 % damage at 0.35 m, 5 microstrain)

| action (3 to 3.5 s after each click) | health banner | fibers blamed | guard statistic | tip error shown | tip error, other choice |
|---|---|---|---|---|---|
| swap fibers 1 and 2, guard on | sensor fault and damage alert: "fibers 1 and 2 swapped, confidence 100%. Readings corrected" | 1, 2 | 1.3e6, identified | 0.05 mm | 165.30 mm (guard off) |
| same, guard switched off | "Not corrected: shape and damage result are unreliable" | 1, 2 | 4.0e6, identified | 207.27 mm | 0.04 mm (guard on) |
| swap the two helices (3 and 4), guard on | "Damage alert" only; nothing flagged; the page says the swap is "invisible by construction" | none | 3.1, healthy | 11.93 mm | 11.96 mm |
| fiber 0 offset +800 microstrain | "fiber 0 offset, confidence 100%. Readings corrected" | 0 | 1.2e5, identified | 0.04 mm | 35.08 mm |
| fiber 1 gain -30 % | "fiber 1 gain, confidence 100%. Readings corrected" | 1 | 2152, identified | 0.07 mm | 4.42 mm |
| fiber 2 dead | "fiber 2 dead, confidence 100%. Readings corrected" | 2 | 2.9e5, identified | 0.30 mm | 39.81 mm |
| clear the fault | "Damage alert" only | none | 1.9, healthy | 0.04 mm | 0.04 mm |

Alerts list of that session (simulated seconds):

    37.0s Damage alert: about 30% stiffness lost at 0.35 m
    46.0s You injected: Swap fibers 1 & 2
    47.1s Sensor fault: fibers 1 and 2 swapped (confidence 100%); 1.1 s after you injected it, including a 1 s hold
    49.5s You turned the guard's corrections off: the shape is rebuilt from the raw readings
    52.1s You turned the guard's corrections on
    53.6s You injected: Swap the two helices
    54.3s The guard now says: Sensor readings are inconsistent and the guard cannot explain why
    55.6s Sensor alarm cleared
    57.1s You injected: Fiber 0 offset +800 µε
    58.2s Sensor fault: fiber 0 offset (confidence 100%); 1.1 s after you injected it, including a 1 s hold
    60.7s You injected: Fiber 1 gain −30%
    61.3s The guard now says: fiber 1 gain (confidence 100%)
    64.2s You injected: Fiber 2 dies
    64.9s The guard now says: fiber 2 dead (confidence 100%)
    67.7s You cleared the sensor fault
    68.4s The guard now says: Sensor readings are inconsistent and the guard cannot explain why
    69.8s Sensor alarm cleared

Two of those lines are wrong in a way that was fixed afterwards: while a fault is being cleared and the alarm is in its 2-second hold,
the page said "cannot explain why" (the guard had already returned to healthy; the page was reading the status text of a verdict
that no longer flagged). The page now says "Sensor fault clearing" in that state.

## WebAssembly build

Healthy rod (damage slider at 0), then fiber 2 dead:

| state | health banner | tip error shown | tip error, other choice |
|---|---|---|---|
| no fault | healthy | 0.04 mm | 0.06 mm |
| fiber 2 dead, guard off | sensor fault, not corrected | 42.79 mm | 0.56 mm (guard on) |
| fiber 2 dead, guard on | sensor fault, readings corrected | 0.15 mm | 92.84 mm (guard off) |

(The other-choice error is a different frame from the shown one, so the pairs do not have to match between rows.)

## Headless screenshots

`docs/evidence/dashboard-*.png`, taken with headless Chrome against the WebAssembly build after 9 s of virtual time, with the page's
`#key=value` start-up link (for example `#fault=1&fiber_a=1&fiber_b=2&guard=0`):

| file | link | what it shows |
|---|---|---|
| `dashboard-healthy.png` | `#severity=0` | healthy rod, nothing flagged |
| `dashboard-swap-guard-on.png` | `#fault=1&fiber_a=1&fiber_b=2&guard=1` | swap identified, readings corrected, tip error 0.03 mm against 283 mm uncorrected |
| `dashboard-swap-guard-off.png` | `#fault=1&fiber_a=1&fiber_b=2&guard=0` | the same swap, not corrected |
| `dashboard-helix-swap-invisible.png` | `#fault=1&fiber_a=3&fiber_b=4&guard=1` | the swap no consistency check can see: nothing flagged, tip error 10 mm, the page says why |
| `dashboard-fiber-dead-healthy-rod-guard-off.png` | `#fault=2&fiber_a=1&guard=0&severity=0` | a healthy rod with fiber 1 dead and the corrections off: the damage detector raises a false alarm at 0.06 m, tip error 101 mm (1.2 mm with the corrections on) |

The alerts panel in these pictures says "the fault came from the start-up link" instead of a time since injection: the page cannot know
when a link-injected fault began (an earlier version printed the server's clock there, 292 s on a server that had been running a while;
found in a later check on the native server, and fixed).

In headless virtual time the browser's clock is frozen, so the two timing boxes read 0 in these pictures; in a normal browser they show
the measured microseconds (the page already says that the browser's clock is coarse).
