// Checks against answers that do not come from this code: closed-form arcs,
// beam theory, published large-deflection values, and convergence order.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <thread>
#include <vector>

#include "geoedge/alloc_count.hpp"
#include "geoedge/experiment.hpp"
#include "geoedge/loadfilter.hpp"
#include "geoedge/nn.hpp"
#include "geoedge/sensorguard.hpp"
#include "geoedge/spsc.hpp"
#include "geoedge/viewer_world.hpp"

using namespace geoedge;

static int g_failed = 0, g_checks = 0;
#define CHECK(cond)                                                      \
    do {                                                                 \
        ++g_checks;                                                      \
        if (!(cond)) {                                                   \
            ++g_failed;                                                  \
            std::printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
        }                                                                \
    } while (0)
#define CHECK_NEAR(a, b, tol)                                                                  \
    do {                                                                                       \
        ++g_checks;                                                                            \
        const double va = (a), vb = (b);                                                       \
        if (!(std::abs(va - vb) <= (tol))) {                                                   \
            ++g_failed;                                                                        \
            std::printf("  FAIL %s:%d  %s = %.8g, expected %.8g\n", __FILE__, __LINE__, #a, va, vb); \
        }                                                                                      \
    } while (0)

// Strain that a section state u would produce, according to the reconstructor's own matrices.
template <int N, class F>
static std::array<Strain4, N> strain_from(const Reconstructor<N>& r, F u_of_s) {
    std::array<Strain4, N> eps{};
    for (int k = 0; k < N; ++k) {
        const State4 u = u_of_s(r.arc(k));
        const Mat4& A = r.matrix(k);
        for (std::size_t i = 0; i < 4; ++i)
            eps[static_cast<std::size_t>(k)][i] = A[i][0] * u[0] + A[i][1] * u[1] + A[i][2] * u[2] + A[i][3] * u[3];
    }
    return eps;
}

static void rotations() {
    std::puts("rotations");
    const Mat3 R = exp_so3({0.3, -1.1, 0.7});
    const Mat3 I = R.transpose() * R;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) CHECK_NEAR(I(i, j), i == j ? 1.0 : 0.0, 1e-12);
    CHECK_NEAR(rotation_angle(Mat3::identity(), exp_so3({0, 0.4, 0})), 0.4, 1e-12);
    // Rotations do not commute: this is why orientation is not a vector space.
    const Mat3 ab = exp_so3({0.8, 0, 0}) * exp_so3({0, 0.8, 0});
    const Mat3 ba = exp_so3({0, 0.8, 0}) * exp_so3({0.8, 0, 0});
    CHECK(rotation_angle(ab, ba) > 0.5);
}

static void fiber_model() {
    std::puts("fiber model");
    auto r = std::make_unique<Reconstructor<64>>(1.0, ReconstructOptions{});
    CHECK(r->valid());
    const State4 u{40e-6, 0.6, -0.4, 0.25};
    CHECK(r->update(strain_from<64>(*r, [&](double) { return u; })));
    CHECK_NEAR(r->common_mode()[10], u[0], 1e-12);
    CHECK_NEAR(r->curvature()[10].x, u[1], 1e-9);
    CHECK_NEAR(r->curvature()[10].y, u[2], 1e-9);
    CHECK_NEAR(r->curvature()[10].z, u[3], 1e-9);

    ReconstructOptions bad;
    bad.layout.theta[1] = bad.layout.theta[0];  // two fibers on top of each other
    CHECK(!std::make_unique<Reconstructor<64>>(1.0, bad)->valid());

    auto eps = strain_from<64>(*r, [&](double) { return u; });
    const Vec3 tip = r->node_position()[64];
    eps[3][2] = std::numeric_limits<double>::quiet_NaN();
    CHECK(!r->update(eps));  // rejected ...
    CHECK_NEAR(norm(r->node_position()[64] - tip), 0.0, 0.0);  // ... and last good shape kept
}

static void circular_arc() {
    std::puts("constant curvature is an exact circle");
    auto r = std::make_unique<Reconstructor<64>>(1.0, ReconstructOptions{});
    const double k = 1.7;
    r->update(strain_from<64>(*r, [&](double) { return State4{0, k, 0, 0}; }));
    const Vec3 tip = r->node_position()[64];
    CHECK_NEAR(tip.x, 0.0, 1e-9);
    CHECK_NEAR(tip.y, -(1 - std::cos(k)) / k, 1e-9);
    CHECK_NEAR(tip.z, std::sin(k) / k, 1e-9);
}

template <int N>
static Vec3 tip_for_smooth_state() {
    auto r = std::make_unique<Reconstructor<N>>(1.0, ReconstructOptions{});
    r->update(strain_from<N>(*r, [](double s) {
        return State4{0, 1.2 * (1 - s), 0.9 * std::sin(3 * s), 0.8 * s};
    }));
    return r->node_position()[N];
}

static void convergence() {
    std::puts("integration error falls as h^2");
    const Vec3 ref = tip_for_smooth_state<2048>();
    const double e16 = norm(tip_for_smooth_state<16>() - ref);
    const double e32 = norm(tip_for_smooth_state<32>() - ref);
    const double e64 = norm(tip_for_smooth_state<64>() - ref);
    CHECK_NEAR(e16 / e32, 4.0, 0.3);
    CHECK_NEAR(e32 / e64, 4.0, 0.3);
    std::printf("  tip error: N=16 %.3f mm, N=32 %.3f mm, N=64 %.3f mm\n", 1000 * e16, 1000 * e32, 1000 * e64);
}

static void simulator_against_theory() {
    std::puts("simulator against beam theory");
    Scene sc;
    auto sim = std::make_unique<BeamSim<64>>(sc);
    const double EI = sc.stiffness.EI, L = sc.length;

    // Pure tip moment: a circular arc with curvature M/EI.
    CHECK(sim->solve({{0, 0, 0}, {EI * 1.0, 0, 0}}) > 0);
    CHECK_NEAR(sim->node_position(64).y, -(1 - std::cos(1.0)), 1e-6);
    CHECK_NEAR(sim->node_position(64).z, std::sin(1.0), 1e-6);

    // Small tip force: deflection F L^3 / 3 EI.
    sim->reset();
    CHECK(sim->solve({{0, -0.5, 0}, {0, 0, 0}}) > 0);
    CHECK_NEAR(-sim->node_position(64).y, 0.5 * L * L * L / (3 * EI), 1e-6);

    // Self-weight: deflection w L^4 / 8 EI.
    {
        Scene heavy;
        heavy.self_weight = 0.5;
        auto h = std::make_unique<BeamSim<64>>(heavy);
        CHECK(h->solve({{0, 0, 0}, {0, 0, 0}}) > 0);
        CHECK_NEAR(-h->node_position(64).y, 0.5 * L * L * L * L / (8 * EI), 1e-6);
    }

    // Large deflection, published elastica values (Bisshopp & Drucker 1945).
    struct Row { double alpha, dv, dh; };
    for (const Row& row : {Row{1.0, 0.30172, 0.05643}, Row{2.0, 0.49346, 0.16064}}) {
        sim->reset();
        CHECK(sim->solve({{0, -row.alpha * EI / (L * L), 0}, {0, 0, 0}}) > 0);
        CHECK_NEAR(-sim->node_position(64).y / L, row.dv, 2e-4);
        CHECK_NEAR(1 - sim->node_position(64).z / L, row.dh, 2e-4);
    }
}

static void end_to_end() {
    std::puts("end to end with noise");
    Scene sc;
    const RunResult r = run(sc, Flaw::None, 40, 3);
    CHECK(r.solved);
    CHECK(r.mean.tip_mm < 0.3);
    CHECK(r.mean.tip_angle_deg < 0.1);
}

static void flat_rotations() {
    std::puts("adding rotations as vectors is only right in a plane");
    ReconstructOptions flat;
    flat.flat_integration = true;
    auto good = std::make_unique<Reconstructor<64>>(1.0, ReconstructOptions{});
    auto bad = std::make_unique<Reconstructor<64>>(1.0, flat);
    const auto planar = strain_from<64>(*good, [](double s) { return State4{0, 1.5 * (1 - s), 0, 0}; });
    good->update(planar);
    bad->update(planar);
    CHECK(norm(good->node_position()[64] - bad->node_position()[64]) < 1e-3);
    const auto spatial = strain_from<64>(*good, [](double s) { return State4{0, 1.5 * (1 - s), 0.3, 0.9}; });
    good->update(spatial);
    bad->update(spatial);
    CHECK(norm(good->node_position()[64] - bad->node_position()[64]) > 0.02);
}

static void damage_detection() {
    std::puts("damage detection");
    for (std::uint64_t seed = 1; seed <= 5; ++seed) {
        Scene healthy;
        CHECK(!run(healthy, Flaw::None, 40, seed, 3.0 * static_cast<double>(seed)).detection.found);
    }
    for (double pos : {0.08, 0.25, 0.5, 0.75}) {
        Scene sc;
        sc.damage = {pos, 0.08, 0.3};
        const Detection d = run(sc, Flaw::None, 40, 11).detection;
        CHECK(d.found);
        CHECK_NEAR(d.position, pos, 0.02);
        CHECK_NEAR(d.loss, 0.3, 0.05);
    }
}

