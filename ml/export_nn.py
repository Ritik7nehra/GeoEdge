"""Export a trained SegNet to the binary format read by include/geoedge/nn.hpp (float32 and int8).

  python3 ml/export_nn.py <model.pt> <kind: curv|raw> <data_dir> <out_prefix>

Writes <out_prefix>.gemodel and <out_prefix>_vector.bin (one input and PyTorch's output, to check the C++ code).

.gemodel: "GENN0001", int32 layers, then per layer
   int32 cin, cout, kernel, dilation, relu
   float32 weight[cout][cin][kernel], float32 bias[cout]
   float32 weight_scale                      (int8 weights = round(weight / weight_scale))
   float32 input_scale                       (int8 input activation = round(x / input_scale))
and finally float32 output scale of the last layer's input is not needed (the last layer returns float logits).
"""
import os
import struct
import sys

import numpy as np
import torch

sys.path.insert(0, os.path.dirname(__file__))
from common import SegNet, features, load


def main():
    model_path, kind, data_dir, prefix = sys.argv[1:5]
    d = load(os.path.join(data_dir, "val"))
    x = torch.from_numpy(features(d, kind))
    model = SegNet(x.shape[1])
    model.load_state_dict(torch.load(model_path))
    model.eval()
    convs = [model.c1, model.c2, model.c3, model.c4]
    relu = [1, 1, 1, 0]
    # Activation scales from validation frames: 99.99th percentile of |value| entering each layer.
    sub = x[::10]
    scales, a = [], sub
    with torch.no_grad():
        for c, r in zip(convs, relu):
            scales.append(float(np.percentile(a.abs().numpy(), 99.99)) / 127.0)
            a = c(a)
            if r:
                a = torch.relu(a)
    with open(prefix + ".gemodel", "wb") as f:
        f.write(b"GENN0001")
        f.write(struct.pack("<i", len(convs)))
        for c, r, s_in in zip(convs, relu, scales):
            w = c.weight.detach().numpy().astype(np.float32)
            b = c.bias.detach().numpy().astype(np.float32)
            f.write(struct.pack("<5i", c.in_channels, c.out_channels, c.kernel_size[0], c.dilation[0], r))
            f.write(w.tobytes())
            f.write(b.tobytes())
            f.write(struct.pack("<2f", float(np.abs(w).max() / 127.0), s_in))
    i = 5
    with torch.no_grad():
        y = model(x[i:i + 1])
    with open(prefix + "_vector.bin", "wb") as f:
        f.write(x[i].numpy().astype(np.float32).tobytes())
        f.write(y[0].numpy().astype(np.float32).tobytes())
    print("wrote", prefix + ".gemodel", "params", sum(p.numel() for p in model.parameters()))


if __name__ == "__main__":
    main()
