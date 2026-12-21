# Better learned detectors? (simulated drone arm, curvature input)

Four networks, same 12-epoch recipe (Adam, one-cycle, BCE with pos_weight 4), same test runs. `small` is the shipped net (2945 parameters);
`wide` has 24 channels, 4 dilated layers (9241 parameters, receptive field 61 segments). `nominal` = trained on the nominal layout only;
`random` = trained on 600 nominal + 450 each of three installed layout errors (bundle clocked, one fibre +10 deg, radius +10 %).
Two fibres swapped is in no training set. The alarm threshold of each model is the 95th percentile of its score on healthy runs of the nominal validation set.
Cells: AUC / false alarm rate on healthy runs / detection rate on damaged runs.

| test set | small_nominal | wide_nominal | small_random | wide_random |
|---|---|---|---|---|
| nominal layout | 0.9989 / 7% / 100% | 0.9979 / 8% / 99% | 0.9988 / 11% / 100% | 0.9981 / 8% / 99% |
| bundle clocked +10 deg | 0.9986 / 9% / 100% | 0.9984 / 13% / 99% | 0.9973 / 14% / 100% | 0.9975 / 7% / 100% |
| one fibre off +10 deg | 0.9964 / 2% / 98% | 0.9996 / 2% / 99% | 0.9998 / 4% / 100% | 0.9999 / 3% / 100% |
| radius +10 % | 0.9998 / 4% / 100% | 0.9998 / 2% / 100% | 1.0 / 6% / 100% | 0.9999 / 2% / 100% |
| two fibres swapped (never trained on) | 0.4796 / 0% / 0% | 0.5497 / 0% / 0% | 0.538 / 0% / 0% | 0.4992 / 0% / 0% |

## Reading it

- On the nominal layout all four are within noise of each other (AUC 0.998 to 0.999; with 293 healthy runs a false-alarm rate has a standard error of about 1.5 points).
- Training on mixed layout errors lifted the one-fibre-off case for the small net from AUC 0.9964 to 0.9998 (the wide net trained on the nominal layout alone already reached 0.9996, and radius +10 % was at 0.9998 for every model), but it did not reduce false alarms on the nominal layout, and the small net got slightly worse on it (10.6 % false alarms against 7.2 %). Only the wide net trained on the mix cut false alarms on the clocked bundle (7.4 % against 8.9 % to 13.9 %), a gap about the size of the noise.
- The wider net did not beat the small one. At roughly 3 times the parameters the cost (and C++ code limits `kMaxCh=16`, `kMaxLayers=4`) is not justified by these results, so the shipped model stays the small net.
- Two fibres swapped stays undetected by all four (AUC 0.48 to 0.55, 0 % detection, 0 % false alarms: the nets read the wrong geometry as 'no damage'). More capacity and more training variety do not fix a failure no training run contained. Four fibres for four unknowns leave no redundancy to expose it; a fifth fibre or a consistency check is the fix, not a better net.
- Same simulator for training and testing; nothing here says anything about hardware.
