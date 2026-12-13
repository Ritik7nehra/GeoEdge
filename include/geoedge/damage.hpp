// Damage detection without a healthy recording.
//
// Statics of a cantilever with a force F and moment M at the tip says that the
// internal moment at position p is  M + (p_tip - p) x F.  A healthy section
// therefore has
//   kappa = K0^-1 R^T [ M + (p_tip - p) x F ]
// which is linear in the six unknowns (F, M). We fit them robustly to the
// reconstructed shape, then ask where the measured curvature is larger than the
// healthy prediction. kappa_measured / kappa_healthy = EI0 / EI.
//
// Assumes: tip loading only (no self-weight) and a healthy rod of uniform
// stiffness with a known EI/GJ ratio. The absolute value of EI does not matter:
// scaling it just rescales the fitted F and M.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>

#include "geoedge/reconstruct.hpp"

namespace geoedge {

struct Stiffness {
    double EI = 128.7;  // bending [N m^2]: 16 mm glass-fibre rod, E = 40 GPa
    double GJ = 28.9;   // torsion [N m^2]
};

struct DetectorConfig {
    double noise_sigma = 5e-6;  // strain noise assumed per gauge
    double forgetting = 0.97;   // memory across frames
    int half_window = 2;        // neighbours pooled on each side
    double min_loss = 0.10;     // smallest stiffness loss worth reporting
    double min_z = 6.0;         // and it must be this many standard errors above zero
    int min_frames = 10;        // frames before an alarm is allowed
};

struct Detection {
    bool found = false;
    double position = 0;  // arc length [m]
    double loss = 0;      // estimated stiffness loss, 0..1
    double z = 0;
};

template <int N>
class DamageDetector {
public:
    DamageDetector(const Stiffness& k, const DetectorConfig& cfg) : k_(k), cfg_(cfg) {}

    void reset() {
        num_ = {};
        den_ = {};
        var_ = {};
        loss_ = {};
        frames_ = 0;
    }

    // Precompute the per-segment noise weighting from the reconstructor's geometry.
    void prepare(const Reconstructor<N>& r) {
        for (int k = 0; k < N; ++k) {
            const Mat4& B = r.inverse(k);
            double C[3][3];  // covariance of (kx, ky, kz) per unit strain variance
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j) {
                    double s = 0;
                    for (std::size_t c = 0; c < 4; ++c)
                        s += B[static_cast<std::size_t>(i + 1)][c] * B[static_cast<std::size_t>(j + 1)][c];
                    C[i][j] = s * cfg_.noise_sigma * cfg_.noise_sigma;
                }
            if (C[2][2] <= 0) C[2][2] = 1.0;  // twist not estimated: give it almost no weight
            invert3(C, W_[idx(k)]);
        }
    }

    Detection update(const Reconstructor<N>& r) {
        fit_load(r);
        for (int k = 0; k < N; ++k) {
            const Vec3 pred = predict(k);
            const Vec3 Wp = W_[idx(k)] * pred;
            const double d = dot(pred, Wp);
            num_[idx(k)] = cfg_.forgetting * num_[idx(k)] + dot(r.curvature()[idx(k)], Wp);
            den_[idx(k)] = cfg_.forgetting * den_[idx(k)] + d;
            var_[idx(k)] = cfg_.forgetting * cfg_.forgetting * var_[idx(k)] + d;
        }
        ++frames_;
        return decide(r);
    }

    // Estimated stiffness loss along the beam (0 = healthy).
    const std::array<double, N>& loss_profile() const { return loss_; }
    Vec3 fitted_force() const { return {theta_[0], theta_[1], theta_[2]}; }
    Vec3 fitted_moment() const { return {theta_[3], theta_[4], theta_[5]}; }

private:
    static constexpr std::size_t idx(int k) { return static_cast<std::size_t>(k); }
    using Row6 = std::array<double, 6>;

    static void invert3(const double (&C)[3][3], Mat3& out) {
        const double c00 = C[1][1] * C[2][2] - C[1][2] * C[2][1];
        const double c01 = C[1][2] * C[2][0] - C[1][0] * C[2][2];
        const double c02 = C[1][0] * C[2][1] - C[1][1] * C[2][0];
        const double det = C[0][0] * c00 + C[0][1] * c01 + C[0][2] * c02;
        const double d = 1.0 / det;
        out = {{c00 * d, (C[0][2] * C[2][1] - C[0][1] * C[2][2]) * d, (C[0][1] * C[1][2] - C[0][2] * C[1][1]) * d,
                c01 * d, (C[0][0] * C[2][2] - C[0][2] * C[2][0]) * d, (C[0][2] * C[1][0] - C[0][0] * C[1][2]) * d,
                c02 * d, (C[0][1] * C[2][0] - C[0][0] * C[2][1]) * d, (C[0][0] * C[1][1] - C[0][1] * C[1][0]) * d}};
    }

    Vec3 predict(int k) const {
        Vec3 out{};
        for (std::size_t j = 0; j < 6; ++j) {
            out.x += H_[idx(k)][0][j] * theta_[j];
            out.y += H_[idx(k)][1][j] * theta_[j];
            out.z += H_[idx(k)][2][j] * theta_[j];
        }
        return out;
    }

