// Four optical fibers on a rod: three straight, one helical.
//
// State of one cross-section: u = (c, kx, ky, kz)
//   c       common-mode strain, the same in every fiber (mostly temperature)
//   kx, ky  bending curvature about the two cross-section axes [1/m]
//   kz      twist rate [1/m]
//
// A straight fiber at offset (x, y) reads   c + kx*y - ky*x
// Straight fibers cannot see twist to first order, so a helical fiber with
// angle theta(s) = theta0 + alpha*s is added. It reads
//   c + (kx*y(s) - ky*x(s) + r^2*alpha*kz) / (1 + (r*alpha)^2)
#pragma once
#include <array>
#include <cmath>
#include <utility>

#include "geoedge/so3.hpp"

namespace geoedge {

inline constexpr int kFibers = 4;
inline constexpr int kHelical = 3;  // index of the helical fiber

using Strain4 = std::array<double, kFibers>;
using State4 = std::array<double, 4>;
using Mat4 = std::array<std::array<double, 4>, 4>;

// Where the fibers are. The simulator holds the true layout; the reconstructor
// holds the layout it *believes*, which is how geometry errors are injected.
struct FiberLayout {
    double radius = 0.008;                                           // fiber offset from the axis [m]
    std::array<double, 3> theta{kPi / 2, 7 * kPi / 6, 11 * kPi / 6};  // straight fiber angles [rad]
    double helix_theta0 = 0.0;                                       // helical fiber angle at s = 0
    double helix_rate = 2 * kPi / 0.10;                              // one turn every 100 mm [rad/m]
};

// A fifth fiber for the sensor guard (docs/SENSOR_GUARD.md): a second helix of opposite handedness, same radius. The layout is
// called 5B in docs/FIFTH_FIBER.md; its start angle was chosen there for conditioning. Nothing in the four-fiber path uses it.
struct ExtraFiber {
    double theta0 = 11.0 * kPi / 180.0;  // angle at s = 0 [rad]
    double rate = -2 * kPi / 0.10;       // [rad/m], negative = opposite handedness to FiberLayout::helix_rate
};

// Linear map from section state to the four readings, averaged over a gauge of
// length h centred at s. Averaging matters for the helical fiber: it turns
// through an appreciable angle inside one gauge length.
inline Mat4 measurement_matrix(const FiberLayout& f, double s, double h, bool use_twist = true) {
    Mat4 A{};
    for (int i = 0; i < 3; ++i) {
        const double x = f.radius * std::cos(f.theta[static_cast<std::size_t>(i)]);
        const double y = f.radius * std::sin(f.theta[static_cast<std::size_t>(i)]);
        A[static_cast<std::size_t>(i)] = {1.0, y, -x, 0.0};
    }
    const double half = 0.5 * f.helix_rate * h;
    const double sinc = std::abs(half) < 1e-9 ? 1.0 : std::sin(half) / half;
    const double th = f.helix_theta0 + f.helix_rate * s;
    const double x = f.radius * std::cos(th) * sinc;
    const double y = f.radius * std::sin(th) * sinc;
    const double ra = f.radius * f.helix_rate;
    const double c = 1.0 + ra * ra;
    A[kHelical] = {1.0, y / c, -x / c, use_twist ? f.radius * f.radius * f.helix_rate / c : 0.0};
    return A;
}

// Gauss-Jordan with partial pivoting. Returns false if the layout is degenerate
// (for example two fibers at the same angle).
inline bool invert4(const Mat4& A, Mat4& inv) {
    Mat4 a = A;
    inv = Mat4{};
    for (std::size_t i = 0; i < 4; ++i) inv[i][i] = 1.0;
    for (std::size_t col = 0; col < 4; ++col) {
        std::size_t piv = col;
        for (std::size_t r = col + 1; r < 4; ++r)
            if (std::abs(a[r][col]) > std::abs(a[piv][col])) piv = r;
        if (std::abs(a[piv][col]) < 1e-12) return false;
        std::swap(a[piv], a[col]);
        std::swap(inv[piv], inv[col]);
        const double d = 1.0 / a[col][col];
        for (std::size_t c = 0; c < 4; ++c) {
            a[col][c] *= d;
            inv[col][c] *= d;
        }
        for (std::size_t r = 0; r < 4; ++r) {
            if (r == col) continue;
            const double k = a[r][col];
            for (std::size_t c = 0; c < 4; ++c) {
                a[r][c] -= k * a[col][c];
                inv[r][c] -= k * inv[col][c];
            }
        }
    }
    return true;
}

}  // namespace geoedge
