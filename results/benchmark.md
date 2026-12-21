# Benchmark

Platform: Linux x86_64, compiler 13.3.0, flags -O2

50000 frames, 64 segments, single thread, no real-time guarantees from the OS.

| stage (microseconds) | p50 | p99 | p99.9 | max |
|---|---|---|---|---|
| reconstruct | 8.68 | 21.14 | 45.80 | 727.9 |
| damage detection | 21.16 | 40.18 | 87.64 | 1779.9 |
| mesh | 13.12 | 27.14 | 54.96 | 843.1 |
| whole frame | 43.02 | 72.66 | 159.24 | 1806.3 |

Heap allocations during those frames: 0
Pipeline objects: reconstructor 30.2 KB, detector 71.3 KB, mesh 48.4 KB
Peak resident memory of this benchmark process (includes simulator and test data): 6.1 MB

## Memory layout of the strain solve (nanoseconds per segment, best of 7)

| segments | array of structs | struct of arrays |
|---|---|---|
| 64 | 4.65 | 6.01 |
| 4096 | 5.25 | 6.54 |
| 262144 | 8.31 | 13.99 |
