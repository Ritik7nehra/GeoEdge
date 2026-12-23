"""Contract tests between the PyTorch scripts in ml/ and the C++ side. Standard library only, so they run without numpy or torch.

The scripts themselves (train.py, compare_models.py, export_nn.py, common.py) need numpy and torch and cannot be run here; what these
tests pin down is everything that must stay in step with the C++ code, by reading the scripts as text / syntax trees:

  * the input scaling constants (ml/common.py  <->  include/geoedge/nn.hpp)
  * the dataset file layout (ml/common.py's reader  <->  src/dataset.cpp's writer)
  * the network architecture (ml/common.py's SegNet  <->  the shipped models/*.gemodel files  <->  nn.hpp's limits)
  * the scripts at least parse
"""
import ast
import os
import re
import struct
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ML = os.path.dirname(HERE)
ROOT = os.path.dirname(ML)


def read(*parts):
    with open(os.path.join(ROOT, *parts)) as f:
        return f.read()


def module_constants(path):
    tree = ast.parse(read(*path))
    out = {}
    for node in tree.body:
        if isinstance(node, ast.Assign) and len(node.targets) == 1 and isinstance(node.targets[0], ast.Name):
            try:
                out[node.targets[0].id] = ast.literal_eval(node.value)
            except ValueError:
                pass
    return out


def find_function(tree, name):
    for node in ast.walk(tree):
        if isinstance(node, ast.FunctionDef) and node.name == name:
            return node
    raise AssertionError(f"function {name} not found")


class ScriptsParse(unittest.TestCase):
    def test_every_script_compiles(self):
        for name in sorted(os.listdir(ML)):
            if name.endswith(".py"):
                with self.subTest(name):
                    compile(read("ml", name), name, "exec")


class Scaling(unittest.TestCase):
    def test_input_scales_match_the_cpp_detector(self):
        py = module_constants(("ml", "common.py"))
        hpp = read("include", "geoedge", "nn.hpp")
        kappa = float(re.search(r"kKappaScale\s*=\s*([0-9.eE+-]+)f", hpp).group(1))
        strain = float(re.search(r"kStrainScale\s*=\s*([0-9.eE+-]+)f", hpp).group(1))
        self.assertAlmostEqual(py["KAPPA_SCALE"], kappa, places=12)
        self.assertAlmostEqual(py["STRAIN_SCALE"], strain, places=12)


class DatasetLayout(unittest.TestCase):
    """common.load() slices columns out of one row per frame; the C++ writer decides what is in each column."""

    def reader_columns(self, n):
        tree = ast.parse(read("ml", "common.py"))
        load = find_function(tree, "load")
        cols = {}
        for node in ast.walk(load):
            if isinstance(node, ast.Dict):
                for k, v in zip(node.keys, node.values):
                    sub = v
                    while not isinstance(sub, ast.Subscript):  # unwrap .astype(...) / .reshape(...)
                        sub = sub.func.value if isinstance(sub, ast.Call) else sub.value
                    idx = sub.slice
                    if isinstance(idx, ast.Index):  # Python 3.8
                        idx = idx.value
                    col = idx.elts[1]
                    if isinstance(col, ast.Slice):
                        lo = eval(compile(ast.Expression(col.lower), "", "eval"), {"n": n})
                        hi = eval(compile(ast.Expression(col.upper), "", "eval"), {"n": n})
                        cols[k.value] = (lo, hi)
                    else:
                        c = eval(compile(ast.Expression(col), "", "eval"), {"n": n})
                        cols[k.value] = (c, c + 1)
        return cols

    def test_reader_columns_match_the_writer(self):
        n = 64
        cols = self.reader_columns(n)
        self.assertEqual(cols["damaged"], (2, 3))
        self.assertEqual(cols["centre"], (3, 4))
        self.assertEqual(cols["severity"], (4, 5))
        self.assertEqual(cols["noise"], (5, 6))
        self.assertEqual(cols["kappa"], (6, 6 + 3 * n))
        self.assertEqual(cols["strain"], (6 + 3 * n, 6 + 7 * n))
        self.assertEqual(cols["mask"], (6 + 7 * n, 6 + 8 * n))
        # ... and that is what the C++ writer says it writes
        cpp = read("src", "dataset.cpp")
        self.assertIn("6 + 3 * kN + 4 * kN + kN", cpp)
        self.assertIn("run(1) frame(1) damaged(1) centre(1) severity(1) noise_uE(1)", cpp)
        order = [m.start() for m in (re.search(p, cpp) for p in (r"curvature\[3\]\[N\]", r"strain\[4\]\[N\]", r"mask\[N\]"))]
        self.assertEqual(order, sorted(order))

    def test_magic_and_header_agree_everywhere(self):
        self.assertIn('b"GEDS0001"', read("ml", "common.py"))
        self.assertIn('"GEDS0001"', read("src", "dataset.cpp"))
        self.assertIn('"GEDS0001"', read("src", "nn_cmd.cpp"))
        self.assertIn("np.frombuffer(f.read(16), dtype=np.int32)", read("ml", "common.py"))  # n, runs, frames, floats per frame
        self.assertIn("const std::int32_t header[4] = {kN, runs, frames, per_frame}", read("src", "dataset.cpp"))

    def test_features_put_position_last(self):
        # nn.hpp feeds [channels..., position] in this order; the models were trained with it
        src = read("ml", "common.py")
        self.assertRegex(src, r"np\.concatenate\(\[base, pos\], axis=1\)")
        hpp = read("include", "geoedge", "nn.hpp")
        self.assertIn("kMaxInputCh", hpp)


