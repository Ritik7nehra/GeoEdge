// Rotations in 3D: the curved space the beam's orientation lives on.
// Fixed-size value types, no heap, no external libraries.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>

namespace geoedge {

inline constexpr double kPi = 3.14159265358979323846;

struct Vec3 {
    double x = 0, y = 0, z = 0;
    constexpr Vec3 operator+(const Vec3& o) const { return {x + o.x, y + o.y, z + o.z}; }
    constexpr Vec3 operator-(const Vec3& o) const { return {x - o.x, y - o.y, z - o.z}; }
    constexpr Vec3 operator*(double s) const { return {x * s, y * s, z * s}; }
    Vec3& operator+=(const Vec3& o) { x += o.x; y += o.y; z += o.z; return *this; }
};
inline constexpr double dot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline constexpr Vec3 cross(const Vec3& a, const Vec3& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline double norm(const Vec3& a) { return std::sqrt(dot(a, a)); }

struct Mat3 {
    std::array<double, 9> m{};  // row-major

    static constexpr Mat3 identity() { return {{1, 0, 0, 0, 1, 0, 0, 0, 1}}; }
    constexpr double operator()(int r, int c) const { return m[static_cast<std::size_t>(3 * r + c)]; }
    double& operator()(int r, int c) { return m[static_cast<std::size_t>(3 * r + c)]; }

    Vec3 operator*(const Vec3& v) const {
        return {m[0] * v.x + m[1] * v.y + m[2] * v.z, m[3] * v.x + m[4] * v.y + m[5] * v.z,
                m[6] * v.x + m[7] * v.y + m[8] * v.z};
    }
    Mat3 operator*(const Mat3& o) const {
        Mat3 r;
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j)
                r(i, j) = (*this)(i, 0) * o(0, j) + (*this)(i, 1) * o(1, j) + (*this)(i, 2) * o(2, j);
        return r;
    }
    Mat3 transpose() const { return {{m[0], m[3], m[6], m[1], m[4], m[7], m[2], m[5], m[8]}}; }
};

// Skew matrix K with K v = a x v.
inline Mat3 skew(const Vec3& a) { return {{0, -a.z, a.y, a.z, 0, -a.x, -a.y, a.x, 0}}; }

namespace detail {
inline Mat3 identity_plus(const Mat3& K, double a, double b) {
    const Mat3 K2 = K * K;
    Mat3 r = Mat3::identity();
    for (std::size_t i = 0; i < 9; ++i) r.m[i] += a * K.m[i] + b * K2.m[i];
    return r;
}
}  // namespace detail

// Exponential map so(3) -> SO(3) (Rodrigues).
inline Mat3 exp_so3(const Vec3& phi) {
    const double t2 = dot(phi, phi);
    double a, b;
    if (t2 < 1e-8) {
        a = 1.0 - t2 / 6.0;
        b = 0.5 - t2 / 24.0;
    } else {
        const double t = std::sqrt(t2);
        a = std::sin(t) / t;
        b = (1.0 - std::cos(t)) / t2;
    }
    return detail::identity_plus(skew(phi), a, b);
}

// J(phi) = integral_0^1 exp(t phi) dt. It gives the exact position step of a
// segment with constant curvature and twist: p1 = p0 + h * R0 * J(phi) * e3.
inline Mat3 left_jacobian(const Vec3& phi) {
    const double t2 = dot(phi, phi);
    double a, b;
    if (t2 < 1e-8) {
        a = 0.5 - t2 / 24.0;
        b = 1.0 / 6.0 - t2 / 120.0;
    } else {
        const double t = std::sqrt(t2);
        a = (1.0 - std::cos(t)) / t2;
        b = (t - std::sin(t)) / (t2 * t);
    }
    return detail::identity_plus(skew(phi), a, b);
}

// Geodesic distance on SO(3): the angle of the rotation taking A to B (radians).
inline double rotation_angle(const Mat3& A, const Mat3& B) {
    const Mat3 R = A.transpose() * B;
    const Vec3 v{R(2, 1) - R(1, 2), R(0, 2) - R(2, 0), R(1, 0) - R(0, 1)};
    const double c = 0.5 * (R(0, 0) + R(1, 1) + R(2, 2) - 1.0);
    return std::atan2(0.5 * norm(v), c);
}

}  // namespace geoedge
