// The "physical world": a cantilever rod with large deflection, a local
// stiffness loss, and four noisy fibers. It is deliberately *more* detailed than
// the reconstructor (16x finer, exact nonlinear fiber length, axial stretch) so
// the reconstruction is not simply inverting its own model.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

#include "geoedge/damage.hpp"
#include "geoedge/fiber.hpp"
#include "geoedge/so3.hpp"

namespace geoedge {

// Own generator so that results are identical with libstdc++ and libc++.
class Rng {
public:
    explicit Rng(std::uint64_t seed) : s_(seed * 0x9E3779B97F4A7C15ULL + 1) {}
    double uniform() {  // [0, 1)
        s_ ^= s_ >> 12;
        s_ ^= s_ << 25;
        s_ ^= s_ >> 27;
        return static_cast<double>((s_ * 0x2545F4914F6CDD1DULL) >> 11) * 0x1.0p-53;
    }
    double uniform(double a, double b) { return a + (b - a) * uniform(); }
    double gauss() {  // Box-Muller
        const double u = 1.0 - uniform(), v = uniform();
        return std::sqrt(-2.0 * std::log(u)) * std::cos(2 * kPi * v);
    }

private:
    std::uint64_t s_;
};

struct Damage {
    double position = 0.35;  // centre [m]
    double width = 0.08;     // [m]
    double severity = 0.0;   // fraction of stiffness lost, 0..0.9
};

struct Load {
    Vec3 force{0, -40, 0};  // tip force, world frame [N]
    Vec3 moment{0, 0, 3};   // tip moment, world frame [N m]
    double lift = 0.0;      // distributed lift along +y, world frame [N/m]: elliptical, peak at the root
};

struct Scene {
    double length = 1.0;
    double axial_EA = 8.04e6;  // [N]
    Stiffness stiffness{};
    FiberLayout layout{};
    Damage damage{};
    double noise_sigma = 5e-6;  // strain noise per gauge
    double temperature = 0.0;   // uniform apparent strain added to every fiber
    double self_weight = 0.0;   // distributed load along -y [N/m]; NOT modelled by the detector

    // Sensor fault: over [debond_from, debond_to) one fiber is partly unglued
    // and follows only `debond_transfer` of the rod's strain. -1 = no fault.
    int debond_fiber = -1;
    double debond_from = 0.30, debond_to = 0.38, debond_transfer = 0.8;
};

template <int N, int Sub = 16>
class BeamSim {
public:
    static constexpr int kFine = N * Sub;

    explicit BeamSim(const Scene& scene) : scene_(scene) { reset(); }

    Scene& scene() { return scene_; }

    void reset() {
        const double ds = scene_.length / kFine;
        for (int i = 0; i <= kFine; ++i) p_[static_cast<std::size_t>(i)] = {0, 0, i * ds};
    }

    // Solve static equilibrium by fixed-point iteration on the shape, warm
    // started from the previous one. Returns the number of iterations, or -1 if
    // it did not converge.
    int solve(const Load& load, int max_iter = 200, double tol = 1e-9) {
        const double ds = scene_.length / kFine;
        double relax = 1.0, last = 1e30;
        for (int it = 1; it <= max_iter; ++it) {
            Mat3 R = Mat3::identity();
            Vec3 p{};
            const Vec3 tip = p_[kFine];
            double change = 0;
            // Distributed load q_j (world frame) on each fine segment: self-weight plus elliptical lift.
            // The moment it puts on segment i is  sum_{j>i} (mid_j - mid_i) x q_j ds
            //   = smq_[i] - mid_i x sq_[i]   with the two suffix sums below.
            sq_[kFine] = {};
            smq_[kFine] = {};
            for (std::size_t i = kFine; i-- > 0;) {
                const Vec3 mid = (p_[i] + p_[i + 1]) * 0.5;
                const double t = (static_cast<double>(i) + 0.5) * ds / scene_.length;
                const double ell = std::sqrt(std::max(0.0, 1.0 - t * t));
                const Vec3 q{0, load.lift * ell - scene_.self_weight, 0};
                sq_[i] = sq_[i + 1] + q * ds;
                smq_[i] = smq_[i + 1] + cross(mid, q) * ds;
            }
            for (int i = 0; i < kFine; ++i) {
                const double s = (i + 0.5) * ds;
                const Vec3 mid_old = (p_[static_cast<std::size_t>(i)] + p_[static_cast<std::size_t>(i) + 1]) * 0.5;
                const Vec3 m = load.moment + cross(tip - mid_old, load.force) + smq_[static_cast<std::size_t>(i)] -
                               cross(mid_old, sq_[static_cast<std::size_t>(i)]);
                const Vec3 guess = compliance(s, R.transpose() * m);
                const Vec3 kap = compliance(s, (R * exp_so3(guess * (0.5 * ds))).transpose() * m);
                const Vec3 phi = kap * ds;
                const double e0 = dot(load.force, R * Vec3{0, 0, 1}) / scene_.axial_EA;
                kappa_[static_cast<std::size_t>(i)] = kap;
                axial_[static_cast<std::size_t>(i)] = e0;
                frame_[static_cast<std::size_t>(i)] = R;
                const Vec3 next = p + (R * (left_jacobian(phi) * Vec3{0, 0, 1})) * ds;
                const Vec3 old = p_[static_cast<std::size_t>(i) + 1];
                const Vec3 blended = old + (next - old) * relax;
                change = std::max(change, norm(next - old));
                new_p_[static_cast<std::size_t>(i) + 1] = blended;
                p = next;
                R = R * exp_so3(phi);
            }
            frame_[kFine] = R;
            new_p_[0] = {};
            p_ = new_p_;
            if (change < tol) return it;
            if (change > last) relax = std::max(0.2, relax * 0.6);  // oscillating: damp
            last = change;
        }
        return -1;
    }

