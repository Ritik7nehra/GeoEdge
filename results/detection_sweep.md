# Where damage detection works and where it fails

40 trials per row, 30 frames each, random damage position 80 to 700 mm, random load history.
A loss below 10% is never reported (a design threshold, see DetectorConfig).

## Severity and noise

| noise (microstrain) | true loss | detected | median position error mm | median est. loss |
|---|---|---|---|---|
| 5 | healthy | 0/40 false alarms | - | - |
| 5 | 8% | 0/40 | - | - |
| 5 | 12% | 40/40 | 2.1 | 0.12 |
| 5 | 20% | 40/40 | 2.1 | 0.19 |
| 5 | 40% | 40/40 | 2.3 | 0.39 |
| 50 | healthy | 0/40 false alarms | - | - |
| 50 | 8% | 0/40 | - | - |
| 50 | 12% | 37/40 | 1.7 | 0.11 |
| 50 | 20% | 40/40 | 2.0 | 0.19 |
| 50 | 40% | 40/40 | 2.4 | 0.39 |
| 200 | healthy | 0/40 false alarms | - | - |
| 200 | 8% | 0/40 | - | - |
| 200 | 12% | 16/40 | 1.5 | 0.11 |
| 200 | 20% | 40/40 | 1.6 | 0.17 |
| 200 | 40% | 40/40 | 2.2 | 0.37 |

## Position along the rod (30% loss, 200 microstrain noise: a poor interrogator)

Bending moment falls to zero at the free end, so the bending signal of damage fades there.
Torque is constant along the rod, so the twist measured by the helical fiber does not fade.

| damage centre mm | with tip torque: detected | bending only: detected |
|---|---|---|
| 200 | 40/40 | 40/40 |
| 500 | 40/40 | 40/40 |
| 800 | 40/40 | 40/40 |
| 900 | 40/40 | 29/40 |
| 930 | 40/40 | 2/40 |
| 960 | 37/40 | 0/40 |

## An effect the detector does not model: the rod's own weight

The load fit assumes force and moment at the tip only. A 16 mm glass-fibre rod weighs about 4 N/m;
the tip force here is 30 to 60 N. The mismatch shows up near the free end as apparent *stiffening*,
which is not reported as damage.

| distributed load N/m | healthy rod: false alarms | 20% damage: detected | median position error mm |
|---|---|---|---|
| 0 | 0/40 | 40/40 | 2.6 |
| 4 | 0/40 | 40/40 | 2.6 |
| 40 | 0/40 | 40/40 | 2.9 |
| 80 | 0/40 | 40/40 | 3.0 |
| 120 | 0/40 | 40/40 | 2.9 |

## A sensor fault on a healthy rod

One fiber reads wrong from 300 to 380 mm (below 100%: partly unglued; above: local gain error).
Four fibers for four unknowns leaves no redundancy, so nothing checks a reading against the others.

| faulty fiber | reads | falsely reported as damage | tip error mm |
|---|---|---|---|
| straight 0 | 70% | 0/40 | 2.03 |
| straight 0 | 130% | 20/40 | 2.04 |
| straight 1 | 70% | 0/40 | 0.95 |
| straight 1 | 130% | 8/40 | 0.93 |
| straight 2 | 70% | 0/40 | 2.57 |
| straight 2 | 130% | 12/40 | 2.56 |
| helical | 70% | 0/40 | 0.24 |
| helical | 130% | 0/40 | 0.22 |
