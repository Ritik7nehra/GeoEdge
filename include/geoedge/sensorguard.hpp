// Sensor guard: notice that the fiber readings disagree with each other, say which fiber (or which pair) is at fault, say
// how sure it is, and hand the reconstruction four readings that it can trust. Protocol and hypotheses: docs/SENSOR_GUARD.md.
//
// Five readings y (the four fibers of fiber.hpp plus an ExtraFiber helix) and four unknowns per section leave one residual
// r = n . y, where n is the unit vector orthogonal to the columns of the 5x4 measurement matrix A. Damage changes the curvature,
// which every fiber sees consistently, so it leaves r alone. A sensor fault moves it, and because the helical fibers rotate
// along the rod, the fault of each fiber leaves a different pattern of r along the rod. The guard scores 26 hypotheses on the
// residuals of every section and recent frame: healthy; for each fiber dead, offset or gain; for each pair of fibers swapped.
//
// All storage is inside the object (no allocation after construction). Header only.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <limits>

#include "geoedge/fiber.hpp"
#include "geoedge/sim.hpp"

namespace geoedge {

inline constexpr int kFibers5 = 5;
inline constexpr int kHypotheses = 1 + 3 * kFibers5 + kFibers5 * (kFibers5 - 1) / 2;  // 26

using Strain5 = std::array<double, kFibers5>;
using Row4 = std::array<double, 4>;
using Mat54 = std::array<Row4, kFibers5>;

enum class HypKind { Healthy, Dead, Offset, Gain, Swap };

struct Hypothesis {
    HypKind kind = HypKind::Healthy;
    int a = -1, b = -1;  // the fiber (a), or the pair (a < b)
};

// 0 healthy; 1..5 dead; 6..10 offset; 11..15 gain; 16..25 swapped pairs (0,1) (0,2) (0,3) (0,4) (1,2) (1,3) (1,4) (2,3) (2,4) (3,4).
inline Hypothesis hypothesis(int id) {
    if (id <= 0) return {};
    if (id <= kFibers5) return {HypKind::Dead, id - 1, -1};
    if (id <= 2 * kFibers5) return {HypKind::Offset, id - 1 - kFibers5, -1};
    if (id <= 3 * kFibers5) return {HypKind::Gain, id - 1 - 2 * kFibers5, -1};
    int p = id - 1 - 3 * kFibers5;
    for (int a = 0; a < kFibers5; ++a)
        for (int b = a + 1; b < kFibers5; ++b)
            if (p-- == 0) return {HypKind::Swap, a, b};
    return {};
}

inline int hypothesis_id(HypKind kind, int a, int b = -1) {
    switch (kind) {
        case HypKind::Healthy: return 0;
        case HypKind::Dead: return 1 + a;
        case HypKind::Offset: return 1 + kFibers5 + a;
        case HypKind::Gain: return 1 + 2 * kFibers5 + a;
        case HypKind::Swap: {
            if (a > b) std::swap(a, b);
            int p = 0;
            for (int i = 0; i < kFibers5; ++i)
                for (int j = i + 1; j < kFibers5; ++j, ++p)
                    if (i == a && j == b) return 1 + 3 * kFibers5 + p;
            return -1;
        }
    }
    return -1;
}

// "healthy", "fiber 2 dead", "fiber 0 offset", "fiber 4 gain", "fibers 0 and 1 swapped" (fibers are numbered 0 to 4).
inline const char* hypothesis_name(int id) {
    static const auto names = [] {
        std::array<std::array<char, 32>, kHypotheses> n{};
        for (int i = 0; i < kHypotheses; ++i) {
            const Hypothesis h = hypothesis(i);
            switch (h.kind) {
                case HypKind::Healthy: std::snprintf(n[static_cast<std::size_t>(i)].data(), 32, "healthy"); break;
                case HypKind::Dead: std::snprintf(n[static_cast<std::size_t>(i)].data(), 32, "fiber %d dead", h.a); break;
                case HypKind::Offset: std::snprintf(n[static_cast<std::size_t>(i)].data(), 32, "fiber %d offset", h.a); break;
                case HypKind::Gain: std::snprintf(n[static_cast<std::size_t>(i)].data(), 32, "fiber %d gain", h.a); break;
                case HypKind::Swap: std::snprintf(n[static_cast<std::size_t>(i)].data(), 32, "fibers %d and %d swapped", h.a, h.b); break;
            }
        }
        return n;
    }();
    return names[static_cast<std::size_t>(std::clamp(id, 0, kHypotheses - 1))].data();
}

// The five rows of the measurement matrix at arc length s (gauge length h): the four of measurement_matrix(), then the extra helix.
inline Mat54 measurement_matrix5(const FiberLayout& f, const ExtraFiber& x, double s, double h) {
    const Mat4 A = measurement_matrix(f, s, h, true);
    Mat54 M{};
    for (std::size_t i = 0; i < 4; ++i) M[i] = A[i];
    const double half = 0.5 * x.rate * h;
    const double sinc = std::abs(half) < 1e-9 ? 1.0 : std::sin(half) / half;
    const double th = x.theta0 + x.rate * s;
    const double px = f.radius * std::cos(th) * sinc, py = f.radius * std::sin(th) * sinc;
    const double ra = f.radius * x.rate, c = 1.0 + ra * ra;
    M[4] = {1.0, py / c, -px / c, f.radius * f.radius * x.rate / c};
    return M;
}

struct GuardConfig {
    double noise_sigma = 5e-6;     // strain noise assumed per gauge
    double forgetting = 0.97;      // memory across frames (the damage detector uses the same)
    double prior_healthy = 0.5;    // the other 25 hypotheses share the rest equally
    double alarm_z = 6.0;          // flag when the healthy hypothesis' residual exceeds its expectation by this many sigma
    double fit_z = 3.0;            // ... and call the culprit identified only if its hypothesis explains the residual to within this
    double min_confidence = 0.8;   // below this the culprit is "ambiguous": no fiber is dropped, all five are fitted
    double local_z = 4.0;          // a section whose own misfit exceeds this many sigma is a candidate for "local effect"
    int max_local = 12;            // ... and is set aside only if there are at most this many of them (else the fault is global)
    int min_frames = 3;            // frames before a flag is allowed
    // Onset restart. The memory is an exponential forgetting of squared residuals, and a strain of a thousand microstrain is 200 sigma,
    // so after a fault starts in the middle of a stream the frames from before it still weigh more than the noise level for hundreds of
    // frames: the guard flags at once but cannot name the culprit for a long time (found with the viewer, docs/SENSOR_GUARD.md, deviation 4).
    // If the hypothesis the guard trusts explained the data until now and then fails to explain more than `onset_sections` sections in two
    // frames in a row, the memory is restarted from those two frames. 0 turns this off. Not applied while a flag is already "unexplained".
    int onset_sections = 24;
    int onset_holdoff = 20;        // frames after a restart before another is allowed
};

struct Assessment {
    enum class Status { Healthy, Identified, Ambiguous, Unexplained };
    Status status = Status::Healthy;
    bool flag = false;        // the readings are inconsistent
    double z = 0;             // the statistic behind `flag`
    int best = 0;             // hypothesis with the highest posterior (a culprit only if status == Identified)
    double confidence = 1.0;  // posterior of `best`, within the hypotheses that can be told apart
    int second = 0;           // runner-up hypothesis
    double second_confidence = 0;
    double fit_z = 0;         // how far the best hypothesis' residual is above what noise alone would leave
    int frames = 0;
    int masked = 0;           // sections set aside as a local effect
    double param = 0;         // fitted offset [strain], or (g - 1) / g for a gain error g, of the best hypothesis
};

template <int N>
class SensorGuard {
    static_assert(N >= 8, "need at least 8 sections");

public:
    SensorGuard(const FiberLayout& layout, const ExtraFiber& extra, double length, const GuardConfig& cfg = {})
        : cfg_(cfg) {
        const double h = length / N;
        for (int k = 0; k < N; ++k) {
            Section& S = sec_[idx(k)];
            S.A = measurement_matrix5(layout, extra, (k + 0.5) * h, h);
            Mat4 A4{}, B4{};
            for (std::size_t i = 0; i < 4; ++i) A4[i] = S.A[i];
            valid_ = invert4(A4, B4) && valid_;
            // n: left null vector of A, from  n . (A u) = 0  with  y_4 = A_4 u  giving  n_i = -(row4 . B4)_i for the first four.
            double nn = 1.0;
            for (std::size_t i = 0; i < 4; ++i) {
                double v = 0;
                for (std::size_t c = 0; c < 4; ++c) v -= S.A[4][c] * B4[c][i];
                S.n[i] = v;
                nn += v * v;
            }
            S.n[4] = 1.0;
            for (double& v : S.n) v /= std::sqrt(nn);

            // Least-squares gain G = (A^T A)^-1 A^T (4x5).
            Mat4 N4{}, N4inv{};
            for (std::size_t i = 0; i < 4; ++i)
                for (std::size_t j = 0; j < 4; ++j)
                    for (std::size_t r = 0; r < 5; ++r) N4[i][j] += S.A[r][i] * S.A[r][j];
            valid_ = invert4(N4, N4inv) && valid_;
            for (std::size_t i = 0; i < 4; ++i)
                for (std::size_t r = 0; r < 5; ++r) {
                    double v = 0;
                    for (std::size_t c = 0; c < 4; ++c) v += N4inv[i][c] * S.A[r][c];
                    S.G[i][r] = v;
                }

            // Leave-one-out: exact solve from the four fibers that are not j.
            for (std::size_t j = 0; j < 5; ++j) {
                Mat4 R{}, Rinv{};
                std::size_t row = 0;
                for (std::size_t i = 0; i < 5; ++i)
                    if (i != j) R[row++] = S.A[i];
                S.loo_inv[j] = invert4(R, Rinv);
                S.loo[j] = Rinv;
            }
        }
        for (int a = 0; a < kFibers5; ++a)
            for (int b = 0; b < kFibers5; ++b) {
                double worst = 0;
                for (const Section& S : sec_) worst = std::max(worst, std::abs(S.n[static_cast<std::size_t>(a)] - S.n[static_cast<std::size_t>(b)]));
                twin_[static_cast<std::size_t>(a)][static_cast<std::size_t>(b)] = (a != b) && worst < 1e-9;
                if (a < b) swap_vis_[static_cast<std::size_t>(pair_index(a, b))] = worst >= 1e-9;
            }
        reset();
    }