static void damage_near_free_end_needs_torque() {
    std::puts("noisy gauges, damage near the free end: only twist reveals it");
    Scene sc;
    sc.noise_sigma = 200e-6;
    sc.damage = {0.96, 0.08, 0.3};
    CHECK(run(sc, Flaw::None, 40, 2).detection.found);
    CHECK(!run(sc, Flaw::None, 40, 2, 0.0, 0.0).detection.found);  // torque scaled to zero
}

static void stiffness_scale_does_not_matter() {
    std::puts("detector needs EI/GJ, not EI itself");
    Scene sc;
    sc.damage.severity = 0.3;
    auto sim = std::make_unique<BeamSim<64>>(sc);
    auto rec = std::make_unique<Reconstructor<64>>(1.0, ReconstructOptions{});
    Stiffness wrong = sc.stiffness;
    wrong.EI *= 3;
    wrong.GJ *= 3;
    DamageDetector<64> a(sc.stiffness, {}), b(wrong, {});
    a.prepare(*rec);
    b.prepare(*rec);
    Rng rng(5);
    std::array<Strain4, 64> eps{};
    Detection da, db;
    for (int f = 0; f < 30; ++f) {
        sim->solve(moving_load(f / 7.5));
        sim->measure(rng, eps);
        rec->update(eps);
        da = a.update(*rec);
        db = b.update(*rec);
    }
    CHECK(da.found && db.found);
    CHECK_NEAR(da.position, db.position, 1e-6);
    CHECK_NEAR(da.loss, db.loss, 1e-6);
}

static void temperature() {
    std::puts("temperature leaks into twist by alpha * strain if mis-modelled");
    const double T = 100e-6;
    ReconstructOptions wrong;
    wrong.thermal_common_mode = false;
    auto good = std::make_unique<Reconstructor<64>>(1.0, ReconstructOptions{});
    auto bad = std::make_unique<Reconstructor<64>>(1.0, wrong);
    std::array<Strain4, 64> eps{};
    for (auto& e : eps) e = {T, T, T, T};  // straight rod, only warmer
    good->update(eps);
    bad->update(eps);
    CHECK_NEAR(good->curvature()[20].z, 0.0, 1e-9);
    CHECK_NEAR(bad->curvature()[20].z, FiberLayout{}.helix_rate * T, 1e-9);
}

static void no_allocation_per_frame() {
    std::puts("no heap allocation in the per-frame path");
    Scene sc;
    sc.damage.severity = 0.3;
    auto sim = std::make_unique<BeamSim<64>>(sc);
    auto rec = std::make_unique<Reconstructor<64>>(1.0, ReconstructOptions{});
    auto det = std::make_unique<DamageDetector<64>>(sc.stiffness, DetectorConfig{});
    auto mesh = std::make_unique<TubeMesh<64>>();
    det->prepare(*rec);
    Rng rng(9);
    std::array<Strain4, 64> eps{};
    sim->solve(moving_load(0));
    sim->measure(rng, eps);
    const unsigned long long before = allocation_count();
    for (int f = 0; f < 200; ++f) {
        rec->update(eps);
        det->update(*rec);
        mesh->update(rec->node_position(), rec->node_frame(), 0.008);
    }
    CHECK(allocation_count() == before);
    CHECK(before > 0);  // the counter is really hooked up
    for (int v : mesh->index) CHECK(v >= 0 && v < TubeMesh<64>::kVertices);
}

// ---------------------------------------------------------------------------------------------------------------------
// Added with the drone-arm / wing work.

static void stiffness_profile() {
    std::puts("stiffness taper and bend-twist coupling");
    Stiffness k;
    k.EI = 25;
    k.GJ = 9;
    k.taper_EI = 0.35;
    k.taper_GJ = 0.45;
    k.coupling = 0.3;
    const Mat3 root = k.compliance(0.0, 1.2), mid = k.compliance(0.6, 1.2), tip = k.compliance(1.2, 1.2);
    CHECK_NEAR(root(0, 0), 1.0 / 25.0, 1e-12);
    CHECK_NEAR(tip(0, 0), 1.0 / (25.0 * 0.35), 1e-12);
    CHECK_NEAR(tip(2, 2), 1.0 / (9.0 * 0.45), 1e-12);
    CHECK_NEAR(mid(0, 0), 1.0 / (25.0 * 0.675), 1e-12);  // linear taper: halfway is the average ratio
    // Coupling is c / sqrt(EI GJ) at each station and the matrix stays symmetric.
    CHECK_NEAR(root(0, 2), 0.3 / std::sqrt(25.0 * 9.0), 1e-12);
    CHECK_NEAR(root(0, 2), root(2, 0), 0.0);
    CHECK_NEAR(tip(0, 2), 0.3 / std::sqrt(25.0 * 0.35 * 9.0 * 0.45), 1e-12);
    // Positive definite everywhere: coupling below 1 keeps 1/(ei gj) - c^2 > 0.
    for (double s : {0.0, 0.3, 0.6, 0.9, 1.2}) {
        const Mat3 C = k.compliance(s, 1.2);
        CHECK(C(0, 0) * C(2, 2) - C(0, 2) * C(2, 0) > 0);
    }
    Stiffness plain;
    CHECK_NEAR(plain.compliance(0.7, 1.0)(0, 2), 0.0, 0.0);
}

// Cantilever under an elliptical distributed lift, small load so the deflection stays small: the simulator must match the
// double integral of beam theory, y(L) = int (L - s) M(s) / EI ds with M(s) = int_s^L q(u) (u - s) du.
static void distributed_lift_against_beam_theory() {
    std::puts("distributed lift against beam theory");
    Scene sc;
    const double q0 = 2.0;  // [N/m] at the root
    auto sim = std::make_unique<BeamSim<64>>(sc);
    Load load;
    load.force = {};
    load.moment = {};
    load.lift = q0;
    CHECK(sim->solve(load) >= 0);
    const int n = 4000;
    const double L = sc.length, ds = L / n;
    auto q = [&](double u) { return q0 * std::sqrt(std::max(0.0, 1.0 - (u / L) * (u / L))); };
    double y = 0;
    for (int i = 0; i < n; ++i) {
        const double s = (i + 0.5) * ds;
        double M = 0;
        for (int j = i; j < n; ++j) {
            const double u = (j + 0.5) * ds;
            M += q(u) * (u - s) * ds;
        }
        y += (L - s) * M / sc.stiffness.EI * ds;
    }
    const double tip_y = sim->node_position(64).y;
    CHECK(y > 1e-4 && y < 0.01 * L);
    CHECK_NEAR(tip_y, y, 0.01 * y);
    // Lift along y, no torque and no coupling -> nothing moves sideways in x.
    CHECK_NEAR(sim->node_position(64).x, 0.0, 1e-9);  // the beam runs along z; y is the lift direction
    // Self-weight is the same load with the opposite sign and a uniform profile: it must pull the tip the other way.
    Scene sw;
    sw.self_weight = 4.0;
    auto sim2 = std::make_unique<BeamSim<64>>(sw);
    Load none;
    none.force = {};
    none.moment = {};
    CHECK(sim2->solve(none) >= 0);
    CHECK_NEAR(sim2->node_position(64).y, -4.0 * L * L * L * L / (8.0 * sw.stiffness.EI), 0.01 * 4.0 * L * L * L * L / (8.0 * sw.stiffness.EI));
}

static void ring_buffer() {
    std::puts("lock-free ring buffer");
    SpscRing<int, 8> r;
    int v = -1;
    CHECK(!r.try_pop(v));
    for (int i = 0; i < 8; ++i) CHECK(r.try_push(i));
    CHECK(!r.try_push(99));  // full
    for (int i = 0; i < 8; ++i) {
        CHECK(r.try_pop(v));
        CHECK(v == i);
    }
    CHECK(!r.try_pop(v));
    // Two threads, a million items through a ring of 64: every item arrives once, in order.
    auto ring = std::make_unique<SpscRing<long, 64>>();
    const long total = 1000000;
    long bad = 0, got = 0;
    std::thread prod([&] {
        for (long i = 0; i < total; ++i)
            while (!ring->try_push(i)) {}
    });
    long x = 0;
    while (got < total) {
        if (ring->try_pop(x)) {
            if (x != got) ++bad;
            ++got;
        }
    }
    prod.join();
    CHECK(bad == 0);
    CHECK(got == total);
}

static void network_matches_pytorch() {
    std::puts("network in C++ against PyTorch");
    for (const char* name : {"arm_curv", "arm_raw"}) {
        SegNet<64> net;
        const std::string base = std::string("models/") + name;
        const std::string err = net.load(base + ".gemodel");
        if (!err.empty()) {
            std::printf("  skipped (%s)\n", err.c_str());
            return;
        }
        std::FILE* f = std::fopen((base + "_vector.bin").c_str(), "rb");
        CHECK(f != nullptr);
        if (!f) return;
        std::vector<float> x(static_cast<std::size_t>(net.input_channels() * 64)), want(64), got(64);
        CHECK(std::fread(x.data(), 4, x.size(), f) == x.size());
        CHECK(std::fread(want.data(), 4, want.size(), f) == want.size());
        std::fclose(f);
        net.forward(x.data(), got.data());
        float worst = 0, worst_q = 0, scale = 0;
        for (int i = 0; i < 64; ++i) {
            worst = std::max(worst, std::abs(got[static_cast<std::size_t>(i)] - want[static_cast<std::size_t>(i)]));
            scale = std::max(scale, std::abs(want[static_cast<std::size_t>(i)]));
        }
        CHECK(worst < 1e-4f);
        std::vector<float> gq(64);
        net.forward_int8(x.data(), gq.data());
        for (int i = 0; i < 64; ++i) worst_q = std::max(worst_q, std::abs(gq[static_cast<std::size_t>(i)] - want[static_cast<std::size_t>(i)]));
        std::printf("  %s: float32 max diff %.2g, int8 max diff %.3g (largest logit %.2f)\n", name, static_cast<double>(worst),
                    static_cast<double>(worst_q), static_cast<double>(scale));
        CHECK(worst_q < 0.1f * std::max(1.0f, scale));  // 8-bit rounding may move a logit, not change the picture
        // The forward pass must not touch the heap.
        const unsigned long long before = allocation_count();
        for (int i = 0; i < 100; ++i) {
            net.forward(x.data(), got.data());
            net.forward_int8(x.data(), gq.data());
        }
        CHECK(allocation_count() == before);
    }
}

