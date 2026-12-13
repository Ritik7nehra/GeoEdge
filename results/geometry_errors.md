# What each geometry error does

Same data, 90 frames of moving load, 30% stiffness loss at 350 mm, 5 microstrain noise.
`temperature as stretch` also warms the rod by 100 microstrain (in that row only).
"False alarm" is the same setup on a healthy rod.

| reconstruction believes | tip error mm | shape RMS mm | tip angle deg | damage found at mm | est. loss | false alarm |
|---|---|---|---|---|---|---|
| correct geometry | 0.05 | 0.02 | 0.01 | 351 | 0.30 | no |
| bundle clocked +10 deg | 21.62 | 10.58 | 1.86 | 351 | 0.30 | no |
| one fiber off +10 deg | 8.17 | 4.03 | 1.20 | 351 | 0.30 | no |
| two fibers swapped | 154.84 | 75.75 | 13.38 | 347 | 0.20 | no |
| fiber radius +10% | 11.34 | 5.54 | 1.41 | 351 | 0.30 | no |
| gauges shifted 10 mm | 0.63 | 0.31 | 0.27 | 361 | 0.29 | no |
| segments mis-connected | 4.48 | 3.18 | 0.03 | 351 | 0.30 | no |
| rotations added flat | 0.92 | 0.32 | 0.21 | 351 | 0.30 | no |
| twist ignored | 3.75 | 1.63 | 6.87 | 352 | 0.30 | no |
| temperature as stretch | 0.21 | 0.09 | 0.37 | 351 | 0.30 | no |

## When does composing rotations properly matter?

Tip error of the correct SE(3) integration and of the flat one (rotation vectors added).
Fixed 40 N downward plus 20 N sideways, with increasing tip torque.

| tip torque N m | correct: tip error mm | flat: tip error mm | flat: tip angle error deg |
|---|---|---|---|
| 0 | 0.04 | 0.04 | 0.02 |
| 5 | 0.04 | 1.34 | 0.30 |
| 10 | 0.04 | 2.65 | 0.59 |
| 20 | 0.05 | 5.27 | 1.16 |
| 30 | 0.11 | 7.95 | 1.70 |
