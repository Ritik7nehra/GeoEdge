"""Reading GeoEdge datasets (written by `geoedge dataset`) and the small fully-convolutional detector."""
import numpy as np
import torch
import torch.nn as nn

KAPPA_SCALE = 0.05    # typical curvature [1/m]; inputs are divided by this
STRAIN_SCALE = 5e-4   # typical strain


def load(prefix):
    """Return (frames, runs). frames: dict of float32 arrays, one row per frame; runs: dict of per-run arrays."""
    with open(prefix + ".bin", "rb") as f:
        magic = f.read(8)
        if magic != b"GEDS0001":
            raise ValueError(f"{prefix}.bin: not a GeoEdge dataset")
        n, runs, frames, per_frame = np.frombuffer(f.read(16), dtype=np.int32)
        raw = np.fromfile(f, dtype=np.float32)
    raw = raw.reshape(-1, per_frame)
    assert raw.shape[0] == runs * frames, "truncated dataset"
    d = {
        "run": raw[:, 0].astype(np.int32),
        "damaged": raw[:, 2],
        "centre": raw[:, 3],
        "severity": raw[:, 4],
        "noise": raw[:, 5],
        "kappa": raw[:, 6:6 + 3 * n].reshape(-1, 3, n),
        "strain": raw[:, 6 + 3 * n:6 + 7 * n].reshape(-1, 4, n),
        "mask": raw[:, 6 + 7 * n:6 + 8 * n],
    }
    d["n"], d["runs"], d["frames"] = int(n), int(runs), int(frames)
    return d


def features(d, kind):
    """Network input (frames, channels, N). 'curv' = reconstructed curvature, 'raw' = fiber strain."""
    n = d["n"]
    pos = np.broadcast_to(((np.arange(n) + 0.5) / n).astype(np.float32), (d["kappa"].shape[0], 1, n))
    base = d["kappa"] / KAPPA_SCALE if kind == "curv" else d["strain"] / STRAIN_SCALE
    return np.concatenate([base, pos], axis=1).astype(np.float32)


class SegNet(nn.Module):
    """Per-segment damage logit from a profile along the beam. Receptive field 29 segments."""

    def __init__(self, cin, width=16):
        super().__init__()
        self.c1 = nn.Conv1d(cin, width, 5, padding=2)
        self.c2 = nn.Conv1d(width, width, 5, padding=4, dilation=2)
        self.c3 = nn.Conv1d(width, width, 5, padding=8, dilation=4)
        self.c4 = nn.Conv1d(width, 1, 1)

    def forward(self, x):
        x = torch.relu(self.c1(x))
        x = torch.relu(self.c2(x))
        x = torch.relu(self.c3(x))
        return self.c4(x).squeeze(1)


def run_scores(model, d, kind, smooth=5, skip_tip=3):
    """Average the per-segment probability over each run's frames; score = largest smoothed value."""
    model.eval()
    x = torch.from_numpy(features(d, kind))
    out = np.empty((x.shape[0], d["n"]), dtype=np.float32)
    with torch.no_grad():
        for i in range(0, x.shape[0], 4096):
            out[i:i + 4096] = torch.sigmoid(model(x[i:i + 4096])).numpy()
    runs, frames, n = d["runs"], d["frames"], d["n"]
    p = out.reshape(runs, frames, n).mean(axis=1)
    k = np.ones(smooth, dtype=np.float32) / smooth
    ps = np.stack([np.convolve(r, k, mode="same") for r in p])
    ps[:, n - skip_tip:] = 0
    return ps.max(axis=1), ps.argmax(axis=1), ps
