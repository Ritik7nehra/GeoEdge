"""Remaining useful life of a drone arm from the damage-growth history the C++ detector reports.

    ./build/geoedge fatigue 120 fatigue.csv 5
    python3 ml/remaining_life.py fatigue.csv out_prefix

Simulation only. Each simulated arm loses stiffness as loss(t) = L0 * exp(g * t) (t in flight hours) until 50 % is lost.
Every 10 flight hours the detector reports its estimate of the loss. This script

  1. calibrates the detector's estimate against the true loss on the first 40 arms and splits the remaining error into a
     shared per-arm part (the same arm is biased the same way every flight) and a per-flight part,
  2. on the other arms computes a grid posterior over (L0, g) from the reports up to a cut-off time, with that error model,
  3. turns it into a distribution of remaining life and checks how often the true remaining life lies inside the intervals.

The "independent noise" variant ignores the shared part; it is kept to show that it gives intervals that are too narrow.
NASA's CFRP fatigue data (see docs/STUDY.md) can be read into the same (history, hours, est_loss) table, but that has not
been done here: the files were not reachable from where this was built.
"""
import sys

import numpy as np
import pandas as pd


def main(path, prefix):
    d = pd.read_csv(path)
    d = d[d.found == 1].copy()
    cal = d[d.history < 40]
    c = np.polyfit(cal.est_loss, cal.true_loss, 2)
    cal = cal.assign(res=cal.true_loss - np.polyval(c, cal.est_loss))
    b_i = cal.groupby("history").apply(lambda g: (g.res * g.true_loss).sum() / (g.true_loss ** 2).sum())
    cal["e"] = cal.res - cal.history.map(b_i) * cal.true_loss
    s_b, s_e, s_tot = b_i.std(), cal.e.std(), cal.res.std()
    print(f"per-arm relative bias sd {s_b:.4f}, per-flight noise sd {s_e:.5f}")

    L0g = np.exp(np.linspace(np.log(0.005), np.log(0.15), 200))
    gg = np.linspace(0.003, 0.05, 200)
    LL, G = np.meshgrid(L0g, gg, indexing="ij")
    EOL = np.log(0.5 / LL) / G  # hours until 50 % loss

    def wquant(x, w, qs):
        o = np.argsort(x)
        x, w = x[o], w[o]
        cw = np.cumsum(w) / w.sum()
        return np.interp(qs, cw, x)

    def posterior(h, T, correlated):
        r = h[h.hours <= T]
        if len(r) < 3:
            return None
        ll_ = np.zeros_like(LL); lr = np.zeros_like(LL); rr = np.zeros_like(LL)
        for hrs, e in zip(r.hours, r.est_loss):
            l = LL * np.exp(G * hrs)
            res = np.polyval(c, e) - l
            ll_ += l * l; lr += l * res; rr += res * res
        if correlated:  # covariance s_b^2 l l^T + s_e^2 I, inverted with Sherman-Morrison
            lp = -0.5 * (rr / s_e ** 2 - (s_b ** 2 / s_e ** 2) * lr ** 2 / (s_e ** 2 + s_b ** 2 * ll_)) \
                 - 0.5 * np.log(1 + s_b ** 2 * ll_ / s_e ** 2)
        else:
            lp = -0.5 * rr / s_tot ** 2
        w = np.exp(lp - lp.max())
        rul = (EOL - T).ravel()
        keep = rul > -50
        return rul[keep], w.ravel()[keep]

    levels = np.array([0.5, 0.6, 0.7, 0.8, 0.9, 0.95])
    rows = []
    for name, corr in (("independent-noise model", False), ("shared per-arm bias model", True)):
        for T in (50, 100, 150):
            cov = {lv: [] for lv in levels}
            err, width = [], []
            for hid in sorted(d.history.unique()):
                if hid < 40:
                    continue
                h = d[d.history == hid]
                tr = h.true_rul_hours.iloc[0]
                if tr <= T:
                    continue
                p = posterior(h, T, corr)
                if p is None:
                    continue
                q = wquant(*p, np.concatenate([(1 - levels) / 2, 1 - (1 - levels) / 2, [0.5]]))
                for i, lv in enumerate(levels):
                    cov[lv].append(q[i] <= tr - T <= q[len(levels) + i])
                err.append(q[-1] - (tr - T))
                i90 = list(levels).index(0.9)
                width.append(q[len(levels) + i90] - q[i90])
            rows.append(dict(model=name, T_obs_h=T, n_arms=len(err), median_abs_err_h=np.median(np.abs(err)),
                             mean_90_width_h=np.mean(width), **{f"cov_{int(lv * 100)}": np.mean(v) for lv, v in cov.items()}))
    out = pd.DataFrame(rows).round(3)
    out.to_csv(prefix + "_remaining_life.csv", index=False)
    print(out.to_string())


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
