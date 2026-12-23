# Hostile input: what was tested and what it found

Two places in the C++ code read bytes that someone else wrote: the **model-file loader** (`SegNet::load` in
`include/geoedge/nn.hpp`, used by `geoedge nn` and `geoedge pipeline <seconds> <model>`) and the **viewer query parser**
(`viewer::parse_query` in `include/geoedge/viewer_world.hpp`, used by `GET /set?...` in `geoedge serve` and by the browser build).
A broken or malicious file or URL must produce an error message, never a memory error.

## Found, reproduced, then fixed

| Bug | How it showed up | Fix |
|---|---|---|
| **Buffer overflow.** `load()` accepted a model whose first layer takes 6 to 16 input channels, but `LearnedDetector` holds 5 (3 curvature or 4 strain components plus the position channel). | With 16 channels AddressSanitizer reported a stack-buffer-overflow in `SegNet::forward`. With 6 channels no sanitizer reports anything (an overflow that stays inside one object is invisible to it) and the detector's score came out as 1.4, for a number that is an average of probabilities and cannot exceed 1. The extra channel most likely lands in the next member of the object; this was not traced further. | The loader refuses a first layer with more than `SegNet::kMaxInputCh` (5) channels; the detector's buffer is sized from the same constant. |
| **Signed integer overflow.** The shape check computed `dil * (k / 2)` in `int`, and `dil` comes from the file. | Found by the random-file test under UBSan: `2062353665 * 2 cannot be represented in type 'int'`. | The product is computed in 64 bits. |
| A failed `load()` left a half-overwritten network behind. | Reading wrote into the live layers before the file was known to be valid. | The loader reads into a scratch copy and commits only a complete, valid model. |
| A NaN or infinite bias was accepted (weights and scales were already checked). | Found by reading the loader. | Biases are checked too. |
| A detector built on a network that was never loaded indexed with `-1`. | Found by reading `finish()`. | `SegNet::loaded()`; an unloaded network leaves the score at 0. |

## How it is tested

All in `tests/test_main.cpp`, so `make test` runs them and `make sanitize` (AddressSanitizer + UBSan) runs them again with
the sanitizers watching:

- **Broken model files.** Every prefix of a valid file (truncation); wrong magic; 0, too many and negative layer counts; even,
  zero and oversized kernels; bad dilation, including one that overflows; zero, negative and too many channels; layers that
  do not chain; two outputs; NaN and infinite weights, biases and scales. Each must be refused. A failed load must leave an
  already loaded network bit-for-bit unchanged.
- **Random damage to real model files.** The two models in `models/` and one synthetic model, each hit 8000 times with random
  byte flips, truncation, header words overwritten with awkward values (0, 6, 17, `INT_MAX`, NaN, infinity), appended junk and zeroed spans.
  Every result must be either a refusal or a network that obeys the loader's own limits and runs both detectors (float and
  int8) for three frames with a score in [0, 1]. The generator is seeded, so every run damages the same files. At the time of writing
  24000 damaged files gave 6962 refused and 17038 loaded and ran, and none broke a limit. (If a file named in `models/` is missing, that base is skipped.)
- **Query parser.** Exact answers (clamping, last value wins, trailing text ignored, a later bad value does not undo a good one),
  24 hostile strings (`nan`, `inf`, `1e999`, hex, empty keys, raw bytes), 40000 random queries (half random text, half real
  field names with numbers from 1e-350 to 1e350), and a megabyte of pairs to show the parse is linear. Every result must have
  every field finite and inside its range.
- **The tests were checked by breaking the code.** Putting back, one at a time, the channel limit, the bias check, the scratch
  copy, the 64-bit product and the unloaded-network guard each made the suite fail. The 64-bit product was caught only by the sanitizer build, and the unloaded-network guard was
  checked only with the sanitizers on. This was done by hand and is not part of the suite.

## Not covered

- The HTTP request handler in `src/server.cpp` is not tested with hostile requests (it is in an anonymous namespace and
  needs a socket). It listens on `127.0.0.1` only, checks the `Host` header, limits a request to 8 KiB and drops idle clients
  after about 5 s, but that is reading, not a test.
- No coverage-guided fuzzer (libFuzzer or AFL) was used; Apple clang does not ship one. The tests above are seeded random
  damage, which finds the cheap bugs and is repeatable, but not the ones that need many steps to reach.
- The dataset (`.bin`) reader in `src/nn_cmd.cpp` and the numeric command-line arguments (`atoi`) were not audited.
- These tests ran on a Mac with Apple clang. The Linux job of `geoedge-ci` has not run them yet.
