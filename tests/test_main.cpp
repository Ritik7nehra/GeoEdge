// Checks against answers that do not come from this code: closed-form arcs,
// beam theory, published large-deflection values, and convergence order.
#include <cmath>
#include <cstdio>
#include <limits>
#include <memory>

#include "geoedge/alloc_count.hpp"
#include "geoedge/experiment.hpp"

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
    std::printf("\n%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
