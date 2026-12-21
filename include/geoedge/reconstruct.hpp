// Strain readings -> curvature and twist -> 3D frames -> tube mesh.
//
// Each of the N segments has constant (kx, ky, kz), so the beam is a product of
// SE(3) exponentials:
//   R[k+1] = R[k] * exp(phi_k),   p[k+1] = p[k] + h * R[k] * J(phi_k) * e3
// with phi_k = h * kappa_k. All storage is inside the object.
#pragma once
#include <array>
#include <cmath>

#include "geoedge/fiber.hpp"
#include "geoedge/so3.hpp"

namespace geoedge {

struct ReconstructOptions {
    FiberLayout layout{};            // the layout the software believes
    double station_offset = 0.0;     // believed shift of every gauge along s [m]
    bool use_twist = true;           // false: ignore twist altogether
    bool thermal_common_mode = true; // false: treat common mode as axial stretch
    bool flat_integration = false;   // true: add rotations as if they were vectors (wrong)
    bool swap_blocks = false;        // true: two blocks of segments chained in the wrong order
};

template <int N>
class Reconstructor {
    static_assert(N >= 8, "need at least 8 segments");

public:
    static constexpr int kSegments = N;

    Reconstructor(double length, const ReconstructOptions& opt) : length_(length), h_(length / N), opt_(opt) {
        for (int k = 0; k < N; ++k) {
            const double s = (k + 0.5) * h_ + opt.station_offset;
            Mat4 A = measurement_matrix(opt.layout, s, h_, opt.use_twist);
            // If common mode is really an axial stretch, the helix sees only 1/c of it.
            if (!opt.thermal_common_mode) {
                const double ra = opt.layout.radius * opt.layout.helix_rate;
                A[kHelical][0] = 1.0 / (1.0 + ra * ra);
            }
            // Without a twist unknown, fit (c, kx, ky) to the three straight fibers only.
            if (!opt.use_twist) A[kHelical] = {0.0, 0.0, 0.0, 1.0};
            A_[idx(k)] = A;
            valid_ = invert4(A, B_[idx(k)]) && valid_;
            if (!opt.use_twist)
                for (std::size_t r = 0; r < 4; ++r) B_[idx(k)][r][kHelical] = 0.0;
        }
    }

    bool valid() const { return valid_; }

    // eps[k][i] is the strain (dimensionless) of fiber i over segment k.
    // Returns false, leaving the last good shape in place, if a reading is not finite.
    bool update(const std::array<Strain4, N>& eps) {
        for (const auto& e : eps)
            for (double v : e)
                if (!std::isfinite(v)) return false;

        for (int k = 0; k < N; ++k) {
            const Mat4& B = B_[idx(k)];
            const Strain4& e = eps[idx(k)];
            State4 u{};
            for (std::size_t r = 0; r < 4; ++r) u[r] = B[r][0] * e[0] + B[r][1] * e[1] + B[r][2] * e[2] + B[r][3] * e[3];
            common_[idx(k)] = u[0];
            kappa_[idx(k)] = {u[1], u[2], opt_.use_twist ? u[3] : 0.0};
        }
        integrate();
        return true;
    }

    const std::array<Vec3, N>& curvature() const { return kappa_; }
    const std::array<double, N>& common_mode() const { return common_; }
    const std::array<Vec3, N + 1>& node_position() const { return p_; }
    const std::array<Mat3, N + 1>& node_frame() const { return R_; }
    const std::array<Vec3, N>& mid_position() const { return pm_; }
    const std::array<Mat3, N>& mid_frame() const { return Rm_; }
    const Mat4& matrix(int k) const { return A_[idx(k)]; }
    const Mat4& inverse(int k) const { return B_[idx(k)]; }
    double segment_length() const { return h_; }
    double length() const { return length_; }
    double arc(int k) const { return (k + 0.5) * h_ + opt_.station_offset; }  // believed position of gauge k