// Predicted pose error bars against a Monte Carlo of the same reconstruction with noisy strain.
static void tip_uncertainty_monte_carlo() {
    std::puts("tip position error bars against Monte Carlo");
    Scene sc;
    sc.noise_sigma = 5e-6;
    auto sim = std::make_unique<BeamSim<64>>(sc);
    auto rec = std::make_unique<Reconstructor<64>>(sc.length, ReconstructOptions{});
    Load load;
    CHECK(sim->solve(load) >= 0);
    Rng rng(5);
    const int reps = 2000;
    double sx = 0, sxx = 0, sy = 0, syy = 0;
    for (int r = 0; r < reps; ++r) {
        std::array<Strain4, 64> eps{};
        sim->measure(rng, eps);
        rec->update(eps);
        const Vec3 p = rec->node_position()[64];
        sx += p.x;
        sxx += p.x * p.x;
        sy += p.y;
        syy += p.y * p.y;
    }
    const double vx = sxx / reps - (sx / reps) * (sx / reps), vy = syy / reps - (sy / reps) * (sy / reps);
    const auto u = rec->tip_uncertainty(sc.noise_sigma);
    CHECK_NEAR(std::sqrt(vx), std::sqrt(u.position(0, 0)), 0.1 * std::sqrt(u.position(0, 0)));
    CHECK_NEAR(std::sqrt(vy), std::sqrt(u.position(1, 1)), 0.1 * std::sqrt(u.position(1, 1)));
    CHECK(u.position(0, 0) > 0 && u.position(1, 1) > 0);
}

static void load_filter() {
    std::puts("Kalman filter on the load");
    LoadFilter kf(0.02, 0.002);
    LoadFilter::V6 truth{1.0, -2.0, 0.0, 0.05, -0.03, 0.01}, z{};
    LoadFilter::M6 R{};
    const double sig_f = 0.4, sig_m = 0.02;
    for (std::size_t i = 0; i < 6; ++i) R[i][i] = (i < 3 ? sig_f * sig_f : sig_m * sig_m);
    Rng rng(11);
    for (int k = 0; k < 400; ++k) {
        for (std::size_t i = 0; i < 6; ++i) z[i] = truth[i] + rng.gauss() * (i < 3 ? sig_f : sig_m);
        kf.update(z, R);
    }
    for (int i = 0; i < 6; ++i) {
        CHECK(std::abs(kf.estimate()[static_cast<std::size_t>(i)] - truth[static_cast<std::size_t>(i)]) < 4 * kf.sigma(i));
        CHECK(kf.sigma(i) < (i < 3 ? sig_f : sig_m) * 0.5);  // averaging many frames beats a single one
    }
    kf.reset();
    CHECK(kf.steps() == 0);
}

static void aero_platforms() {
    std::puts("drone arm and wing platforms");
    const Platform arm = arm_platform(), wing = wing_platform();
    const double f1 = first_mode_hz(arm.scene.stiffness.EI, arm.scene.length, arm.mass_per_length, arm.tip_mass);
    CHECK(f1 > 40 && f1 < 80);  // the 100 Hz motor sits above the first mode
    CHECK(arm.frame_period == 0.002);
    // The load history is finite and changes with time.
    double lo = 1e30, hi = -1e30;
    for (int i = 0; i < 500; ++i) {
        const Load l = platform_load(arm, i * arm.frame_period);
        CHECK(std::isfinite(l.force.x) && std::isfinite(l.force.y) && std::isfinite(l.moment.z));
        lo = std::min(lo, l.force.y);
        hi = std::max(hi, l.force.y);
    }
    CHECK(hi - lo > 0.1);
    // Healthy platforms raise no alarm; a 30 % stiffness loss is found where it was put.
    for (const Platform* p : {&arm, &wing}) {
        Platform healthy = *p;
        healthy.scene.damage.severity = 0;
        const PlatformRun h = run_platform(healthy, Flaw::None, 200, 3);
        CHECK(h.solved);
        CHECK(!h.detection.found);
        Platform hurt = *p;
        hurt.scene.damage = {0.5 * p->scene.length, 0.08 * p->scene.length, 0.3};
        const PlatformRun d = run_platform(hurt, Flaw::None, 200, 4);
        CHECK(d.detection.found);
        CHECK_NEAR(d.detection.position, 0.5 * p->scene.length, 0.03 * p->scene.length);
        CHECK_NEAR(d.detection.loss, 0.3, 0.1);
    }
    // The wing bends a lot (its deflection is the point of the test): more than 5 % of its span.
    Platform w = wing;
    w.scene.damage.severity = 0;
    CHECK(run_platform(w, Flaw::None, 50, 1).tip_deflection_mm > 0.05 * 1000 * w.scene.length);
}

// Hard case the project is honest about: with the wrong stiffness profile the wing detector raises false alarms.
static void wing_profile_limit() {
    std::puts("wing detector needs the right stiffness profile and the distributed-load model");
    Platform w = wing_platform();
    w.scene.damage.severity = 0;
    int alarms_right = 0, alarms_flat = 0, alarms_noload = 0;
    for (int seed = 1; seed <= 6; ++seed) {
        alarms_right += run_platform(w, Flaw::None, 200, static_cast<std::uint64_t>(seed)).detection.found;
        Stiffness flat = w.scene.stiffness;
        flat.taper_EI = flat.taper_GJ = 1.0;
        flat.coupling = 0.0;
        alarms_flat += run_platform(w, Flaw::None, 200, static_cast<std::uint64_t>(seed), 0.0, &flat).detection.found;
        Platform nl = w;
        nl.detector.distributed_load = false;
        alarms_noload += run_platform(nl, Flaw::None, 200, static_cast<std::uint64_t>(seed)).detection.found;
    }
    CHECK(alarms_right == 0);
    CHECK(alarms_flat > 0);
    CHECK(alarms_noload > 0);
}

// ---- Hostile input: the model-file loader and the viewer's query parser --------------------------------------------------
// Both read bytes that someone else wrote (a model file from disk, a URL from a browser). These tests feed them broken and
// random input; run under `make sanitize` they also prove that no memory error or undefined behaviour is hit on the way.

struct SplitMix {  // tiny deterministic generator, the same on every platform
    std::uint64_t s;
    explicit SplitMix(std::uint64_t seed) : s(seed) {}
    std::uint64_t next() {
        std::uint64_t z = (s += 0x9e3779b97f4a7c15ULL);
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
        return z ^ (z >> 31);
    }
    std::size_t below(std::size_t n) { return static_cast<std::size_t>(next() % n); }
    double unit() { return static_cast<double>(next() >> 11) / 9007199254740992.0; }
};

struct LayerSpec {
    std::int32_t cin, cout, k, dil, relu;
    std::vector<float> w, b;
    float w_scale = 0.01f, in_scale = 1.f;
};

static LayerSpec make_layer(SplitMix& rng, int cin, int cout, int k, int dil, bool relu) {
    LayerSpec L{cin, cout, k, dil, relu ? 1 : 0, {}, {}, 0.01f, 1.f};
    for (int i = 0; i < cin * cout * k; ++i) L.w.push_back(static_cast<float>(rng.unit() - 0.5));
    for (int i = 0; i < cout; ++i) L.b.push_back(static_cast<float>(rng.unit() - 0.5));
    return L;
}

// A model file's bytes, written exactly as ml/export_nn.py does it (see SegNet::read).
static constexpr std::int32_t kRealCount = std::numeric_limits<std::int32_t>::min();  // "write the real layer count"
static std::vector<std::uint8_t> model_bytes(const std::vector<LayerSpec>& layers, std::int32_t count = kRealCount) {
    std::vector<std::uint8_t> out;
    auto put = [&](const void* p, std::size_t n) {
        const auto* c = static_cast<const std::uint8_t*>(p);
        out.insert(out.end(), c, c + n);
    };
    put("GENN0001", 8);
    const std::int32_t n = count != kRealCount ? count : static_cast<std::int32_t>(layers.size());
    put(&n, 4);
    for (const LayerSpec& L : layers) {
        const std::int32_t h[5] = {L.cin, L.cout, L.k, L.dil, L.relu};
        put(h, sizeof h);
        put(L.w.data(), L.w.size() * 4);
        put(L.b.data(), L.b.size() * 4);
        const float s[2] = {L.w_scale, L.in_scale};
        put(s, sizeof s);
    }
    return out;
}

