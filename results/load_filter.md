# Error bars on the tip pose, and a Kalman filter on the applied load (simulation)

## Tip pose uncertainty: predicted by first-order propagation vs measured by repeating the noise 3000 times

| structure | quantity | predicted std (um or mrad) | measured std |
|---|---|---|---|
| drone arm | position x | 3.3 | 3.3 |
| drone arm | position y | 3.3 | 3.3 |
| drone arm | orientation about x (mrad) | 0.019 | 0.019 |
| drone arm | orientation about y (mrad) | 0.019 | 0.019 |
| drone arm | orientation about z (mrad) | 0.077 | 0.077 |
| tapered swept wing | position x | 54.8 | 55.6 |
| tapered swept wing | position y | 52.6 | 53.2 |
| tapered swept wing | orientation about x (mrad) | 0.077 | 0.076 |
| tapered swept wing | orientation about y (mrad) | 0.084 | 0.089 |
| tapered swept wing | orientation about z (mrad) | 0.304 | 0.443 |

## Load filter, drone arm (20 runs x 600 frames at 500 Hz, half with 30% damage)

Filter assumes the load moves by about 0.15 N and 0.01 N m per frame (chosen after trying 0.06 N and 0.004 N m, which lagged the thrust changes and gave error bars that were too narrow; it was tuned on this same simulation). Errors are against the true simulated load,
after the first 100 frames. 'inside 95% bar' is how often the true value lay within 1.96 standard deviations
of the estimate (95 is what a well-calibrated bar gives).

| scenario | component | raw fit RMSE | filter RMSE | raw: inside 95% bar | filter: inside 95% bar |
|---|---|---|---|---|---|
| no motor vibration | force x (N) | 0.0854 | 0.0490 | 98% | 98% |
| no motor vibration | force y (N) | 0.3823 | 0.1316 | 97% | 63% |
| no motor vibration | moment x (N m) | 0.0155 | 0.0072 | 98% | 99% |
| no motor vibration | moment y (N m) | 0.0117 | 0.0067 | 98% | 99% |
| no motor vibration | moment z (N m) | 0.0130 | 0.0077 | 98% | 99% |
| 100 Hz motor vibration | force x (N) | 0.0855 | 0.0619 | 97% | 95% |
| 100 Hz motor vibration | force y (N) | 0.3822 | 0.1921 | 97% | 44% |
| 100 Hz motor vibration | moment x (N m) | 0.0155 | 0.0085 | 98% | 98% |
| 100 Hz motor vibration | moment y (N m) | 0.0117 | 0.0073 | 98% | 99% |
| 100 Hz motor vibration | moment z (N m) | 0.0130 | 0.0078 | 98% | 99% |