    // Iteratively reweighted least squares: damaged segments disagree with the
    // healthy model, so they are progressively down-weighted.
    void fit_load(const Reconstructor<N>& r) {
        const Vec3 tip = r.node_position()[N];
        for (int k = 0; k < N; ++k) {
            const Vec3 d = tip - r.mid_position()[idx(k)];
            const Mat3 Rt = r.mid_frame()[idx(k)].transpose();
            // M + d x F = [d]x F + M
            const Mat3 F = Rt * skew(d);
            const double inv[3] = {1.0 / k_.EI, 1.0 / k_.EI, 1.0 / k_.GJ};
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j) {
                    H_[idx(k)][idx(i)][idx(j)] = F(i, j) * inv[i];
                    H_[idx(k)][idx(i)][idx(j + 3)] = Rt(i, j) * inv[i];
                }
        }
        std::array<double, N> w;
        w.fill(1.0);
        std::array<double, N> e{}, sorted{};
        for (int iter = 0; iter < 6; ++iter) {
            std::array<Row6, 6> G{};
            Row6 g{};
            for (int k = 0; k < N; ++k) {
                const Mat3& W = W_[idx(k)];
                std::array<Row6, 3> WH{};
                for (int i = 0; i < 3; ++i)
                    for (std::size_t j = 0; j < 6; ++j)
                        WH[idx(i)][j] = W(i, 0) * H_[idx(k)][0][j] + W(i, 1) * H_[idx(k)][1][j] + W(i, 2) * H_[idx(k)][2][j];
                const Vec3 Wy = W * r.curvature()[idx(k)];
                for (std::size_t a = 0; a < 6; ++a) {
                    g[a] += w[idx(k)] * (H_[idx(k)][0][a] * Wy.x + H_[idx(k)][1][a] * Wy.y + H_[idx(k)][2][a] * Wy.z);
                    for (std::size_t b = 0; b <= a; ++b)
                        G[a][b] += w[idx(k)] * (H_[idx(k)][0][a] * WH[0][b] + H_[idx(k)][1][a] * WH[1][b] +
                                                H_[idx(k)][2][a] * WH[2][b]);
                }
            }
            // Tiny ridge: the force component along a straight beam is unobservable.
            double tr = 0;
            for (std::size_t a = 0; a < 6; ++a) tr += G[a][a];
            for (std::size_t a = 0; a < 6; ++a) G[a][a] += 1e-10 * tr + 1e-12;
            cholesky_solve(G, g, theta_);

            for (int k = 0; k < N; ++k) {
                const Vec3 res = r.curvature()[idx(k)] - predict(k);
                e[idx(k)] = dot(res, W_[idx(k)] * res);
            }
            sorted = e;
            std::nth_element(sorted.begin(), sorted.begin() + N / 2, sorted.end());
            const double scale = std::max(sorted[N / 2] / 2.366, 1.0);  // 2.366 = median of chi^2(3)
            for (int k = 0; k < N; ++k) w[idx(k)] = 1.0 / (1.0 + e[idx(k)] / (4.0 * scale));
        }
    }

    // Uses the lower triangle of G.
    static void cholesky_solve(std::array<Row6, 6>& G, const Row6& g, Row6& x) {
        for (std::size_t j = 0; j < 6; ++j) {
            for (std::size_t m = 0; m < j; ++m) G[j][j] -= G[j][m] * G[j][m];
            G[j][j] = std::sqrt(std::max(G[j][j], 1e-30));
            for (std::size_t i = j + 1; i < 6; ++i) {
                for (std::size_t m = 0; m < j; ++m) G[i][j] -= G[i][m] * G[j][m];
                G[i][j] /= G[j][j];
            }
        }
        Row6 y{};
        for (std::size_t i = 0; i < 6; ++i) {
            double s = g[i];
            for (std::size_t m = 0; m < i; ++m) s -= G[i][m] * y[m];
            y[i] = s / G[i][i];
        }
        for (std::size_t i = 6; i-- > 0;) {
            double s = y[i];
            for (std::size_t m = i + 1; m < 6; ++m) s -= G[m][i] * x[m];
            x[i] = s / G[i][i];
        }
    }

    Detection decide(const Reconstructor<N>& r) {
        std::array<double, N> z{};
        for (int k = 0; k < N; ++k) {
            double n = 0, d = 0, v = 0;
            for (int j = std::max(0, k - cfg_.half_window); j <= std::min(N - 1, k + cfg_.half_window); ++j) {
                n += num_[idx(j)];
                d += den_[idx(j)];
                v += var_[idx(j)];
            }
            // Where the bending moment is near zero the ratio means nothing: require signal.
            const bool observable = d > 0 && d * d / std::max(v, 1e-30) > 100.0;
            const double rho = observable ? n / d : 1.0;
            loss_[idx(k)] = rho > 1.0 ? 1.0 - 1.0 / rho : 0.0;
            z[idx(k)] = observable ? (n - d) / std::sqrt(v) : 0.0;
        }
        Detection out;
        if (frames_ < cfg_.min_frames) return out;
        int best = -1;
        for (int k = 0; k < N; ++k)
            if (loss_[idx(k)] >= cfg_.min_loss && z[idx(k)] >= cfg_.min_z && (best < 0 || loss_[idx(k)] > loss_[idx(best)]))
                best = k;
        if (best < 0) return out;
        // Centroid of the connected region around the peak that is above half its height.
        const double half = 0.5 * loss_[idx(best)];
        int lo = best, hi = best;
        while (lo > 0 && loss_[idx(lo - 1)] > half) --lo;
        while (hi < N - 1 && loss_[idx(hi + 1)] > half) ++hi;
        double sw = 0, ss = 0;
        for (int k = lo; k <= hi; ++k) {
            const double wk = loss_[idx(k)] - half;
            sw += wk;
            ss += wk * r.arc(k);
        }
        out.found = true;
        out.position = ss / sw;
        out.loss = loss_[idx(best)];
        out.z = z[idx(best)];
        return out;
    }

    Stiffness k_;
    DetectorConfig cfg_;
    std::array<Mat3, N> W_{};
    std::array<std::array<Row6, 3>, N> H_{};
    std::array<double, N> num_{}, den_{}, var_{}, loss_{};
    Row6 theta_{};
    int frames_ = 0;
};

}  // namespace geoedge
