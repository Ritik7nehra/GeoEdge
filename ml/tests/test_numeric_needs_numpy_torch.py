"""Checks of ml/common.py that need numpy and torch. They are SKIPPED when those are missing, which is the case on the machine this
file was written on: it has not been executed there. They are small and mirror what test_contracts.py pins down structurally.
"""
import os
import struct
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))

try:
    import numpy as np
    import torch  # noqa: F401

    import common

    HAVE = True
except ImportError:
    HAVE = False


@unittest.skipUnless(HAVE, "numpy and torch are not installed")
class Common(unittest.TestCase):
    def write_dataset(self, prefix, n=8, runs=2, frames=3):
        per_frame = 6 + 8 * n
        raw = np.arange(runs * frames * per_frame, dtype=np.float32).reshape(runs * frames, per_frame)
        raw[:, 0] = np.repeat(np.arange(runs), frames)
        with open(prefix + ".bin", "wb") as f:
            f.write(b"GEDS0001")
            f.write(struct.pack("<4i", n, runs, frames, per_frame))
            f.write(raw.tobytes())
        return raw

    def test_load_slices_the_columns_the_writer_writes(self):
        with tempfile.TemporaryDirectory() as d:
            raw = self.write_dataset(os.path.join(d, "x"))
            data = common.load(os.path.join(d, "x"))
            n = 8
            self.assertEqual(data["kappa"].shape, (6, 3, n))
            self.assertEqual(data["strain"].shape, (6, 4, n))
            np.testing.assert_array_equal(data["mask"], raw[:, 6 + 7 * n:6 + 8 * n])
            np.testing.assert_array_equal(data["kappa"][:, 0, :], raw[:, 6:6 + n])

    def test_features_channels_and_scaling(self):
        with tempfile.TemporaryDirectory() as d:
            self.write_dataset(os.path.join(d, "x"))
            data = common.load(os.path.join(d, "x"))
            curv, raw = common.features(data, "curv"), common.features(data, "raw")
            self.assertEqual(curv.shape[1], 4)  # kx, ky, kz, position
            self.assertEqual(raw.shape[1], 5)  # four fibers + position
            np.testing.assert_allclose(curv[:, 3, :], np.broadcast_to((np.arange(8) + 0.5) / 8, (6, 8)), rtol=1e-6)
            np.testing.assert_allclose(curv[:, 0, :], data["kappa"][:, 0, :] / common.KAPPA_SCALE, rtol=1e-6)

    def test_segnet_output_shape_and_receptive_field(self):
        net = common.SegNet(4)
        x = torch.zeros(2, 4, 64)
        self.assertEqual(tuple(net(x).shape), (2, 64))
        # a change further than 14 segments away cannot reach the output of segment 32
        net.eval()
        base = net(x)[0, 32].item()
        x2 = x.clone()
        x2[0, :, 32 + 15] = 5.0
        self.assertAlmostEqual(net(x2)[0, 32].item(), base, places=6)


if __name__ == "__main__":
    unittest.main()
