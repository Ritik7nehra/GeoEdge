# Drone arm and tapered swept wing (simulation)

All numbers come from a simulated beam with simulated fiber readings. Nothing here is a flight or lab measurement.

## drone arm

- length 0.30 m, root EI 93.2 N m^2, root GJ 53.2 N m^2, EI tip/root 1.00, bend-twist coupling 0.00
- frame rate 500 Hz, strain noise 5 microstrain per gauge
- first bending mode 55 Hz (Rayleigh estimate); motor imbalance at 100 Hz is applied as a force scaled by the mode's amplification factor

### Geometry errors (5 runs each; 30% stiffness loss at 40% span)

| reconstruction believes | tip error mm | shape RMS mm | tip angle deg | damage found | median location error mm | false alarms on healthy |
|---|---|---|---|---|---|---|
| correct geometry | 0.00 | 0.00 | 0.00 | 5/5 | 0.9 | 0/5 |
| bundle clocked +10 deg | 0.32 | 0.15 | 0.09 | 5/5 | 0.9 | 0/5 |
| one fiber off +10 deg | 0.16 | 0.08 | 0.07 | 5/5 | 0.7 | 0/5 |
| two fibers swapped | 3.30 | 1.61 | 0.99 | 5/5 | 157.3 | 5/5 |
| fiber radius +10% | 0.16 | 0.08 | 0.06 | 5/5 | 0.9 | 0/5 |
| gauges shifted 10 mm | 0.00 | 0.00 | 0.02 | 5/5 | 12.7 | 5/5 |
| segments mis-connected | 0.05 | 0.03 | 0.00 | 5/5 | 0.9 | 0/5 |
| rotations added flat | 0.00 | 0.00 | 0.00 | 5/5 | 0.9 | 0/5 |
| twist ignored | 0.00 | 0.00 | 0.18 | 5/5 | 0.8 | 0/5 |
| temperature as stretch | 0.00 | 0.00 | 0.00 | 5/5 | 0.9 | 0/5 |

### Damage detection: how many of 20 random-position trials were found (median location error)

| noise microstrain | healthy: false alarms | 8% loss | 12% loss | 20% loss | 40% loss |
|---|---|---|---|---|---|
| 5 | 0/20 | 0/20 (0 mm) | 20/20 (1 mm) | 20/20 (1 mm) | 20/20 (1 mm) |
| 25 | 0/20 | 0/20 (0 mm) | 6/20 (0 mm) | 20/20 (0 mm) | 20/20 (1 mm) |
| 100 | 0/20 | 0/20 (0 mm) | 1/20 (1 mm) | 20/20 (0 mm) | 20/20 (0 mm) |

## tapered swept wing

- length 1.20 m, root EI 25.0 N m^2, root GJ 9.0 N m^2, EI tip/root 0.35, bend-twist coupling 0.30
- frame rate 200 Hz, strain noise 5 microstrain per gauge
- elliptical lift, peak 20.8 N/m at 1 g, load factor from manoeuvres and 1-cosine gusts; aileron torque about the spar

### Geometry errors (5 runs each; 30% stiffness loss at 40% span)

| reconstruction believes | tip error mm | shape RMS mm | tip angle deg | damage found | median location error mm | false alarms on healthy |
|---|---|---|---|---|---|---|
| correct geometry | 0.07 | 0.04 | 0.02 | 5/5 | 6.9 | 0/5 |
| bundle clocked +10 deg | 23.10 | 11.93 | 1.40 | 5/5 | 6.9 | 0/5 |
| one fiber off +10 deg | 13.92 | 7.14 | 1.24 | 5/5 | 7.1 | 0/5 |
| two fibers swapped | 224.19 | 115.83 | 13.72 | 5/5 | 1.9 | 3/5 |
| fiber radius +10% | 12.09 | 6.24 | 1.70 | 5/5 | 6.9 | 0/5 |
| gauges shifted 10 mm | 0.27 | 0.13 | 0.14 | 5/5 | 15.3 | 0/5 |
| segments mis-connected | 5.67 | 4.04 | 0.06 | 5/5 | 6.8 | 0/5 |
| rotations added flat | 2.93 | 1.05 | 0.50 | 5/5 | 6.9 | 0/5 |
| twist ignored | 4.96 | 2.29 | 10.63 | 5/5 | 7.3 | 0/5 |
| temperature as stretch | 0.07 | 0.04 | 0.02 | 5/5 | 6.9 | 0/5 |

### Damage detection: how many of 20 random-position trials were found (median location error)

| noise microstrain | healthy: false alarms | 8% loss | 12% loss | 20% loss | 40% loss |
|---|---|---|---|---|---|
| 5 | 0/20 | 0/20 (0 mm) | 20/20 (6 mm) | 20/20 (6 mm) | 20/20 (5 mm) |
| 25 | 0/20 | 0/20 (0 mm) | 16/20 (4 mm) | 20/20 (6 mm) | 20/20 (5 mm) |
| 100 | 0/20 | 0/20 (0 mm) | 2/20 (6 mm) | 20/20 (4 mm) | 20/20 (5 mm) |

## Limit: the detector must know the stiffness profile

Wing, 5 microstrain noise. The simulated wing is tapered with bend-twist coupling; the detector is told something different.

| detector believes | healthy wing: false alarms | 30% loss: found |
|---|---|---|
| the true profile | 0/20 | 20/20 |
| true profile, but no distributed-load model | 8/20 | 20/20 |
| EI taper 15% off | 0/20 | 20/20 |
| no bend-twist coupling | 0/20 | 20/20 |
| uniform stiffness | 16/20 | 20/20 |
