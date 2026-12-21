// loadkf: error bars on the tip pose, and a Kalman filter on the applied load.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "geoedge/cli.hpp"
#include "geoedge/experiment.hpp"
#include "geoedge/loadfilter.hpp"
#include "geoedge/report.hpp"

namespace geoedge {
namespace {

// Rotation vector of R (small angles: from the skew part).
Vec3 rotvec(const Mat3& R) { return {0.5 * (R(2, 1) - R(1, 2)), 0.5 * (R(0, 2) - R(2, 0)), 0.5 * (R(1, 0) - R(0, 1))}; }

void pose_check(Report& rep, const Platform& p, double t_load) {
    auto sim = std::make_unique<BeamSim<kN>>(p.scene);
    auto rec = std::make_unique<Reconstructor<kN>>(p.scene.length, options_for(Flaw::None, p.scene.layout));
    sim->solve(platform_load(p, t_load));
    Rng rng(99);
    std::array<Strain4, kN> eps{};
    const int M = 3000;
    Vec3 dp[2] = {};
    double pp[3][3] = {}, oo[3][3] = {};
    for (int i = 0; i < M; ++i) {
        sim->measure(rng, eps);
        rec->update(eps);
        const Vec3 e = rec->node_position()[kN] - sim->node_position(kN);
        // error rotation in the world frame: R_est R_true^T
        const Vec3 w = rotvec(rec->node_frame()[kN] * sim->node_frame(kN).transpose());
        const double ev[3] = {e.x, e.y, e.z}, wv[3] = {w.x, w.y, w.z};
        for (int a = 0; a < 3; ++a)
            for (int b = 0; b < 3; ++b) {
                pp[a][b] += ev[a] * ev[b] / M;
                oo[a][b] += wv[a] * wv[b] / M;
            }
    }
    const auto u = rec->tip_uncertainty(p.scene.noise_sigma);
    rep.line("| %s | position x | %.1f | %.1f |", p.name, 1e6 * std::sqrt(u.position(0, 0)), 1e6 * std::sqrt(pp[0][0]));
    rep.line("| %s | position y | %.1f | %.1f |", p.name, 1e6 * std::sqrt(u.position(1, 1)), 1e6 * std::sqrt(pp[1][1]));
    rep.line("| %s | orientation about x (mrad) | %.3f | %.3f |", p.name, 1e3 * std::sqrt(u.orientation(0, 0)), 1e3 * std::sqrt(oo[0][0]));
    rep.line("| %s | orientation about y (mrad) | %.3f | %.3f |", p.name, 1e3 * std::sqrt(u.orientation(1, 1)), 1e3 * std::sqrt(oo[1][1]));
    rep.line("| %s | orientation about z (mrad) | %.3f | %.3f |", p.name, 1e3 * std::sqrt(u.orientation(2, 2)), 1e3 * std::sqrt(oo[2][2]));
    (void)dp;
}

struct Scores {
    double sq_raw[5] = {}, sq_kf[5] = {};
    long n = 0, in_raw[5] = {}, in_kf[5] = {};
};

Scores load_trial(Platform p, bool damaged, std::uint64_t seed, int frames) {
    p.scene.damage = {0.4 * p.scene.length, 0.08 * p.scene.length, damaged ? 0.3 : 0.0};
    auto sim = std::make_unique<BeamSim<kN>>(p.scene);
    auto rec = std::make_unique<Reconstructor<kN>>(p.scene.length, options_for(Flaw::None, p.scene.layout));
    auto det = std::make_unique<DamageDetector<kN>>(p.scene.stiffness, p.detector);
    det->prepare(*rec);
    LoadFilter kf(0.15, 0.01);
    Rng rng(seed);
    const double t0 = rng.uniform(0, 60);
    std::array<Strain4, kN> eps{};
    Scores s;
    // components: Fx, Fy, Mx, My, Mz  (Fz, the force along the arm, is not observable from bending)
    const int idx[5] = {0, 1, 3, 4, 5};
    for (int f = 0; f < frames; ++f) {
        const Load truth = platform_load(p, t0 + f * p.frame_period);
        sim->solve(truth);
        sim->measure(rng, eps);
        rec->update(eps);
        det->update(*rec);
        LoadFilter::V6 z{};
        const Vec3 F = det->fitted_force(), M = det->fitted_moment();
        z = {F.x, F.y, F.z, M.x, M.y, M.z};
        LoadFilter::M6 R{};
        det->load_covariance(R);
        kf.update(z, R);
        if (f < 100) continue;  // let the filter converge
        const double tv[6] = {truth.force.x, truth.force.y, truth.force.z, truth.moment.x, truth.moment.y, truth.moment.z};
        ++s.n;
        for (int c = 0; c < 5; ++c) {
            const int i = idx[c];
            const double er = z[static_cast<std::size_t>(i)] - tv[i], ek = kf.estimate()[static_cast<std::size_t>(i)] - tv[i];
            s.sq_raw[c] += er * er;
            s.sq_kf[c] += ek * ek;
            if (std::abs(er) < 1.96 * std::sqrt(R[static_cast<std::size_t>(i)][static_cast<std::size_t>(i)])) ++s.in_raw[c];
            if (std::abs(ek) < 1.96 * kf.sigma(i)) ++s.in_kf[c];
        }
    }
    return s;
}

}  // namespace

int cmd_loadkf(const std::string& out_dir) {
    Report rep(out_dir + "/load_filter.md");
    rep.line("# Error bars on the tip pose, and a Kalman filter on the applied load (simulation)");
    rep.line("%s", "");
    rep.line("## Tip pose uncertainty: predicted by first-order propagation vs measured by repeating the noise 3000 times");
    rep.line("%s", "");
    rep.line("| structure | quantity | predicted std (um or mrad) | measured std |");
    rep.line("|---|---|---|---|");
    pose_check(rep, arm_platform(), 1.0);
    pose_check(rep, wing_platform(), 3.0);
    rep.line("%s", "");

    rep.line("## Load filter, drone arm (20 runs x 600 frames at 500 Hz, half with 30%% damage)");
    rep.line("%s", "");
    rep.line("Filter assumes the load moves by about 0.15 N and 0.01 N m per frame (chosen after trying 0.06 N and 0.004 N m, which lagged the thrust changes and gave error bars that were too narrow; it was tuned on this same simulation). Errors are against the true simulated load,");
    rep.line("after the first 100 frames. 'inside 95%% bar' is how often the true value lay within 1.96 standard deviations");
    rep.line("of the estimate (95 is what a well-calibrated bar gives).");
    rep.line("%s", "");
    rep.line("| scenario | component | raw fit RMSE | filter RMSE | raw: inside 95%% bar | filter: inside 95%% bar |");
    rep.line("|---|---|---|---|---|---|");
    const char* names[5] = {"force x (N)", "force y (N)", "moment x (N m)", "moment y (N m)", "moment z (N m)"};
    for (int scenario = 0; scenario < 2; ++scenario) {
        Platform p = arm_platform();
        p.imbalance_force = scenario == 0 ? 0.0 : 0.8;
        Scores tot;
        for (int r = 0; r < 20; ++r) {
            const Scores s = load_trial(p, r % 2 == 1, 7000 + static_cast<std::uint64_t>(r), 600);
            tot.n += s.n;
            for (int c = 0; c < 5; ++c) {
                tot.sq_raw[c] += s.sq_raw[c];
                tot.sq_kf[c] += s.sq_kf[c];
                tot.in_raw[c] += s.in_raw[c];
                tot.in_kf[c] += s.in_kf[c];
            }
        }
        for (int c = 0; c < 5; ++c)
            rep.line("| %s | %s | %.4f | %.4f | %.0f%% | %.0f%% |", scenario == 0 ? "no motor vibration" : "100 Hz motor vibration", names[c],
                     std::sqrt(tot.sq_raw[c] / static_cast<double>(tot.n)), std::sqrt(tot.sq_kf[c] / static_cast<double>(tot.n)),
                     100.0 * static_cast<double>(tot.in_raw[c]) / static_cast<double>(tot.n),
                     100.0 * static_cast<double>(tot.in_kf[c]) / static_cast<double>(tot.n));
    }
    return 0;
}

}  // namespace geoedge
