"""Held-out evaluation of the shipped learned detectors against the physics baseline.

  python3 ml/evaluate_heldout.py [--binary build/geoedge] [--models models] [--out results/heldout_eval.md]
                                 [--runs 300] [--frames 40] [--val-runs 600] [--workdir build/heldout] [--quick]

Standard library only: it drives `geoedge dataset` (simulated runs) and `geoedge nn` (the exported networks in C++) and does the
statistics itself, so it needs neither numpy nor torch. Protocol and the reasons for each choice: docs/ML_EVALUATION.md.

Every decision rule is fixed on ONE nominal validation set (arm, noise 5/25/50 microstrain, correct layout) and then applied
unchanged to each held-out condition: the alarm threshold of a network is the 95th percentile of its score on the healthy validation
runs, and the calibration map (Platt scaling) is fitted on the validation set. Nothing is re-tuned on a held-out condition.
"""
import argparse
import csv
import math
import os
import re
import subprocess
import sys
import time
from dataclasses import dataclass

# ---------------------------------------------------------------- statistics (no numpy)


def percentile(values, q):
    """q in [0, 1]; the value at rank floor(q * n), clipped (the convention ml/compare_models.py's np.quantile approximates)."""
    v = sorted(values)
    if not v:
        return float("nan")
    return v[min(len(v) - 1, int(q * len(v)))]


def auc(neg, pos):
    """Probability that a random damaged run scores above a random healthy one (ties count half)."""
    if not neg or not pos:
        return float("nan")
    wins = 0.0
    for p in pos:
        for n in neg:
            wins += 1.0 if p > n else (0.5 if p == n else 0.0)
    return wins / (len(neg) * len(pos))


def wilson(k, n, z=1.96):
    """95 % Wilson score interval for k successes in n trials."""
    if n == 0:
        return (float("nan"), float("nan"))
    p = k / n
    d = 1 + z * z / n
    c = (p + z * z / (2 * n)) / d
    h = z * math.sqrt(p * (1 - p) / n + z * z / (4 * n * n)) / d
    return (max(0.0, c - h), min(1.0, c + h))


def confusion(flags, labels):
    """flags, labels: sequences of 0/1. Returns tp, fp, tn, fn."""
    tp = sum(1 for f, y in zip(flags, labels) if f and y)
    fp = sum(1 for f, y in zip(flags, labels) if f and not y)
    tn = sum(1 for f, y in zip(flags, labels) if not f and not y)
    fn = sum(1 for f, y in zip(flags, labels) if not f and y)
    return tp, fp, tn, fn


def platt_fit(scores, labels, ridge=1e-2, steps=60):
    """Fit p = 1 / (1 + exp(-(a * s + b))) by Newton's method on standardised scores with a small ridge on a.
    Returns a function score -> probability. The slope is never negative: a score that ranks the wrong way would be a bug upstream."""
    n = len(scores)
    mu = sum(scores) / n
    sd = math.sqrt(sum((s - mu) ** 2 for s in scores) / n) or 1.0
    x = [(s - mu) / sd for s in scores]
    a, b = 0.0, math.log(max(1e-6, sum(labels) / n) / max(1e-6, 1 - sum(labels) / n))
    for _ in range(steps):
        g = [0.0, 0.0]
        h = [[ridge, 0.0], [0.0, 1e-9]]
        for xi, yi in zip(x, labels):
            z = max(-30.0, min(30.0, a * xi + b))
            p = 1 / (1 + math.exp(-z))
            w = max(p * (1 - p), 1e-9)
            g[0] += (p - yi) * xi
            g[1] += (p - yi)
            h[0][0] += w * xi * xi
            h[0][1] += w * xi
            h[1][0] += w * xi
            h[1][1] += w
        g[0] += ridge * a
        det = h[0][0] * h[1][1] - h[0][1] * h[1][0]
        if abs(det) < 1e-18:
            break
        da = (h[1][1] * g[0] - h[0][1] * g[1]) / det
        db = (-h[1][0] * g[0] + h[0][0] * g[1]) / det
        a, b = a - da, b - db
        if abs(da) + abs(db) < 1e-10:
            break
    a = max(a, 0.0)

    def predict(s):
        z = max(-30.0, min(30.0, a * (s - mu) / sd + b))
        return 1 / (1 + math.exp(-z))

    return predict


