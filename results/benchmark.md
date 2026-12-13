# Benchmark

Platform: macOS arm64, compiler Apple LLVM 21.0.0 (clang-2100.4.1.1), flags -O2

50000 frames, 64 segments, single thread, no real-time guarantees from the OS.

| stage (microseconds) | p50 | p99 | p99.9 | max |
|---|---|---|---|---|
| reconstruct | 1.83 | 1.96 | 2.21 | 17.7 |
| damage detection | 5.88 | 6.71 | 12.50 | 24.0 |
| mesh | 3.08 | 3.29 | 7.42 | 21.5 |
| whole frame | 10.75 | 11.75 | 20.50 | 29.5 |

Heap allocations during those frames: 0
Pipeline objects: reconstructor 30.2 KB, detector 15.6 KB, mesh 48.4 KB
Peak resident memory of this benchmark process (includes simulator and test data): 9.2 MB

## Memory layout of the strain solve (nanoseconds per segment, best of 7)

| segments | array of structs | struct of arrays |
|---|---|---|
| 64 | 1.29 | 1.24 |
| 4096 | 1.37 | 2.10 |
| 262144 | 1.51 | 3.41 |
