// A Kalman filter on the applied tip load.
//
// Each frame the damage detector already fits the tip force and moment (F, M) to the reconstructed shape, together with
// the covariance of that fit (it knows the gauge noise). This filter treats the fit as a measurement of a load that
// drifts as a random walk, so it averages over frames and carries error bars:
//     x(t) = x(t-1) + w,  w ~ N(0, Q)          z(t) = x(t) + v,  v ~ N(0, R(t))
// Q is chosen from how fast the load is expected to change per frame. The filter does not know the structure's
// dynamics: a load that oscillates faster than Q allows (motor vibration) is smoothed away, not tracked.
#pragma once
#include <array>
#include <cmath>

namespace geoedge {

class LoadFilter {
public:
    using V6 = std::array<double, 6>;
    using M6 = std::array<std::array<double, 6>, 6>;

    // sigma_force [N] and sigma_moment [N m]: how far the load may move between two frames.
    LoadFilter(double sigma_force, double sigma_moment) : qf_(sigma_force), qm_(sigma_moment) { reset(); }

    void reset() {
        x_ = {};
        P_ = {};
        for (std::size_t i = 0; i < 6; ++i) P_[i][i] = 1e8;  // know nothing at first
        steps_ = 0;
    }

    // z: fitted load, R: covariance of that fit.
    void update(const V6& z, const M6& R) {
        for (std::size_t i = 0; i < 6; ++i) P_[i][i] += (i < 3 ? qf_ * qf_ : qm_ * qm_);
        // S = P + R, K = P S^-1, x += K (z - x), P = (I - K) P
        M6 S = P_;
        for (std::size_t i = 0; i < 6; ++i)
            for (std::size_t j = 0; j < 6; ++j) S[i][j] += R[i][j];
        M6 Sinv;
        if (!invert(S, Sinv)) return;  // singular: skip this measurement
        M6 K{};
        for (std::size_t i = 0; i < 6; ++i)
            for (std::size_t j = 0; j < 6; ++j)
                for (std::size_t m = 0; m < 6; ++m) K[i][j] += P_[i][m] * Sinv[m][j];
        V6 innov{};
        for (std::size_t i = 0; i < 6; ++i) innov[i] = z[i] - x_[i];
        for (std::size_t i = 0; i < 6; ++i)
            for (std::size_t j = 0; j < 6; ++j) x_[i] += K[i][j] * innov[j];
        M6 Pn{};
        for (std::size_t i = 0; i < 6; ++i)
            for (std::size_t j = 0; j < 6; ++j) {
                double s = P_[i][j];
                for (std::size_t m = 0; m < 6; ++m) s -= K[i][m] * P_[m][j];
                Pn[i][j] = s;
            }
        for (std::size_t i = 0; i < 6; ++i)
            for (std::size_t j = 0; j < 6; ++j) P_[i][j] = 0.5 * (Pn[i][j] + Pn[j][i]);  // keep it symmetric
        ++steps_;
    }

    const V6& estimate() const { return x_; }
    double sigma(int i) const { return std::sqrt(std::max(P_[static_cast<std::size_t>(i)][static_cast<std::size_t>(i)], 0.0)); }
    int steps() const { return steps_; }

private:
    static bool invert(const M6& A, M6& inv) {
        M6 a = A;
        inv = {};
        for (std::size_t i = 0; i < 6; ++i) inv[i][i] = 1.0;
        for (std::size_t c = 0; c < 6; ++c) {
            std::size_t piv = c;
            for (std::size_t r = c + 1; r < 6; ++r)
                if (std::abs(a[r][c]) > std::abs(a[piv][c])) piv = r;
            if (!(std::abs(a[piv][c]) > 1e-300)) return false;
            std::swap(a[piv], a[c]);
            std::swap(inv[piv], inv[c]);
            const double d = 1.0 / a[c][c];
            for (std::size_t j = 0; j < 6; ++j) {
                a[c][j] *= d;
                inv[c][j] *= d;
            }
            for (std::size_t r = 0; r < 6; ++r) {
                if (r == c) continue;
                const double k = a[r][c];
                for (std::size_t j = 0; j < 6; ++j) {
                    a[r][j] -= k * a[c][j];
                    inv[r][j] -= k * inv[c][j];
                }
            }
        }
        return true;
    }

    double qf_, qm_;
    V6 x_{};
    M6 P_{};
    int steps_ = 0;
};

}  // namespace geoedge
