// compare, sweep, record, stream, export.
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include "geoedge/cli.hpp"
#include "geoedge/experiment.hpp"

namespace geoedge {
namespace {

// Print to the terminal and to a Markdown file.
class Report {
public:
    explicit Report(const std::string& path) : f_(std::fopen(path.c_str(), "w")) {
        if (!f_) std::fprintf(stderr, "note: cannot write %s (run from the project folder)\n", path.c_str());
    }
    ~Report() {
        if (f_) std::fclose(f_);
    }
    Report(const Report&) = delete;
    Report& operator=(const Report&) = delete;

#if defined(__GNUC__)
    __attribute__((format(printf, 2, 3)))
#endif
    void line(const char* fmt, ...) {
        char buf[512];
        va_list ap;
        va_start(ap, fmt);
        std::vsnprintf(buf, sizeof buf, fmt, ap);
        va_end(ap);
        std::puts(buf);
        if (f_) std::fprintf(f_, "%s\n", buf);
    }

private:
    std::FILE* f_;
};

double median(std::vector<double> v) {
    if (v.empty()) return 0;
    std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(v.size() / 2), v.end());
    return v[v.size() / 2];
}

struct Batch {
    int trials = 0, detected = 0;
    std::vector<double> position_mm, loss;
};

// Many trials with random damage position and random load history.
Batch batch(Scene scene, int trials, std::uint64_t seed, double lo = 0.08, double hi = 0.70,
            double torque_scale = 1.0) {
    Rng rng(seed);
    Batch b;
    for (int i = 0; i < trials; ++i) {
        scene.damage.position = rng.uniform(lo, hi);
        const RunResult r = run(scene, Flaw::None, 30, seed * 1000 + static_cast<std::uint64_t>(i), rng.uniform(0, 60),
                                torque_scale);
        ++b.trials;
        if (r.detection.found) {
            // With no damage, any detection is a false alarm.
            ++b.detected;
            b.position_mm.push_back(1000 * std::abs(r.detection.position - scene.damage.position));
            b.loss.push_back(r.detection.loss);
        }
    }
    return b;
}

}  // namespace

int cmd_compare(const std::string& out_dir) {
    Report rep(out_dir + "/geometry_errors.md");
    Scene base;
    base.damage = {0.35, 0.08, 0.30};
    rep.line("# What each geometry error does");
    rep.line("%s", "");
    rep.line("Same data, 90 frames of moving load, 30%% stiffness loss at 350 mm, 5 microstrain noise.");
    rep.line("`temperature as stretch` also warms the rod by 100 microstrain (in that row only).");
    rep.line("\"False alarm\" is the same setup on a healthy rod.");
    rep.line("%s", "");
    rep.line("| reconstruction believes | tip error mm | shape RMS mm | tip angle deg | damage found at mm | est. loss | false alarm |");
    rep.line("|---|---|---|---|---|---|---|");
    for (int f = 0; f < static_cast<int>(Flaw::Count); ++f) {
        Scene sc = base;
        if (static_cast<Flaw>(f) == Flaw::AxialNotThermal) sc.temperature = 100e-6;
        const RunResult r = run(sc, static_cast<Flaw>(f), 90, 1);
        sc.damage.severity = 0;
        const RunResult h = run(sc, static_cast<Flaw>(f), 90, 2);
        char found[32] = "not found";
        if (r.detection.found) std::snprintf(found, sizeof found, "%.0f", 1000 * r.detection.position);
        rep.line("| %s | %.2f | %.2f | %.2f | %s | %.2f | %s |", kFlawNames[static_cast<std::size_t>(f)], r.mean.tip_mm,
                 r.mean.rms_mm, r.mean.tip_angle_deg, found, r.detection.loss, h.detection.found ? "YES" : "no");
    }

    rep.line("%s", "");
    rep.line("## When does composing rotations properly matter?");
    rep.line("%s", "");
    rep.line("Tip error of the correct SE(3) integration and of the flat one (rotation vectors added).");
    rep.line("Fixed 40 N downward plus 20 N sideways, with increasing tip torque.");
    rep.line("%s", "");
    rep.line("| tip torque N m | correct: tip error mm | flat: tip error mm | flat: tip angle error deg |");
    rep.line("|---|---|---|---|");
    for (double torque : {0.0, 5.0, 10.0, 20.0, 30.0}) {
        auto sim = std::make_unique<BeamSim<kN>>(base);
        auto good = std::make_unique<Reconstructor<kN>>(1.0, options_for(Flaw::None, base.layout));
        auto flat = std::make_unique<Reconstructor<kN>>(1.0, options_for(Flaw::FlatRotations, base.layout));
        sim->solve({{20, -40, 0}, {0, 0, torque}});
        Rng rng(4);
        std::array<Strain4, kN> eps{};
        sim->measure(rng, eps);
        good->update(eps);
        flat->update(eps);
        const Errors g = shape_errors(*sim, *good), x = shape_errors(*sim, *flat);
        rep.line("| %.0f | %.2f | %.2f | %.2f |", torque, g.tip_mm, x.tip_mm, x.tip_angle_deg);
    }
    return 0;
}

