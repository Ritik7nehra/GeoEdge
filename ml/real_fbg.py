"""Impact-damage index on real FBG spectra (Mendeley Data, doi 10.17632/9gv36gk59k.1, file 9gv36gk59k-1.zip).

    python3 ml/real_fbg.py <9gv36gk59k-1.zip or the unpacked folder> <out_prefix>

What the files are (checked on the downloaded archive): MATLAB 5 files holding RAW optical spectra, not wavelengths and not the
dataset's damage index. Each `spectra` struct has four interrogator channels (only ch1 and ch2 carry fibers), 58 to 89 scans of
16001 points from 1510 to 1590 nm, in dB. Flat panels FP1 to FP3 carry about 30 FBGs per channel (60 per panel);
mono-stringers 1 and 2 carry 6 to 8 per channel. Each specimen has a pristine recording and one to three recordings after
successive impacts (FP2: one). The impact positions are not given.

What this script does:
  1. finds the FBG peaks (prominence 10 dB) on the median spectrum of each recording and the centroid of the top half of each peak
     in every scan (wavelength, in nm), plus peak power and half-maximum width;
  2. matches peaks across recordings after estimating one common wavelength offset per recording and channel (temperature and
     mounting move all sensors together);
  3. baseline = mean over the EVEN pristine scans; "healthy held-out" = the ODD pristine scans;
  4. for every scan, residual shift = (centroid - baseline) minus the median over the sensors of one channel (the common mode);
  5. index = root-mean-square of the residual shifts over all matched sensors (picometres). ROC/AUC of index, impact scans against
     held-out pristine scans, and the detection rate at the 95th percentile of the held-out pristine scans.

What it does NOT show: (a) pristine and post-impact files are different recording sessions, so anything that changed between
sessions (re-connection, tension, temperature gradient) is mixed into the index; there is no undamaged control session. (b) It tests
damage DETECTION on real sensors, not shape reconstruction (these are not four-fibre shape-sensing data). (c) It is not the dataset's
own global damage index. (d) The ROC saturates (AUC about 1), so it says "separable", not "how well it would work in service".
"""
import glob
import os
import sys
import tempfile
import zipfile

import numpy as np
import pandas as pd
import scipy.io as sio
from scipy.signal import find_peaks

WIN = 120  # samples either side of a peak (0.6 nm)
PANELS = {
    "FP1": ("flat panels/FP1/Pristine/spectra.mat", [f"flat panels/FP1/After impact {i}/spectra.mat" for i in (1, 2, 3)]),
    "FP2": ("flat panels/FP2/Before impact/spectra.mat", ["flat panels/FP2/After impact/spectra.mat"]),
    "FP3": ("flat panels/FP3/Pristine/spectra.mat", [f"flat panels/FP3/After impact {i}/spectra.mat" for i in (2, 4, 6)]),
    "S1": ("mono-stringers/specimen 1/spectra pristine.mat", [f"mono-stringers/specimen 1/spectra after impact {i}.mat" for i in (1, 2, 3)]),
    "S2": ("mono-stringers/specimen 2/spectra pristine.mat", [f"mono-stringers/specimen 2/spectra after impact {i}.mat" for i in (1, 2, 3)]),
}


def state_name(path):
    return path.split("/")[-2] if path.startswith("flat") else path.split("/")[-1][:-4].replace("spectra ", "")


def peak_features(mat, ch):
    S, w = mat[ch], mat["wav"].ravel()
    pk, _ = find_peaks(np.median(S, axis=0), prominence=10, distance=100)
    P = 10 ** (S / 10)
    cen = np.full((S.shape[0], len(pk)), np.nan); pw = cen.copy(); fw = cen.copy()
    for j, p0 in enumerate(pk):
        lo, hi = max(p0 - WIN, 0), min(p0 + WIN + 1, S.shape[1])
        seg, ww = P[:, lo:hi], w[lo:hi]
        mx = seg.max(axis=1, keepdims=True)
        msk = seg > 0.5 * mx
        cen[:, j] = (seg * msk * ww).sum(1) / (seg * msk).sum(1)
        pw[:, j] = 10 * np.log10(mx[:, 0])
        fw[:, j] = msk.sum(1) * (w[1] - w[0])
    return w[pk], cen, pw, fw


def pair(ref, other, tol=0.35):
    """Indices of `other` peaks matching `ref` peaks after one common offset (the offset with most matches within 0.15 nm)."""
    best = (-1, 0.0)
    for off in np.arange(-2.0, 2.0, 0.01):
        n = sum(np.min(np.abs(other - (r + off))) < 0.15 for r in ref)
        if n > best[0]:
            best = (n, off)
    idx = []
    for r in ref:
        d = np.abs(other - (r + best[1])); j = int(np.argmin(d)); idx.append(j if d[j] < tol else -1)
    return np.array(idx), best[1]


