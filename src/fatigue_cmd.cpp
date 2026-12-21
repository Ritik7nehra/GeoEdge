// fatigue: simulated damage growth over many flights, as the pipeline would see it.
//
//   geoedge fatigue <histories> <out.csv> [seed]
//
// Each history is one arm whose damage grows as  loss(t) = L0 * exp(g * t)  (t in flight hours; an exponential
// growth law of the kind used for crack and delamination growth), until loss reaches the failure level 0.5.
// Every 10 flight hours the pipeline watches 200 frames and reports what it sees. ml/remaining_life.py reads the CSV.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "geoedge/cli.hpp"
#include "geoedge/experiment.hpp"

namespace geoedge {

int cmd_fatigue(int argc, char** argv) {
    if (argc < 4) {
        std::fputs("usage: geoedge fatigue <histories> <out.csv> [seed]\n", stderr);
        return 2;
    }
    const int histories = std::atoi(argv[2]);
    const std::uint64_t seed = argc > 4 ? static_cast<std::uint64_t>(std::atoll(argv[4])) : 1;
    std::FILE* out = std::fopen(argv[3], "w");
    if (!out || histories < 1) {
        std::fputs("fatigue: bad arguments\n", stderr);
        return 1;
    }
    std::fprintf(out, "history,hours,true_loss,found,est_loss,est_pos_m,true_pos_m,L0,g,true_rul_hours\n");
    Rng rng(seed * 7919 + 3);
    for (int h = 0; h < histories; ++h) {
        Platform p = arm_platform();
        p.detector.min_loss = 0.03;  // report small damage too; the z >= 6 significance test still guards against false alarms
        const double L0 = rng.uniform(0.02, 0.06), g = rng.uniform(0.012, 0.025);
        const double eol = std::log(0.5 / L0) / g;  // hours until 50 % stiffness loss
        const double pos = p.scene.length * rng.uniform(p.damage_lo, p.damage_hi);
        for (int e = 1; e <= 20; ++e) {
            const double hours = 10.0 * e;
            const double loss = std::min(0.9, L0 * std::exp(g * hours));
            p.scene.damage = {pos, 0.08 * p.scene.length, loss};
            const PlatformRun r = run_platform(p, Flaw::None, 200, seed * 100003ULL + static_cast<std::uint64_t>(h * 31 + e), rng.uniform(0, 60));
            std::fprintf(out, "%d,%.0f,%.4f,%d,%.4f,%.5f,%.5f,%.4f,%.5f,%.2f\n", h, hours, loss, r.detection.found ? 1 : 0,
                         r.detection.found ? r.detection.loss : 0.0, r.detection.found ? r.detection.position : 0.0, pos, L0, g, eol);
            if (hours > eol + 20) break;  // keep a little past failure
        }
    }
    std::fclose(out);
    return 0;
}

}  // namespace geoedge