def ece(probs, labels, bins=10):
    """Expected calibration error, equal-width bins on [0, 1]."""
    n = len(probs)
    if n == 0:
        return float("nan")
    total = 0.0
    for k in range(bins):
        lo, hi = k / bins, (k + 1) / bins
        idx = [i for i, p in enumerate(probs) if (lo <= p < hi) or (k == bins - 1 and p >= 1.0)]
        if idx:
            conf = sum(probs[i] for i in idx) / len(idx)
            acc = sum(labels[i] for i in idx) / len(idx)
            total += abs(conf - acc) * len(idx) / n
    return total


def brier(probs, labels):
    return sum((p - y) ** 2 for p, y in zip(probs, labels)) / len(probs) if probs else float("nan")


# ---------------------------------------------------------------- reading what the C++ tools write


def read_runs_csv(path):
    """`geoedge dataset` writes <prefix>_runs.csv: one row per run with the physics detector's result."""
    with open(path, newline="") as f:
        return [{k: float(v) for k, v in row.items()} for row in csv.DictReader(f)]


def read_nn_csv(path):
    """`geoedge nn` writes run,damaged,float_score,int8_score."""
    with open(path, newline="") as f:
        return [{k: float(v) for k, v in row.items()} for row in csv.DictReader(f)]


_TIMING = re.compile(r"^(float32|int8)\s+p50 ([0-9.]+) us\s+p99 ([0-9.]+) us\s+max ([0-9.]+) us", re.M)


def parse_timing(text):
    """Latency lines printed by `geoedge nn`: {'float32': (p50, p99, max), 'int8': (...)} in microseconds per frame."""
    return {m.group(1): (float(m.group(2)), float(m.group(3)), float(m.group(4))) for m in _TIMING.finditer(text)}


def read_dataset_header(path):
    """(n_segments, runs, frames, floats_per_frame) from the first 24 bytes of <prefix>.bin."""
    import struct

    with open(path, "rb") as f:
        magic = f.read(8)
        if magic != b"GEDS0001":
            raise ValueError(f"{path}: not a GeoEdge dataset")
        return struct.unpack("<4i", f.read(16))


# ---------------------------------------------------------------- the experiment


@dataclass(frozen=True)
class Condition:
    key: str
    group: str
    description: str
    platform: str = "arm"
    flaw: int = 0
    noise: str = "mix"  # microstrain, or "mix" = the training mixture (5, 25, 50)
    seed: int = 0


TRAINING_MIX = "5, 25 and 50 microstrain"


def conditions(seed_base=9_000_000):
    c = []

    def add(*a, **k):
        c.append(Condition(*a, seed=seed_base + len(c) * 101, **k))

    add("nominal", "in distribution", "arm, correct layout, noise mix (new random runs)")
    for noise in ("2", "10", "75", "100"):
        add(f"noise{noise}", "held-out noise", f"arm, correct layout, noise {noise} microstrain", noise=noise)
    add("clock", "held-out geometry (installed)", "bundle clocked +10 deg", flaw=1)
    add("onefiber", "held-out geometry (installed)", "one fiber off +10 deg", flaw=2)
    add("swap", "held-out geometry (installed)", "two fibers swapped", flaw=3)
    add("radius", "held-out geometry (installed)", "fiber radius +10 %", flaw=4)
    add("station", "held-out sensor placement", "gauges 10 mm from where the software thinks", flaw=5)
    add("wing", "held-out structure", "1.2 m tapered swept wing (the nets were trained on the 0.30 m arm)", platform="wing")
    return c


def run(cmd, **kw):
    r = subprocess.run(cmd, capture_output=True, text=True, **kw)
    if r.returncode != 0:
        raise RuntimeError(f"{' '.join(cmd)} failed ({r.returncode}): {r.stderr.strip()}")
    return r.stdout


def generate(binary, cond, workdir, runs, frames, healthy_fraction=0.5):
    prefix = os.path.join(workdir, cond.key)
    run([binary, "dataset", cond.platform, prefix, str(runs), str(frames), str(cond.seed), str(cond.flaw), cond.noise, str(healthy_fraction)])
    return prefix


def net_scores(binary, model, kind, prefix, workdir, tag):
    out = os.path.join(workdir, f"{tag}_{kind}.csv")
    text = run([binary, "nn", model, kind, prefix, out])
    return read_nn_csv(out), parse_timing(text)


class Detector:
    """One decision rule: how to read its score from a scored run set, and its alarm."""

    def __init__(self, name, score_of, threshold=None, flag_of=None):
        self.name, self.score_of, self.threshold, self.flag_of = name, score_of, threshold, flag_of
        self.platt = None

    def flag(self, row):
        return self.flag_of(row) if self.flag_of else self.score_of(row) > self.threshold