    // Covariance of the reconstructed tip pose caused by independent strain noise of standard deviation
    // `sigma` on every gauge, to first order in the noise. Both in the world frame: position [m^2], orientation [rad^2].
    //
    // A small error d(phi) = h * d(kappa) in segment k turns everything beyond it by w = Rm_k d(phi) about that
    // segment's midpoint, which moves the tip by w x (p_tip - pm_k) and turns it by w. Segments are independent.
    struct TipUncertainty {
        Mat3 position{}, orientation{};
    };
    TipUncertainty tip_uncertainty(double sigma) const {
        TipUncertainty out;
        const Vec3 tip = p_[N];
        for (int k = 0; k < N; ++k) {
            const Mat4& B = B_[idx(k)];
            Mat3 C;  // covariance of kappa_k
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j) {
                    double sum = 0;
                    for (std::size_t c = 0; c < 4; ++c) sum += B[static_cast<std::size_t>(i + 1)][c] * B[static_cast<std::size_t>(j + 1)][c];
                    C(i, j) = sum * sigma * sigma * h_ * h_;
                }
            if (!opt_.use_twist) C(2, 2) = 0.0;
            const Mat3& R = Rm_[idx(k)];
            const Mat3 Cw = R * C * R.transpose();  // covariance of the world-frame rotation w
            const Mat3 A = skew(tip - pm_[idx(k)]);  // w x d = -[d]x w
            const Mat3 Cp = A * Cw * A.transpose();
            for (std::size_t m = 0; m < 9; ++m) {
                out.orientation.m[m] += Cw.m[m];
                out.position.m[m] += Cp.m[m];
            }
        }
        return out;
    }

private:
    static constexpr std::size_t idx(int k) { return static_cast<std::size_t>(k); }

    // Which reading is chained at slot k. The identity unless connectivity is broken.
    int chain(int k) const {
        if (!opt_.swap_blocks) return k;
        const int a = N / 4, b = N / 2, w = N / 8;
        if (k >= a && k < a + w) return k - a + b;
        if (k >= b && k < b + w) return k - b + a;
        return k;
    }

    void integrate() {
        const Vec3 e3{0, 0, 1};
        Mat3 R = Mat3::identity();
        Vec3 p{}, sum{};  // sum of rotation vectors, used only by the flat variant
        R_[0] = R;
        p_[0] = p;
        for (int k = 0; k < N; ++k) {
            const Vec3 phi = kappa_[idx(chain(k))] * h_;
            const Vec3 half = phi * 0.5;
            if (!opt_.flat_integration) {
                Rm_[idx(k)] = R * exp_so3(half);
                pm_[idx(k)] = p + (R * (left_jacobian(half) * e3)) * (0.5 * h_);
                p += (R * (left_jacobian(phi) * e3)) * h_;
                R = R * exp_so3(phi);
            } else {
                const Vec3 mid = sum + half;
                Rm_[idx(k)] = exp_so3(mid);
                pm_[idx(k)] = p + (Rm_[idx(k)] * e3) * (0.5 * h_);
                p += (Rm_[idx(k)] * e3) * h_;
                sum += phi;
                R = exp_so3(sum);
            }
            R_[idx(k) + 1] = R;
            p_[idx(k) + 1] = p;
        }
    }

    double length_, h_;
    ReconstructOptions opt_;
    bool valid_ = true;
    std::array<Mat4, N> A_{}, B_{};
    std::array<Vec3, N> kappa_{}, pm_{};
    std::array<double, N> common_{};
    std::array<Mat3, N> Rm_{};
    std::array<Vec3, N + 1> p_{};
    std::array<Mat3, N + 1> R_{};
};

// Triangulated tube around the reconstructed axis.
template <int N, int Sides = 16>
struct TubeMesh {
    static constexpr int kVertices = (N + 1) * Sides;
    static constexpr int kTriangles = 2 * N * Sides;
    std::array<Vec3, kVertices> vertex{};
    std::array<int, 3 * kTriangles> index{};

    TubeMesh() {
        std::size_t t = 0;
        for (int k = 0; k < N; ++k)
            for (int j = 0; j < Sides; ++j) {
                const int a = k * Sides + j, b = k * Sides + (j + 1) % Sides;
                const int c = a + Sides, d = b + Sides;
                for (int v : {a, b, c, b, d, c}) index[t++] = v;
            }
    }

    void update(const std::array<Vec3, N + 1>& p, const std::array<Mat3, N + 1>& R, double radius) {
        for (int k = 0; k <= N; ++k)
            for (int j = 0; j < Sides; ++j) {
                const double a = 2 * kPi * j / Sides;
                vertex[static_cast<std::size_t>(k * Sides + j)] =
                    p[static_cast<std::size_t>(k)] +
                    R[static_cast<std::size_t>(k)] * Vec3{radius * std::cos(a), radius * std::sin(a), 0.0};
            }
    }
};

}  // namespace geoedge