static std::string load_bytes(SegNet<64>& net, const std::vector<std::uint8_t>& bytes) {
    const char* path = "build/_test_model.gemodel";
    std::FILE* f = std::fopen(path, "wb");
    if (!f) return "test could not write build/_test_model.gemodel";
    if (!bytes.empty()) std::fwrite(bytes.data(), 1, bytes.size(), f);
    std::fclose(f);
    return net.load(path);
}

static std::vector<LayerSpec> good_model(SplitMix& rng) {
    return {make_layer(rng, 4, 8, 3, 2, true), make_layer(rng, 8, 8, 3, 1, true), make_layer(rng, 8, 1, 1, 1, false)};
}

static bool loaded_net_is_sane(const SegNet<64>& net) {
    if (!net.loaded() || net.layer_count() < 1 || net.layer_count() > SegNet<64>::kMaxLayers) return false;
    if (net.input_channels() < 1 || net.input_channels() > SegNet<64>::kMaxInputCh) return false;
    for (int l = 0; l < net.layer_count(); ++l) {
        const auto& L = net.layer(l);
        if (l > 0 && L.cin != net.layer(l - 1).cout) return false;
        if (L.cout < 1 || L.cout > SegNet<64>::kMaxCh || L.k % 2 == 0 || L.k > SegNet<64>::kMaxK) return false;
    }
    return net.layer(net.layer_count() - 1).cout == 1;
}

static void model_loader_rejects_bad_files() {
    std::puts("model loader refuses broken files, and a failed load changes nothing");
    SplitMix rng(7);
    const std::vector<LayerSpec> good = good_model(rng);
    SegNet<64> net;
    CHECK(load_bytes(net, model_bytes(good)).empty());
    CHECK(loaded_net_is_sane(net));

    // The bug this block was written for: a first layer with more than 5 input channels was accepted, and the detector then
    // read and wrote past its 5-channel buffer. 5 is the most it can supply; more must be refused.
    for (int cin : {1, 4, 5}) {
        SegNet<64> n;
        CHECK(load_bytes(n, model_bytes({make_layer(rng, cin, 1, 1, 1, false)})).empty());
    }
    for (int cin : {6, 7, 8, 16}) {
        SegNet<64> n;
        CHECK(!load_bytes(n, model_bytes({make_layer(rng, cin, 1, 1, 1, false)})).empty());
        CHECK(!n.loaded());
    }

    // Every prefix of a valid file is a truncated file.
    const std::vector<std::uint8_t> bytes = model_bytes(good);
    int accepted_prefixes = 0;
    for (std::size_t len = 0; len < bytes.size(); ++len) {
        SegNet<64> n;
        const std::vector<std::uint8_t> cut(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(len));
        if (load_bytes(n, cut).empty()) ++accepted_prefixes;
    }
    CHECK(accepted_prefixes == 0);

    auto rejects = [&](const char* what, std::vector<LayerSpec> m, std::int32_t count = kRealCount) {
        SegNet<64> n;
        const std::string err = load_bytes(n, model_bytes(m, count));
        if (err.empty() || n.loaded()) std::printf("  accepted a model with %s\n", what);
        CHECK(!err.empty());
        CHECK(!n.loaded());
    };
    const float nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
    { auto m = good; m[0].k = 2; rejects("an even kernel", m); }
    { auto m = good; m[0].k = 7; rejects("a kernel above the maximum", m); }
    { auto m = good; m[0].k = 0; rejects("kernel 0", m); }
    { auto m = good; m[0].dil = 0; rejects("dilation 0", m); }
    { auto m = good; m[0].dil = 9; rejects("padding beyond the supported pad", m); }
    // dil x (k / 2) was computed in int, so a huge dilation from the file overflowed: undefined behaviour that only the
    // sanitizer build (`make sanitize`) can see.
    { auto m = good; m[0].k = 5; m[0].dil = std::numeric_limits<std::int32_t>::max(); rejects("a dilation that overflows the padding check", m); }
    { auto m = good; m[0].cout = 0; m[1].cin = 0; rejects("zero channels", m); }
    { auto m = good; m[1].cout = 17; m[2].cin = 17; rejects("more channels than supported", m); }
    { auto m = good; m[0].cin = -3; rejects("negative channels", m); }
    { auto m = good; m[1].cin = 5; rejects("layers that do not chain", m); }
    { auto m = good; m[2].cout = 2; m[2].w.resize(8 * 2); m[2].b.resize(2); rejects("two outputs", m); }
    { auto m = good; m[1].w[3] = nan; rejects("a NaN weight", m); }
    { auto m = good; m[0].w[0] = inf; rejects("an infinite weight", m); }
    { auto m = good; m[1].b[0] = nan; rejects("a NaN bias", m); }
    { auto m = good; m[2].b[0] = -inf; rejects("an infinite bias", m); }
    { auto m = good; m[0].w_scale = 0; rejects("weight scale 0", m); }
    { auto m = good; m[0].w_scale = -1; rejects("a negative weight scale", m); }
    { auto m = good; m[0].w_scale = nan; rejects("a NaN weight scale", m); }
    { auto m = good; m[1].in_scale = inf; rejects("an infinite input scale", m); }
    rejects("zero layers", {}, 0);
    rejects("more layers than supported", good, SegNet<64>::kMaxLayers + 1);
    rejects("a negative layer count", good, -2);
    {
        auto b = model_bytes(good);
        b[0] = 'X';
        SegNet<64> n;
        CHECK(!load_bytes(n, b).empty());
        CHECK(!n.loaded());
    }

    // A failed load must leave a model that was already loaded exactly as it was.
    std::vector<float> x(static_cast<std::size_t>(net.input_channels() * 64)), before(64), after(64);
    for (std::size_t i = 0; i < x.size(); ++i) x[i] = static_cast<float>(std::sin(0.37 * static_cast<double>(i)));
    net.forward(x.data(), before.data());
    const int layers_before = net.layer_count();
    auto broken = good;
    broken[2].b[0] = nan;  // fails on the last layer, after two good ones were read
    CHECK(!load_bytes(net, model_bytes(broken)).empty());
    CHECK(!load_bytes(net, std::vector<std::uint8_t>(bytes.begin(), bytes.begin() + 100)).empty());
    CHECK(net.layer_count() == layers_before);
    net.forward(x.data(), after.data());
    CHECK(std::memcmp(before.data(), after.data(), sizeof(float) * 64) == 0);
    CHECK(!net.load("build/does_not_exist.gemodel").empty());
    CHECK(net.layer_count() == layers_before);

    // A detector built on a network that was never loaded must be inert, not index with -1.
    SegNet<64> empty;
    CHECK(!empty.loaded());
    for (bool q : {false, true}) {
        LearnedDetector<64> det(empty, NnInput::Curvature, q);
        std::array<Vec3, 64> kappa{};
        std::array<Strain4, 64> eps{};
        det.update_curvature(kappa);
        det.update_strain(eps);
        CHECK(det.score() == 0.f);
    }
}

// Random damage to real model files: whatever the bytes, load() must either say what is wrong or give a network that obeys
// its own limits and runs without a memory error. Under `make sanitize` that last part is checked by the sanitizers.
static void model_loader_fuzz() {
    std::puts("model loader against randomly damaged model files");
    SplitMix rng(2024);
    std::vector<std::vector<std::uint8_t>> bases{model_bytes(good_model(rng))};
    for (const char* name : {"models/arm_curv.gemodel", "models/arm_raw.gemodel"})
        if (std::FILE* f = std::fopen(name, "rb")) {
            std::vector<std::uint8_t> b;
            std::uint8_t buf[4096];
            std::size_t n;
            while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) b.insert(b.end(), buf, buf + n);
            std::fclose(f);
            bases.push_back(b);
        }
    const std::uint32_t specials[] = {0u, 1u, 2u, 5u, 6u, 16u, 17u, 0x7fffffffu, 0x80000000u, 0xffffffffu, 0x7f800000u, 0xff800000u, 0x7fc00000u};
    int rejected = 0, ran = 0, bad_invariant = 0, bad_score = 0;
    const int per_base = 8000;
    for (const auto& base : bases)
        for (int r = 0; r < per_base; ++r) {
            std::vector<std::uint8_t> m = base;
            switch (rng.below(5)) {
                case 0:  // flip 1 to 8 random bytes
                    for (std::size_t k = 1 + rng.below(8); k-- > 0;) m[rng.below(m.size())] = static_cast<std::uint8_t>(rng.next());
                    break;
                case 1:  // truncate
                    m.resize(rng.below(m.size()));
                    break;
                case 2: {  // overwrite a 4-byte word near the header, where the sizes live
                    const std::size_t at = rng.below(std::min<std::size_t>(m.size() - 3, 120));
                    const std::uint32_t v = rng.below(3) ? specials[rng.below(sizeof specials / sizeof specials[0])]
                                                         : static_cast<std::uint32_t>(rng.next());
                    std::memcpy(m.data() + at, &v, 4);
                    break;
                }
                case 3:  // append junk
                    for (std::size_t k = 1 + rng.below(64); k-- > 0;) m.push_back(static_cast<std::uint8_t>(rng.next()));
                    break;
                default: {  // zero a span
                    const std::size_t at = rng.below(m.size()), len = 1 + rng.below(32);
                    for (std::size_t k = at; k < std::min(m.size(), at + len); ++k) m[k] = 0;
                }
            }
            SegNet<64> net;
            if (!load_bytes(net, m).empty()) {
                ++rejected;
                if (net.loaded()) ++bad_invariant;
                continue;
            }
            if (!loaded_net_is_sane(net)) {
                ++bad_invariant;
                continue;
            }
            ++ran;
            for (bool q : {false, true}) {
                LearnedDetector<64> det(net, NnInput::Curvature, q), det_s(net, NnInput::Strain, q);
                std::array<Vec3, 64> kappa{};
                std::array<Strain4, 64> eps{};
                for (int frame = 0; frame < 3; ++frame) {
                    for (auto& v : kappa) v = {rng.unit() * 0.1 - 0.05, rng.unit() * 0.1 - 0.05, rng.unit() * 0.1 - 0.05};
                    for (auto& e : eps)
                        for (auto& c : e) c = rng.unit() * 1e-3 - 5e-4;
                    det.update_curvature(kappa);
                    det_s.update_strain(eps);
                }
                for (float s : {det.score(), det_s.score()})
                    if (!(s >= 0.f && s <= 1.0001f)) ++bad_score;
            }
        }
    std::printf("  %d damaged files: %d refused, %d loaded and ran, %d broke a limit, %d scores outside [0, 1]\n", rejected + ran + bad_invariant, rejected,
                ran, bad_invariant, bad_score);
    CHECK(bad_invariant == 0);
    CHECK(bad_score == 0);
    CHECK(rejected > 100);  // the damage must be biting ...
    CHECK(ran > 100);       // ... and also sometimes leave a loadable file, or the run part checks nothing
}

