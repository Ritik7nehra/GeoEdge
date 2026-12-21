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
// Assumes a healthy rod whose stiffness profile (taper, bend-twist coupling) is
// KNOWN, and loading by a tip force and moment, optionally plus a distributed
// load (uniform and linearly-varying parts, fixed direction in the world frame)
// when `distributed_load` is on. The absolute value of EI does not matter:
// scaling it just rescales the fitted loads.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>

#include "geoedge/reconstruct.hpp"

namespace geoedge {

struct Stiffness {
    double EI = 128.7;  // bending at the root [N m^2]: 16 mm glass-fibre rod, E = 40 GPa
    double GJ = 28.9;   // torsion at the root [N m^2]
    double taper_EI = 1.0;  // tip/root ratio of EI, linear in arc length (1 = uniform)
    double taper_GJ = 1.0;  // tip/root ratio of GJ
    double coupling = 0.0;  // bend-twist coupling, 0..1 of sqrt(EI*GJ): twist per unit bending moment about x
                            // (a swept wing twists when it bends)

    // Curvature (kx, ky, kz) per unit moment (mx, my, mz), at arc length s of a beam of length L.
    Mat3 compliance(double s, double L) const {
        const double t = L > 0 ? s / L : 0.0;
        const double ei = EI * (1.0 + (taper_EI - 1.0) * t);
        const double gj = GJ * (1.0 + (taper_GJ - 1.0) * t);
        const double c = coupling / std::sqrt(ei * gj);
        return {{1.0 / ei, 0, c, 0, 1.0 / ei, 0, c, 0, 1.0 / gj}};
    }
};

struct DetectorConfig {
    double noise_sigma = 5e-6;  // strain noise assumed per gauge
    double forgetting = 0.97;   // memory across frames
    int half_window = 2;        // neighbours pooled on each side
    double min_loss = 0.10;     // smallest stiffness loss worth reporting
    double min_z = 6.0;         // and it must be this many standard errors above zero
    int min_frames = 10;        // frames before an alarm is allowed
    bool distributed_load = false;  // also fit a uniform and a linearly-varying distributed load (wing lift)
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
        z_ = {};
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
    // Significance (standard errors above a healthy rod) per segment; the largest value is a detection score.
    const std::array<double, N>& z_profile() const { return z_; }
    // Covariance of the fitted tip load (F, M) from the last frame's weighted fit: the inverse of its information
    // matrix, which already contains the per-gauge noise. The axial force is almost unobservable (huge variance).
    void load_covariance(std::array<std::array<double, 6>, 6>& out) const {
        const std::size_t n = np_;
        for (std::size_t col = 0; col < 6; ++col) {
            RowP y{}, x{};
            for (std::size_t i = 0; i < n; ++i) {  // L y = e_col
                double s = i == col ? 1.0 : 0.0;
                for (std::size_t m = 0; m < i; ++m) s -= chol_[i][m] * y[m];
                y[i] = s / chol_[i][i];
            }
            for (std::size_t i = n; i-- > 0;) {  // L^T x = y
                double s = y[i];
                for (std::size_t m = i + 1; m < n; ++m) s -= chol_[m][i] * x[m];
                x[i] = s / chol_[i][i];
            }
            for (std::size_t row = 0; row < 6; ++row) out[row][col] = x[row];
        }
    }
    Vec3 fitted_force() const { return {theta_[0], theta_[1], theta_[2]}; }
    Vec3 fitted_moment() const { return {theta_[3], theta_[4], theta_[5]}; }

private:
    static constexpr std::size_t idx(int k) { return static_cast<std::size_t>(k); }
    static constexpr std::size_t kMaxP = 12;  // 6 tip-load unknowns + 6 distributed-load unknowns
    using RowP = std::array<double, kMaxP>;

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
        for (std::size_t j = 0; j < np_; ++j) {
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
        const double L = r.length(), h = r.segment_length();
        np_ = cfg_.distributed_load ? 12 : 6;
        // Suffix sums for the distributed-load lever arms (see header comment).
        Vec3 s1{}, t1{};
        double s0 = 0, t0 = 0;
        for (int k = N - 1; k >= 0; --k) {
            const Vec3 pm = r.mid_position()[idx(k)];
            const double wj = r.arc(k) / L;
            s0 += h;
            s1 += pm * h;
            t0 += wj * h;
            t1 += pm * (wj * h);
            const Mat3 Rt = r.mid_frame()[idx(k)].transpose();
            const Mat3 C = k_.compliance(r.arc(k), L);
            const Vec3 d = tip - pm;
            // Internal moment (body frame) = Rt * ( M + d x F + A x w0 + B x w1 ); curvature = C * moment.
            const Mat3 cols[4] = {C * (Rt * skew(d)), C * Rt, C * (Rt * skew(s1 - pm * s0)),
                                  C * (Rt * skew(t1 - pm * t0))};
            const std::size_t used = cfg_.distributed_load ? 4 : 2;
            for (std::size_t b = 0; b < used; ++b)
                for (int i = 0; i < 3; ++i)
                    for (int j = 0; j < 3; ++j) H_[idx(k)][idx(i)][3 * b + idx(j)] = cols[b](i, j);
        }
        // H^T W H and H^T W y of each segment do not change between the reweighting iterations (only the segment
        // weights do), so they are formed once per frame and every iteration is a weighted sum of them.
        constexpr std::size_t kTri = kMaxP * (kMaxP + 1) / 2;
        for (int k = 0; k < N; ++k) {
            const Mat3& W = W_[idx(k)];
            std::array<RowP, 3> WH{};
            for (int i = 0; i < 3; ++i)
                for (std::size_t j = 0; j < np_; ++j)
                    WH[idx(i)][j] = W(i, 0) * H_[idx(k)][0][j] + W(i, 1) * H_[idx(k)][1][j] + W(i, 2) * H_[idx(k)][2][j];
            const Vec3 Wy = W * r.curvature()[idx(k)];
            std::size_t t = 0;
            for (std::size_t a = 0; a < np_; ++a) {
                gk_[idx(k)][a] = H_[idx(k)][0][a] * Wy.x + H_[idx(k)][1][a] * Wy.y + H_[idx(k)][2][a] * Wy.z;
                for (std::size_t b = 0; b <= a; ++b, ++t)
                    Gk_[idx(k)][t] = H_[idx(k)][0][a] * WH[0][b] + H_[idx(k)][1][a] * WH[1][b] + H_[idx(k)][2][a] * WH[2][b];
            }
        }
        static_assert(kTri == 78, "triangle size");
        std::array<double, N> w;
        w.fill(1.0);
        std::array<double, N> e{}, sorted{};
        for (int iter = 0; iter < 6; ++iter) {
            std::array<RowP, kMaxP> G{};
            RowP g{};
            for (int k = 0; k < N; ++k) {
                const double wk = w[idx(k)];
                std::size_t t = 0;
                for (std::size_t a = 0; a < np_; ++a) {
                    g[a] += wk * gk_[idx(k)][a];
                    for (std::size_t b = 0; b <= a; ++b, ++t) G[a][b] += wk * Gk_[idx(k)][t];
                }
            }
            // Tiny ridge: the force component along a straight beam is unobservable.
            double tr = 0;
            for (std::size_t a = 0; a < np_; ++a) tr += G[a][a];
            for (std::size_t a = 0; a < np_; ++a) G[a][a] += (cfg_.distributed_load ? 1e-8 * G[a][a] : 0.0) + 1e-10 * tr + 1e-12;
            cholesky_solve(G, g, theta_);
            chol_ = G;  // lower triangle now holds the Cholesky factor of the information matrix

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
    void cholesky_solve(std::array<RowP, kMaxP>& G, const RowP& g, RowP& x) const {
        const std::size_t n = np_;
        for (std::size_t j = 0; j < n; ++j) {
            for (std::size_t m = 0; m < j; ++m) G[j][j] -= G[j][m] * G[j][m];
            G[j][j] = std::sqrt(std::max(G[j][j], 1e-30));
            for (std::size_t i = j + 1; i < n; ++i) {
                for (std::size_t m = 0; m < j; ++m) G[i][j] -= G[i][m] * G[j][m];
                G[i][j] /= G[j][j];
            }
        }
        RowP y{};
        for (std::size_t i = 0; i < n; ++i) {
            double s = g[i];
            for (std::size_t m = 0; m < i; ++m) s -= G[i][m] * y[m];
            y[i] = s / G[i][i];
        }
        for (std::size_t i = n; i-- > 0;) {
            double s = y[i];
            for (std::size_t m = i + 1; m < n; ++m) s -= G[m][i] * x[m];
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
        z_ = z;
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
    std::array<std::array<RowP, 3>, N> H_{};
    std::array<double, N> num_{}, den_{}, var_{}, loss_{};
    std::array<std::array<double, 78>, N> Gk_{};  // per-segment H^T W H, lower triangle row by row (12 unknowns -> 78)
    std::array<RowP, N> gk_{};                    // per-segment H^T W y
    RowP theta_{};
    std::array<RowP, kMaxP> chol_{};
    std::size_t np_ = 6;
    std::array<double, N> z_{};
    int frames_ = 0;
};

}  // namespace geoedge
