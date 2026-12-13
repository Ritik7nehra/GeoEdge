// Latency, allocations, memory and memory layout, measured on this machine.
#include <sys/resource.h>

#include <algorithm>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "geoedge/alloc_count.hpp"
#include "geoedge/cli.hpp"
#include "geoedge/experiment.hpp"

namespace geoedge {
namespace {

using Clock = std::chrono::steady_clock;
double us_since(Clock::time_point t) { return std::chrono::duration<double, std::micro>(Clock::now() - t).count(); }

struct Stats {
    double p50, p99, p999, max;
};
Stats stats(std::vector<double>& v) {
    std::sort(v.begin(), v.end());
    const auto at = [&](double q) { return v[static_cast<std::size_t>(q * static_cast<double>(v.size() - 1))]; };
    return {at(0.5), at(0.99), at(0.999), v.back()};
}

double peak_rss_mb() {
    rusage u{};
    getrusage(RUSAGE_SELF, &u);
#if defined(__APPLE__)
    return static_cast<double>(u.ru_maxrss) / (1024.0 * 1024.0);  // bytes on macOS
#else
    return static_cast<double>(u.ru_maxrss) / 1024.0;  // kilobytes on Linux
#endif
}

// Strain -> state for many segments, two ways of laying the data out.
struct AoS {
    std::vector<Strain4> e;
    std::vector<Mat4> B;
    std::vector<State4> u;
};
struct SoA {
    std::vector<double> e[4], B[4][4], u[4];
};

double solve_aos(AoS& d) {
    for (std::size_t k = 0; k < d.e.size(); ++k)
        for (std::size_t r = 0; r < 4; ++r)
            d.u[k][r] = d.B[k][r][0] * d.e[k][0] + d.B[k][r][1] * d.e[k][1] + d.B[k][r][2] * d.e[k][2] +
                        d.B[k][r][3] * d.e[k][3];
    return d.u[d.u.size() / 2][1];
}

double solve_soa(SoA& d) {
    const std::size_t n = d.e[0].size();
    for (std::size_t r = 0; r < 4; ++r) {
        double* out = d.u[r].data();
        const double *b0 = d.B[r][0].data(), *b1 = d.B[r][1].data(), *b2 = d.B[r][2].data(), *b3 = d.B[r][3].data();
        const double *e0 = d.e[0].data(), *e1 = d.e[1].data(), *e2 = d.e[2].data(), *e3 = d.e[3].data();
        for (std::size_t k = 0; k < n; ++k) out[k] = b0[k] * e0[k] + b1[k] * e1[k] + b2[k] * e2[k] + b3[k] * e3[k];
    }
    return d.u[1][n / 2];
}

template <class F>
double ns_per_segment(F work, std::size_t n) {
    static volatile double sink;
    const std::size_t reps = std::max<std::size_t>(20, 4000000 / n);
    double best = 1e30;
    for (int trial = 0; trial < 7; ++trial) {
        const auto t = Clock::now();
        for (std::size_t i = 0; i < reps; ++i) sink = work();
        best = std::min(best, us_since(t) * 1000.0 / static_cast<double>(reps * n));
    }
    static_cast<void>(sink);
    return best;
}

}  // namespace

int cmd_bench(const std::string& out_dir) {
    Scene sc;
    sc.damage.severity = 0.3;
    auto sim = std::make_unique<BeamSim<kN>>(sc);
    auto rec = std::make_unique<Reconstructor<kN>>(sc.length, options_for(Flaw::None, sc.layout));
    auto det = std::make_unique<DamageDetector<kN>>(sc.stiffness, DetectorConfig{});
    auto mesh = std::make_unique<TubeMesh<kN>>();
    det->prepare(*rec);

    constexpr int kInputs = 256;
    constexpr int kIterations = 50000;
    std::vector<std::array<Strain4, kN>> inputs(kInputs);
    Rng rng(1);
    for (int f = 0; f < kInputs; ++f) {
        sim->solve(moving_load(f / 7.5));
        sim->measure(rng, inputs[static_cast<std::size_t>(f)]);
    }
    std::vector<double> t_rec(kIterations), t_det(kIterations), t_mesh(kIterations), t_all(kIterations);
    for (int i = 0; i < 2000; ++i) {  // warm up
        rec->update(inputs[static_cast<std::size_t>(i % kInputs)]);
        det->update(*rec);
    }

    volatile double sink = 0;
    const unsigned long long before = allocation_count();
    for (int i = 0; i < kIterations; ++i) {
        const auto& in = inputs[static_cast<std::size_t>(i % kInputs)];
        const auto t0 = Clock::now();
        rec->update(in);
        const auto t1 = Clock::now();
        const Detection d = det->update(*rec);
        const auto t2 = Clock::now();
        mesh->update(rec->node_position(), rec->node_frame(), sc.layout.radius);
        const auto t3 = Clock::now();
        sink = d.position + mesh->vertex[100].x;
        const auto us = [](Clock::time_point a, Clock::time_point b) {
            return std::chrono::duration<double, std::micro>(b - a).count();
        };
        const auto k = static_cast<std::size_t>(i);
        t_rec[k] = us(t0, t1);
        t_det[k] = us(t1, t2);
        t_mesh[k] = us(t2, t3);
        t_all[k] = us(t0, t3);
    }
    const unsigned long long allocs = allocation_count() - before;

    std::FILE* f = std::fopen((out_dir + "/benchmark.md").c_str(), "w");
    const auto out = [&](const char* fmt, auto... a) {
        std::printf(fmt, a...);
        if (f) std::fprintf(f, fmt, a...);
    };
    out("%s", "# Benchmark\n\n");
#if defined(__APPLE__)
    out("%s", "Platform: macOS");
#else
    out("%s", "Platform: Linux");
#endif
#if defined(__aarch64__) || defined(__arm64__)
    out("%s", " arm64");
#else
    out("%s", " x86_64");
#endif
#ifndef GEOEDGE_FLAGS
#define GEOEDGE_FLAGS "unknown"
#endif
    out(", compiler %s, flags %s\n\n", __VERSION__, GEOEDGE_FLAGS);
    out("%d frames, %d segments, single thread, no real-time guarantees from the OS.\n\n", kIterations, kN);
    out("%s", "| stage (microseconds) | p50 | p99 | p99.9 | max |\n|---|---|---|---|---|\n");
    const std::pair<const char*, std::vector<double>*> rows[] = {
        {"reconstruct", &t_rec}, {"damage detection", &t_det}, {"mesh", &t_mesh}, {"whole frame", &t_all}};
    for (const auto& r : rows) {
        const Stats s = stats(*r.second);
        out("| %s | %.2f | %.2f | %.2f | %.1f |\n", r.first, s.p50, s.p99, s.p999, s.max);
    }
    out("\nHeap allocations during those frames: %llu\n", allocs);
    out("Pipeline objects: reconstructor %.1f KB, detector %.1f KB, mesh %.1f KB\n",
        sizeof(Reconstructor<kN>) / 1024.0, sizeof(DamageDetector<kN>) / 1024.0, sizeof(TubeMesh<kN>) / 1024.0);
    out("Peak resident memory of this benchmark process (includes simulator and test data): %.1f MB\n", peak_rss_mb());

    out("%s", "\n## Memory layout of the strain solve (nanoseconds per segment, best of 7)\n\n");
    out("%s", "| segments | array of structs | struct of arrays |\n|---|---|---|\n");
    for (std::size_t n : {std::size_t{64}, std::size_t{4096}, std::size_t{262144}}) {
        AoS a;
        SoA s;
        a.e.resize(n);
        a.B.resize(n);
        a.u.resize(n);
        for (std::size_t i = 0; i < 4; ++i) {
            s.e[i].resize(n);
            s.u[i].resize(n);
            for (std::size_t j = 0; j < 4; ++j) s.B[i][j].resize(n);
        }
        for (std::size_t k = 0; k < n; ++k) {
            a.B[k] = rec->inverse(static_cast<int>(k % kN));
            a.e[k] = inputs[0][k % kN];
            for (std::size_t i = 0; i < 4; ++i) {
                s.e[i][k] = a.e[k][i];
                for (std::size_t j = 0; j < 4; ++j) s.B[i][j][k] = a.B[k][i][j];
            }
        }
        const double x = ns_per_segment([&] { return solve_aos(a); }, n);
        const double y = ns_per_segment([&] { return solve_soa(s); }, n);
        out("| %zu | %.2f | %.2f |\n", n, x, y);
    }
    static_cast<void>(sink);
    if (f) std::fclose(f);
    return 0;
}

}  // namespace geoedge