int cmd_sweep(const std::string& out_dir) {
    Report rep(out_dir + "/detection_sweep.md");
    constexpr int kTrials = 40;
    rep.line("# Where damage detection works and where it fails");
    rep.line("%s", "");
    rep.line("%d trials per row, 30 frames each, random damage position 80 to 700 mm, random load history.", kTrials);
    rep.line("A loss below 10%% is never reported (a design threshold, see DetectorConfig).");
    rep.line("%s", "");
    rep.line("## Severity and noise");
    rep.line("%s", "");
    rep.line("| noise (microstrain) | true loss | detected | median position error mm | median est. loss |");
    rep.line("|---|---|---|---|---|");
    for (double noise : {5.0, 50.0, 200.0})
        for (double sev : {0.0, 0.08, 0.12, 0.20, 0.40}) {
            Scene sc;
            sc.noise_sigma = noise * 1e-6;
            sc.damage.severity = sev;
            const Batch b = batch(sc, kTrials, 7);
            if (sev == 0.0)
                rep.line("| %.0f | healthy | %d/%d false alarms | - | - |", noise, b.detected, b.trials);
            else if (b.detected == 0)
                rep.line("| %.0f | %.0f%% | 0/%d | - | - |", noise, 100 * sev, b.trials);
            else
                rep.line("| %.0f | %.0f%% | %d/%d | %.1f | %.2f |", noise, 100 * sev, b.detected, b.trials,
                         median(b.position_mm), median(b.loss));
        }

    rep.line("%s", "");
    rep.line("## Position along the rod (30%% loss, 200 microstrain noise: a poor interrogator)");
    rep.line("%s", "");
    rep.line("Bending moment falls to zero at the free end, so the bending signal of damage fades there.");
    rep.line("Torque is constant along the rod, so the twist measured by the helical fiber does not fade.");
    rep.line("%s", "");
    rep.line("| damage centre mm | with tip torque: detected | bending only: detected |");
    rep.line("|---|---|---|");
    for (double pos : {0.20, 0.50, 0.80, 0.90, 0.93, 0.96}) {
        Scene sc;
        sc.noise_sigma = 200e-6;
        sc.damage.severity = 0.3;
        const Batch both = batch(sc, kTrials, 13, pos, pos);
        const Batch bend = batch(sc, kTrials, 13, pos, pos, 0.0);
        rep.line("| %.0f | %d/%d | %d/%d |", 1000 * pos, both.detected, both.trials, bend.detected, bend.trials);
    }

    rep.line("%s", "");
    rep.line("## An effect the detector does not model: the rod's own weight");
    rep.line("%s", "");
    rep.line("The load fit assumes force and moment at the tip only. A 16 mm glass-fibre rod weighs about 4 N/m;");
    rep.line("the tip force here is 30 to 60 N. The mismatch shows up near the free end as apparent *stiffening*,");
    rep.line("which is not reported as damage.");
    rep.line("%s", "");
    rep.line("| distributed load N/m | healthy rod: false alarms | 20%% damage: detected | median position error mm |");
    rep.line("|---|---|---|---|");
    for (double w : {0.0, 4.0, 40.0, 80.0, 120.0}) {
        Scene sc;
        sc.self_weight = w;
        const Batch h = batch(sc, kTrials, 17);
        sc.damage.severity = 0.2;
        const Batch d = batch(sc, kTrials, 19);
        rep.line("| %.0f | %d/%d | %d/%d | %.1f |", w, h.detected, h.trials, d.detected, d.trials, median(d.position_mm));
    }

    rep.line("%s", "");
    rep.line("## A sensor fault on a healthy rod");
    rep.line("%s", "");
    rep.line("One fiber reads wrong from 300 to 380 mm (below 100%%: partly unglued; above: local gain error).");
    rep.line("Four fibers for four unknowns leaves no redundancy, so nothing checks a reading against the others.");
    rep.line("%s", "");
    rep.line("| faulty fiber | reads | falsely reported as damage | tip error mm |");
    rep.line("|---|---|---|---|");
    const char* names[4] = {"straight 0", "straight 1", "straight 2", "helical"};
    for (int fiber = 0; fiber < kFibers; ++fiber)
        for (double transfer : {0.7, 1.3}) {
            Scene sc;
            sc.debond_fiber = fiber;
            sc.debond_transfer = transfer;
            const Batch b = batch(sc, kTrials, 23);
            const double tip = run(sc, Flaw::None, 30, 1).mean.tip_mm;
            rep.line("| %s | %.0f%% | %d/%d | %.2f |", names[fiber], 100 * transfer, b.detected, b.trials, tip);
        }
    return 0;
}

