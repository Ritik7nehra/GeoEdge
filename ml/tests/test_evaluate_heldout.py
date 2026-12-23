"""Tests for the statistics and plumbing of ml/evaluate_heldout.py. Standard library only.

  python3 -m unittest discover -s ml/tests -v

The two integration tests need the C++ binary (`make build/geoedge`) and are skipped without it.
"""
import math
import os
import random
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ML = os.path.dirname(HERE)
ROOT = os.path.dirname(ML)
sys.path.insert(0, ML)

import evaluate_heldout as ev  # noqa: E402

BINARY = os.path.join(ROOT, "build", "geoedge")


class Statistics(unittest.TestCase):
    def test_auc_perfect_reversed_and_ties(self):
        self.assertEqual(ev.auc([0.1, 0.2], [0.8, 0.9]), 1.0)
        self.assertEqual(ev.auc([0.8, 0.9], [0.1, 0.2]), 0.0)
        self.assertEqual(ev.auc([0.5, 0.5], [0.5, 0.5]), 0.5)
        self.assertAlmostEqual(ev.auc([0.1, 0.6], [0.5, 0.9]), 0.75)  # 3 of 4 pairs won
        self.assertTrue(math.isnan(ev.auc([], [1.0])))

    def test_auc_matches_brute_force_on_random_data(self):
        rng = random.Random(3)
        neg = [rng.gauss(0, 1) for _ in range(40)]
        pos = [rng.gauss(1, 1) for _ in range(35)]
        brute = sum((p > n) + 0.5 * (p == n) for p in pos for n in neg) / (len(pos) * len(neg))
        self.assertAlmostEqual(ev.auc(neg, pos), brute, places=12)

    def test_percentile_convention(self):
        v = list(range(1, 101))  # 1..100
        self.assertEqual(ev.percentile(v, 0.95), 96)  # rank floor(0.95 * 100) = 95 -> value 96
        self.assertEqual(ev.percentile(v, 0.0), 1)
        self.assertEqual(ev.percentile(v, 1.0), 100)  # clipped to the last element
        self.assertTrue(math.isnan(ev.percentile([], 0.5)))

    def test_wilson_interval(self):
        lo, hi = ev.wilson(5, 10)
        self.assertAlmostEqual(lo, 0.2366, places=3)
        self.assertAlmostEqual(hi, 0.7634, places=3)
        self.assertEqual(ev.wilson(0, 20)[0], 0.0)
        self.assertEqual(ev.wilson(20, 20)[1], 1.0)
        lo, hi = ev.wilson(0, 20)
        self.assertGreater(hi, 0.1)  # zero of twenty does not mean "zero"
        self.assertTrue(all(math.isnan(x) for x in ev.wilson(0, 0)))

    def test_confusion(self):
        self.assertEqual(ev.confusion([1, 1, 0, 0, 1], [1, 0, 0, 1, 1]), (2, 1, 1, 1))

    def test_ece_and_brier(self):
        self.assertAlmostEqual(ev.ece([0.0, 0.0, 1.0, 1.0], [0, 0, 1, 1]), 0.0)
        self.assertAlmostEqual(ev.ece([1.0, 1.0], [0, 0]), 1.0)  # confidently wrong
        self.assertAlmostEqual(ev.ece([0.5] * 4, [0, 1, 0, 1]), 0.0)  # honest coin
        self.assertAlmostEqual(ev.brier([1.0, 0.0], [1, 0]), 0.0)
        self.assertAlmostEqual(ev.brier([0.5, 0.5], [1, 0]), 0.25)
        self.assertTrue(math.isnan(ev.ece([], [])))

    def test_ece_counts_probability_one_in_the_last_bin(self):
        self.assertAlmostEqual(ev.ece([1.0] * 5, [1] * 5), 0.0)


