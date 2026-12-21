"""Compare four learned detectors on the simulated drone arm (curvature input only).

  python3 ml/compare_models.py <data_dir> <out.csv> [epochs]

Models
  small_nominal  the shipped network (16 channels, 3 conv layers), trained on nominal fiber layouts only
  wide_nominal   24 channels, 4 dilated layers (receptive field 61 segments), nominal layouts only
  small_random   the small network trained on a mix: 600 nominal runs + 450 each of three installed layout errors
                 (bundle clocked, one fibre off, radius +10 %)
  wide_random    the wide network on the same mix
Held out from every training set: the "two fibres swapped" error, so that column says whether randomising over some layout
errors helps with a kind of error the network never saw.
The alarm threshold of every model is the 95th percentile of its score on healthy runs of the NOMINAL validation set.
Needs in <data_dir>: train, val, test_nom, test_flaw1..4, dr_nom, dr_flaw1, dr_flaw2, dr_flaw4.
"""
import csv
import os
import sys
import time

import numpy as np
import torch
import torch.nn as nn

sys.path.insert(0, os.path.dirname(__file__))
from common import SegNet, features, load, run_scores


class WideNet(nn.Module):
    def __init__(self, cin, width=24, dils=(1, 2, 4, 8)):
        super().__init__()
        layers, c = [], cin
        for d in dils:
            layers += [nn.Conv1d(c, width, 5, padding=2 * d, dilation=d), nn.ReLU()]
            c = width
        layers.append(nn.Conv1d(c, 1, 1))
        self.net = nn.Sequential(*layers)

    def forward(self, x):
        return self.net(x).squeeze(1)


def concat(sets):
    out = {k: np.concatenate([s[k] for s in sets]) for k in ("damaged", "centre", "severity", "noise", "kappa", "strain", "mask")}
    out["n"], out["frames"] = sets[0]["n"], sets[0]["frames"]
    out["runs"] = sum(s["runs"] for s in sets)
    return out


def train(model, data, epochs, seed=0):
    torch.manual_seed(seed)
    x, y = torch.from_numpy(features(data, "curv")), torch.from_numpy(data["mask"])
    opt = torch.optim.Adam(model.parameters(), lr=2e-3)
    steps = epochs * ((x.shape[0] + 255) // 256)
    sched = torch.optim.lr_scheduler.OneCycleLR(opt, max_lr=3e-3, total_steps=steps)
    lossf = nn.BCEWithLogitsLoss(pos_weight=torch.tensor(4.0))
    t0 = time.time()
    for ep in range(epochs):
        model.train()
        perm = torch.randperm(x.shape[0])
        for i in range(0, x.shape[0], 256):
            idx = perm[i:i + 256]
            opt.zero_grad()
            lossf(model(x[idx]), y[idx]).backward()
            opt.step()
            sched.step()
    print(f"  trained {sum(p.numel() for p in model.parameters())} parameters in {time.time() - t0:.0f} s", flush=True)
    return model


def auc(neg, pos):
    neg, pos = np.asarray(neg), np.asarray(pos)
    return float((pos[:, None] > neg[None, :]).mean() + 0.5 * (pos[:, None] == neg[None, :]).mean())


def run_damaged(path):
    with open(path) as f:
        return np.array([int(float(r["damaged"])) for r in csv.DictReader(f)])


def main():
    data_dir, out_csv = sys.argv[1], sys.argv[2]
    epochs = int(sys.argv[3]) if len(sys.argv) > 3 else 12
    L = lambda n: load(os.path.join(data_dir, n))
    nominal = L("train")
    mixed = concat([L("dr_nom"), L("dr_flaw1"), L("dr_flaw2"), L("dr_flaw4")])
    models = {}
    small = SegNet(4)
    small.load_state_dict(torch.load(os.path.join(os.path.dirname(data_dir.rstrip("/")), "ml_out", "curv.pt")))
    models["small_nominal"] = small
    models["wide_nominal"] = train(WideNet(4), nominal, epochs)
    models["small_random"] = train(SegNet(4), mixed, epochs)
    models["wide_random"] = train(WideNet(4), mixed, epochs)
    val, val_dam = L("val"), run_damaged(os.path.join(data_dir, "val_runs.csv"))
    rows = []
    sets = ["test_nom", "test_flaw1", "test_flaw2", "test_flaw4", "test_flaw3"]
    names = {"test_nom": "nominal layout", "test_flaw1": "bundle clocked +10 deg", "test_flaw2": "one fibre off +10 deg",
             "test_flaw4": "radius +10 %", "test_flaw3": "two fibres swapped (never trained on)"}
    for mname, m in models.items():
        thr = np.quantile(run_scores(m, val, "curv")[0][val_dam == 0], 0.95)
        for s in sets:
            d, dam = L(s), run_damaged(os.path.join(data_dir, s + "_runs.csv"))
            sc = run_scores(m, d, "curv")[0]
            rows.append(dict(model=mname, test=names[s], parameters=sum(p.numel() for p in m.parameters()), AUC=round(auc(sc[dam == 0], sc[dam == 1]), 4),
                             false_alarm=round(float((sc[dam == 0] > thr).mean()), 3), detected=round(float((sc[dam == 1] > thr).mean()), 3),
                             n_healthy=int((dam == 0).sum()), n_damaged=int((dam == 1).sum())))
            print(rows[-1], flush=True)
    with open(out_csv, "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=list(rows[0]))
        w.writeheader()
        w.writerows(rows)


if __name__ == "__main__":
    main()