def evaluate(det, rows, labels):
    scores = [det.score_of(r) for r in rows]
    flags = [1 if det.flag(r) else 0 for r in rows]
    tp, fp, tn, fn = confusion(flags, labels)
    probs = [det.platt(s) for s in scores]
    neg = [s for s, y in zip(scores, labels) if not y]
    pos = [s for s, y in zip(scores, labels) if y]
    return dict(
        auc=auc(neg, pos), n_healthy=tn + fp, n_damaged=tp + fn,
        fa=fp / (tn + fp) if tn + fp else float("nan"), fa_ci=wilson(fp, tn + fp),
        recall=tp / (tp + fn) if tp + fn else float("nan"), recall_ci=wilson(tp, tp + fn),
        precision=tp / (tp + fp) if tp + fp else float("nan"),
        ece=ece(probs, labels), brier=brier(probs, labels))


def pct(x):
    return "n/a" if x != x else f"{100 * x:.0f}%"


def fmt_rate(p, ci):
    return "n/a" if p != p else f"{100 * p:.0f}% ({100 * ci[0]:.0f}-{100 * ci[1]:.0f})"


def main(argv=None):
    ap = argparse.ArgumentParser()
    ap.add_argument("--binary", default="build/geoedge")
    ap.add_argument("--models", default="models")
    ap.add_argument("--out", default="results/heldout_eval.md")
    ap.add_argument("--runs", type=int, default=300)
    ap.add_argument("--frames", type=int, default=40)
    ap.add_argument("--val-runs", type=int, default=600)
    ap.add_argument("--workdir", default="build/heldout")
    ap.add_argument("--quick", action="store_true", help="60 runs, 20 frames, 120 validation runs: a smoke test, not a result")
    a = ap.parse_args(argv)
    if a.quick:
        a.runs, a.frames, a.val_runs = 60, 20, 120
    os.makedirs(a.workdir, exist_ok=True)
    t0 = time.time()

    models = {k: os.path.join(a.models, f"arm_{k}.gemodel") for k in ("curv", "raw")}

    # --- validation: fixes thresholds and calibration, then is never touched again
    val_cond = Condition("validation", "validation", "arm, correct layout, noise mix", seed=8_000_000)
    prefix = generate(a.binary, val_cond, a.workdir, a.val_runs, a.frames)
    val_phys = read_runs_csv(prefix + "_runs.csv")
    val_net, timing = {}, {}
    for kind, path in models.items():
        val_net[kind], timing[kind] = net_scores(a.binary, path, kind, prefix, a.workdir, "validation")
    val_labels = [int(r["damaged"]) for r in val_phys]
    healthy = [i for i, y in enumerate(val_labels) if not y]

    dets = [
        Detector("physics, its own alarm rule", lambda r: r["physics_score"], flag_of=lambda r: r["physics_found"] > 0.5),
        Detector("physics, threshold matched to 5% false alarms", lambda r: r["physics_score"]),
        Detector("curvature net", lambda r: r["float_score"]),
        Detector("raw-strain net", lambda r: r["float_score"]),
    ]
    val_rows = [val_phys, val_phys, val_net["curv"], val_net["raw"]]
    for det, rows in zip(dets, val_rows):
        scores = [det.score_of(r) for r in rows]
        if det.flag_of is None:
            det.threshold = percentile([scores[i] for i in healthy], 0.95)
        det.platt = platt_fit(scores, val_labels)

    # --- held-out conditions
    results = []  # (condition, [metrics per detector])
    q_rows = []  # per condition: (description, agreeing decisions, scored runs, largest score difference), networks only
    for cond in conditions():
        prefix = generate(a.binary, cond, a.workdir, a.runs, a.frames)
        phys = read_runs_csv(prefix + "_runs.csv")
        labels = [int(r["damaged"]) for r in phys]
        nets = {}
        for kind, path in models.items():
            nets[kind], _ = net_scores(a.binary, path, kind, prefix, a.workdir, cond.key)
        per = [evaluate(d, rows, labels) for d, rows in zip(dets, [phys, phys, nets["curv"], nets["raw"]])]
        same = total = 0
        worst = 0.0
        for det, kind in ((dets[2], "curv"), (dets[3], "raw")):
            for r in nets[kind]:
                total += 1
                same += 1 if (r["float_score"] > det.threshold) == (r["int8_score"] > det.threshold) else 0
                worst = max(worst, abs(r["float_score"] - r["int8_score"]))
        q_rows.append((cond.description, same, total, worst))
        results.append((cond, per, phys))
        print(f"  {cond.key}: done ({time.time() - t0:.0f}s)", flush=True)

    # --- report
    L = []
    w = L.append
    w("# Held-out evaluation of the learned detectors (simulation only)")
    w("")
    w("Generated by `ml/evaluate_heldout.py` (standard library only; it drives `geoedge dataset` and `geoedge nn`). Protocol, choices and limits: `docs/ML_EVALUATION.md`.")
    w("")
    w(f"Each test set: {a.runs} simulated runs of {a.frames} frames, half healthy and half damaged (random position, severity 5-60 %, width 6-12 % of the length). "
      f"Validation set (never a test set): {a.val_runs} runs. The two networks are the shipped `models/arm_curv.gemodel` and `models/arm_raw.gemodel`.")
    w("")
    w("Decision rules fixed on the nominal validation set, then applied unchanged everywhere below:")
    w("")
    for d in dets:
        if d.flag_of is None:
            w(f"- **{d.name}**: alarm if score > {d.threshold:.4g} (95th percentile of its healthy validation scores)")
        else:
            w(f"- **{d.name}**: the detector's own alarm (z >= 6 and loss >= 10 %); AUC uses its largest z")
    w("")
    w("`recall` is the fraction of damaged runs alarmed, `false alarm` the fraction of healthy runs alarmed (95 % Wilson interval in brackets), "
      "`precision` is true alarms over all alarms **at the 50/50 class balance of these test sets** (rarer damage in the field would lower it). "
      "`ECE` and `Brier` are for the detector's score turned into a probability by Platt scaling fitted on the validation set only (ECE: 10 equal-width bins).")
    w("")
    w("| condition | detector | AUC | false alarm | recall | precision | ECE | Brier |")
    w("|---|---|---|---|---|---|---|---|")
    last_group = None
    for cond, per, _ in results:
        if cond.group != last_group:
            w(f"| **{cond.group}** | | | | | | | |")
            last_group = cond.group
        for det, m in zip(dets, per):
            w(f"| {cond.description} | {det.name} | {m['auc']:.3f} | {fmt_rate(m['fa'], m['fa_ci'])} | {fmt_rate(m['recall'], m['recall_ci'])} | "
              f"{pct(m['precision'])} | {m['ece']:.3f} | {m['brier']:.3f} |")
    w("")
    w("## Does int8 change the decisions?")
    w("")
    w("Same threshold applied to the float32 and the int8 score of the same run (both networks counted).")
    w("")
    w("| condition | same decision | largest score difference |")
    w("|---|---|---|")
    for desc, same, total, worst in q_rows:
        w(f"| {desc} | {same} of {total} | {worst:.3f} |")
    w("")
    w("## Inference time (the networks, C++, one frame of 64 segments)")
    w("")
    w("| network | float32 p50 / p99 | int8 p50 / p99 |")
    w("|---|---|---|")
    for kind in ("curv", "raw"):
        t = timing[kind]
        w(f"| {kind} | {t['float32'][0]:.1f} / {t['float32'][1]:.1f} us | {t['int8'][0]:.1f} / {t['int8'][1]:.1f} us |")
    w("")
    w("Measured by `geoedge nn` on this machine (20,000 forward passes each); timing of the physics detector is in `results/benchmark.md`.")
    w("")
    w("## What this does not show")
    w("")
    w("- Everything here is **simulated**, by the same simulator that produced the training data. A network that does well on held-out noise, layout errors and a different structure "
      "has been shown robust to those *simulated* shifts, not to real strain data, real adhesive layers, temperature drift, or manufacturing scatter.")
    w("- The training data's own seeds and exact recipe are not stored in this repository; the test seeds here are arbitrary and the run parameters random, so an overlap would be chance, but it cannot be excluded by construction.")
    w("- Held-out *noise* means noise levels outside the training mixture; the noise is still independent Gaussian on every gauge.")
    w("- The nets give a score, not a position, so localisation is not scored here (the physics detector's is in the runs files).")
    w("- Calibration is of the run-level score as a probability **of damage**, after Platt scaling on one nominal validation set. A well-calibrated nominal set says nothing about the held-out ones; the table shows how far it drifts.")
    w("- One damage region per run; losses below 5 % are not generated; the physics detector is told the true stiffness profile of the structure it watches.")
    text = "\n".join(L) + "\n"
    os.makedirs(os.path.dirname(os.path.abspath(a.out)), exist_ok=True)
    with open(a.out, "w") as f:
        f.write(text)
    print(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