    bool valid() const { return valid_; }
    // Can swapping readings a and b ever change the residual? If n_a == n_b at every section it cannot, and no consistency check
    // can see that swap. For the opposite-handed helices (fibers 3 and 4) this holds exactly: only they respond to twist, so n
    // must be orthogonal to the twist column [0 0 0 w -w] and n_3 = n_4.
    bool swap_visible(int a, int b) const { return swap_vis_[static_cast<std::size_t>(pair_index(a, b))]; }
    // Do faults of fiber a and fiber b leave the same pattern of residuals along the rod (n_a == n_b at every section)? An offset
    // of one then looks exactly like an offset of the other, and the guard can only report the tie.
    bool offset_twins(int a, int b) const { return twin_[static_cast<std::size_t>(a)][static_cast<std::size_t>(b)]; }
    const GuardConfig& config() const { return cfg_; }
    void set_alarm_z(double z) { cfg_.alarm_z = z; }
    // The unit vector orthogonal to the columns of the measurement matrix at section k.
    const Strain5& null_vector(int k) const { return sec_[idx(k)].n; }
    int frames() const { return frames_; }
    int rejected() const { return rejected_; }

    void reset() {
        for (auto& a : acc_) a = {};
        w_ = w2_ = 0;
        frames_ = 0;
        rejected_ = 0;
        restarts_ = 0;
        holdoff_ = bad_streak_ = 0;
        have_prev_ = false;
        last_ = trusted_ = {};
    }
    int restarts() const { return restarts_; }  // how often the memory was restarted at a fault onset