class Architecture(unittest.TestCase):
    def python_layers(self):
        """SegNet's convolutions as (kernel, padding, dilation, last) read from the class body."""
        tree = ast.parse(read("ml", "common.py"))
        seg = next(n for n in tree.body if isinstance(n, ast.ClassDef) and n.name == "SegNet")
        init = next(n for n in seg.body if isinstance(n, ast.FunctionDef) and n.name == "__init__")
        convs = []
        for node in ast.walk(init):
            if isinstance(node, ast.Call) and isinstance(node.func, ast.Attribute) and node.func.attr == "Conv1d":
                kw = {k.arg: ast.literal_eval(k.value) for k in node.keywords if isinstance(k.value, ast.Constant)}
                kernel = ast.literal_eval(node.args[2])
                convs.append((kernel, kw.get("padding", 0), kw.get("dilation", 1)))
        return convs

    def model_layers(self, name):
        with open(os.path.join(ROOT, "models", name), "rb") as f:
            data = f.read()
        self.assertEqual(data[:8], b"GENN0001")
        (count,) = struct.unpack("<i", data[8:12])
        off, layers = 12, []
        for _ in range(count):
            cin, cout, k, dil, relu = struct.unpack("<5i", data[off:off + 20])
            off += 20 + 4 * (cout * cin * k + cout + 2)
            layers.append(dict(cin=cin, cout=cout, k=k, dil=dil, relu=relu))
        self.assertEqual(off, len(data), "no bytes left over: the file is exactly what the format says")
        return layers

    def test_shipped_models_have_the_architecture_common_py_defines(self):
        convs = self.python_layers()
        self.assertEqual(convs, [(5, 2, 1), (5, 4, 2), (5, 8, 4), (1, 0, 1)])
        for name, cin in (("arm_curv.gemodel", 4), ("arm_raw.gemodel", 5)):
            with self.subTest(name):
                layers = self.model_layers(name)
                self.assertEqual(len(layers), len(convs))
                self.assertEqual(layers[0]["cin"], cin)
                for L, (k, pad, dil) in zip(layers, convs):
                    self.assertEqual((L["k"], L["dil"]), (k, dil))
                    self.assertEqual(pad, dil * (k // 2), "'same' padding, which is what nn.hpp assumes")
                self.assertEqual([L["relu"] for L in layers], [1, 1, 1, 0])
                self.assertEqual(layers[-1]["cout"], 1)
                self.assertEqual({L["cout"] for L in layers[:-1]}, {16})

    def test_cpp_limits_admit_the_shipped_models(self):
        hpp = read("include", "geoedge", "nn.hpp")
        max_ch = int(re.search(r"kMaxCh\s*=\s*(\d+)", hpp).group(1))
        max_layers = int(re.search(r"kMaxLayers\s*=\s*(\d+)", hpp).group(1))
        for name in ("arm_curv.gemodel", "arm_raw.gemodel"):
            layers = self.model_layers(name)
            self.assertLessEqual(len(layers), max_layers)
            self.assertLessEqual(max(max(L["cin"], L["cout"]) for L in layers), max_ch)

    def test_export_script_writes_the_format_the_loader_reads(self):
        src = read("ml", "export_nn.py")
        self.assertIn('b"GENN0001"', src)
        self.assertIn('"GENN0001"', read("include", "geoedge", "nn.hpp"))

    def test_receptive_field_claim(self):
        # "Receptive field 29 segments" (common.py's docstring): 1 + sum((k - 1) * dilation) over the three wide layers
        field = 1 + sum((k - 1) * d for k, _, d in self.python_layers())
        self.assertEqual(field, 29)
        self.assertIn("Receptive field 29 segments", read("ml", "common.py"))


class TrainingRecipeIsWhatTheDocsSay(unittest.TestCase):
    def test_threshold_and_loss_constants(self):
        # the held-out evaluation's thresholds come from this convention (95th percentile of healthy validation scores)
        self.assertIn("0.95", read("ml", "compare_models.py"))
        self.assertIn("pos_weight", read("ml", "train.py"))
        self.assertIn("torch.tensor(4.0)", read("ml", "train.py"))


if __name__ == "__main__":
    unittest.main()
