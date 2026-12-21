# Benchmark

Platform: Linux x86_64, compiler 13.3.0, flags -O3 

50000 frames, 64 segments, single thread, no real-time guarantees from the OS.

| stage (microseconds) | p50 | p99 | p99.9 | max |
|---|---|---|---|---|
| reconstruct | 6.34 | 16.91 | 33.72 | 844.1 |
| damage detection | 19.34 | 37.65 | 71.31 | 6348.1 |
| mesh | 13.14 | 27.18 | 56.16 | 1224.6 |
| whole frame | 38.89 | 65.43 | 154.94 | 6372.6 |

Heap allocations during those frames: 0
Pipeline objects: reconstructor 30.2 KB, detector 71.3 KB, mesh 48.4 KB
Peak resident memory of this benchmark process (includes simulator and test data): 6.2 MB

## Memory layout of the strain solve (nanoseconds per segment, best of 7)

| segments | array of structs | struct of arrays |
|---|---|---|
| 64 | 10.76 | 2.67 |
| 4096 | 10.74 | 3.41 |
| 262144 | 12.35 | 11.05 |