static bool params_in_range(const viewer::Params& p) {
    for (const viewer::Field& f : viewer::kFields) {
        const double v = p.*(f.member);
        if (!std::isfinite(v) || v < f.lo || v > f.hi) return false;
    }
    return p.flaw == std::floor(p.flaw) && p.fault == std::floor(p.fault) && p.fiber_a == std::floor(p.fiber_a) && p.fiber_b == std::floor(p.fiber_b);
}

static void viewer_query_parser() {
    std::puts("viewer query parser: exact answers, then hostile and random input");
    using viewer::Params;
    using viewer::parse_query;
    const Params d;
    {
        const Params p = parse_query("force=45.5&severity=0.2", d);
        CHECK_NEAR(p.force, 45.5, 1e-12);
        CHECK_NEAR(p.severity, 0.2, 1e-12);
        CHECK_NEAR(p.torque, d.torque, 0);  // untouched
    }
    CHECK_NEAR(parse_query("force=500", d).force, 90, 0);     // clamped to the field's range
    CHECK_NEAR(parse_query("force=-5", d).force, 0, 0);
    CHECK_NEAR(parse_query("force=abc", d).force, d.force, 0);  // not a number: ignored
    CHECK_NEAR(parse_query("force=12abc", d).force, d.force, 0);  // trailing text: ignored, not half-parsed
    CHECK_NEAR(parse_query("force=1&force=2", d).force, 2, 0);    // the last one wins
    CHECK_NEAR(parse_query("force=5&force=nan", d).force, 5, 0);  // a later bad value does not undo a good one
    CHECK_NEAR(parse_query("flaw=1.9", d).flaw, 1, 0);            // whole numbers only
    CHECK_NEAR(parse_query("nosuchkey=7", d).force, d.force, 0);

    const char* hostile[] = {"force=nan", "force=inf", "force=-inf", "force=1e999", "force=-1e999", "force=1e308", "force=", "=5",
                             "force", "&&&", "=&=&=", "a=b=c", "force==5", "force=0x1p3", "force= 5", "force=5 ", "damage_pos=0",
                             "damage_pos=1", "severity=-0", "noise_ue=1e-320", "temp_ue=-1e400", "flaw=-0.5", "flaw=1e9", "\xff\xfe=\x01"};
    for (const char* q : hostile) CHECK(params_in_range(parse_query(q, d)));

    SplitMix rng(99);
    const char alphabet[] = "abcdefghijklmnopqrstuvwxyz_=&.-+eE0123456789 %x";
    int out_of_range = 0;
    for (int i = 0; i < 20000; ++i) {
        std::string q;
        const std::size_t len = rng.below(160);
        for (std::size_t k = 0; k < len; ++k)
            q += rng.below(8) ? alphabet[rng.below(sizeof alphabet - 1)] : static_cast<char>(rng.next());  // some raw bytes, NUL too
        out_of_range += !params_in_range(parse_query(q, d));
        // well-formed keys with awful numbers
        const viewer::Field& f = viewer::kFields[rng.below(sizeof viewer::kFields / sizeof viewer::kFields[0])];
        char num[64];
        std::snprintf(num, sizeof num, "%s=%.*g", f.name, 1 + static_cast<int>(rng.below(17)),
                      (rng.unit() - 0.5) * std::pow(10.0, static_cast<double>(rng.below(700)) - 350));
        out_of_range += !params_in_range(parse_query(num, d));
    }
    CHECK(out_of_range == 0);

    std::string big;  // a megabyte of pairs is parsed in linear time, not quadratic
    for (int i = 0; i < (1 << 17); ++i) big += "force=1&";
    CHECK_NEAR(parse_query(big, d).force, 1, 0);
}


// ---- sensor guard (docs/SENSOR_GUARD.md) ----

namespace {
constexpr int kG = 64;

// Five readings per section from a smooth state, noise added. `bump` multiplies the bending near 0.35 m (a stiffness drop, seen
// by all fibers alike).
void guard_frame(const FiberLayout& lay, const ExtraFiber& ex, int t, Rng& rng, double sigma, std::array<Strain5, kG>& y,
                 bool bump = false) {
    for (int k = 0; k < kG; ++k) {
        const Mat54 A = measurement_matrix5(lay, ex, (k + 0.5) / kG, 1.0 / kG);
        const double b = bump && std::abs((k + 0.5) / kG - 0.35) < 0.04 ? 1.4 : 1.0;
        const double u[4] = {40e-6 * std::sin(0.3 * t) * (1 + 0.3 * k / kG), 0.8 * b * std::sin(0.2 * t + 1) * (1 - 0.5 * k / kG),
                             0.5 * b * std::cos(0.15 * t) * (1 - 0.4 * k / kG), 0.1 * std::sin(0.1 * t)};
        for (std::size_t i = 0; i < 5; ++i) {
            double s = 0;
            for (std::size_t c = 0; c < 4; ++c) s += A[i][c] * u[c];
            y[static_cast<std::size_t>(k)][i] = s + sigma * rng.gauss();
        }
    }
}
}  // namespace

static void sensor_guard_geometry() {
    std::puts("sensor guard: the residual direction and what cannot be seen");
    FiberLayout lay;
    ExtraFiber ex;
    auto g = std::make_unique<SensorGuard<kG>>(lay, ex, 1.0);
    CHECK(g->valid());
    double worst_orth = 0, worst_norm = 0, worst_tie = 0;
    for (int k = 0; k < kG; ++k) {
        const Mat54 A = measurement_matrix5(lay, ex, (k + 0.5) / kG, 1.0 / kG);
        const Strain5& n = g->null_vector(k);
        for (std::size_t c = 0; c < 4; ++c) {
            double s = 0;
            for (std::size_t i = 0; i < 5; ++i) s += n[i] * A[i][c];
            worst_orth = std::max(worst_orth, std::abs(s));
        }
        double nn = 0;
        for (double v : n) nn += v * v;
        worst_norm = std::max(worst_norm, std::abs(nn - 1.0));
        worst_tie = std::max(worst_tie, std::abs(n[3] - n[4]));
    }
    CHECK(worst_orth < 1e-12);
    CHECK(worst_norm < 1e-12);
    // only the two helices respond to twist, so the residual direction must satisfy n_3 = n_4 exactly
    CHECK(worst_tie < 1e-9);
    for (int a = 0; a < 5; ++a)
        for (int b = a + 1; b < 5; ++b) {
            CHECK(g->swap_visible(a, b) == !(a == 3 && b == 4));
            CHECK(g->offset_twins(a, b) == (a == 3 && b == 4));
            CHECK(g->offset_twins(b, a) == g->offset_twins(a, b));
        }
    // the first four rows are the existing four-fiber matrix
    const Mat4 A4 = measurement_matrix(lay, 0.5, 1.0 / kG, true);
    const Mat54 A5 = measurement_matrix5(lay, ex, 0.5, 1.0 / kG);
    for (std::size_t i = 0; i < 4; ++i)
        for (std::size_t c = 0; c < 4; ++c) CHECK(A5[i][c] == A4[i][c]);
}

static void sensor_guard_hypotheses() {
    std::puts("sensor guard: hypothesis numbering");
    std::array<bool, kHypotheses> seen{};
    for (int id = 0; id < kHypotheses; ++id) {
        const Hypothesis h = hypothesis(id);
        CHECK(hypothesis_id(h.kind, h.a, h.b) == id);
        CHECK(std::strlen(hypothesis_name(id)) > 0);
        seen[static_cast<std::size_t>(id)] = true;
    }
    for (bool s : seen) CHECK(s);
    CHECK(hypothesis_id(HypKind::Swap, 4, 3) == hypothesis_id(HypKind::Swap, 3, 4));  // order does not matter
    CHECK(std::strcmp(hypothesis_name(0), "healthy") == 0);
    CHECK(std::strcmp(hypothesis_name(hypothesis_id(HypKind::Swap, 0, 1)), "fibers 0 and 1 swapped") == 0);
    CHECK(hypothesis(-5).kind == HypKind::Healthy && hypothesis(999).kind == HypKind::Healthy);  // out of range is harmless
    CHECK(std::strcmp(hypothesis_name(-5), "healthy") == 0 && std::strlen(hypothesis_name(999)) > 0);
}

