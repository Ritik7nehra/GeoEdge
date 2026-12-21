// Section-level study of a fifth fiber (protocol and hypotheses: docs/FIFTH_FIBER.md, written before this was run).
//
//   build/fifth_fiber [output.md] [runs_per_cell]
//
// Simulation only, one cross-section at a time. It does not touch the 4-fiber reconstruction, the detector or the tests:
// the only things it takes from the library are the Rng, the 4-fiber layout and invert4.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <numeric>
#include <sstream>
#include <string>
#include <vector>

#include "geoedge/fiber.hpp"
#include "geoedge/sim.hpp"

using namespace geoedge;

namespace {

constexpr double kSigma = 5e-6;     // strain noise per gauge [-]  (Scene::noise_sigma)
constexpr double kGauge = 1.0 / 64; // gauge length [m]
constexpr double kRod = 1.0;        // rod length [m]
constexpr int kMax = 5;

using Row = std::array<double, 4>;

Row straight_row(double r, double theta) { return {1.0, r * std::sin(theta), -r * std::cos(theta), 0.0}; }

// Same formula as measurement_matrix() in fiber.hpp, for any helix rate (negative = opposite handedness).
Row helix_row(double r, double rate, double theta0, double s, double h) {
    const double half = 0.5 * rate * h;
    const double sinc = std::abs(half) < 1e-9 ? 1.0 : std::sin(half) / half;
    const double th = theta0 + rate * s;
    const double x = r * std::cos(th) * sinc, y = r * std::sin(th) * sinc;
    const double ra = r * rate, c = 1.0 + ra * ra;
    return {1.0, y / c, -x / c, r * r * rate / c};
}

struct Layout {
    std::string name;
    int n = 4;                         // number of fibers
    std::array<double, 3> straight{};  // angles of the straight fibers (first 3 always)
    double extra_straight = NAN;       // 5A: fourth straight fiber
    double helix_rate = 2 * kPi / 0.10;
    double extra_helix_theta0 = NAN;   // 5B: second helix, opposite handedness
    double radius = 0.008;

    std::array<Row, kMax> rows(double s) const {
        std::array<Row, kMax> A{};
        for (int i = 0; i < 3; ++i) A[static_cast<std::size_t>(i)] = straight_row(radius, straight[static_cast<std::size_t>(i)]);
        A[3] = helix_row(radius, helix_rate, 0.0, s, kGauge);
        if (n == 5) A[4] = !std::isnan(extra_straight) ? straight_row(radius, extra_straight)
                                                       : helix_row(radius, -helix_rate, extra_helix_theta0, s, kGauge);
        return A;
    }
};

// ---- small dense algebra for an n x 4 matrix ----

struct Fit {
    std::array<double, 4> u{};        // least-squares state
    std::array<double, kMax> resid{}; // y - A u
    double resid_sq = 0;
    bool ok = true;
};

Fit fit(const std::array<Row, kMax>& A, int n, const std::array<double, kMax>& y) {
    Mat4 N{};
    std::array<double, 4> b{};
    for (int k = 0; k < n; ++k)
        for (int i = 0; i < 4; ++i) {
            b[static_cast<std::size_t>(i)] += A[static_cast<std::size_t>(k)][static_cast<std::size_t>(i)] * y[static_cast<std::size_t>(k)];
            for (int j = 0; j < 4; ++j)
                N[static_cast<std::size_t>(i)][static_cast<std::size_t>(j)] += A[static_cast<std::size_t>(k)][static_cast<std::size_t>(i)] * A[static_cast<std::size_t>(k)][static_cast<std::size_t>(j)];
        }
    Mat4 inv{};
    Fit f;
    if (!invert4(N, inv)) { f.ok = false; return f; }
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) f.u[static_cast<std::size_t>(i)] += inv[static_cast<std::size_t>(i)][static_cast<std::size_t>(j)] * b[static_cast<std::size_t>(j)];
    for (int k = 0; k < n; ++k) {
        double pred = 0;
        for (int i = 0; i < 4; ++i) pred += A[static_cast<std::size_t>(k)][static_cast<std::size_t>(i)] * f.u[static_cast<std::size_t>(i)];
        f.resid[static_cast<std::size_t>(k)] = y[static_cast<std::size_t>(k)] - pred;
        f.resid_sq += f.resid[static_cast<std::size_t>(k)] * f.resid[static_cast<std::size_t>(k)];
    }
    return f;
}

