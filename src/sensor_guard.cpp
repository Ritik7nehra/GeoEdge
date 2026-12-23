// Sensor guard experiment (protocol and hypotheses: docs/SENSOR_GUARD.md, written before this was run).
//
//   build/sensor_guard [output.md] [scale]
//
// scale (default 1) multiplies the number of runs per cell; use 0.25 for a quick look. Simulation only.
// Three pipelines see identical data in every run:
//   unguarded: the existing four-fiber pipeline on the four original fibers (with the fault in them)
//   guarded:   SensorGuard on five fibers, then the same Reconstructor and DamageDetector
//   oracle:    the four original fibers with no fault (what the others would give if nothing were wrong)
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "geoedge/experiment.hpp"
#include "geoedge/sensorguard.hpp"

using namespace geoedge;

namespace {

constexpr int kFrames = 90;
constexpr double kSigma = 5e-6;
constexpr double kTrueDamageAt = 0.35;
constexpr double kLocateTol = 0.050;  // [m] "found at the right place"
constexpr std::uint64_t kSeedBase = 10000000;  // v2 runs use seeds the v1 trial never saw (v1: base 0)

// ---- a tiny report writer: everything goes to stdout and to the file ----
struct Report {
    std::ostringstream out;
    void line(const char* fmt, ...) __attribute__((format(printf, 2, 3))) {
        char buf[2048];
        va_list ap;
        va_start(ap, fmt);
        std::vsnprintf(buf, sizeof buf, fmt, ap);
        va_end(ap);
        out << buf << "\n";
    }
};

// ---- statistics ----
struct Rate {
    int k = 0, n = 0;
    void add(bool hit) { ++n; k += hit ? 1 : 0; }
    double p() const { return n ? static_cast<double>(k) / n : 0.0; }
    // Wilson 95 % interval
    void ci(double& lo, double& hi) const {
        if (!n) { lo = hi = 0; return; }
        const double z = 1.96, ph = p(), d = 1 + z * z / n;
        const double c = (ph + z * z / (2 * n)) / d, h = z * std::sqrt(ph * (1 - ph) / n + z * z / (4.0 * n * n)) / d;
        lo = std::max(0.0, c - h);
        hi = std::min(1.0, c + h);
    }
};
std::string pct(const Rate& r) {
    double lo, hi;
    r.ci(lo, hi);
    char b[64];
    std::snprintf(b, sizeof b, "%.1f%% (%.0f to %.0f) n=%d", 100 * r.p(), 100 * lo, 100 * hi, r.n);
    return b;
}
double median(std::vector<double> v) {
    if (v.empty()) return NAN;
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
}
double percentile(std::vector<double> v, double q) {
    if (v.empty()) return NAN;
    std::sort(v.begin(), v.end());
    return v[std::min(v.size() - 1, static_cast<std::size_t>(q * static_cast<double>(v.size())))];
}
struct Mean {
    double sum = 0;
    int n = 0;
    void add(double v) { sum += v; ++n; }
    double v() const { return n ? sum / n : NAN; }
};

// ---- one run ----
struct Pipe {
    Detection det;
    Mean tip;
    bool at_truth(bool damage) const {  // found, and where the damage is
        return det.found && damage && std::abs(det.position - kTrueDamageAt) <= kLocateTol;
    }
};

struct RunOut {
    Pipe unguarded, guarded, oracle;
    double zmax = -1e9;
    int first_flag = -1;
    Assessment last;
    double guard_us_per_frame = 0;
};

struct Setup {
    bool damage = false;
    SensorFault fault{};
    Flaw flaw = Flaw::None;  // the layout the reconstruction and the guard believe in is wrong (layout flaws only)
    std::uint64_t seed = 1;
    double alarm_z = 6.0;
};

ReconstructOptions believed_options(const Scene& sc, Flaw flaw) { return options_for(flaw, sc.layout); }

RunOut run_one(const Setup& su) {
    Scene sc;
    if (su.damage) sc.damage = {kTrueDamageAt, 0.08, 0.30};
    const ReconstructOptions opt = believed_options(sc, su.flaw);
    ExtraFiber truth_extra, believed_extra;
    if (su.flaw == Flaw::Clocking) believed_extra.theta0 += 10.0 * kPi / 180.0;

    auto sim = std::make_unique<BeamSim<kN>>(sc);
    std::array<std::unique_ptr<Reconstructor<kN>>, 3> rec;
    std::array<std::unique_ptr<DamageDetector<kN>>, 3> det;
    DetectorConfig dcfg;
    dcfg.noise_sigma = kSigma;
    for (std::size_t i = 0; i < 3; ++i) {
        // the oracle sees healthy data under the correct geometry; the two others use what is believed
        rec[i] = std::make_unique<Reconstructor<kN>>(sc.length, i == 2 ? options_for(Flaw::None, sc.layout) : opt);
        det[i] = std::make_unique<DamageDetector<kN>>(sc.stiffness, dcfg);
        det[i]->prepare(*rec[i]);
    }
    GuardConfig gcfg;
    gcfg.noise_sigma = kSigma;
    gcfg.alarm_z = su.alarm_z;
    gcfg.fit_z = su.alarm_z;  // a culprit is accepted if it leaves no more unexplained than a healthy rod's calibrated residual does
    auto guard = std::make_unique<SensorGuard<kN>>(opt.layout, believed_extra, sc.length, gcfg);

    Rng rng(su.seed), rng5(su.seed * 104729 + 7), frng(su.seed * 7919 + 13), trng(su.seed * 31 + 5);
    const double t0 = trng.uniform(0, 60);
    std::array<Strain4, kN> eps{}, eu{}, eg{};
    std::array<double, kN> e5{};
    std::array<Strain5, kN> y{}, y_clean{};
    RunOut out;
    double guard_time = 0;
    for (int f = 0; f < kFrames; ++f) {
        sim->solve(moving_load(t0 + f / 7.5));
        sim->measure(rng, eps);
        sim->measure_extra(rng5, truth_extra, e5);
        for (int k = 0; k < kN; ++k) {
            for (std::size_t i = 0; i < 4; ++i) y[static_cast<std::size_t>(k)][i] = eps[static_cast<std::size_t>(k)][i];
            y[static_cast<std::size_t>(k)][4] = e5[static_cast<std::size_t>(k)];
        }
        y_clean = y;
        inject_fault<kN>(y, su.fault, sc.length, kSigma, frng);
        for (int k = 0; k < kN; ++k)
            for (std::size_t i = 0; i < 4; ++i) eu[static_cast<std::size_t>(k)][i] = y[static_cast<std::size_t>(k)][i];

        const auto t_a = std::chrono::steady_clock::now();
        const Assessment a = guard->update(y);
        guard->clean(y, a, eg);
        guard_time += std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t_a).count();
        if (a.flag && out.first_flag < 0) out.first_flag = f;
        if (f >= gcfg.min_frames) out.zmax = std::max(out.zmax, a.z);
        out.last = a;

        const std::array<const std::array<Strain4, kN>*, 3> in{&eu, &eg, &eps};
        std::array<Pipe*, 3> pipe{&out.unguarded, &out.guarded, &out.oracle};
        for (std::size_t i = 0; i < 3; ++i) {
            rec[i]->update(*in[i]);
            pipe[i]->det = det[i]->update(*rec[i]);
            pipe[i]->tip.add(1000 * norm(sim->node_position(kN) - rec[i]->node_position()[kN]));
        }
        (void)y_clean;
    }
    out.guard_us_per_frame = guard_time / kFrames;
    return out;
}

