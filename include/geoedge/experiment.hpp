// One simulated run, and the list of deliberate geometry errors.
#pragma once
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>

#include "geoedge/aero.hpp"
#include "geoedge/damage.hpp"
#include "geoedge/reconstruct.hpp"
#include "geoedge/sim.hpp"

namespace geoedge {

inline constexpr int kN = 64;  // segments along the 1 m rod

enum class Flaw {
    None = 0,
    Clocking,       // whole fiber bundle rotated 10 degrees
    OneFiber,       // one fiber angle wrong by 10 degrees
    SwappedFibers,  // two straight fibers wired the wrong way round
    Radius,         // fiber radius wrong by 10 %
    StationShift,   // gauge positions wrong by 10 mm
    Connectivity,   // two blocks of segments chained in the wrong order
    FlatRotations,  // rotations added as vectors instead of composed
    NoTwist,        // helical fiber ignored
    AxialNotThermal,// common mode treated as stretch instead of temperature
    Count
};

inline constexpr std::array<const char*, static_cast<std::size_t>(Flaw::Count)> kFlawNames{
    "correct geometry",       "bundle clocked +10 deg", "one fiber off +10 deg",  "two fibers swapped",
    "fiber radius +10%",      "gauges shifted 10 mm",   "segments mis-connected", "rotations added flat",
    "twist ignored",          "temperature as stretch"};

inline ReconstructOptions options_for(Flaw f, const FiberLayout& truth) {
    ReconstructOptions o;
    o.layout = truth;
    const double ten = 10.0 * kPi / 180.0;
    switch (f) {
        case Flaw::Clocking:
            for (double& t : o.layout.theta) t += ten;
            o.layout.helix_theta0 += ten;
            break;
        case Flaw::OneFiber: o.layout.theta[1] += ten; break;
        case Flaw::SwappedFibers: std::swap(o.layout.theta[0], o.layout.theta[1]); break;
        case Flaw::Radius: o.layout.radius *= 1.10; break;
        case Flaw::StationShift: o.station_offset = 0.010; break;
        case Flaw::Connectivity: o.swap_blocks = true; break;
        case Flaw::FlatRotations: o.flat_integration = true; break;
        case Flaw::NoTwist: o.use_twist = false; break;
        case Flaw::AxialNotThermal: o.thermal_common_mode = false; break;
        case Flaw::None:
        case Flaw::Count: break;
    }
    return o;
}

struct Errors {
    double tip_mm = 0;       // distance between true and reconstructed tip
    double rms_mm = 0;       // RMS distance over all nodes
    double tip_angle_deg = 0;// geodesic distance on SO(3) at the tip
};

template <int N>
Errors shape_errors(const BeamSim<N>& sim, const Reconstructor<N>& r) {
    Errors e;
    double sum = 0;
    for (int k = 0; k <= N; ++k) {
        const double d = norm(sim.node_position(k) - r.node_position()[static_cast<std::size_t>(k)]);
        sum += d * d;
    }
    e.rms_mm = 1000 * std::sqrt(sum / (N + 1));
    e.tip_mm = 1000 * norm(sim.node_position(N) - r.node_position()[N]);
    e.tip_angle_deg = 180 / kPi * rotation_angle(sim.node_frame(N), r.node_frame()[N]);
    return e;
}

struct RunResult {
    Errors mean;          // averaged over frames
    Detection detection;  // at the final frame
    bool solved = true;
};

// Simulate `frames` frames at 30 Hz under a moving load and run the pipeline.
inline RunResult run(const Scene& scene, Flaw flaw, int frames, std::uint64_t seed, double t0 = 0.0,
                     double torque_scale = 1.0) {
    auto sim = std::make_unique<BeamSim<kN>>(scene);
    auto rec = std::make_unique<Reconstructor<kN>>(scene.length, options_for(flaw, scene.layout));
    DetectorConfig cfg;
    cfg.noise_sigma = std::max(scene.noise_sigma, 1e-6);
    auto det = std::make_unique<DamageDetector<kN>>(scene.stiffness, cfg);
    det->prepare(*rec);

    Rng rng(seed);
    std::array<Strain4, kN> eps{};
    RunResult out;
    for (int f = 0; f < frames; ++f) {
        Load load = moving_load(t0 + f / 7.5);
        load.moment = load.moment * torque_scale;
        if (sim->solve(load) < 0) out.solved = false;
        sim->measure(rng, eps);
        rec->update(eps);
        out.detection = det->update(*rec);
        const Errors e = shape_errors(*sim, *rec);
        out.mean.tip_mm += e.tip_mm / frames;
        out.mean.rms_mm += e.rms_mm / frames;
        out.mean.tip_angle_deg += e.tip_angle_deg / frames;
    }
    return out;
}

struct PlatformRun {
    Errors mean;          // averaged over frames
    Detection detection;  // at the final frame
    double score = 0;     // largest z over the beam at the final frame (for ROC curves)
    double tip_deflection_mm = 0;  // largest true tip displacement from the straight beam seen in the run
    bool solved = true;
};

// Simulate `frames` frames of a platform (arm or wing) and run the pipeline on them.
inline PlatformRun run_platform(const Platform& p, Flaw flaw, int frames, std::uint64_t seed, double t0 = 0.0,
                                const Stiffness* believed = nullptr) {
    auto sim = std::make_unique<BeamSim<kN>>(p.scene);
    auto rec = std::make_unique<Reconstructor<kN>>(p.scene.length, options_for(flaw, p.scene.layout));
    DetectorConfig cfg = p.detector;
    auto det = std::make_unique<DamageDetector<kN>>(believed ? *believed : p.scene.stiffness, cfg);
    det->prepare(*rec);
    Rng rng(seed);
    std::array<Strain4, kN> eps{};
    PlatformRun out;
    for (int f = 0; f < frames; ++f) {
        const Load load = platform_load(p, t0 + f * p.frame_period);
        if (sim->solve(load) < 0) out.solved = false;
        sim->measure(rng, eps);
        rec->update(eps);
        out.detection = det->update(*rec);
        const Errors e = shape_errors(*sim, *rec);
        out.mean.tip_mm += e.tip_mm / frames;
        out.mean.rms_mm += e.rms_mm / frames;
        out.mean.tip_angle_deg += e.tip_angle_deg / frames;
        const Vec3 tip = sim->node_position(kN);
        out.tip_deflection_mm = std::max(out.tip_deflection_mm, 1000 * std::sqrt(tip.x * tip.x + tip.y * tip.y));
    }
    double best = 0;
    for (double z : det->z_profile()) best = std::max(best, z);
    out.score = best;
    return out;
}

}  // namespace geoedge