def auc(neg, pos):
    neg, pos = np.asarray(neg), np.asarray(pos)
    return float((pos[:, None] > neg[None, :]).mean() + 0.5 * (pos[:, None] == neg[None, :]).mean())


def analyse(root, prefix):
    cache = {}
    def get(path, ch):
        if (path, ch) not in cache:
            cache[(path, ch)] = peak_features(sio.loadmat(os.path.join(root, path))["spectra"][0, 0], ch)
        return cache[(path, ch)]
    scan_rows, sensor_rows, offset_rows = [], [], []
    for name, (base_path, afters) in PANELS.items():
        parts = {}
        for ch in ("ch1", "ch2"):
            wb, cb, pb, fb = get(base_path, ch)
            pairs = {a: pair(wb, get(a, ch)[0]) for a in afters}
            keep = np.ones(len(wb), bool)
            for ix, _ in pairs.values():
                keep &= ix >= 0
            base_c, base_p, base_f = cb[0::2][:, keep].mean(0), pb[0::2][:, keep].mean(0), fb[0::2][:, keep].mean(0)
            parts.setdefault("pristine_heldout", {})[ch] = (cb[1::2][:, keep] - base_c, pb[1::2][:, keep] - base_p, fb[1::2][:, keep] - base_f)
            for a, (ix, off) in pairs.items():
                _, ca, pa, fa = get(a, ch)
                k = ix[keep]
                parts.setdefault(state_name(a), {})[ch] = (ca[:, k] - base_c, pa[:, k] - base_p, fa[:, k] - base_f)
                offset_rows.append(dict(specimen=name, state=state_name(a), channel=ch, offset_nm=off, sensors_matched=int(keep.sum()), baseline_peaks=len(wb)))
        for stn, d in parts.items():
            cm = lambda x: x - np.median(x, axis=1, keepdims=True)
            shift = np.concatenate([cm(d[c][0]) for c in ("ch1", "ch2")], axis=1) * 1000  # pm
            power = np.concatenate([cm(d[c][1]) for c in ("ch1", "ch2")], axis=1)
            width = np.concatenate([cm(d[c][2]) for c in ("ch1", "ch2")], axis=1) * 1000
            for k in range(shift.shape[0]):
                scan_rows.append(dict(specimen=name, state=stn, rms_pm=float(np.sqrt((shift[k] ** 2).mean())), max_pm=float(np.abs(shift[k]).max()),
                                      width_change_pm=float(np.median(np.abs(width[k]))), power_change_db=float(np.median(np.abs(power[k]))),
                                      sensors=shift.shape[1]))
            for j, v in enumerate(np.median(np.abs(shift), axis=0)):
                sensor_rows.append(dict(specimen=name, state=stn, sensor=j, median_abs_residual_pm=float(v)))
    scans = pd.DataFrame(scan_rows)
    states = []
    for (sp, st), g in scans.groupby(["specimen", "state"], sort=False):
        if st == "pristine_heldout":
            continue
        neg = scans[(scans.specimen == sp) & (scans.state == "pristine_heldout")].rms_pm.values
        thr = np.quantile(neg, 0.95)
        states.append(dict(specimen=sp, state=st, impact_scans=len(g), healthy_scans=len(neg), sensors=int(g.sensors.iloc[0]),
                           median_rms_pm=g.rms_pm.median(), healthy_median_rms_pm=float(np.median(neg)), healthy_p95_rms_pm=thr,
                           AUC=auc(neg, g.rms_pm.values), detected_at_healthy_p95=float((g.rms_pm > thr).mean())))
    states = pd.DataFrame(states).round(3)
    scans.to_csv(prefix + "_scans.csv", index=False)
    pd.DataFrame(sensor_rows).to_csv(prefix + "_sensors.csv", index=False)
    pd.DataFrame(offset_rows).round(3).to_csv(prefix + "_alignment.csv", index=False)
    states.to_csv(prefix + "_states.csv", index=False)
    print(states.to_string())
    return states


if __name__ == "__main__":
    src, prefix = sys.argv[1], sys.argv[2] if len(sys.argv) > 2 else "real_fbg"
    if src.lower().endswith(".zip"):
        with zipfile.ZipFile(src) as z:
            if any(n.startswith("/") or ".." in n.split("/") for n in z.namelist()):
                raise SystemExit("archive has unsafe paths")
            tmp = tempfile.mkdtemp(prefix="fbg_")
            z.extractall(tmp)
        src = tmp
    analyse(src, prefix)