static void sensor_guard_synthetic() {
    std::puts("sensor guard: finds and names faults on synthetic readings");
    FiberLayout lay;
    ExtraFiber ex;
    const double sigma = 5e-6;
    auto run = [&](const SensorFault& f, bool bump, int frames, std::uint64_t seed) {
        auto g = std::make_unique<SensorGuard<kG>>(lay, ex, 1.0);
        Rng rng(seed), frng(seed + 1);
        std::array<Strain5, kG> y{};
        Assessment a;
        for (int t = 0; t < frames; ++t) {
            guard_frame(lay, ex, t, rng, sigma, y, bump);
            inject_fault<kG>(y, f, 1.0, sigma, frng);
            a = g->update(y);
        }
        return a;
    };
    for (bool bump : {false, true}) {
        const Assessment healthy = run({}, bump, 60, 4);
        CHECK(!healthy.flag && healthy.status == Assessment::Status::Healthy);
        CHECK(healthy.confidence > 0.9);
    }
    for (int j = 0; j < 5; ++j) {
        const Assessment dead = run({FaultKind::Dead, j}, true, 40, 10 + static_cast<std::uint64_t>(j));
        CHECK(dead.flag && dead.best == hypothesis_id(HypKind::Dead, j) && dead.status == Assessment::Status::Identified);
        const Assessment gain = run({FaultKind::Gain, j, 0, 0.8}, true, 40, 20 + static_cast<std::uint64_t>(j));
        CHECK(gain.flag && gain.best == hypothesis_id(HypKind::Gain, j) && gain.status == Assessment::Status::Identified);
        const Assessment off = run({FaultKind::Offset, j, 0, 100e-6}, true, 40, 30 + static_cast<std::uint64_t>(j));
        CHECK(off.flag);
        if (j < 3) {
            CHECK(off.best == hypothesis_id(HypKind::Offset, j) && off.status == Assessment::Status::Identified);
        } else {
            // offsets on the two helices leave the same residual: the guard must say it cannot choose, not pick one
            CHECK(off.status == Assessment::Status::Ambiguous);
            CHECK(off.confidence > 0.4 && off.confidence < 0.6);
            const int twin = hypothesis_id(HypKind::Offset, j == 3 ? 4 : 3);
            CHECK((off.best == hypothesis_id(HypKind::Offset, j) && off.second == twin) ||
                  (off.best == twin && off.second == hypothesis_id(HypKind::Offset, j)));
        }
    }
    for (int a = 0; a < 5; ++a)
        for (int b = a + 1; b < 5; ++b) {
            const Assessment s = run({FaultKind::Swap, a, b}, true, 40, 40 + static_cast<std::uint64_t>(a * 5 + b));
            if (a == 3 && b == 4) {
                CHECK(!s.flag);  // invisible by construction
            } else {
                CHECK(s.flag && s.best == hypothesis_id(HypKind::Swap, a, b) && s.status == Assessment::Status::Identified);
                CHECK(s.confidence > 0.99);
            }
        }
}

static void sensor_guard_cleaning() {
    std::puts("sensor guard: the cleaned readings are the readings of a healthy rod");
    FiberLayout lay;
    ExtraFiber ex;
    const double sigma = 5e-6;
    // (dropping a dead straight fiber 1 or 2 amplifies noise, up to 135 times in some sections: see the next test)
    const SensorFault faults[] = {{FaultKind::Swap, 0, 1}, {FaultKind::Swap, 2, 4}, {FaultKind::Dead, 0}, {FaultKind::Dead, 4},
                                  {FaultKind::Gain, 0, 0, 0.8}, {FaultKind::Gain, 2, 0, 1.3}, {FaultKind::Offset, 2, 0, 100e-6},
                                  {FaultKind::Offset, 1, 0, -60e-6}};
    for (const SensorFault& f : faults) {
        auto g = std::make_unique<SensorGuard<kG>>(lay, ex, 1.0);
        Rng rng(77), frng(78), rng_none(1);
        std::array<Strain5, kG> y{}, ref{};
        std::array<Strain4, kG> out{};
        Assessment a;
        double err_bad = 0, err_clean = 0;
        int counted = 0;
        for (int t = 0; t < 50; ++t) {
            guard_frame(lay, ex, t, rng, sigma, y);
            guard_frame(lay, ex, t, rng_none, 0.0, ref);  // the noise-free readings of the same state
            inject_fault<kG>(y, f, 1.0, sigma, frng);
            a = g->update(y);
            g->clean(y, a, out);
            if (t < 20) continue;  // let it settle
            for (int k = 0; k < kG; ++k)
                for (std::size_t i = 0; i < 4; ++i) {
                    const double healthy = ref[static_cast<std::size_t>(k)][i];
                    err_bad += std::pow(y[static_cast<std::size_t>(k)][i] - healthy, 2);
                    err_clean += std::pow(out[static_cast<std::size_t>(k)][i] - healthy, 2);
                }
            ++counted;
        }
        const double rms_bad = std::sqrt(err_bad / (counted * kG * 4)), rms_clean = std::sqrt(err_clean / (counted * kG * 4));
        CHECK(a.status == Assessment::Status::Identified);
        CHECK(rms_clean < 2.0 * sigma);  // about the noise level of one gauge (five readings are averaged, dropping one costs a little)
        // far better than what came in; a fault on the fifth fiber alone never reached the four original readings
        if (f.kind == FaultKind::Swap || f.a != 4) CHECK(rms_bad > 5.0 * rms_clean);
    }
    // with nothing wrong the cleaned readings average five noisy readings: no worse than the original four
    auto g = std::make_unique<SensorGuard<kG>>(lay, ex, 1.0);
    Rng rng(5);
    std::array<Strain5, kG> y{};
    std::array<Strain4, kG> out{};
    double e_in = 0, e_out = 0;
    for (int t = 0; t < 30; ++t) {
        guard_frame(lay, ex, t, rng, 0.0, y);
        std::array<Strain5, kG> clean_y = y;
        for (auto& row : y)
            for (double& v : row) v += sigma * rng.gauss();
        const Assessment a = g->update(y);
        CHECK(a.status == Assessment::Status::Healthy);
        g->clean(y, a, out);
        for (int k = 0; k < kG; ++k)
            for (std::size_t i = 0; i < 4; ++i) {
                e_in += std::pow(y[static_cast<std::size_t>(k)][i] - clean_y[static_cast<std::size_t>(k)][i], 2);
                e_out += std::pow(out[static_cast<std::size_t>(k)][i] - clean_y[static_cast<std::size_t>(k)][i], 2);
            }
    }
    CHECK(e_out < e_in);
}

static void sensor_guard_dropping_a_straight_fiber() {
    std::puts("sensor guard: dropping straight fiber 1 or 2 amplifies noise (documented limit)");
    FiberLayout lay;
    ExtraFiber ex;
    // noise gain of the four cleaned readings when fiber j is left out, worst section and mean over the rod
    auto gain = [&](int j, double& worst, double& mean) {
        worst = mean = 0;
        for (int k = 0; k < kG; ++k) {
            const Mat54 A = measurement_matrix5(lay, ex, (k + 0.5) / kG, 1.0 / kG);
            Mat4 R{}, Ri{};
            int row = 0;
            for (int i = 0; i < 5; ++i)
                if (i != j) R[static_cast<std::size_t>(row++)] = A[static_cast<std::size_t>(i)];
            CHECK(invert4(R, Ri));
            double s = 0;
            for (std::size_t i = 0; i < 4; ++i)
                for (std::size_t c = 0; c < 4; ++c) {
                    double v = 0;
                    for (std::size_t q = 0; q < 4; ++q) v += A[i][q] * Ri[q][c];
                    s += v * v;
                }
            worst = std::max(worst, std::sqrt(s / 4));
            mean += std::sqrt(s / 4) / kG;
        }
    };
    double w, m;
    for (int j : {0, 3, 4}) {
        gain(j, w, m);
        CHECK(w < 3.0);
    }
    for (int j : {1, 2}) {
        gain(j, w, m);
        CHECK(w > 20.0);  // the limit is real, and the README must keep saying so
        CHECK(m > 3.0);
    }
}

static void sensor_guard_local_effect() {
    std::puts("sensor guard: a few bad sections are a local effect, a faulty fiber is not");
    FiberLayout lay;
    ExtraFiber ex;
    const double sigma = 5e-6;
    auto run = [&](int from, int to, double amp) {
        auto g = std::make_unique<SensorGuard<kG>>(lay, ex, 1.0);
        Rng rng(3);
        std::array<Strain5, kG> y{};
        Assessment a;
        for (int t = 0; t < 40; ++t) {
            guard_frame(lay, ex, t, rng, sigma, y);
            for (int k = from; k < to; ++k) y[static_cast<std::size_t>(k)][2] += amp * sigma;  // fiber 2 reads too high, over a stretch
            a = g->update(y);
        }
        return a;
    };
    const Assessment few = run(20, 23, 60);   // 3 sections, huge
    CHECK(!few.flag && few.masked == 3);
    const Assessment limit = run(20, 32, 60);  // 12 sections (one of them barely sees fiber 2): still set aside
    CHECK(!limit.flag && limit.masked >= 10 && limit.masked <= 12);
    const Assessment many = run(10, 40, 60);   // 30 sections: a sensor problem, nothing set aside
    CHECK(many.flag && many.masked == 0);
    const Assessment all = run(0, kG, 60);
    CHECK(all.flag && all.masked == 0 && all.status == Assessment::Status::Identified);
    CHECK(all.best == hypothesis_id(HypKind::Offset, 2));
}