struct Verdict {
    const char* id;
    bool pass;
    std::string text;
};

}  // namespace

int main(int argc, char** argv) {
    const std::string path = argc > 1 ? argv[1] : "";
    const double scale = argc > 2 ? std::atof(argv[2]) : 1.0;
    auto runs = [&](int n) { return std::max(8, static_cast<int>(std::lround(n * scale))); };
    Report R;
    std::vector<Verdict> verdicts;
    double guard_us = 0;
    int guard_runs = 0;
    auto timed = [&](const Setup& su) {
        RunOut o = run_one(su);
        guard_us += o.guard_us_per_frame;
        ++guard_runs;
        return o;
    };

    R.line("# Sensor guard: results");
    R.line("%s", "");
    R.line("Protocol and hypotheses: `docs/SENSOR_GUARD.md` (written before this ran). Simulation only: Gaussian noise of 5 microstrain on");
    R.line("every gauge, the guard is told that figure, no real strain data. %d frames per run, scale factor %.2f on the run counts.", kFrames, scale);
    R.line("Rates are shown as `value (95%% Wilson interval) n=runs`.");
    R.line("%s", "");

    // ---------------- structure of the five-fiber layout ----------------
    {
        FiberLayout lay;
        ExtraFiber ex;
        auto g = std::make_unique<SensorGuard<kN>>(lay, ex, 1.0);
        R.line("## Which faults can be seen at all");
        R.line("%s", "");
        R.line("Swaps whose effect on the residual is exactly zero (n_a = n_b at every section) cannot be seen by any consistency check:");
        R.line("%s", "");
        for (int a = 0; a < 5; ++a)
            for (int b = a + 1; b < 5; ++b)
                if (!g->swap_visible(a, b)) R.line("- fibers %d and %d swapped: **invisible**", a, b);
        for (int a = 0; a < 5; ++a)
            for (int b = a + 1; b < 5; ++b)
                if (g->offset_twins(a, b)) R.line("- an offset on fiber %d looks exactly like an offset on fiber %d (same residual pattern): only a tie can be reported", a, b);
        R.line("%s", "");
    }

    // ---------------- calibration: healthy runs, threshold for a 1 % false-alarm rate ----------------
    std::vector<double> zmax_cal;
    const int n_cal = runs(400);
    for (int i = 1; i <= n_cal; ++i) {
        Setup su;
        su.seed = kSeedBase + static_cast<std::uint64_t>(i);
        su.alarm_z = 1e30;  // never flags: only the statistic is wanted
        zmax_cal.push_back(timed(su).zmax);
    }
    const double T = std::max(percentile(zmax_cal, 0.99), 3.0);
    R.line("## Calibration");
    R.line("%s", "");
    R.line("%d healthy runs (seeds %llu and up). The largest value of the statistic reached in each run: median %.2f, 99th percentile %.2f, maximum %.2f.", n_cal, static_cast<unsigned long long>(kSeedBase + 1), median(zmax_cal), percentile(zmax_cal, 0.99), *std::max_element(zmax_cal.begin(), zmax_cal.end()));
    R.line("Alarm threshold used everywhere below: **T = %.2f** (the guard's default before calibration was 6).", T);
    R.line("%s", "");

    auto setup = [&](std::uint64_t seed, bool damage, SensorFault f = {}, Flaw flaw = Flaw::None) {
        Setup su;
        su.seed = kSeedBase + seed;
        su.damage = damage;
        su.fault = f;
        su.flaw = flaw;
        su.alarm_z = T;
        return su;
    };

    // ---------------- A and B: nothing wrong, and damage only ----------------
    Mean a_masked, b_masked;
    Rate a_flag, b_flag, a_found_u, a_found_g, b_found_u, b_found_g, b_found_o;
    Mean a_tip_u, a_tip_g, b_tip_u, b_tip_g;
    const int n_ab = runs(200);
    for (int i = 0; i < n_ab; ++i) {
        const RunOut a = timed(setup(1001 + static_cast<std::uint64_t>(i), false));
        a_flag.add(a.first_flag >= 0);
        a_masked.add(a.last.masked);
        a_found_u.add(a.unguarded.det.found);
        a_found_g.add(a.guarded.det.found);
        a_tip_u.add(a.unguarded.tip.v());
        a_tip_g.add(a.guarded.tip.v());
        const RunOut b = timed(setup(2001 + static_cast<std::uint64_t>(i), true));
        b_flag.add(b.first_flag >= 0);
        b_masked.add(b.last.masked);
        b_found_u.add(b.unguarded.at_truth(true));
        b_found_g.add(b.guarded.at_truth(true));
        b_found_o.add(b.oracle.at_truth(true));
        b_tip_u.add(b.unguarded.tip.v());
        b_tip_g.add(b.guarded.tip.v());
    }
    R.line("## A and B: nothing wrong, and damage without a sensor fault");
    R.line("%s", "");
    R.line("| scenario | guard raises a flag | damage alarm (healthy rod) or damage found within 50 mm (damaged rod), unguarded | same, guarded | mean tip error unguarded / guarded [mm] |");
    R.line("|---|---|---|---|---|");
    R.line("| A healthy rod | %s | false damage alarm %s | false damage alarm %s | %.3f / %.3f |", pct(a_flag).c_str(), pct(a_found_u).c_str(), pct(a_found_g).c_str(), a_tip_u.v(), a_tip_g.v());
    R.line("| B 30%% loss at 350 mm | %s | %s | %s | %.3f / %.3f |", pct(b_flag).c_str(), pct(b_found_u).c_str(), pct(b_found_g).c_str(), b_tip_u.v(), b_tip_g.v());
    R.line("%s", "");
    R.line("Sections set aside as a local effect at the end of a run (of 64): healthy rod %.2f on average, damaged rod %.2f.", a_masked.v(), b_masked.v());
    R.line("%s", "");
    {
        double lo, hi;
        b_flag.ci(lo, hi);
        const bool pass = b_flag.p() <= 0.02;
        verdicts.push_back({"G1", pass, "damage alone raised the flag in " + pct(b_flag) + (pass ? "; limit 2%" : "; limit 2%: NOT met")});
    }
    {
        const bool pass = a_tip_g.v() <= a_tip_u.v() && b_found_g.p() >= b_found_u.p() - 0.05;
        char b[256];
        std::snprintf(b, sizeof b, "healthy tip error guarded %.3f mm vs unguarded %.3f mm; damage found guarded %.1f%% vs unguarded %.1f%% (allowed: guarded >= unguarded - 5 points)", a_tip_g.v(), a_tip_u.v(), 100 * b_found_g.p(), 100 * b_found_u.p());
        verdicts.push_back({"G6", pass, b});
    }

    // ---------------- C: one sensor fault on a healthy rod ----------------
    struct Cell { const char* what; SensorFault f; };
    std::vector<Cell> cells;
    static char names[40][48];
    int nn = 0;
    for (int a = 0; a < 5; ++a)
        for (int b = a + 1; b < 5; ++b) {
            std::snprintf(names[nn], 48, "fibers %d and %d swapped", a, b);
            cells.push_back({names[nn++], {FaultKind::Swap, a, b}});
        }
    for (int j = 0; j < 5; ++j) {
        std::snprintf(names[nn], 48, "fiber %d dead", j);
        cells.push_back({names[nn++], {FaultKind::Dead, j}});
    }
    for (int j = 0; j < 5; ++j) {
        std::snprintf(names[nn], 48, "fiber %d offset +20 sigma", j);
        cells.push_back({names[nn++], {FaultKind::Offset, j, 0, 20 * kSigma}});
    }
    for (int j = 0; j < 5; ++j) {
        std::snprintf(names[nn], 48, "fiber %d gain 0.8", j);
        cells.push_back({names[nn++], {FaultKind::Gain, j, 0, 0.8}});
    }
    const int n_c = runs(40);
    struct CellStat {
        Rate detected, named;       // named: of all runs, flagged AND identified AND right
        Rate named_of_detected;
        std::vector<double> frames;
        Mean tip_u, tip_g, tip_o;
        Rate ambiguous;
        int tied_with_twin = 0;
    };
    std::vector<CellStat> cs(cells.size());
    std::vector<std::pair<double, bool>> calib;  // (confidence, correct) for detected runs whose fault is in the set
    Rate swaps_visible_detected, swaps_visible_named_of_detected;
    Rate single_named_of_detected;
    Rate offset_named, dead_named, gain_named;  // of detected
    Rate swap34_detected;
    for (std::size_t c = 0; c < cells.size(); ++c) {
        const Hypothesis truth_h = hypothesis(true_hypothesis(cells[c].f));
        for (int i = 0; i < n_c; ++i) {
            const RunOut o = timed(setup(3001 + 1000 * c + static_cast<std::uint64_t>(i), false, cells[c].f));
            const bool detected = o.first_flag >= 0;
            const bool named = detected && o.last.status == Assessment::Status::Identified && o.last.best == true_hypothesis(cells[c].f);
            CellStat& s = cs[c];
            s.detected.add(detected);
            s.named.add(named);
            if (detected) {
                s.named_of_detected.add(named);
                s.frames.push_back(o.first_flag);
                calib.push_back({o.last.confidence, o.last.best == true_hypothesis(cells[c].f)});
                s.ambiguous.add(o.last.status == Assessment::Status::Ambiguous);
            }
            s.tip_u.add(o.unguarded.tip.v());
            s.tip_g.add(o.guarded.tip.v());
            s.tip_o.add(o.oracle.tip.v());
            if (truth_h.kind == HypKind::Swap) {
                if (truth_h.a == 3 && truth_h.b == 4) {
                    swap34_detected.add(detected);
                } else {
                    swaps_visible_detected.add(detected);
                    if (detected) swaps_visible_named_of_detected.add(named);
                }
            } else {
                if (detected) {
                    single_named_of_detected.add(named);
                    (truth_h.kind == HypKind::Offset ? offset_named : truth_h.kind == HypKind::Dead ? dead_named : gain_named).add(named);
                }
            }
        }
    }
    R.line("## C: one sensor fault on a healthy rod (%d runs per row)", n_c);
    R.line("%s", "");
    R.line("\"Right fiber named\" means: flagged, status `identified`, and the best hypothesis is exactly the injected fault.");
    R.line("%s", "");
    R.line("| injected fault | flag raised | right culprit named (of flagged) | median frames to flag | tip error mm: unguarded / guarded / healthy |");
    R.line("|---|---|---|---|---|");
    for (std::size_t c = 0; c < cells.size(); ++c)
        R.line("| %s | %s | %s | %.0f | %.2f / %.2f / %.2f |", cells[c].what, pct(cs[c].detected).c_str(), cs[c].named_of_detected.n ? pct(cs[c].named_of_detected).c_str() : "n/a", median(cs[c].frames), cs[c].tip_u.v(), cs[c].tip_g.v(), cs[c].tip_o.v());
    R.line("%s", "");
    R.line("Pooled: visible swaps (9 pairs) flagged in %s, pair named in %s of the flagged.", pct(swaps_visible_detected).c_str(), pct(swaps_visible_named_of_detected).c_str());
    R.line("The invisible swap (fibers 3 and 4) was flagged in %s.", pct(swap34_detected).c_str());
    R.line("Single-fiber faults, culprit named in: offsets %s; dead %s; gain %s; all three pooled %s.", pct(offset_named).c_str(), pct(dead_named).c_str(), pct(gain_named).c_str(), pct(single_named_of_detected).c_str());
    R.line("The section-level study (`results/fifth_fiber.md`, H3) named the fiber in 21 to 44 %% of the cases it flagged; chance is 20 %%.");
    R.line("%s", "");
    {
        const bool g2 = swaps_visible_detected.p() >= 0.90 && swaps_visible_named_of_detected.p() >= 0.80;
        char b[300];
        std::snprintf(b, sizeof b, "nine visible swaps flagged %.1f%% (need 90), pair named %.1f%% of flagged (need 80); the invisible swap (3,4) flagged %.1f%%", 100 * swaps_visible_detected.p(), 100 * swaps_visible_named_of_detected.p(), 100 * swap34_detected.p());
        verdicts.push_back({"G2", g2, b});
        const bool g3 = single_named_of_detected.p() >= 0.60;
        std::snprintf(b, sizeof b, "culprit named in %.1f%% of flagged single-fiber faults (need 60); offsets %.1f%%, dead %.1f%%, gain %.1f%%", 100 * single_named_of_detected.p(), 100 * offset_named.p(), 100 * dead_named.p(), 100 * gain_named.p());
        verdicts.push_back({"G3", g3, b});
    }

    // calibration of the confidence
    {
        R.line("### Is the confidence honest? (C, flagged runs)");
        R.line("%s", "");
        R.line("| confidence bin | runs | mean confidence | fraction right |");
        R.line("|---|---|---|---|");
        double ece = 0;
        for (int bin = 0; bin < 10; ++bin) {
            double lo = bin / 10.0, hi = (bin + 1) / 10.0, sc = 0, sr = 0;
            int n = 0;
            for (const auto& [conf, ok] : calib)
                if ((conf >= lo && conf < hi) || (bin == 9 && conf >= 1.0)) { sc += conf; sr += ok ? 1 : 0; ++n; }
            if (!n) continue;
            R.line("| %.1f to %.1f | %d | %.3f | %.3f |", lo, hi, n, sc / n, sr / n);
            ece += std::abs(sc / n - sr / n) * n / static_cast<double>(calib.size());
        }
        R.line("%s", "");
        R.line("Expected calibration error (10 bins): **%.3f** over %zu flagged runs.", ece, calib.size());
        R.line("%s", "");
        const bool pass = ece <= 0.10;
        char b[160];
        std::snprintf(b, sizeof b, "expected calibration error %.3f over %zu runs (limit 0.10)", ece, calib.size());
        verdicts.push_back({"G4", pass, b});
    }

    // ---------------- D: a sensor fault and damage together ----------------
    struct DCell { const char* what; SensorFault f; bool damage; };
    const std::vector<DCell> dcells = {
        {"fibers 0 and 1 swapped, 30% damage", {FaultKind::Swap, 0, 1}, true},
        {"fibers 0 and 1 swapped, healthy rod", {FaultKind::Swap, 0, 1}, false},
        {"fiber 2 dead, 30% damage", {FaultKind::Dead, 2}, true},
        {"fiber 2 offset +20 sigma, 30% damage", {FaultKind::Offset, 2, 0, 20 * kSigma}, true},
        {"fiber 2 gain 0.8, 30% damage", {FaultKind::Gain, 2, 0, 0.8}, true},
        {"fiber 2 dead, healthy rod", {FaultKind::Dead, 2}, false},
        {"fiber 2 gain 0.8, healthy rod", {FaultKind::Gain, 2, 0, 0.8}, false},
    };
    const int n_d = runs(100);
    R.line("## D: a sensor fault and damage together (%d runs per row)", n_d);
    R.line("%s", "");
    R.line("With damage: damage found within 50 mm of 350 mm. On a healthy rod: any damage alarm is false. Three pipelines on the same data.");
    R.line("%s", "");
    R.line("| scenario | flag raised | unguarded | guarded | healthy-data reference | tip error mm: unguarded / guarded / healthy |");
    R.line("|---|---|---|---|---|---|");
    Rate d_swap_found_g, d_swap_found_u, d_swap_false_g, d_swap_false_u;
    for (std::size_t c = 0; c < dcells.size(); ++c) {
        Rate fl, ru, rg, ro;
        Mean tu, tg, to;
        for (int i = 0; i < n_d; ++i) {
            const RunOut o = timed(setup(40001 + 1000 * c + static_cast<std::uint64_t>(i), dcells[c].damage, dcells[c].f));
            fl.add(o.first_flag >= 0);
            const bool d = dcells[c].damage;
            ru.add(d ? o.unguarded.at_truth(true) : o.unguarded.det.found);
            rg.add(d ? o.guarded.at_truth(true) : o.guarded.det.found);
            ro.add(d ? o.oracle.at_truth(true) : o.oracle.det.found);
            tu.add(o.unguarded.tip.v());
            tg.add(o.guarded.tip.v());
            to.add(o.oracle.tip.v());
        }
        R.line("| %s | %s | %s | %s | %s | %.2f / %.2f / %.2f |", dcells[c].what, pct(fl).c_str(), pct(ru).c_str(), pct(rg).c_str(), pct(ro).c_str(), tu.v(), tg.v(), to.v());
        if (c == 0) { d_swap_found_g = rg; d_swap_found_u = ru; }
        if (c == 1) { d_swap_false_g = rg; d_swap_false_u = ru; }
    }
    R.line("%s", "");
    {
        const bool pass = d_swap_found_g.p() >= 0.80 && d_swap_false_g.p() <= 0.10;
        char b[300];
        std::snprintf(b, sizeof b, "swap + damage: guarded finds it in %.1f%% (need 80; unguarded %.1f%%); swap + healthy rod: guarded false alarm %.1f%% (limit 10; unguarded %.1f%%)", 100 * d_swap_found_g.p(), 100 * d_swap_found_u.p(), 100 * d_swap_false_g.p(), 100 * d_swap_false_u.p());
        verdicts.push_back({"G5", pass, b});
    }

    // ---------------- E: faults that are not in the hypothesis set ----------------
    struct ECell { const char* what; FaultKind k; double v; };
    const std::vector<ECell> ecells = {{"noise x10", FaultKind::Noise, 10}, {"drift to +20 sigma at the tip", FaultKind::Drift, 20 * kSigma}, {"gain 0.8 over 300 to 380 mm", FaultKind::PartialGain, 0.8}};
    const int n_e = runs(40);
    R.line("## E: faults that are not in the hypothesis set (%d runs per fiber and kind, 5 fibers)", n_e);
    R.line("%s", "");
    R.line("Nothing here has a right answer in the guard's vocabulary. What matters is whether it admits that. `identified` is a confident culprit and is wrong by construction.");
    R.line("%s", "");
    R.line("| fault | flag raised | status at the end: identified | ambiguous | unexplained | healthy |");
    R.line("|---|---|---|---|---|---|");
    Rate e_ident_all;
    for (const ECell& e : ecells) {
        Rate fl, id, am, un, he;
        for (int j = 0; j < 5; ++j)
            for (int i = 0; i < n_e; ++i) {
                SensorFault f;
                f.kind = e.k;
                f.a = j;
                f.value = e.v;
                const RunOut o = timed(setup(90001 + 100000 * j + 10000 * static_cast<std::uint64_t>(&e - &ecells[0]) + static_cast<std::uint64_t>(i), false, f));
                fl.add(o.first_flag >= 0);
                id.add(o.last.status == Assessment::Status::Identified);
                am.add(o.last.status == Assessment::Status::Ambiguous);
                un.add(o.last.status == Assessment::Status::Unexplained);
                he.add(o.last.status == Assessment::Status::Healthy);
                if (o.first_flag >= 0) e_ident_all.add(o.last.status == Assessment::Status::Identified);
            }
        R.line("| %s | %s | %s | %s | %s | %s |", e.what, pct(fl).c_str(), pct(id).c_str(), pct(am).c_str(), pct(un).c_str(), pct(he).c_str());
    }
    R.line("%s", "");
    R.line("Of all flagged runs in E, a confident (wrong) culprit was named in %s.", pct(e_ident_all).c_str());
    R.line("%s", "");

    // ---------------- F: the believed geometry is wrong, the sensors are fine ----------------
    struct FCell { const char* what; Flaw flaw; };
    const std::vector<FCell> fcells = {{"bundle clocked +10 deg", Flaw::Clocking}, {"one fiber off +10 deg", Flaw::OneFiber}, {"fiber radius +10%", Flaw::Radius}};
    const int n_f = runs(100);
    R.line("## F: the sensors are fine but the believed geometry is wrong (30%% damage, %d runs per row)", n_f);
    R.line("%s", "");
    R.line("| believed geometry | flag raised | status at the end (identified / ambiguous / unexplained) | damage found: unguarded | guarded | tip error mm: unguarded / guarded |");
    R.line("|---|---|---|---|---|---|");
    for (std::size_t c = 0; c < fcells.size(); ++c) {
        Rate fl, id, am, un, ru, rg;
        Mean tu, tg;
        for (int i = 0; i < n_f; ++i) {
            const RunOut o = timed(setup(700001 + 1000 * c + static_cast<std::uint64_t>(i), true, {}, fcells[c].flaw));
            fl.add(o.first_flag >= 0);
            id.add(o.last.status == Assessment::Status::Identified);
            am.add(o.last.status == Assessment::Status::Ambiguous);
            un.add(o.last.status == Assessment::Status::Unexplained);
            ru.add(o.unguarded.at_truth(true));
            rg.add(o.guarded.at_truth(true));
            tu.add(o.unguarded.tip.v());
            tg.add(o.guarded.tip.v());
        }
        R.line("| %s | %s | %.0f%% / %.0f%% / %.0f%% | %s | %s | %.2f / %.2f |", fcells[c].what, pct(fl).c_str(), 100 * id.p(), 100 * am.p(), 100 * un.p(), pct(ru).c_str(), pct(rg).c_str(), tu.v(), tg.v());
    }
    R.line("%s", "");

    // ---------------- cost ----------------
    R.line("## Cost");
    R.line("%s", "");
    R.line("The guard (update plus cleaning, 64 sections) took %.0f microseconds per frame on average over %d runs on this machine (-O2, one thread, includes timer overhead).", guard_us / std::max(guard_runs, 1), guard_runs);
    R.line("%s", "");

    // ---------------- verdicts ----------------
    verdicts.push_back({"G7", true, "reported above (E and F): not pass or fail. In E a confident culprit was named in " + pct(e_ident_all) + " of the flagged runs"});
    R.line("## Verdicts (computed from the rules in the protocol)");
    R.line("%s", "");
    R.line("| hypothesis | verdict | numbers |");
    R.line("|---|---|---|");
    for (const Verdict& v : verdicts) R.line("| %s | %s | %s |", v.id, std::string(v.id) == "G7" ? "reported" : (v.pass ? "supported" : "**not supported**"), v.text.c_str());
    R.line("%s", "");
    R.line("## Limits");
    R.line("%s", "");
    R.line("- The simulator and the guard share the same physics, noise model and the same noise figure; real strain data would have neither a perfect model nor Gaussian noise. These numbers are an upper bound.");
    R.line("- One fault at a time. Two simultaneous faults are outside the hypothesis set.");
    R.line("- The threshold was calibrated on %d healthy runs; its own uncertainty is roughly the 1 %% false-alarm rate times the width of the tail, and is not propagated.", n_cal);
    R.line("- Fibers 3 and 4: a swap of the two is invisible and offsets on them cannot be told apart (see the top of this file).");

    std::fputs(R.out.str().c_str(), stdout);
    if (!path.empty()) {
        std::ofstream f(path);
        if (!f) { std::fprintf(stderr, "cannot write %s\n", path.c_str()); return 1; }
        f << R.out.str();
    }
    return 0;
}