    // One frame of five readings per section. Returns the current assessment.
    // A frame with a reading that is not finite is dropped (and counted in rejected()): one NaN must not poison the memory.
    Assessment update(const std::array<Strain5, N>& y) {
        for (const Strain5& row : y)
            for (double v : row)
                if (!std::isfinite(v)) {
                    ++rejected_;
                    return assess();
                }
        if (cfg_.onset_sections > 0 && holdoff_ > 0) --holdoff_;
        // The hypothesis trusted when a streak of bad frames starts is the one the frames are judged against (the first bad frame
        // itself already makes the memory look inconsistent).
        if (cfg_.onset_sections > 0 && bad_streak_ == 0 && settled(last_)) trusted_ = last_;
        if (cfg_.onset_sections > 0 && have_prev_ && frames_ >= cfg_.min_frames && holdoff_ == 0 && (bad_streak_ > 0 || settled(last_))) {
            bad_streak_ = unexplained_sections(y, trusted_) > cfg_.onset_sections ? bad_streak_ + 1 : 0;
            if (bad_streak_ >= 2) {  // onset: forget what came before, keep the two frames that show it
                for (auto& a : acc_) a = {};
                w_ = w2_ = 0;
                frames_ = 0;
                accumulate(prev_y_);
                ++restarts_;
                holdoff_ = cfg_.onset_holdoff;
                bad_streak_ = 0;
            }
        } else {
            bad_streak_ = 0;
        }
        accumulate(y);
        prev_y_ = y;
        have_prev_ = true;
        last_ = assess();
        return last_;
    }