// sqrt of the largest / smallest eigenvalue ratio of A^T A (power iteration; invert4 for the smallest)
double condition_number(const std::array<Row, kMax>& A, int n) {
    Mat4 N{};
    for (int k = 0; k < n; ++k)
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 4; ++j) N[static_cast<std::size_t>(i)][static_cast<std::size_t>(j)] += A[static_cast<std::size_t>(k)][static_cast<std::size_t>(i)] * A[static_cast<std::size_t>(k)][static_cast<std::size_t>(j)];
    Mat4 inv{};
    if (!invert4(N, inv)) return 1e300;
    auto top = [](const Mat4& M) {
        std::array<double, 4> v{1, 1, 1, 1};
        double lam = 0;
        for (int it = 0; it < 300; ++it) {
            std::array<double, 4> w{};
            for (int i = 0; i < 4; ++i)
                for (int j = 0; j < 4; ++j) w[static_cast<std::size_t>(i)] += M[static_cast<std::size_t>(i)][static_cast<std::size_t>(j)] * v[static_cast<std::size_t>(j)];
            double nrm = 0;
            for (double x : w) nrm += x * x;
            nrm = std::sqrt(nrm);
            lam = nrm;
            for (int i = 0; i < 4; ++i) v[static_cast<std::size_t>(i)] = w[static_cast<std::size_t>(i)] / nrm;
        }
        return lam;
    };
    return std::sqrt(top(N) / (1.0 / top(inv)));
}

double mean_condition(const Layout& L) {
    double sum = 0;
    for (int i = 0; i < 64; ++i) sum += std::log10(condition_number(L.rows((i + 0.5) / 64 * kRod), L.n));
    return std::pow(10.0, sum / 64);
}

// unit vector n with A^T n = 0 (only for 5 fibers): the column of I - A (A^T A)^-1 A^T with the largest diagonal
std::array<double, kMax> null_vector(const std::array<Row, kMax>& A) {
    std::array<std::array<double, kMax>, kMax> P{};
    for (int k = 0; k < kMax; ++k) {
        std::array<double, kMax> e{};
        e[static_cast<std::size_t>(k)] = 1.0;
        const Fit f = fit(A, kMax, e);
        for (int i = 0; i < kMax; ++i) P[static_cast<std::size_t>(i)][static_cast<std::size_t>(k)] = f.resid[static_cast<std::size_t>(i)];
    }
    int best = 0;
    for (int k = 1; k < kMax; ++k) if (P[static_cast<std::size_t>(k)][static_cast<std::size_t>(k)] > P[static_cast<std::size_t>(best)][static_cast<std::size_t>(best)]) best = k;
    std::array<double, kMax> n{};
    const double d = std::sqrt(P[static_cast<std::size_t>(best)][static_cast<std::size_t>(best)]);
    for (int i = 0; i < kMax; ++i) n[static_cast<std::size_t>(i)] = P[static_cast<std::size_t>(i)][static_cast<std::size_t>(best)] / d;
    return n;
}

// ---- layouts: scan the extra fiber's angle for the best average conditioning ----

Layout base() {
    Layout L;
    L.name = "4F";
    L.straight = {kPi / 2, 7 * kPi / 6, 11 * kPi / 6};
    return L;
}

