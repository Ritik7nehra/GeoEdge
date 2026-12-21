# Streaming pipeline: latency and jitter

Platform: Linux, 2 hardware threads.
Two threads: a producer stands in for the sensor interrogator, a consumer runs reconstruction, damage detection and the neural detector (float32).
Latency = time from the frame's scheduled arrival to the end of its processing. 20 s per run.

| mode | frames | dropped | work p50 (us) | work p99 | latency p50 (us) | latency p99 | latency p99.9 | latency max | throughput (frames/s) | consumer CPU (cores) | heap allocations |
|---|---|---|---|---|---|---|---|---|---|---|---|
| paced at 500 Hz, spin | 10000 | 0 | 57.7 | 117.5 | 67.2 | 1150.8 | 6038.8 | 25377.0 | 500 | 0.99 | 0 |
| paced at 500 Hz, backoff | 10000 | 0 | 62.8 | 204.8 | 179.8 | 1286.2 | 4234.9 | 6684.0 | 500 | 0.31 | 0 |
| unpaced (as fast as possible), spin | 60000 | 0 | 62.7 | 143.7 | 4212.4 | 7587.2 | 9148.5 | 10312.7 | 13737 | 0.99 | 0 |

The unpaced row makes the producer wait for room, so its latency is queueing time and only its throughput means anything.
Completion jitter at 500 Hz, |time between finished frames - 2000 us|: median 12.8 us, p99 1393.9 us, p99.9 2436.2 us, max 25301.6 us.

A single run on one machine, with whatever else it was doing. On a shared cloud server (`sched` noise) the tail (p99.9, max) says more about the machine than the code; re-run on the target device.