    // The four readings the nominal four-fiber matrix would give for the state the guard trusts, given hypothesis `id` and its
    // fitted parameter: a swap is undone; an offset is subtracted and a gain divided out (all five fibers are then fitted, which
    // averages their noise); a dead fiber is dropped and the state is solved exactly from the other four (there is nothing to
    // correct it with). Dropping a straight fiber (1 or 2) amplifies the noise of the result, by up to 135 times in the sections
    // where the helices line up with the remaining straight fibers. Otherwise all five readings are fitted by least squares.
    // Feed the result to Reconstructor::update.
    void clean_with(int id, double param, const std::array<Strain5, N>& y, std::array<Strain4, N>& out) const {
        const Hypothesis h = hypothesis(id);
        for (int k = 0; k < N; ++k) {
            const Section& S = sec_[idx(k)];
            Strain5 v = y[idx(k)];
            const std::size_t a = static_cast<std::size_t>(std::max(h.a, 0));
            bool exclude = false;
            switch (h.kind) {
                case HypKind::Swap: std::swap(v[a], v[static_cast<std::size_t>(h.b)]); break;
                case HypKind::Offset: v[a] += param; break;
                case HypKind::Gain: v[a] *= 1.0 - param; break;  // param = (g - 1) / g, so 1 / g = 1 - param
                case HypKind::Dead: exclude = S.loo_inv[a]; break;
                case HypKind::Healthy: break;
            }
            std::array<double, 4> u{};
            if (exclude) {
                std::array<double, 4> rest{};
                std::size_t row = 0;
                for (std::size_t i = 0; i < 5; ++i)
                    if (i != a) rest[row++] = v[i];
                for (std::size_t c = 0; c < 4; ++c)
                    for (std::size_t q = 0; q < 4; ++q) u[c] += S.loo[a][c][q] * rest[q];
            } else {
                for (std::size_t c = 0; c < 4; ++c)
                    for (std::size_t i = 0; i < 5; ++i) u[c] += S.G[c][i] * v[i];
            }
            for (std::size_t i = 0; i < 4; ++i) {
                double e = 0;
                for (std::size_t c = 0; c < 4; ++c) e += S.A[i][c] * u[c];
                out[idx(k)][i] = e;
            }
        }
    }

    // What the guard itself recommends: the culprit's fix if it was identified, otherwise the plain five-fiber fit.
    void clean(const std::array<Strain5, N>& y, const Assessment& a, std::array<Strain4, N>& out) const {
        const bool fix = a.status == Assessment::Status::Identified;
        clean_with(fix ? a.best : 0, fix ? a.param : 0.0, y, out);
    }

private:
    // Adds one frame to the memory.
    void accumulate(const std::array<Strain5, N>& y) {
        const double lam = cfg_.forgetting;
        for (int k = 0; k < N; ++k) {
            const Section& S = sec_[idx(k)];
            const Strain5& yk = y[idx(k)];
            Acc& a = acc_[idx(k)];
            double r = 0;
            for (std::size_t i = 0; i < 5; ++i) r += S.n[i] * yk[i];
            Acc now{};
            now[0] = r * r;
            for (std::size_t j = 0; j < 5; ++j) {
                now[1 + j] = yk[j] * yk[j];
                now[6 + j] = S.n[j] * r;
                // A gain error g on fiber j gives r = n_j (g-1) A_j u + noise = kappa * (n_j y_j) with kappa = (g-1)/g, so regress the
                // residual on the fiber's own reading: no other fiber is needed, hence no noise amplification.
                const double w = S.n[j] * yk[j];
                now[11 + j] = w * r;
                now[16 + j] = w * w;
            }
            std::size_t p = 0;
            for (std::size_t i = 0; i < 5; ++i)
                for (std::size_t j = i + 1; j < 5; ++j, ++p) {
                    const double rr = r + (S.n[i] - S.n[j]) * (yk[j] - yk[i]);  // residual after swapping readings i and j
                    now[21 + p] = rr * rr;
                }
            for (std::size_t q = 0; q < kAcc; ++q) a[q] = lam * a[q] + now[q];
        }
        w_ = lam * w_ + 1.0;
        w2_ = lam * lam * w2_ + 1.0;
        ++frames_;
    }