Layout best_5a() {
    Layout best = base();
    double best_c = 1e300;
    for (int deg = 0; deg < 360; ++deg) {
        Layout L = base();
        L.name = "5A", L.n = 5, L.extra_straight = deg * kPi / 180;
        const double c = mean_condition(L);
        if (c < best_c) best_c = c, best = L;
    }
    return best;
}

Layout best_5b() {
    Layout best = base();
    double best_c = 1e300;
    for (int deg = 0; deg < 360; ++deg) {
        Layout L = base();
        L.name = "5B", L.n = 5, L.extra_helix_theta0 = deg * kPi / 180;
        const double c = mean_condition(L);
        if (c < best_c) best_c = c, best = L;
    }
    return best;
}

// ---- faults ----

enum class Fault { None, Dead, Offset5, Offset20, Gain08, Noisy10, Spike100 };
constexpr std::array<Fault, 6> kFaults{Fault::Dead, Fault::Offset5, Fault::Offset20, Fault::Gain08, Fault::Noisy10, Fault::Spike100};
const char* fault_name(Fault f) {
    switch (f) {
        case Fault::Dead: return "dead (reads 0)";
        case Fault::Offset5: return "offset +5 sigma";
        case Fault::Offset20: return "offset +20 sigma";
        case Fault::Gain08: return "gain 0.8";
        case Fault::Noisy10: return "noise x10";
        case Fault::Spike100: return "spike +100 sigma";
        default: return "none";
    }
}

struct Draw {  // everything random about one run, drawn once and shared by the layouts
    double s;
    std::array<double, 4> u;
    std::array<double, kMax> noise;      // per-gauge noise
    std::array<double, kMax> extra_noise;// used only by Noisy10
    int fiber;                           // which fiber is faulty: any of the five positions (the 4F layout only has 0..3 and is not tested)
};

Draw draw(Rng& rng) {
    Draw d{};
    d.s = rng.uniform() * kRod;
    d.u = {50e-6 * rng.gauss(), 0.05 * rng.gauss(), 0.05 * rng.gauss(), 0.05 * rng.gauss()};
    for (int k = 0; k < kMax; ++k) d.noise[static_cast<std::size_t>(k)] = kSigma * rng.gauss(), d.extra_noise[static_cast<std::size_t>(k)] = 9 * kSigma * rng.gauss();
    d.fiber = static_cast<int>(rng.uniform() * 5) % 5;
    return d;
}

std::array<double, kMax> readings(const Layout& L, const Draw& d, Fault f, std::array<Row, kMax>& A) {
    A = L.rows(d.s);
    std::array<double, kMax> y{};
    for (int k = 0; k < L.n; ++k) {
        double v = 0;
        for (int i = 0; i < 4; ++i) v += A[static_cast<std::size_t>(k)][static_cast<std::size_t>(i)] * d.u[static_cast<std::size_t>(i)];
        y[static_cast<std::size_t>(k)] = v + d.noise[static_cast<std::size_t>(k)];
    }
    const std::size_t j = static_cast<std::size_t>(d.fiber);
    switch (f) {
        case Fault::Dead: y[j] = 0.0; break;
        case Fault::Offset5: y[j] += 5 * kSigma; break;
        case Fault::Offset20: y[j] += 20 * kSigma; break;
        case Fault::Gain08: y[j] = 0.8 * (y[j] - d.noise[j]) + d.noise[j]; break;
        case Fault::Noisy10: y[j] += d.extra_noise[j]; break;
        case Fault::Spike100: y[j] += 100 * kSigma; break;
        case Fault::None: break;
    }
    return y;
}

// ---- statistics ----

struct Interval { double rate, lo, hi; };
Interval wilson(long k, long n) {
    const double z = 1.959964, p = static_cast<double>(k) / static_cast<double>(n), nn = static_cast<double>(n);
    const double den = 1 + z * z / nn, centre = (p + z * z / (2 * nn)) / den;
    const double half = z * std::sqrt(p * (1 - p) / nn + z * z / (4 * nn * nn)) / den;
    return {p, std::max(0.0, centre - half), std::min(1.0, centre + half)};
}
std::string pct(const Interval& i) {
    char b[64];
    std::snprintf(b, sizeof b, "%.1f %% (%.1f to %.1f)", 100 * i.rate, 100 * i.lo, 100 * i.hi);
    return b;
}

}  // namespace

