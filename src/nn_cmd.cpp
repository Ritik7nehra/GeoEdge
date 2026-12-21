// nn: run the exported network on a dataset in C++ (float32 and int8) and time it.
//
//   geoedge nn <model.gemodel> <curv|raw> <dataset prefix> <out.csv>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "geoedge/cli.hpp"
#include "geoedge/nn.hpp"

namespace geoedge {

int cmd_nn(int argc, char** argv) {
    if (argc < 6) {
        std::fputs("usage: geoedge nn <model.gemodel> <curv|raw> <dataset prefix> <out.csv>\n", stderr);
        return 2;
    }
    constexpr int N = 64;
    SegNet<N> net;
    const std::string err = net.load(argv[2]);
    if (!err.empty()) {
        std::fprintf(stderr, "nn: %s\n", err.c_str());
        return 1;
    }
    const NnInput kind = std::string(argv[3]) == "raw" ? NnInput::Strain : NnInput::Curvature;
    std::FILE* f = std::fopen((std::string(argv[4]) + ".bin").c_str(), "rb");
    std::FILE* out = std::fopen(argv[5], "w");
    if (!f || !out) {
        std::fputs("nn: cannot open files\n", stderr);
        return 1;
    }
    char magic[8];
    std::int32_t h[4];
    if (std::fread(magic, 1, 8, f) != 8 || std::memcmp(magic, "GEDS0001", 8) != 0 || std::fread(h, 4, 4, f) != 4 || h[0] != N) {
        std::fputs("nn: not a dataset of 64 segments\n", stderr);
        return 1;
    }
    const int runs = h[1], frames = h[2], per_frame = h[3];
    std::vector<float> row(static_cast<std::size_t>(per_frame));
    LearnedDetector<N> det_f(net, kind, false), det_q(net, kind, true);
    std::fprintf(out, "run,damaged,float_score,int8_score\n");
    std::array<Vec3, N> kappa{};
    std::array<Strain4, N> eps{};
    for (int r = 0; r < runs; ++r) {
        det_f.reset();
        det_q.reset();
        float damaged = 0;
        for (int fr = 0; fr < frames; ++fr) {
            if (std::fread(row.data(), 4, row.size(), f) != row.size()) {
                std::fputs("nn: truncated dataset\n", stderr);
                return 1;
            }
            damaged = row[2];
            if (kind == NnInput::Curvature) {
                for (int i = 0; i < N; ++i)
                    kappa[static_cast<std::size_t>(i)] = {row[static_cast<std::size_t>(6 + i)], row[static_cast<std::size_t>(6 + N + i)],
                                                          row[static_cast<std::size_t>(6 + 2 * N + i)]};
                det_f.update_curvature(kappa);
                det_q.update_curvature(kappa);
            } else {
                for (int i = 0; i < N; ++i)
                    for (int c = 0; c < kFibers; ++c)
                        eps[static_cast<std::size_t>(i)][static_cast<std::size_t>(c)] = row[static_cast<std::size_t>(6 + 3 * N + c * N + i)];
                det_f.update_strain(eps);
                det_q.update_strain(eps);
            }
        }
        std::fprintf(out, "%d,%d,%.5f,%.5f\n", r, damaged > 0.5f ? 1 : 0, det_f.score(), det_q.score());
    }
    std::fclose(f);
    std::fclose(out);

    // Latency of one forward pass (a frame), repeated.
    std::vector<float> x(static_cast<std::size_t>(net.input_channels() * N), 0.3f), y(N);
    auto time_it = [&](bool q) {
        std::vector<double> t;
        for (int i = 0; i < 20000; ++i) {
            const auto a = std::chrono::steady_clock::now();
            if (q)
                net.forward_int8(x.data(), y.data());
            else
                net.forward(x.data(), y.data());
            const auto b = std::chrono::steady_clock::now();
            t.push_back(std::chrono::duration<double, std::micro>(b - a).count());
            x[static_cast<std::size_t>(i % 64)] += y[0] * 1e-9f;  // keep the compiler from hoisting the call
        }
        std::sort(t.begin(), t.end());
        std::printf("%-8s p50 %.1f us  p99 %.1f us  max %.1f us\n", q ? "int8" : "float32", t[t.size() / 2], t[t.size() * 99 / 100], t.back());
    };
    time_it(false);
    time_it(true);
    return 0;
}

}  // namespace geoedge
