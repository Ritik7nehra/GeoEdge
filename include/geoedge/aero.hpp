// Two flying structures built on the same rod model: a drone arm and a flexible wing.
//
// Everything here is a SIMULATION with modest physics:
//  * quasi-static beam statics (same as the rest of the project), not a flutter or CFD model;
//  * the arm's motor vibration is the static response to an oscillating tip force, scaled by the
//    amplification factor of the arm's first bending mode (a one-degree-of-freedom approximation);
//  * wing lift is a fixed elliptical distribution along +y that is scaled by a load factor, not a
//    solved aerodynamic field; the fibers run along a tubular spar, so a round-section rod is used;
//  * material numbers are typical textbook values, not measurements of a specific part.
#pragma once
#include <cmath>
#include <cstdint>

#include "geoedge/damage.hpp"
#include "geoedge/sim.hpp"

namespace geoedge {

enum class Aircraft { Arm = 0, Wing = 1 };

inline std::uint64_t hash64(std::uint64_t x) {  // splitmix64: deterministic "random" numbers from an index
    x += 0x9E3779B97F4A7C15ULL;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
    return x ^ (x >> 31);
}
inline double unit_hash(std::uint64_t x) { return static_cast<double>(hash64(x) >> 11) * 0x1.0p-53; }

// One gust per 6 s window, at a window-dependent time and strength, as a 1-cosine pulse (the standard
// "discrete gust" shape). Returns a value in [0, 1] times the window's strength in [0.3, 1].
inline double gust(double t, double duration = 0.4) {
    const auto k = static_cast<std::int64_t>(std::floor(t / 6.0));
    const double start = 6.0 * static_cast<double>(k) + 0.5 + 4.5 * unit_hash(static_cast<std::uint64_t>(2 * k));
    const double strength = 0.3 + 0.7 * unit_hash(static_cast<std::uint64_t>(2 * k + 1));
    const double u = (t - start) / duration;
    if (u < 0.0 || u > 1.0) return 0.0;
    return strength * 0.5 * (1.0 - std::cos(2.0 * kPi * u));
}

struct Platform {
    const char* name = "";
    Aircraft kind = Aircraft::Arm;
    Scene scene;
    DetectorConfig detector;
    double frame_period = 0.002;  // [s]
    double damage_lo = 0.1, damage_hi = 0.7;  // where simulated damage is placed, fraction of length
    // Arm only
    double tip_mass = 0.08;        // motor + propeller [kg]
    double mass_per_length = 0.0;  // [kg/m]
    double motor_hz = 100.0;       // rotor speed
    double thrust = 18.0;          // mean thrust [N]
    double imbalance_force = 0.8;  // rotor imbalance force amplitude before the mode's amplification [N]
    // Wing only
    double lift_peak = 20.8;       // root lift per length at 1 g [N/m]
};

// Frequency of the first bending mode of a cantilever with a tip mass (Rayleigh estimate, uniform section).
inline double first_mode_hz(double EI, double length, double mass_per_length, double tip_mass) {
    const double m_eff = tip_mass + 0.2357 * mass_per_length * length;
    return std::sqrt(3.0 * EI / (m_eff * length * length * length)) / (2.0 * kPi);
}

// Hollow carbon tube, 16 mm outside, 14 mm inside (E = 70 GPa, G = 20 GPa), 0.30 m long, motor at the tip.
inline Platform arm_platform() {
    Platform p;
    p.name = "drone arm";
    p.kind = Aircraft::Arm;
    const double Do = 0.016, Di = 0.014, I = kPi * (std::pow(Do, 4) - std::pow(Di, 4)) / 64.0;
    p.scene.length = 0.30;
    p.scene.stiffness.EI = 70e9 * I;       // 93 N m^2
    p.scene.stiffness.GJ = 20e9 * 2 * I;   // 53 N m^2
    p.scene.axial_EA = 70e9 * kPi * (Do * Do - Di * Di) / 4.0;
    p.scene.noise_sigma = 5e-6;
    p.mass_per_length = 1600.0 * kPi * (Do * Do - Di * Di) / 4.0;
    p.frame_period = 0.002;  // 500 Hz interrogator
    p.detector.noise_sigma = 5e-6;
    p.detector.forgetting = 0.995;
    p.damage_lo = 0.15;
    p.damage_hi = 0.65;
    return p;
}

// Tapered, swept wing (semi-span 1.2 m): root EI 25 N m^2 falling to 35 % at the tip, and a bend-twist
// coupling of 0.3 (bending up twists the section). The detector is told the profile; it is not told the load.
inline Platform wing_platform() {
    Platform p;
    p.name = "tapered swept wing";
    p.kind = Aircraft::Wing;
    p.scene.length = 1.2;
    p.scene.stiffness.EI = 25.0;
    p.scene.stiffness.GJ = 9.0;
    p.scene.stiffness.taper_EI = 0.35;
    p.scene.stiffness.taper_GJ = 0.45;
    p.scene.stiffness.coupling = 0.3;
    p.scene.axial_EA = 5e6;
    p.scene.noise_sigma = 5e-6;
    p.scene.self_weight = 4.0;
    p.frame_period = 0.005;  // 200 Hz
    p.detector.noise_sigma = 5e-6;
    p.detector.forgetting = 0.99;
    p.detector.distributed_load = true;
    p.damage_lo = 0.15;
    p.damage_hi = 0.70;
    return p;
}

inline Platform make_platform(Aircraft a) { return a == Aircraft::Arm ? arm_platform() : wing_platform(); }

// Load on the structure at time t.
inline Load platform_load(const Platform& p, double t) {
    Load l;
    if (p.kind == Aircraft::Arm) {
        // Thrust varies with attitude control and gusts; the motor adds a rotating imbalance force.
        const double w = 2 * kPi * p.motor_hz;
        const double f1 = first_mode_hz(p.scene.stiffness.EI, p.scene.length, p.mass_per_length, p.tip_mass);
        const double r = p.motor_hz / f1, zeta = 0.02;
        const double amp = 1.0 / std::sqrt((1 - r * r) * (1 - r * r) + (2 * zeta * r) * (2 * zeta * r));
        const double thrust = p.thrust + 3.5 * std::sin(2 * kPi * 1.3 * t) + 1.5 * std::sin(2 * kPi * 3.1 * t + 0.7) +
                              6.0 * gust(t, 0.3);
        const double imbalance = p.imbalance_force * amp;
        const double side = 2.5 * std::sin(2 * kPi * 0.7 * t + 0.4);
        l.force = {side + imbalance * std::cos(w * t), thrust - p.tip_mass * 9.81 + imbalance * std::sin(w * t), 0.0};
        // Reaction torque of the propeller (bends about y) and the thrust line offset 30 mm from the arm axis (twists).
        l.moment = {0.0, 0.02 * thrust, 0.03 * (thrust - p.tip_mass * 9.81)};
    } else {
        const double n = 1.0 + 0.35 * std::sin(2 * kPi * 0.35 * t) + 0.15 * std::sin(2 * kPi * 1.1 * t + 1.0) +
                         1.2 * gust(t, 0.5);
        l.lift = p.lift_peak * n;
        l.force = {0.0, -0.5, 0.0};  // wing-tip fitting
        // Aileron pitching moment twists the outer wing (about the spar axis, z).
        l.moment = {0.0, 0.0, 1.5 * std::sin(2 * kPi * 0.25 * t + 0.3)};
    }
    return l;
}

}  // namespace geoedge