class PlattScaling(unittest.TestCase):
    def sample(self, n, a, b, seed):
        rng = random.Random(seed)
        s = [rng.gauss(0, 2) for _ in range(n)]
        y = [1 if rng.random() < 1 / (1 + math.exp(-(a * x + b))) else 0 for x in s]
        return s, y

    def test_recovers_a_known_calibration(self):
        s, y = self.sample(4000, 1.3, -0.4, 1)
        f = ev.platt_fit(s, y)
        for x in (-3.0, 0.0, 3.0):
            self.assertAlmostEqual(f(x), 1 / (1 + math.exp(-(1.3 * x - 0.4))), delta=0.06)

    def test_improves_calibration_of_a_badly_scaled_score(self):
        s, y = self.sample(3000, 0.4, 0.0, 2)
        raw = [1 / (1 + math.exp(-5 * x)) for x in s]  # overconfident "probability"
        f = ev.platt_fit(raw, y)
        self.assertLess(ev.ece([f(r) for r in raw], y), ev.ece(raw, y))
        self.assertLess(ev.brier([f(r) for r in raw], y), ev.brier(raw, y))

    def test_is_monotone_and_bounded(self):
        s, y = self.sample(500, 1.0, 0.0, 3)
        f = ev.platt_fit(s, y)
        xs = [i / 10 for i in range(-80, 81)]
        ps = [f(x) for x in xs]
        self.assertTrue(all(0.0 <= p <= 1.0 for p in ps))
        self.assertTrue(all(a <= b + 1e-12 for a, b in zip(ps, ps[1:])))

    def test_perfectly_separable_scores_do_not_blow_up(self):
        f = ev.platt_fit([0.0, 0.1, 0.2, 0.8, 0.9, 1.0], [0, 0, 0, 1, 1, 1])
        for x in (-5, 0.0, 0.5, 1.0, 50):
            self.assertTrue(0.0 <= f(x) <= 1.0)
        self.assertLess(f(0.1), 0.2)
        self.assertGreater(f(0.9), 0.8)

    def test_a_score_that_ranks_the_wrong_way_is_not_inverted(self):
        s = [0.1, 0.2, 0.8, 0.9]
        f = ev.platt_fit(s, [1, 1, 0, 0])  # higher score, less damage: a bug upstream, must not be silently "fixed"
        self.assertAlmostEqual(f(0.1), f(0.9), places=6)

    def test_constant_scores(self):
        f = ev.platt_fit([0.5] * 10, [0, 1] * 5)
        self.assertAlmostEqual(f(0.5), 0.5, delta=0.05)


class Parsing(unittest.TestCase):
    def test_timing_lines(self):
        text = "float32  p50 5.4 us  p99 6.1 us  max 40.2 us\nint8     p50 6.1 us  p99 6.8 us  max 31.0 us\n"
        t = ev.parse_timing(text)
        self.assertEqual(t["float32"], (5.4, 6.1, 40.2))
        self.assertEqual(t["int8"], (6.1, 6.8, 31.0))
        self.assertEqual(ev.parse_timing("nothing here"), {})

    def test_csv_readers(self):
        with tempfile.TemporaryDirectory() as d:
            p = os.path.join(d, "r.csv")
            with open(p, "w") as f:
                f.write("run,damaged,float_score,int8_score\n0,1,0.9,0.88\n1,0,0.1,0.12\n")
            rows = ev.read_nn_csv(p)
            self.assertEqual(rows[0]["damaged"], 1.0)
            self.assertAlmostEqual(rows[1]["int8_score"], 0.12)
            with open(p, "w") as f:
                f.write("run,damaged,physics_found,physics_score\n0,1,1,12.5\n")
            self.assertEqual(ev.read_runs_csv(p)[0]["physics_score"], 12.5)

    def test_dataset_header_rejects_other_files(self):
        with tempfile.TemporaryDirectory() as d:
            p = os.path.join(d, "x.bin")
            with open(p, "wb") as f:
                f.write(b"NOTADATA" + b"\0" * 16)
            with self.assertRaises(ValueError):
                ev.read_dataset_header(p)


