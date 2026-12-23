// dataset: simulated runs for training and testing learned detectors.
//
//   geoedge dataset <arm|wing> <prefix> <runs> <frames> <seed> [flaw] [noise] [healthy_fraction]
//
// Writes <prefix>.bin  (float32 frames) and <prefix>_runs.csv  (one row per run, with the physics detector's result).
// `flaw` is a geometry error (see experiment.hpp). Flaws 1 to 4 (clocking, one fiber, swapped, radius) are INSTALLED: the
// simulated fibers sit where the flaw says while the software still believes the design layout. Flaws 5 to 9 (gauge shift,
// wrong connectivity, flat rotations, twist ignored, temperature as stretch) are in the software's belief: the simulated rod is
// as designed and the reconstruction is built with the flaw (before this was fixed they were silently the same as flaw 0).
// noise is in microstrain or "mix".
//
// .bin layout: 8-byte magic "GEDS0001", int32 N, runs, frames, floats_per_frame, then per frame
//   run(1) frame(1) damaged(1) centre(1) severity(1) noise_uE(1)   -- as float32
//   curvature[3][N]   reconstructed (kx, ky, kz) in 1/m
//   strain[4][N]      raw fiber readings
//   mask[N]           1 where the simulated stiffness is reduced
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "geoedge/cli.hpp"
#include "geoedge/experiment.hpp"

namespace geoedge {

int cmd_dataset(int argc, char** argv) {
    if (argc < 7) {
        std::fputs("usage: geoedge dataset <arm|wing> <prefix> <runs> <frames> <seed> [flaw 0-9] [noise_uE|mix] [healthy_fraction]\n", stderr);
        return 2;
    }
    const std::string which = argv[2], prefix = argv[3];
    const int runs = std::atoi(argv[4]), frames = std::atoi(argv[5]);
    const std::uint64_t seed = static_cast<std::uint64_t>(std::atoll(argv[6]));
    const int flaw = argc > 7 ? std::atoi(argv[7]) : 0;
    const std::string noise_arg = argc > 8 ? argv[8] : "mix";
    const double healthy_fraction = argc > 9 ? std::atof(argv[9]) : 0.5;
    if ((which != "arm" && which != "wing") || runs < 1 || frames < 1 || flaw < 0 || flaw >= static_cast<int>(Flaw::Count)) {
        std::fputs("dataset: bad arguments\n", stderr);
        return 2;
    }
    Platform base = make_platform(which == "arm" ? Aircraft::Arm : Aircraft::Wing);

    std::FILE* bin = std::fopen((prefix + ".bin").c_str(), "wb");
    std::FILE* csv = std::fopen((prefix + "_runs.csv").c_str(), "w");
    if (!bin || !csv) {
        std::fputs("dataset: cannot write output files\n", stderr);
        if (bin) std::fclose(bin);
        if (csv) std::fclose(csv);
        return 1;
    }
    const std::int32_t per_frame = 6 + 3 * kN + 4 * kN + kN;
    const std::int32_t header[4] = {kN, runs, frames, per_frame};
    std::fwrite("GEDS0001", 1, 8, bin);
    std::fwrite(header, sizeof(std::int32_t), 4, bin);
    std::fprintf(csv, "run,damaged,centre_m,severity,noise_uE,flaw,physics_found,physics_pos_m,physics_loss,physics_score\n");

    Rng rng(seed * 2654435761ULL + 17);
    auto sim = std::make_unique<BeamSim<kN>>(base.scene);
    const bool installed = flaw >= 1 && flaw <= 4;
    auto rec = std::make_unique<Reconstructor<kN>>(
        base.scene.length, options_for(installed ? Flaw::None : static_cast<Flaw>(flaw), base.scene.layout));
    std::array<Strain4, kN> eps{};
    std::vector<float> row(static_cast<std::size_t>(per_frame));
    for (int r = 0; r < runs; ++r) {
        Platform p = base;
        const bool damaged = rng.uniform() >= healthy_fraction;
        const double noise = noise_arg == "mix" ? (rng.uniform() < 0.34 ? 5.0 : (rng.uniform() < 0.5 ? 25.0 : 50.0))
                                                : std::atof(noise_arg.c_str());
        p.scene.noise_sigma = noise * 1e-6;
        p.detector.noise_sigma = noise * 1e-6;
        p.scene.damage.severity = damaged ? rng.uniform(0.05, 0.60) : 0.0;
        p.scene.damage.width = p.scene.length * rng.uniform(0.06, 0.12);
        p.scene.damage.position = p.scene.length * rng.uniform(p.damage_lo, p.damage_hi);
        p.scene.layout = options_for(static_cast<Flaw>(flaw), base.scene.layout).layout;  // installed layout
        *sim = BeamSim<kN>(p.scene);
        auto det = std::make_unique<DamageDetector<kN>>(p.scene.stiffness, p.detector);
        det->prepare(*rec);
        const double t0 = rng.uniform(0.0, 120.0);
        Rng noise_rng(seed * 1000003ULL + static_cast<std::uint64_t>(r));
        Detection d;
        for (int f = 0; f < frames; ++f) {
            const Load load = platform_load(p, t0 + f * p.frame_period);
            sim->solve(load);
            sim->measure(noise_rng, eps);
            rec->update(eps);
            d = det->update(*rec);
            std::size_t o = 0;
            row[o++] = static_cast<float>(r);
            row[o++] = static_cast<float>(f);
            row[o++] = damaged ? 1.f : 0.f;
            row[o++] = static_cast<float>(p.scene.damage.position / p.scene.length);
            row[o++] = static_cast<float>(p.scene.damage.severity);
            row[o++] = static_cast<float>(noise);
            for (int c = 0; c < 3; ++c)
                for (int k = 0; k < kN; ++k) {
                    const Vec3& v = rec->curvature()[static_cast<std::size_t>(k)];
                    row[o++] = static_cast<float>(c == 0 ? v.x : (c == 1 ? v.y : v.z));
                }
            for (int c = 0; c < 4; ++c)
                for (int k = 0; k < kN; ++k)
                    row[o++] = static_cast<float>(eps[static_cast<std::size_t>(k)][static_cast<std::size_t>(c)]);
            const double h = p.scene.length / kN;
            for (int k = 0; k < kN; ++k)
                row[o++] = damaged && sim->stiffness_factor((k + 0.5) * h) < 1.0 ? 1.f : 0.f;
            std::fwrite(row.data(), sizeof(float), row.size(), bin);
        }
        double score = 0;
        for (double z : det->z_profile()) score = std::max(score, z);
        std::fprintf(csv, "%d,%d,%.5f,%.4f,%.0f,%d,%d,%.5f,%.4f,%.3f\n", r, damaged ? 1 : 0,
                     damaged ? p.scene.damage.position : 0.0, p.scene.damage.severity, noise, flaw, d.found ? 1 : 0,
                     d.position, d.loss, score);
    }
    std::fclose(bin);
    std::fclose(csv);
    return 0;
}

}  // namespace geoedge
