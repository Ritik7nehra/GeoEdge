// pipeline: two-thread streaming pipeline, latency and jitter.
//
//   geoedge pipeline [seconds] [model.gemodel]
//
// Producer thread: stands in for the interrogator (fills one strain frame every 2 ms, or as fast as it can).
// Consumer thread: reconstruct, damage detection and (if a model is given) the neural detector.
// "Latency" is the time from the producer stamping a frame to the consumer finishing with it, both read from one
// steady clock. All buffers are allocated before the clock starts; the heap-allocation counter is checked at the end.
// Writes results/pipeline.md.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <ctime>
#include <cstdio>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "geoedge/alloc_count.hpp"
#include "geoedge/cli.hpp"
#include "geoedge/experiment.hpp"
#include "geoedge/nn.hpp"
#include "geoedge/report.hpp"
#include "geoedge/spsc.hpp"

namespace geoedge {
namespace {

using Clock = std::chrono::steady_clock;
std::int64_t now_ns() { return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count(); }

struct Frame {
    std::int64_t seq = 0;
    std::int64_t stamp_ns = 0;
    std::array<Strain4, kN> eps{};
};

struct Result {
    const char* mode;
    long long produced = 0, processed = 0, dropped = 0;
    double seconds = 0;
    std::vector<double> latency_us, work_us, interval_us;
    unsigned long long allocs = 0;
    float final_nn_score = 0;
    double consumer_cpu = 0;  // fraction of one core the consumer thread used
    double final_z = 0;
};

double q(std::vector<double>& v, double p) {
    std::sort(v.begin(), v.end());
    return v.empty() ? 0 : v[static_cast<std::size_t>(p * static_cast<double>(v.size() - 1))];
}

double thread_cpu_s() {
    timespec ts{};
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
    return static_cast<double>(ts.tv_sec) + 1e-9 * static_cast<double>(ts.tv_nsec);
}

// Consumer waiting policy when the ring is empty. Spin: poll all the time (lowest latency, burns a core).
// Backoff: poll briefly, then yield, then sleep 100 us at a time (uses little CPU, adds up to ~100 us of wake-up delay).
enum class Wait { Spin, Backoff };

Result run(const std::vector<Frame>& frames, const Platform& pl, const SegNet<kN>* net, bool paced, double seconds, Wait wait) {
    constexpr std::size_t kRing = 64;
    auto ring = std::make_unique<SpscRing<Frame, kRing>>();
    const std::int64_t period_ns = static_cast<std::int64_t>(pl.frame_period * 1e9);
    const long long max_frames = paced ? static_cast<long long>(seconds / pl.frame_period) : static_cast<long long>(seconds * 12000);
    Result res;
    res.mode = !paced ? "unpaced (as fast as possible), spin" : wait == Wait::Spin ? "paced at 500 Hz, spin" : "paced at 500 Hz, backoff";
    const std::size_t cap = static_cast<std::size_t>(max_frames) + 16;
    res.latency_us.reserve(cap);
    res.work_us.reserve(cap);
    res.interval_us.reserve(cap);

    auto rec = std::make_unique<Reconstructor<kN>>(pl.scene.length, options_for(Flaw::None, pl.scene.layout));
    auto det = std::make_unique<DamageDetector<kN>>(pl.scene.stiffness, pl.detector);
    det->prepare(*rec);
    std::unique_ptr<LearnedDetector<kN>> nn;
    if (net) nn = std::make_unique<LearnedDetector<kN>>(*net, NnInput::Curvature, false);

    std::atomic<bool> start{false}, done{false};
    std::atomic<long long> dropped{0};
    std::atomic<long long> produced{0};

    std::thread producer([&] {
        while (!start.load(std::memory_order_acquire)) std::this_thread::yield();
        const std::int64_t t0 = now_ns();
        Frame f;
        for (long long i = 0; i < max_frames; ++i) {
            if (paced) {
                const std::int64_t due = t0 + i * period_ns;
                for (;;) {  // sleep while far from the deadline, spin for the last 100 microseconds
                    const std::int64_t rest = due - now_ns();
                    if (rest <= 0) break;
                    if (rest > 200000) std::this_thread::sleep_for(std::chrono::nanoseconds(rest - 150000));
                }
            }
            f.eps = frames[static_cast<std::size_t>(i) % frames.size()].eps;
            f.seq = i;
            f.stamp_ns = paced ? t0 + i * period_ns : now_ns();  // paced: stamp = scheduled arrival time, so late wake-ups count
            if (paced) {
                if (!ring->try_push(f)) dropped.fetch_add(1, std::memory_order_relaxed);  // a real sensor cannot wait
            } else {
                while (!ring->try_push(f)) {}  // unpaced run measures the consumer's speed: wait for room instead of dropping
            }
            produced.fetch_add(1, std::memory_order_relaxed);
        }
        done.store(true, std::memory_order_release);
    });

    Frame f;
    std::int64_t last_done = 0;
    const unsigned long long before = allocation_count();
    const std::int64_t t_start = now_ns();
    const double cpu0 = thread_cpu_s();
    start.store(true, std::memory_order_release);
    int misses = 0;
    for (;;) {
        if (!ring->try_pop(f)) {
            if (done.load(std::memory_order_acquire) && !ring->try_pop(f)) break;
            if (wait == Wait::Backoff) {
                ++misses;
                if (misses > 2000) std::this_thread::sleep_for(std::chrono::microseconds(100));
                else if (misses > 200) std::this_thread::yield();
            }
            continue;
        }
        misses = 0;
        const std::int64_t w0 = now_ns();
        rec->update(f.eps);
        const Detection d = det->update(*rec);
        if (nn) nn->update_curvature(rec->curvature());
        const std::int64_t w1 = now_ns();
        res.latency_us.push_back(static_cast<double>(w1 - f.stamp_ns) * 1e-3);
        res.work_us.push_back(static_cast<double>(w1 - w0) * 1e-3);
        if (last_done) res.interval_us.push_back(static_cast<double>(w1 - last_done) * 1e-3);
        last_done = w1;
        res.final_z = d.z;
        if (nn) res.final_nn_score = nn->score();
        ++res.processed;
    }
    res.seconds = static_cast<double>(now_ns() - t_start) * 1e-9;
    res.consumer_cpu = (thread_cpu_s() - cpu0) / res.seconds;
    res.allocs = allocation_count() - before;
    producer.join();
    res.produced = produced.load();
    res.dropped = dropped.load();
    return res;
}

}  // namespace

int cmd_pipeline(int argc, char** argv, const std::string& out_dir) {
    const double seconds = argc > 2 ? std::atof(argv[2]) : 20.0;
    Platform pl = arm_platform();
    pl.scene.damage = {0.45 * pl.scene.length, 0.08 * pl.scene.length, 0.3};
    std::unique_ptr<SegNet<kN>> net;
    if (argc > 3) {
        net = std::make_unique<SegNet<kN>>();
        const std::string err = net->load(argv[3]);
        if (!err.empty()) {
            std::fprintf(stderr, "pipeline: %s\n", err.c_str());
            return 1;
        }
    }
    // A fixed set of 512 simulated frames of the arm in flight (thrust changes, gusts, 100 Hz motor vibration).
    std::vector<Frame> frames(512);
    {
        auto sim = std::make_unique<BeamSim<kN>>(pl.scene);
        Rng rng(7);
        for (std::size_t i = 0; i < frames.size(); ++i) {
            sim->solve(platform_load(pl, static_cast<double>(i) * pl.frame_period));
            sim->measure(rng, frames[i].eps);
        }
    }
    Report rep(out_dir + "/pipeline.md");
    rep.line("# Streaming pipeline: latency and jitter\n");
#if defined(__APPLE__)
    rep.line("Platform: macOS, %u hardware threads.", std::thread::hardware_concurrency());
#else
    rep.line("Platform: Linux, %u hardware threads.", std::thread::hardware_concurrency());
#endif
    rep.line("Two threads: a producer stands in for the sensor interrogator, a consumer runs reconstruction, damage detection%s.",
             net ? " and the neural detector (float32)" : "");
    rep.line("Latency = time from the frame's scheduled arrival to the end of its processing. %.0f s per run.\n", seconds);
    rep.line("| mode | frames | dropped | work p50 (us) | work p99 | latency p50 (us) | latency p99 | latency p99.9 | latency max | throughput (frames/s) | consumer CPU (cores) | heap allocations |");
    rep.line("|---|---|---|---|---|---|---|---|---|---|---|---|");
    std::vector<double> dev;
    struct Case { bool paced; Wait wait; };
    for (const Case c : {Case{true, Wait::Spin}, Case{true, Wait::Backoff}, Case{false, Wait::Spin}}) {
        const bool paced = c.paced;
        Result r = run(frames, pl, net.get(), paced, paced ? seconds : std::min(seconds, 5.0), c.wait);
        rep.line("| %s | %lld | %lld | %.1f | %.1f | %.1f | %.1f | %.1f | %.1f | %.0f | %.2f | %llu |", r.mode, r.processed, r.dropped,
                 q(r.work_us, 0.5), q(r.work_us, 0.99), q(r.latency_us, 0.5), q(r.latency_us, 0.99), q(r.latency_us, 0.999),
                 q(r.latency_us, 1.0), static_cast<double>(r.processed) / r.seconds, r.consumer_cpu, r.allocs);
        if (paced && c.wait == Wait::Spin) {
            // Jitter of completions: how far the time between finished frames strays from 2 ms.
            dev.reserve(r.interval_us.size());
            for (double x : r.interval_us) dev.push_back(std::abs(x - pl.frame_period * 1e6));
        }
    }
    rep.line("\nThe unpaced row makes the producer wait for room, so its latency is queueing time and only its throughput means anything.");
    rep.line("Completion jitter at 500 Hz, |time between finished frames - 2000 us|: median %.1f us, p99 %.1f us, p99.9 %.1f us, max %.1f us.",
             q(dev, 0.5), q(dev, 0.99), q(dev, 0.999), q(dev, 1.0));
    rep.line("\nA single run on one machine, with whatever else it was doing. On a shared cloud server (`sched` noise) the tail "
             "(p99.9, max) says more about the machine than the code; re-run on the target device.");
    return 0;
}

}  // namespace geoedge