class Experiment(unittest.TestCase):
    def test_conditions_are_what_the_report_claims(self):
        cs = ev.conditions()
        keys = [c.key for c in cs]
        self.assertEqual(len(keys), len(set(keys)))
        self.assertEqual(len({c.seed for c in cs}), len(cs), "every condition has its own seed")
        noises = {c.noise for c in cs if c.group == "held-out noise"}
        self.assertEqual(noises, {"2", "10", "75", "100"})
        self.assertTrue(noises.isdisjoint({"5", "25", "50"}), "held-out noise levels must not be in the training mixture")
        self.assertEqual(sorted(c.flaw for c in cs if "installed" in c.group), [1, 2, 3, 4])
        self.assertEqual([c.flaw for c in cs if c.group == "held-out sensor placement"], [5])
        self.assertEqual([c.platform for c in cs if c.group == "held-out structure"], ["wing"])
        self.assertEqual(cs[0].group, "in distribution")

    def test_decision_rules_are_fixed_before_the_test_sets(self):
        d = ev.Detector("x", lambda r: r["s"])
        d.threshold = 0.5
        self.assertTrue(d.flag({"s": 0.6}))
        self.assertFalse(d.flag({"s": 0.5}))
        d2 = ev.Detector("y", lambda r: r["s"], flag_of=lambda r: r["f"] > 0.5)
        self.assertTrue(d2.flag({"s": 0.0, "f": 1.0}))

    def test_evaluate_on_a_hand_made_set(self):
        det = ev.Detector("d", lambda r: r["s"])
        det.threshold = 0.5
        rows = [{"s": v} for v in (0.1, 0.2, 0.7, 0.9, 0.6, 0.3)]
        labels = [0, 0, 0, 1, 1, 1]
        det.platt = lambda s: s
        m = ev.evaluate(det, rows, labels)
        self.assertAlmostEqual(m["fa"], 1 / 3)  # 0.7 on a healthy run
        self.assertAlmostEqual(m["recall"], 2 / 3)
        self.assertAlmostEqual(m["precision"], 2 / 3)
        self.assertEqual((m["n_healthy"], m["n_damaged"]), (3, 3))
        self.assertAlmostEqual(m["auc"], 7 / 9)  # 0.9 beats three healthy scores, 0.6 and 0.3 each beat two


@unittest.skipUnless(os.path.exists(BINARY), "build/geoedge not built (make build/geoedge)")
class WithTheCppTools(unittest.TestCase):
    def test_dataset_and_networks_end_to_end(self):
        with tempfile.TemporaryDirectory() as d:
            cond = ev.Condition("tiny", "in distribution", "tiny", seed=5)
            prefix = ev.generate(BINARY, cond, d, runs=6, frames=3)
            n, runs, frames, per_frame = ev.read_dataset_header(prefix + ".bin")
            self.assertEqual((n, runs, frames), (64, 6, 3))
            self.assertEqual(per_frame, 6 + 8 * n, "6 header floats + 3 curvature + 4 strain + 1 mask channel per segment")
            self.assertEqual(os.path.getsize(prefix + ".bin"), 24 + 4 * runs * frames * per_frame)
            self.assertEqual(len(ev.read_runs_csv(prefix + "_runs.csv")), 6)
            for kind in ("curv", "raw"):
                rows, timing = ev.net_scores(BINARY, os.path.join(ROOT, "models", f"arm_{kind}.gemodel"), kind, prefix, d, "tiny")
                self.assertEqual(len(rows), 6)
                for r in rows:
                    self.assertTrue(0.0 <= r["float_score"] <= 1.0 and 0.0 <= r["int8_score"] <= 1.0)
                self.assertIn("float32", timing)
                self.assertIn("int8", timing)

    def test_installed_and_believed_flaws_change_the_data_but_flaw_zero_is_reproducible(self):
        # `geoedge dataset ... 5` (gauges shifted) used to be silently identical to flaw 0
        with tempfile.TemporaryDirectory() as d:
            def physics_scores(flaw, seed):
                c = ev.Condition(f"f{flaw}", "x", "x", flaw=flaw, noise="25", seed=seed)
                return [r["physics_score"] for r in ev.read_runs_csv(ev.generate(BINARY, c, d, runs=8, frames=10) + "_runs.csv")]

            a, b = physics_scores(0, 11), physics_scores(0, 11)
            self.assertEqual(a, b)  # deterministic
            for flaw in (1, 2, 5):
                self.assertNotEqual(physics_scores(flaw, 11), a, f"flaw {flaw} must not be a no-op")


if __name__ == "__main__":
    unittest.main()