static void sensor_guard_robustness() {
    std::puts("sensor guard: bad input and cost");
    FiberLayout lay;
    ExtraFiber ex;
    auto g = std::make_unique<SensorGuard<kG>>(lay, ex, 1.0);
    Rng rng(8);
    std::array<Strain5, kG> y{};
    for (int t = 0; t < 10; ++t) {
        guard_frame(lay, ex, t, rng, 5e-6, y);
        g->update(y);
    }
    const int frames = g->frames();
    for (double bad : {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity()}) {
        std::array<Strain5, kG> broken = y;
        broken[17][3] = bad;
        const Assessment a = g->update(broken);
        CHECK(!a.flag && std::isfinite(a.z) && std::isfinite(a.confidence));
    }
    CHECK(g->rejected() == 2 && g->frames() == frames);  // dropped, not counted
    guard_frame(lay, ex, 10, rng, 5e-6, y);
    const Assessment after = g->update(y);
    CHECK(std::isfinite(after.z) && !after.flag);  // memory not poisoned
    g->reset();
    CHECK(g->frames() == 0 && g->rejected() == 0);

    // enormous readings stay finite and are flagged, never undefined behaviour
    std::array<Strain5, kG> huge{};
    for (auto& row : huge) row = {1e30, -1e30, 1e30, -1e30, 1e30};
    const Assessment h = g->update(huge);
    CHECK(!std::isnan(h.confidence));

    // nothing is allocated per frame
    g->reset();
    std::array<Strain4, kG> out{};
    guard_frame(lay, ex, 3, rng, 5e-6, y);
    const unsigned long long before = allocation_count();
    for (int f = 0; f < 50; ++f) {
        const Assessment a = g->update(y);
        g->clean(y, a, out);
    }
    CHECK(allocation_count() == before);
}

static void sensor_guard_with_simulator() {
    std::puts("sensor guard: against the simulator (damage must not look like a sensor fault)");
    const double sigma = 5e-6;
    GuardConfig gc;
    gc.alarm_z = 12;  // above the largest value seen on 400 healthy runs (9.3); the experiment calibrates its own
    gc.fit_z = 12;
    auto run = [&](bool damage, const SensorFault& f, std::uint64_t seed, Assessment& last_out) {
        Scene sc;
        if (damage) sc.damage = {0.35, 0.08, 0.30};
        auto sim = std::make_unique<BeamSim<kG>>(sc);
        auto g = std::make_unique<SensorGuard<kG>>(sc.layout, ExtraFiber{}, sc.length, gc);
        Rng rng(seed), rng5(seed + 100), frng(seed + 200);
        std::array<Strain4, kG> eps{};
        std::array<double, kG> e5{};
        std::array<Strain5, kG> y{};
        bool ever = false;
        for (int fr = 0; fr < 60; ++fr) {
            sim->solve(moving_load(seed + fr / 7.5));
            sim->measure(rng, eps);
            sim->measure_extra(rng5, ExtraFiber{}, e5);
            for (int k = 0; k < kG; ++k) {
                for (std::size_t i = 0; i < 4; ++i) y[static_cast<std::size_t>(k)][i] = eps[static_cast<std::size_t>(k)][i];
                y[static_cast<std::size_t>(k)][4] = e5[static_cast<std::size_t>(k)];
            }
            inject_fault<kG>(y, f, sc.length, sigma, frng);
            last_out = g->update(y);
            ever = ever || last_out.flag;
        }
        return ever;
    };
    Assessment a;
    for (std::uint64_t seed = 1; seed <= 4; ++seed) {
        CHECK(!run(false, {}, seed, a));
        CHECK(!run(true, {}, seed, a));  // damage alone is not a sensor fault
        CHECK(a.masked >= 1);            // ... because its two edges were set aside as a local effect
        CHECK(run(true, {FaultKind::Swap, 0, 1}, seed, a));
        CHECK(a.best == hypothesis_id(HypKind::Swap, 0, 1) && a.status == Assessment::Status::Identified);  // even with damage present
        CHECK(run(false, {FaultKind::Gain, 2, 0, 0.8}, seed, a));
        CHECK(a.best == hypothesis_id(HypKind::Gain, 2));
    }
    // measure_extra is its own noise stream: the four original fibers are bit-for-bit what they were
    Scene sc;
    auto s1 = std::make_unique<BeamSim<kG>>(sc), s2 = std::make_unique<BeamSim<kG>>(sc);
    s1->solve(moving_load(1.0));
    s2->solve(moving_load(1.0));
    Rng r1(42), r2(42), r5(43);
    std::array<Strain4, kG> e1{}, e2{};
    std::array<double, kG> x{};
    s1->measure(r1, e1);
    s2->measure_extra(r5, ExtraFiber{}, x);
    s2->measure(r2, e2);
    CHECK(std::memcmp(e1.data(), e2.data(), sizeof e1) == 0);
}

static void sensor_guard_onset() {
    std::puts("sensor guard: a fault that starts in the middle of a stream");
    FiberLayout lay;
    ExtraFiber ex;
    const double sigma = 5e-6;
    auto run = [&](int onset_sections, bool fault, int frames, int fault_at, std::array<int, 2>& named_at, int& restarts, int& flags) {
        GuardConfig cfg;
        cfg.noise_sigma = sigma;
        cfg.alarm_z = cfg.fit_z = 7.8;
        cfg.onset_sections = onset_sections;
        auto g = std::make_unique<SensorGuard<kG>>(lay, ex, 1.0, cfg);
        Rng rng(77);
        std::array<Strain5, kG> y{};
        named_at = {-1, -1};
        flags = 0;
        for (int t = 0; t < frames; ++t) {
            guard_frame(lay, ex, t, rng, sigma, y);
            if (fault && t >= fault_at) inject_fault<kG>(y, {FaultKind::Swap, 0, 1}, 1.0, sigma, rng);
            const Assessment a = g->update(y);
            flags += a.flag ? 1 : 0;
            if (t >= fault_at && named_at[0] < 0 && a.status == Assessment::Status::Identified &&
                a.best == hypothesis_id(HypKind::Swap, 0, 1))
                named_at[0] = t - fault_at;
        }
        restarts = g->restarts();
    };
    std::array<int, 2> named{};
    int restarts = 0, flags = 0;
    run(24, true, 160, 80, named, restarts, flags);
    CHECK(named[0] >= 0 && named[0] <= 6);  // named within a few frames of the onset
    CHECK(restarts == 1);
    run(0, true, 160, 80, named, restarts, flags);  // the same stream without the restart: flagged, but not named for a long time
    CHECK(restarts == 0);
    CHECK(named[0] < 0 || named[0] > 60);
    CHECK(flags > 70);
    // a healthy stream (and one with damage, which puts a few sections out of line) never restarts the memory
    run(24, false, 600, 0, named, restarts, flags);
    CHECK(restarts == 0 && flags == 0);
    // a fault that is there from the first frame does not use the restart either: the memory was never settled
    run(24, true, 60, 0, named, restarts, flags);
    CHECK(restarts == 0);
    CHECK(named[0] >= 0 && named[0] <= 8);
    // after a restart another one is held off, and reset() clears the count
    GuardConfig cfg;
    cfg.noise_sigma = sigma;
    cfg.alarm_z = cfg.fit_z = 7.8;
    auto g = std::make_unique<SensorGuard<kG>>(lay, ex, 1.0, cfg);
    Rng rng(5);
    std::array<Strain5, kG> y{};
    for (int t = 0; t < 40; ++t) { guard_frame(lay, ex, t, rng, sigma, y); g->update(y); }
    for (int t = 40; t < 50; ++t) {
        guard_frame(lay, ex, t, rng, sigma, y);
        inject_fault<kG>(y, {FaultKind::Dead, 2, 0}, 1.0, sigma, rng);
        g->update(y);
    }
    CHECK(g->restarts() == 1);
    g->reset();
    CHECK(g->restarts() == 0 && g->frames() == 0);
}

// ---- the viewer's World with sensor faults (include/geoedge/viewer_world.hpp) ----