    // Is the trusted hypothesis (healthy, or the identified or tied culprit) consistent with everything remembered?
    bool settled(const Assessment& a) const {
        if (a.status == Assessment::Status::Unexplained) return false;
        return a.status != Assessment::Status::Healthy || a.z <= cfg_.alarm_z;
    }

    // Sections of this one frame that the trusted hypothesis leaves unexplained at more than local_z sigma.
    int unexplained_sections(const std::array<Strain5, N>& y, const Assessment& a) const {
        const bool healthy = a.status == Assessment::Status::Healthy;
        const Hypothesis H = hypothesis(healthy ? 0 : a.best);
        const double lim = cfg_.local_z * cfg_.noise_sigma;
        int bad = 0;
        for (int k = 0; k < N; ++k) {
            const Section& S = sec_[idx(k)];
            const Strain5& yk = y[idx(k)];
            double r = 0;
            for (std::size_t i = 0; i < 5; ++i) r += S.n[i] * yk[i];
            const std::size_t i = static_cast<std::size_t>(std::max(H.a, 0)), j = static_cast<std::size_t>(std::max(H.b, 0));
            switch (H.kind) {
                case HypKind::Healthy: break;
                case HypKind::Dead: r = yk[i]; break;
                case HypKind::Offset: r += a.param * S.n[i]; break;
                case HypKind::Gain: r -= a.param * S.n[i] * yk[i]; break;
                case HypKind::Swap: r += (S.n[i] - S.n[j]) * (yk[j] - yk[i]); break;
            }
            bad += std::abs(r) > lim ? 1 : 0;
        }
        return bad;
    }

    struct Section {
        Mat54 A{};
        Strain5 n{};
        std::array<std::array<double, 5>, 4> G{};  // least-squares gain (A^T A)^-1 A^T, 4x5
        std::array<std::array<Row4, 4>, 5> loo{};  // leave-one-out 4x4 inverses
        std::array<bool, 5> loo_inv{};  // leaving fiber j out is possible (used to drop a dead fiber)
    };
    static constexpr std::size_t idx(int k) { return static_cast<std::size_t>(k); }
    static int pair_index(int a, int b) {
        if (a > b) std::swap(a, b);
        int p = 0;
        for (int i = 0; i < kFibers5; ++i)
            for (int j = i + 1; j < kFibers5; ++j, ++p)
                if (i == a && j == b) return p;
        return 0;
    }

    // What hypothesis h leaves unexplained at section k, given its fitted parameter (offset or gain), in sigma^2 units.
    double section_chi(int h, double param, int k) const {
        const Acc& a = acc_[idx(k)];
        const Section& S = sec_[idx(k)];
        const double s2 = cfg_.noise_sigma * cfg_.noise_sigma;
        const Hypothesis H = hypothesis(h);
        switch (H.kind) {
            case HypKind::Healthy: return a[0] / s2;
            case HypKind::Dead: return a[1 + static_cast<std::size_t>(H.a)] / s2;
            case HypKind::Offset: {
                const std::size_t j = static_cast<std::size_t>(H.a);
                return (a[0] + 2 * param * a[6 + j] + param * param * S.n[j] * S.n[j] * w_) / s2;
            }
            case HypKind::Gain: {
                const std::size_t j = static_cast<std::size_t>(H.a);
                return (a[0] - 2 * param * a[11 + j] + param * param * a[16 + j]) / s2;
            }
            case HypKind::Swap: return a[21 + static_cast<std::size_t>(pair_index(H.a, H.b))] / s2;
        }
        return 0;
    }