// CSV: frame, segment, four strains in microstrain.
int cmd_record(int frames) {
    Scene sc;
    sc.damage.severity = 0.3;
    auto sim = std::make_unique<BeamSim<kN>>(sc);
    Rng rng(1);
    std::array<Strain4, kN> eps{};
    std::puts("frame,segment,ue_fiber0,ue_fiber1,ue_fiber2,ue_helix");
    for (int f = 0; f < frames; ++f) {
        sim->solve(moving_load(f / 7.5));
        sim->measure(rng, eps);
        for (std::size_t k = 0; k < kN; ++k)
            std::printf("%d,%zu,%.3f,%.3f,%.3f,%.3f\n", f, k, 1e6 * eps[k][0], 1e6 * eps[k][1], 1e6 * eps[k][2],
                        1e6 * eps[k][3]);
    }
    return 0;
}

// The pipeline with no simulator behind it: this is what would face real hardware.
int cmd_stream() {
    const Scene sc;  // nominal geometry and stiffness only
    auto rec = std::make_unique<Reconstructor<kN>>(sc.length, options_for(Flaw::None, sc.layout));
    auto det = std::make_unique<DamageDetector<kN>>(sc.stiffness, DetectorConfig{});
    det->prepare(*rec);
    std::array<Strain4, kN> eps{};
    std::array<bool, kN> seen{};
    int count = 0, current = -1, rejected = 0;
    char line[256];
    std::puts("frame,tip_x_mm,tip_y_mm,tip_z_mm,damage_found,damage_mm,loss");
    while (std::fgets(line, sizeof line, stdin)) {
        int frame = 0, seg = 0;
        double a = 0, b = 0, c = 0, d = 0;
        if (std::sscanf(line, "%d,%d,%lf,%lf,%lf,%lf", &frame, &seg, &a, &b, &c, &d) != 6) continue;
        if (seg < 0 || seg >= kN) continue;
        if (frame != current) {
            seen = {};
            count = 0;
            current = frame;
        }
        const auto k = static_cast<std::size_t>(seg);
        if (!seen[k]) ++count;
        seen[k] = true;
        eps[k] = {a * 1e-6, b * 1e-6, c * 1e-6, d * 1e-6};
        if (count == kN) {
            if (!rec->update(eps)) {
                ++rejected;
                continue;
            }
            const Detection dt = det->update(*rec);
            const Vec3 tip = rec->node_position()[kN];
            std::printf("%d,%.2f,%.2f,%.2f,%d,%.0f,%.2f\n", frame, 1000 * tip.x, 1000 * tip.y, 1000 * tip.z, dt.found,
                        1000 * dt.position, dt.loss);
        }
    }
    if (rejected) std::fprintf(stderr, "rejected %d frames with non-finite readings\n", rejected);
    return 0;
}

int cmd_export(const std::string& path) {
    Scene sc;
    sc.damage.severity = 0.3;
    auto sim = std::make_unique<BeamSim<kN>>(sc);
    auto rec = std::make_unique<Reconstructor<kN>>(sc.length, options_for(Flaw::None, sc.layout));
    auto mesh = std::make_unique<TubeMesh<kN>>();
    Rng rng(1);
    std::array<Strain4, kN> eps{};
    sim->solve({{20, -60, 0}, {0, 0, 8}});
    sim->measure(rng, eps);
    rec->update(eps);
    mesh->update(rec->node_position(), rec->node_frame(), sc.layout.radius);
    std::FILE* f = std::fopen(path.c_str(), "w");
    if (!f) {
        std::perror(path.c_str());
        return 1;
    }
    for (const Vec3& v : mesh->vertex) std::fprintf(f, "v %.6f %.6f %.6f\n", v.x, v.y, v.z);
    for (std::size_t t = 0; t < mesh->index.size(); t += 3)
        std::fprintf(f, "f %d %d %d\n", mesh->index[t] + 1, mesh->index[t + 1] + 1, mesh->index[t + 2] + 1);
    std::fclose(f);
    std::printf("wrote %s: %d vertices, %d triangles\n", path.c_str(), TubeMesh<kN>::kVertices, TubeMesh<kN>::kTriangles);
    return 0;
}

}  // namespace geoedge
