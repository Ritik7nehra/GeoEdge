// Checks against answers that do not come from this code: closed-form arcs,
// beam theory, published large-deflection values, and convergence order.
#include <cmath>
#include <cstdio>
#include <limits>
#include <memory>
#include <thread>
#include <vector>

#include "geoedge/alloc_count.hpp"
#include "geoedge/experiment.hpp"
#include "geoedge/loadfilter.hpp"
#include "geoedge/nn.hpp"
#include "geoedge/spsc.hpp"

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
    stiffness_profile();
    distributed_lift_against_beam_theory();
    ring_buffer();
    network_matches_pytorch();
    tip_uncertainty_monte_carlo();
    load_filter();
    aero_platforms();
    wing_profile_limit();
    std::printf("\n%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