    // Gauge-averaged readings of the four fibers.
    void measure(Rng& rng, std::array<Strain4, N>& out) const {
        const double ds = scene_.length / kFine;
        const FiberLayout& f = scene_.layout;
        const double r = f.radius, a = f.helix_rate;
        for (int k = 0; k < N; ++k) {
            Strain4 sum{};
            for (int j = 0; j < Sub; ++j) {
                const std::size_t i = static_cast<std::size_t>(k * Sub + j);
                const double s = (static_cast<double>(i) + 0.5) * ds;
                const Vec3 kap = kappa_[i];
                const double stretch = 1.0 + axial_[i];
                for (int n = 0; n < 3; ++n) {
                    const double th = f.theta[static_cast<std::size_t>(n)];
                    const Vec3 d{r * std::cos(th), r * std::sin(th), 0};
                    sum[static_cast<std::size_t>(n)] += norm(Vec3{0, 0, stretch} + cross(kap, d)) - 1.0;
                }
                const double th = f.helix_theta0 + a * s;
                const Vec3 d{r * std::cos(th), r * std::sin(th), 0};
                const Vec3 dd{-r * a * std::sin(th), r * a * std::cos(th), 0};
                sum[kHelical] += norm(Vec3{0, 0, stretch} + cross(kap, d) + dd) / std::sqrt(1 + r * r * a * a) - 1.0;
            }
            const double s_mid = (k + 0.5) * Sub * ds;
            if (scene_.debond_fiber >= 0 && scene_.debond_fiber < kFibers && s_mid >= scene_.debond_from &&
                s_mid < scene_.debond_to)
                sum[static_cast<std::size_t>(scene_.debond_fiber)] *= scene_.debond_transfer;
            for (int n = 0; n < kFibers; ++n)
                out[static_cast<std::size_t>(k)][static_cast<std::size_t>(n)] =
                    sum[static_cast<std::size_t>(n)] / Sub + scene_.temperature + scene_.noise_sigma * rng.gauss();
        }
    }

    // Gauge-averaged reading of the fifth fiber (an ExtraFiber helix), same physics as measure(). The caller supplies the
    // generator, so the noise of the four original fibers (measure()) is untouched.
    void measure_extra(Rng& rng, const ExtraFiber& x, std::array<double, N>& out) const {
        const double ds = scene_.length / kFine;
        const double r = scene_.layout.radius, a = x.rate;
        for (int k = 0; k < N; ++k) {
            double sum = 0;
            for (int j = 0; j < Sub; ++j) {
                const std::size_t i = static_cast<std::size_t>(k * Sub + j);
                const double s = (static_cast<double>(i) + 0.5) * ds;
                const double th = x.theta0 + a * s;
                const Vec3 d{r * std::cos(th), r * std::sin(th), 0};
                const Vec3 dd{-r * a * std::sin(th), r * a * std::cos(th), 0};
                sum += norm(Vec3{0, 0, 1.0 + axial_[i]} + cross(kappa_[i], d) + dd) / std::sqrt(1 + r * r * a * a) - 1.0;
            }
            out[static_cast<std::size_t>(k)] = sum / Sub + scene_.temperature + scene_.noise_sigma * rng.gauss();
        }
    }

    // True shape sampled at the N+1 segment boundaries.
    Vec3 node_position(int k) const { return p_[static_cast<std::size_t>(k * Sub)]; }
    const Mat3& node_frame(int k) const { return frame_[static_cast<std::size_t>(k * Sub)]; }
    Vec3 fine_curvature(int i) const { return kappa_[static_cast<std::size_t>(i)]; }

    double stiffness_factor(double s) const {
        const Damage& d = scene_.damage;
        return std::abs(s - d.position) < 0.5 * d.width ? 1.0 - d.severity : 1.0;
    }

private:
    Vec3 compliance(double s, const Vec3& m) const {
        // Damage scales every stiffness at s, so it divides the compliance.
        return (scene_.stiffness.compliance(s, scene_.length) * m) * (1.0 / stiffness_factor(s));
    }

    Scene scene_;
    std::array<Vec3, kFine + 1> p_{}, new_p_{}, sq_{}, smq_{};
    std::array<Vec3, kFine> kappa_{};
    std::array<double, kFine> axial_{};
    std::array<Mat3, kFine + 1> frame_{};
};

// Loads that wander over time, so the detector sees the beam bent many ways.
inline Load moving_load(double t) {
    const double mag = 45.0 + 15.0 * std::sin(0.9 * t);
    const double dir = -kPi / 2 + 1.1 * std::sin(0.55 * t);
    return {{mag * std::cos(dir), mag * std::sin(dir), 0}, {0, 0, 5.0 * std::sin(0.7 * t + 0.6)}};
}

}  // namespace geoedge