    // Fit hypothesis h's parameter on the active sections, then return its total unexplained energy there.
    double fit_chi(int h, const std::array<bool, N>& active, double& param) const {
        const Hypothesis H = hypothesis(h);
        param = 0;
        if (H.kind == HypKind::Offset) {
            const std::size_t j = static_cast<std::size_t>(H.a);
            double a = 0, b = 0;
            for (int k = 0; k < N; ++k)
                if (active[idx(k)]) {
                    a += acc_[idx(k)][6 + j];
                    b += sec_[idx(k)].n[j] * sec_[idx(k)].n[j] * w_;
                }
            param = b > 0 ? -a / b : 0.0;
        } else if (H.kind == HypKind::Gain) {
            const std::size_t j = static_cast<std::size_t>(H.a);
            double g = 0, z = 0;
            for (int k = 0; k < N; ++k)
                if (active[idx(k)]) {
                    g += acc_[idx(k)][11 + j];
                    z += acc_[idx(k)][16 + j];
                }
            param = z > 1e-30 ? g / z : 0.0;
        }
        double chi = 0;
        for (int k = 0; k < N; ++k)
            if (active[idx(k)]) chi += section_chi(h, param, k);
        return chi;
    }

    // Sections whose own unexplained energy under h is too large to be noise. If there are only a few of them (a local effect: a
    // sharp change of stiffness puts a jump of curvature inside a gauge, which the straight-gauge model cannot represent), they are
    // set aside; if there are many (a faulty sensor touches the whole rod) nothing is set aside.
    void active_set(int h, const std::array<bool, N>& base, std::array<bool, N>& out) const {
        out = base;
        double param = 0;
        fit_chi(h, base, param);
        const double sd = std::sqrt(2.0 * w2_);
        int bad = 0;
        std::array<bool, N> is_bad{};
        for (int k = 0; k < N; ++k)
            if (base[idx(k)] && (section_chi(h, param, k) - w_) / sd > cfg_.local_z) {
                is_bad[idx(k)] = true;
                ++bad;
            }
        if (bad > 0 && bad <= cfg_.max_local)
            for (int k = 0; k < N; ++k)
                if (is_bad[idx(k)]) out[idx(k)] = false;
    }

    Assessment assess() const {
        std::array<bool, N> all{}, act{};
        all.fill(true);
        active_set(0, all, act);  // the sections the healthy hypothesis cannot explain, if they are few, are set aside
        int n_act = 0;
        for (bool b : act) n_act += b ? 1 : 0;
        const double m = w_ * n_act, sd = std::sqrt(2.0 * w2_ * std::max(n_act, 1));

        std::array<double, kHypotheses> chi{}, par{}, lp{};
        const double pen = 0.5 * std::log(std::max(m, 2.0));
        for (std::size_t i = 0; i < kHypotheses; ++i) chi[i] = fit_chi(static_cast<int>(i), act, par[i]);
        // A swap that no consistency check can see (n_a == n_b everywhere) fits exactly as well as "healthy", so it only
        // steals prior mass from it; it is left out and reported through swap_visible() instead.
        auto visible = [&](int i) {
            const Hypothesis h = hypothesis(i);
            return h.kind != HypKind::Swap || swap_vis_[static_cast<std::size_t>(pair_index(h.a, h.b))];
        };
        int n_other = 0;
        for (int i = 1; i < kHypotheses; ++i) n_other += visible(i) ? 1 : 0;
        const double other = (1.0 - cfg_.prior_healthy) / std::max(n_other, 1);
        double top = -1e300;
        for (int i = 0; i < kHypotheses; ++i) {
            const HypKind kind = hypothesis(i).kind;
            const double penalty = (kind == HypKind::Offset || kind == HypKind::Gain) ? pen : 0.0;
            lp[static_cast<std::size_t>(i)] = visible(i) ? -0.5 * chi[static_cast<std::size_t>(i)] - penalty +
                                                               std::log(i == 0 ? cfg_.prior_healthy : other)
                                                         : -1e300;
            top = std::max(top, lp[static_cast<std::size_t>(i)]);
        }
        double total = 0;
        for (double& v : lp) total += (v = std::exp(v - top));
        int best = 0, second = -1;
        for (int i = 1; i < kHypotheses; ++i)
            if (lp[static_cast<std::size_t>(i)] > lp[static_cast<std::size_t>(best)]) best = i;
        for (int i = 0; i < kHypotheses; ++i)
            if (i != best && (second < 0 || lp[static_cast<std::size_t>(i)] > lp[static_cast<std::size_t>(second)])) second = i;

        Assessment a;
        a.frames = frames_;
        a.z = (chi[0] - m) / sd;
        a.best = best;
        a.confidence = lp[static_cast<std::size_t>(best)] / total;
        a.second = second;
        a.second_confidence = lp[static_cast<std::size_t>(second)] / total;
        a.masked = N - n_act;
        a.param = par[static_cast<std::size_t>(best)];
        {  // does the best hypothesis explain what is left? Judged with its own few local misfits set aside as well
            std::array<bool, N> own{};
            active_set(best, act, own);
            int n_own = 0;
            for (bool b : own) n_own += b ? 1 : 0;
            double prm = 0;
            const double c = fit_chi(best, own, prm);
            a.fit_z = (c - w_ * n_own) / std::sqrt(2.0 * w2_ * std::max(n_own, 1));
        }
        a.flag = frames_ >= cfg_.min_frames && a.z > cfg_.alarm_z;
        if (!a.flag) {
            a.status = Assessment::Status::Healthy;
            a.best = 0;
            a.confidence = lp[0] / total;
        } else if (best != 0 && a.fit_z <= cfg_.fit_z) {
            a.status = a.confidence >= cfg_.min_confidence ? Assessment::Status::Identified : Assessment::Status::Ambiguous;
        } else {
            a.status = Assessment::Status::Unexplained;
        }
        return a;
    }

