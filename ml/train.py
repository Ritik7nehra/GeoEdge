"""Train the two learned detectors on simulated drone-arm runs and score every test set.

  python3 ml/train.py <data_dir> <out_dir> [epochs]

Needs in <data_dir>: train, val, test_nom, test_flaw1..4  (each .bin + _runs.csv from `geoedge dataset`).
Writes <out_dir>/curv.pt, raw.pt, and scores_<set>.csv (one row per run: physics and both learned scores).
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


def read_csv(path):
    with open(path) as f:
        return list(csv.DictReader(f))


def train_one(kind, data, val, epochs, seed=0):
    torch.manual_seed(seed)
    np.random.seed(seed)
    x = torch.from_numpy(features(data, kind))
    y = torch.from_numpy(data["mask"])
    model = SegNet(x.shape[1])
    opt = torch.optim.Adam(model.parameters(), lr=2e-3)
    steps = epochs * ((x.shape[0] + 255) // 256)
    sched = torch.optim.lr_scheduler.OneCycleLR(opt, max_lr=3e-3, total_steps=steps)
    pos_weight = torch.tensor(4.0)
    lossf = nn.BCEWithLogitsLoss(pos_weight=pos_weight)
    t0 = time.time()
    for ep in range(epochs):
        model.train()
        perm = torch.randperm(x.shape[0])
        tot = 0.0
        for i in range(0, x.shape[0], 256):
            idx = perm[i:i + 256]
            opt.zero_grad()
            loss = lossf(model(x[idx]), y[idx])
            loss.backward()
            opt.step()
            sched.step()
            tot += loss.item() * len(idx)
        print(f"  [{kind}] epoch {ep + 1}/{epochs} loss {tot / x.shape[0]:.4f}  ({time.time() - t0:.0f}s)", flush=True)
    return model


def main():
    data_dir, out_dir = sys.argv[1], sys.argv[2]
    epochs = int(sys.argv[3]) if len(sys.argv) > 3 else 12
    os.makedirs(out_dir, exist_ok=True)
    train = load(os.path.join(data_dir, "train"))
    val = load(os.path.join(data_dir, "val"))
    models = {}
    for kind in ("curv", "raw"):
        models[kind] = train_one(kind, train, val, epochs)
        torch.save(models[kind].state_dict(), os.path.join(out_dir, f"{kind}.pt"))
    del train
    for name in ["val", "test_nom", "test_flaw1", "test_flaw2", "test_flaw3", "test_flaw4"]:
        d = load(os.path.join(data_dir, name))
        runs = read_csv(os.path.join(data_dir, name + "_runs.csv"))
        sc = {k: run_scores(models[k], d, k) for k in models}
        n = d["n"]
        with open(os.path.join(out_dir, f"scores_{name}.csv"), "w", newline="") as f:
            w = csv.writer(f)
            w.writerow(["run", "damaged", "severity", "centre_frac", "noise_uE", "flaw", "physics_found", "physics_score",
                        "physics_pos_frac", "curv_score", "curv_pos_frac", "raw_score", "raw_pos_frac"])
            for r, row in enumerate(runs):
                w.writerow([row["run"], row["damaged"], row["severity"], float(row["centre_m"]) / 0.30, row["noise_uE"], row["flaw"],
                            row["physics_found"], row["physics_score"], float(row["physics_pos_m"]) / 0.30,
                            f"{sc['curv'][0][r]:.5f}", f"{(sc['curv'][1][r] + 0.5) / n:.4f}",
                            f"{sc['raw'][0][r]:.5f}", f"{(sc['raw'][1][r] + 0.5) / n:.4f}"])
        print("scored", name, flush=True)


if __name__ == "__main__":
    main()