namespace {
// A strict JSON check: the page calls JSON.parse on every frame, so one "nan" or a stray comma blanks the dashboard.
bool json_value(const char*& p);
void json_ws(const char*& p) { while (*p == ' ' || *p == '\n' || *p == '\t' || *p == '\r') ++p; }
bool json_string(const char*& p) {
    if (*p != '"') return false;
    for (++p; *p && *p != '"'; ++p) {
        if (static_cast<unsigned char>(*p) < 0x20) return false;
        if (*p == '\\' && !*++p) return false;
    }
    if (*p != '"') return false;
    ++p;
    return true;
}
bool json_number(const char*& p) {
    const char* s = p;
    auto digits = [&] { const char* d = p; while (*p >= '0' && *p <= '9') ++p; return p > d; };
    if (*p == '-') ++p;
    if (*p == '0') ++p;
    else if (!digits()) return false;
    if (*p == '.') { ++p; if (!digits()) return false; }
    if (*p == 'e' || *p == 'E') { ++p; if (*p == '+' || *p == '-') ++p; if (!digits()) return false; }
    return p > s;
}
bool json_value(const char*& p) {
    json_ws(p);
    if (*p == '{' || *p == '[') {
        const char close = *p == '{' ? '}' : ']';
        const bool object = *p == '{';
        ++p;
        json_ws(p);
        if (*p == close) { ++p; return true; }
        for (;;) {
            json_ws(p);
            if (object) {
                if (!json_string(p)) return false;
                json_ws(p);
                if (*p != ':') return false;
                ++p;
            }
            if (!json_value(p)) return false;
            json_ws(p);
            if (*p == ',') { ++p; continue; }
            if (*p != close) return false;
            ++p;
            return true;
        }
    }
    if (*p == '"') return json_string(p);
    for (const char* lit : {"true", "false", "null"})
        if (std::strncmp(p, lit, std::strlen(lit)) == 0) { p += std::strlen(lit); return true; }
    return json_number(p);
}
bool is_json(const std::string& s) {
    const char* p = s.c_str();
    if (!json_value(p)) return false;
    json_ws(p);
    return *p == '\0';
}
std::string json_str(const std::string& s, const char* key) {
    const std::string k = std::string("\"") + key + "\":\"";
    const auto at = s.find(k);
    if (at == std::string::npos) return "";
    const auto b = at + k.size();
    return s.substr(b, s.find('"', b) - b);
}
double json_num(const std::string& s, const char* key) {
    const std::string k = std::string("\"") + key + "\":";
    const auto at = s.find(k);
    return at == std::string::npos ? NAN : std::atof(s.c_str() + at + k.size());
}
}  // namespace

static void viewer_world_sensor_faults() {
    std::puts("viewer world: sensor faults, the guard and the JSON the page parses");
    using namespace viewer;
    CHECK(is_json("{\"a\":[1,-2.5e3,true,null,\"x\\\"y\"],\"b\":{}}"));  // the checker itself
    CHECK(!is_json("{\"a\":nan}") && !is_json("{\"a\":1,}") && !is_json("{\"a\":01}") && !is_json("{\"a\":inf}") && !is_json("[1 2]") &&
          !is_json("{\"a\":1.}") && !is_json("{a:1}") && !is_json("{\"a\":1}x"));

    {  // healthy, with damage: valid JSON, the guard says healthy, the shape is right
        World w;
        std::string j;
        for (int f = 0; f < 150; ++f) {
            j = w.step(f / 30.0);
            CHECK(is_json(j));
        }
        CHECK(json_str(j, "status") == "healthy");
        CHECK(j.find("\"flag\":false") != std::string::npos);
        CHECK(json_num(j, "tip_mm") < 0.5);
        CHECK(json_str(j, "description") == "none");
        CHECK(json_num(j, "restarts") == 0);
        CHECK(json_num(j, "alarm_z") == kGuardAlarmZ);
    }
    struct Case {
        const char* query;
        const char* culprit;
    };
    const Case cases[] = {{"fault=1&fiber_a=1&fiber_b=2", "fibers 1 and 2 swapped"}, {"fault=2&fiber_a=2", "fiber 2 dead"},
                          {"fault=3&fiber_a=0&offset_ue=800", "fiber 0 offset"}, {"fault=4&fiber_a=1&gain_pct=-30", "fiber 1 gain"},
                          {"fault=1&fiber_a=3&fiber_b=0", "fibers 0 and 3 swapped"}};
    for (const Case& c : cases) {
        for (int guard_on = 1; guard_on >= 0; --guard_on) {
            World w;
            double t = 0;
            for (int f = 0; f < 80; ++f, t += 1.0 / 30) w.step(t);
            w.apply(parse_query(std::string(c.query) + (guard_on ? "&guard=1" : "&guard=0"), w.params));
            std::string j;
            for (int f = 0; f < 12; ++f, t += 1.0 / 30) {
                j = w.step(t);
                CHECK(is_json(j));
            }
            CHECK(json_str(j, "status") == "identified");
            CHECK(json_str(j, "best") == c.culprit);
            CHECK(json_str(j, "truth_hypothesis") == c.culprit);
            CHECK(json_num(j, "confidence") > 0.95);
            // the shown shape is the cleaned one with the guard on and the raw one with it off, the other is reported next to it
            const double shown = json_num(j, "tip_mm"), other = json_num(j, "tip_alt_mm");
            const double clean = guard_on ? shown : other, raw = guard_on ? other : shown;
            CHECK(clean < 3.0);
            CHECK(raw > 2.0);
            CHECK(json_num(j, "guard_us") >= 0);
        }
    }
    {  // the swap no consistency check can see: nothing flagged, the page is told why
        World w;
        double t = 0;
        for (int f = 0; f < 60; ++f, t += 1.0 / 30) w.step(t);
        w.apply(parse_query("fault=1&fiber_a=3&fiber_b=4", w.params));
        int flagged = 0;
        std::string j;
        for (int f = 0; f < 90; ++f, t += 1.0 / 30) {
            j = w.step(t);
            flagged += j.find("\"flag\":true") != std::string::npos;
        }
        CHECK(flagged == 0);
        CHECK(json_str(j, "note").find("invisible") != std::string::npos);
    }
    {  // an offset on a helix cannot be told from the same offset on the other helix: a tie, not a wrong name
        World w;
        double t = 0;
        for (int f = 0; f < 60; ++f, t += 1.0 / 30) w.step(t);
        w.apply(parse_query("fault=3&fiber_a=3&offset_ue=800", w.params));
        std::string j;
        for (int f = 0; f < 20; ++f, t += 1.0 / 30) j = w.step(t);
        CHECK(json_str(j, "status") == "ambiguous");
        const std::string a = json_str(j, "best"), b = json_str(j, "second");
        CHECK((a == "fiber 3 offset" && b == "fiber 4 offset") || (a == "fiber 4 offset" && b == "fiber 3 offset"));
        CHECK(!json_str(j, "note").empty());
    }
    {  // a "swap" of a fiber with itself is no fault
        World w;
        w.apply(parse_query("fault=1&fiber_a=2&fiber_b=2", w.params));
        const std::string j = w.step(0.0);
        CHECK(json_str(j, "description") == "none");
    }
    {  // clearing a fault: the alarm goes away within a few frames (the memory restarts), the shape is right again
        World w;
        double t = 0;
        w.apply(parse_query("fault=2&fiber_a=1", w.params));
        for (int f = 0; f < 100; ++f, t += 1.0 / 30) w.step(t);
        w.apply(parse_query("fault=0", w.params));
        std::string j;
        for (int f = 0; f < 10; ++f, t += 1.0 / 30) j = w.step(t);
        CHECK(json_str(j, "status") == "healthy");
        CHECK(json_num(j, "tip_mm") < 0.5);
    }
    {  // every fault, every fiber pair, hostile settings: always valid JSON (a nan or inf would not parse)
        SplitMix rng(2024);
        for (int fault = 0; fault <= 4; ++fault)
            for (int a = 0; a <= 4; ++a)
                for (int b = 0; b <= 4; ++b) {
                    World w;
                    char q[256];
                    std::snprintf(q, sizeof q, "fault=%d&fiber_a=%d&fiber_b=%d&offset_ue=%d&gain_pct=%d&noise_ue=%d&severity=%.2f&guard=%d&flaw=%d", fault, a, b,
                                  static_cast<int>(rng.below(4001)) - 2000, static_cast<int>(rng.below(121)) - 60,
                                  static_cast<int>(rng.below(301)), 0.7 * rng.unit(), static_cast<int>(rng.below(2)), static_cast<int>(rng.below(10)));
                    w.apply(parse_query(q, w.params));
                    for (int f = 0; f < 12; ++f) {
                        const std::string j = w.step(f / 30.0);
                        CHECK(is_json(j));
                    }
                }
    }
    {  // the experiment switch: without the restart the same fault is not named quickly
        World w;
        w.set_onset_restart(false);
        double t = 0;
        for (int f = 0; f < 80; ++f, t += 1.0 / 30) w.step(t);
        w.apply(parse_query("fault=1&fiber_a=1&fiber_b=2", w.params));
        std::string j;
        for (int f = 0; f < 12; ++f, t += 1.0 / 30) j = w.step(t);
        CHECK(json_str(j, "status") != "identified");
        CHECK(json_num(j, "restarts") == 0);
    }
}


int main() {
    rotations();
    fiber_model();
    circular_arc();
    convergence();
    simulator_against_theory();
    end_to_end();
    flat_rotations();
    damage_detection();
    damage_near_free_end_needs_torque();
    stiffness_scale_does_not_matter();
    temperature();
    no_allocation_per_frame();
    sensor_guard_geometry();
    sensor_guard_hypotheses();
    sensor_guard_synthetic();
    sensor_guard_cleaning();
    sensor_guard_dropping_a_straight_fiber();
    sensor_guard_local_effect();
    sensor_guard_robustness();
    sensor_guard_with_simulator();
    sensor_guard_onset();
    stiffness_profile();
    distributed_lift_against_beam_theory();
    ring_buffer();
    network_matches_pytorch();
    tip_uncertainty_monte_carlo();
    load_filter();
    aero_platforms();
    wing_profile_limit();
    model_loader_rejects_bad_files();
    model_loader_fuzz();
    viewer_query_parser();
    viewer_world_sensor_faults();
    std::printf("\n%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