    GuardConfig cfg_;
    bool valid_ = true;
    std::array<Section, N> sec_{};
    static constexpr std::size_t kAcc = 31;  // 1 healthy, 5 dead, 5+5 offset, 5+5 gain, 10 swap
    using Acc = std::array<double, kAcc>;
    std::array<Acc, N> acc_{};
    double w_ = 0, w2_ = 0;  // sum of the frame weights, and of their squares
    int frames_ = 0, rejected_ = 0, restarts_ = 0, holdoff_ = 0, bad_streak_ = 0;
    bool have_prev_ = false;
    std::array<Strain5, N> prev_y_{};
    Assessment last_{}, trusted_{};
    std::array<bool, 10> swap_vis_{};
    std::array<std::array<bool, 5>, 5> twin_{};
};

// ---- Faults to inject into the five readings, for experiments and tests ----

enum class FaultKind { None, Swap, Dead, Offset, Gain, Noise, Drift, PartialGain };

struct SensorFault {
    FaultKind kind = FaultKind::None;
    int a = 0, b = 1;      // the fiber (a), or the pair (a, b) for Swap
    double value = 0;      // Offset: strain added; Gain, PartialGain: factor; Noise: extra noise as a multiple of sigma; Drift: strain reached at the tip
    double from = 0.30, to = 0.38;  // PartialGain extent along the rod [m]
};

// The hypothesis that describes the fault exactly, or -1 if the fault is not in the guard's set.
inline int true_hypothesis(const SensorFault& f) {
    switch (f.kind) {
        case FaultKind::Swap: return hypothesis_id(HypKind::Swap, f.a, f.b);
        case FaultKind::Dead: return hypothesis_id(HypKind::Dead, f.a);
        case FaultKind::Offset: return hypothesis_id(HypKind::Offset, f.a);
        case FaultKind::Gain: return hypothesis_id(HypKind::Gain, f.a);
        default: return f.kind == FaultKind::None ? 0 : -1;
    }
}

template <int N>
void inject_fault(std::array<Strain5, N>& y, const SensorFault& f, double length, double sigma, Rng& rng) {
    const std::size_t a = static_cast<std::size_t>(f.a), b = static_cast<std::size_t>(f.b);
    for (int k = 0; k < N; ++k) {
        Strain5& v = y[static_cast<std::size_t>(k)];
        const double s = (k + 0.5) * length / N;
        switch (f.kind) {
            case FaultKind::None: break;
            case FaultKind::Swap: std::swap(v[a], v[b]); break;
            case FaultKind::Dead: v[a] = 0.0; break;
            case FaultKind::Offset: v[a] += f.value; break;
            case FaultKind::Gain: v[a] *= f.value; break;
            case FaultKind::Noise: v[a] += f.value * sigma * rng.gauss(); break;
            case FaultKind::Drift: v[a] += f.value * s / length; break;
            case FaultKind::PartialGain:
                if (s >= f.from && s < f.to) v[a] *= f.value;
                break;
        }
    }
}

}  // namespace geoedge