int main(int argc, char** argv) {
    const std::string out_path = argc > 1 ? argv[1] : "results/fifth_fiber.md";
    const int runs = argc > 2 ? std::atoi(argv[2]) : 2000;
    const int calib = 10 * runs;
    constexpr std::uint64_t kSeedCalibration = 1001, kSeedRuns = 2002;

    // self-check: my rows equal the library's measurement_matrix for the 4-fiber layout
    {
        const Layout L = base();
        FiberLayout lib;
        double worst = 0;
        for (int i = 0; i < 16; ++i) {
            const double s = (i + 0.5) / 16 * kRod;
            const Mat4 A = measurement_matrix(lib, s, kGauge);
            const auto mine = L.rows(s);
            for (int r = 0; r < 4; ++r)
                for (int c = 0; c < 4; ++c) worst = std::max(worst, std::abs(A[static_cast<std::size_t>(r)][static_cast<std::size_t>(c)] - mine[static_cast<std::size_t>(r)][static_cast<std::size_t>(c)]));
        }
        if (worst > 1e-12) { std::fprintf(stderr, "self-check failed: rows differ from measurement_matrix by %g\n", worst); return 1; }
    }

    const Layout l4 = base(), l5a = best_5a(), l5b = best_5b();
    const std::array<Layout, 3> layouts{l4, l5a, l5b};

    std::ostringstream md;
    md << "# Fifth fiber: section-level study (simulation)\n\n"
       << "Protocol and hypotheses were written first: `docs/FIFTH_FIBER.md`. One cross-section, Gaussian noise of 5 microstrain per gauge, "
       << runs << " runs per cell, " << calib << " healthy calibration runs per layout. Seeds: calibration " << kSeedCalibration << ", runs " << kSeedRuns
       << ". Rates with 95 % Wilson intervals. **Simulation only; this is not an end-to-end damage-detection result.**\n\n";

    // 1. layouts and conditioning
    md << "## Layouts and conditioning\n\n| Layout | Extra fiber | Mean condition number (64 positions) |\n|---|---|---|\n";
    char buf[256];
    std::snprintf(buf, sizeof buf, "| 4F | none | %.1f |\n", mean_condition(l4));
    md << buf;
    std::snprintf(buf, sizeof buf, "| 5A | straight at %.0f degrees | %.1f |\n", l5a.extra_straight * 180 / kPi, mean_condition(l5a));
    md << buf;
    std::snprintf(buf, sizeof buf, "| 5B | opposite-handed helix, start %.0f degrees | %.1f |\n\n", l5b.extra_helix_theta0 * 180 / kPi, mean_condition(l5b));
    md << buf;

    std::array<std::array<double, 4>, 3> rms_state{};   // filled in section 2, read by the verdicts
    std::array<std::array<double, 7>, 3> det_rate{}, iso_rate{};  // [layout][fault index 1..6]

    // 2. noise averaging (H1): RMS state error of the healthy estimate, same draws
    {
        std::array<std::array<double, 4>, 3> sq{};
        Rng rng(kSeedRuns);
        for (int r = 0; r < runs; ++r) {
            const Draw d = draw(rng);
            for (std::size_t li = 0; li < 3; ++li) {
                std::array<Row, kMax> A;
                const auto y = readings(layouts[li], d, Fault::None, A);
                const Fit f = fit(A, layouts[li].n, y);
                for (std::size_t i = 0; i < 4; ++i) sq[li][i] += (f.u[i] - d.u[i]) * (f.u[i] - d.u[i]);
            }
        }
        md << "## H1: noise averaging (healthy, no fault): RMS error of the estimated state\n\n"
           << "| Layout | common strain [microstrain] | kx [1/m] | ky [1/m] | kz twist [rad/m] |\n|---|---|---|---|---|\n";
        for (std::size_t li = 0; li < 3; ++li) {
            for (std::size_t i = 0; i < 4; ++i) rms_state[li][i] = std::sqrt(sq[li][i] / runs);
            std::snprintf(buf, sizeof buf, "| %s | %.2f | %.5f | %.5f | %.5f |\n", layouts[li].name.c_str(), 1e6 * std::sqrt(sq[li][0] / runs), std::sqrt(sq[li][1] / runs),
                          std::sqrt(sq[li][2] / runs), std::sqrt(sq[li][3] / runs));
            md << buf;
        }
        md << "\n";
    }

    // 3. thresholds on healthy data, then detection (H2, H4) and isolation (H3)
    std::array<double, 3> threshold{};
    {
        Rng rng(kSeedCalibration);
        std::array<std::vector<double>, 3> stat;
        for (int r = 0; r < calib; ++r) {
            const Draw d = draw(rng);
            for (std::size_t li = 1; li < 3; ++li) {
                std::array<Row, kMax> A;
                const auto y = readings(layouts[li], d, Fault::None, A);
                stat[li].push_back(fit(A, 5, y).resid_sq);
            }
        }
        for (std::size_t li = 1; li < 3; ++li) {
            std::sort(stat[li].begin(), stat[li].end());
            threshold[li] = stat[li][static_cast<std::size_t>(0.99 * static_cast<double>(stat[li].size()))];
        }
        md << "## Detection at an equal 1 % false-alarm budget (H2, H4) and isolation (H3)\n\n"
           << "Threshold on the squared residual = the 99th percentile of " << calib << " healthy runs (theory for one redundant channel: "
           << "chi-square with 1 degree of freedom, 6.63 sigma^2 = " << 6.635 * kSigma * kSigma << "). Measured: 5A " << threshold[1] << ", 5B " << threshold[2]
           << ". The **4F** system has no residual: it has no consistency test, so there is nothing to compare; its false-alarm and detection rates for these faults are not defined (a faulty reading is a valid state).\n\n"
           << "| Fault on one random fiber | 5A detected | 5B detected | 5A culprit = largest abs(n_j) | 5B culprit = largest abs(n_j) |\n|---|---|---|---|---|\n";
        Rng rng_runs(kSeedRuns);
        std::vector<Draw> draws;
        for (int r = 0; r < runs; ++r) draws.push_back(draw(rng_runs));
        // false alarm on healthy runs (should be near 1 %)
        {
            std::array<long, 3> fa{};
            for (const Draw& d : draws)
                for (std::size_t li = 1; li < 3; ++li) {
                    std::array<Row, kMax> A;
                    const auto y = readings(layouts[li], d, Fault::None, A);
                    if (fit(A, 5, y).resid_sq > threshold[li]) ++fa[li];
                }
            md << "| *none (healthy: false alarms)* | " << pct(wilson(fa[1], runs)) << " | " << pct(wilson(fa[2], runs)) << " | - | - |\n";
        }
        std::size_t fi = 0;
        for (Fault ft : kFaults) {
            ++fi;
            std::array<long, 3> det{}, iso{};
            for (const Draw& d : draws)
                for (std::size_t li = 1; li < 3; ++li) {
                    std::array<Row, kMax> A;
                    const auto y = readings(layouts[li], d, ft, A);
                    if (fit(A, 5, y).resid_sq > threshold[li]) {
                        ++det[li];
                        const auto n = null_vector(A);
                        int worst = 0;
                        for (int k = 1; k < 5; ++k) if (std::abs(n[static_cast<std::size_t>(k)]) > std::abs(n[static_cast<std::size_t>(worst)])) worst = k;
                        if (worst == d.fiber) ++iso[li];
                    }
                }
            for (std::size_t li = 1; li < 3; ++li) {
                det_rate[li][fi] = static_cast<double>(det[li]) / runs;
                iso_rate[li][fi] = det[li] ? static_cast<double>(iso[li]) / static_cast<double>(det[li]) : 0.0;
            }
            md << "| " << fault_name(ft) << " | " << pct(wilson(det[1], runs)) << " | " << pct(wilson(det[2], runs)) << " | "
               << (det[1] ? pct(wilson(iso[1], det[1])) : "-") << " | " << (det[2] ? pct(wilson(iso[2], det[2])) : "-") << " |\n";
        }
        md << "\nThe culprit columns are among **detected** runs only. Chance level is 20 % (one fiber in five).\n\n";
    }

    // verdicts: the hypotheses of docs/FIFTH_FIBER.md, checked by rule (point estimates), not by narrative
    {
        md << "## Verdicts on the hypotheses (rules fixed in advance; point estimates)\n\n";
        bool h1 = true;
        for (std::size_t li = 1; li < 3; ++li)
            for (std::size_t i = 0; i < 4; ++i) h1 = h1 && rms_state[li][i] < rms_state[0][i];
        md << "- **H1** (every state component has a lower RMS error with 5 fibers than with 4, for 5A and 5B): " << (h1 ? "supported" : "NOT supported") << ".\n";
        // fault indices: 1 dead, 2 offset+5, 3 offset+20, 4 gain 0.8, 5 noise x10, 6 spike
        for (std::size_t li = 1; li < 3; ++li) {
            const bool a = det_rate[li][3] >= 0.90, b = det_rate[li][2] < 0.50;
            std::snprintf(buf, sizeof buf, "- **H2** %s: +20 sigma detected in %.1f %% (need >= 90 %%): %s; +5 sigma in %.1f %% (need < 50 %%): %s.\n", layouts[li].name.c_str(),
                          100 * det_rate[li][3], a ? "yes" : "NO", 100 * det_rate[li][2], b ? "yes" : "NO");
            md << buf;
        }
        for (std::size_t li = 1; li < 3; ++li) {
            double worst = 0;
            for (std::size_t f = 1; f <= 6; ++f) worst = std::max(worst, iso_rate[li][f]);
            std::snprintf(buf, sizeof buf, "- **H3** %s (culprit identified in at most 30 %% of detected runs, for every fault; chance is 20 %%): highest rate %.1f %%: %s.\n",
                          layouts[li].name.c_str(), 100 * worst, worst <= 0.30 ? "supported" : "NOT supported");
            md << buf;
        }
        for (std::size_t li = 1; li < 3; ++li) {
            const bool ok = det_rate[li][1] < det_rate[li][3] && det_rate[li][4] < det_rate[li][3];
            std::snprintf(buf, sizeof buf, "- **H4** %s (dead fiber and gain 0.8 are detected less often than +20 sigma): dead %.1f %%, gain %.1f %%, +20 sigma %.1f %%: %s.\n",
                          layouts[li].name.c_str(), 100 * det_rate[li][1], 100 * det_rate[li][4], 100 * det_rate[li][3], ok ? "supported" : "NOT supported");
            md << buf;
        }
        md << "\n";
    }

    md << "## What this does and does not show\n\n"
       << "- It shows the algebra of one redundant channel at realistic noise: how much averaging helps (H1), how often a consistency test sees a single-fiber fault at a fixed false-alarm rate (H2, H4) and how little it says about which fiber (H3).\n"
       << "- It does **not** show end-to-end damage detection, the confusion between damage and sensor fault, time to detect, or behaviour along the rod (drift, dropout, debonding over a length). Those need the full pipeline.\n"
       << "- The state distribution, the fault sizes and the 1 % budget are choices made in `docs/FIFTH_FIBER.md`; other choices give other numbers.\n";

    std::ofstream(out_path) << md.str();
    std::fputs(md.str().c_str(), stdout);
    return 0;
}
