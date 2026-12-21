// aero: the drone arm and the tapered swept wing (simulation only).
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "geoedge/cli.hpp"
#include "geoedge/experiment.hpp"
#include "geoedge/report.hpp"

namespace geoedge {
namespace {

struct Tally {
    int trials = 0, found = 0;
    std::vector<double> err_mm, loss;
};

// Random damage position and random load history. severity 0 = healthy (any detection is false).
Tally trials(Platform p, double severity, int count, std::uint64_t seed, int frames, const Stiffness* believed = nullptr) {
    Rng rng(seed);
    Tally t;
    for (int i = 0; i < count; ++i) {
        p.scene.damage.severity = severity;
        p.scene.damage.width = 0.08 * p.scene.length;
        p.scene.damage.position = p.scene.length * rng.uniform(p.damage_lo, p.damage_hi);
        const PlatformRun r =
            run_platform(p, Flaw::None, frames, seed * 7919 + static_cast<std::uint64_t>(i), rng.uniform(0, 60), believed);
        ++t.trials;
        if (r.detection.found) {
            ++t.found;
            t.err_mm.push_back(1000 * std::abs(r.detection.position - p.scene.damage.position));
            t.loss.push_back(r.detection.loss);
        }
    }
    return t;
}

int frames_for(const Platform& p) { return p.kind == Aircraft::Arm ? 300 : 150; }

void flaw_table(Report& rep, Platform p) {
    p.scene.damage = {0.4 * p.scene.length, 0.08 * p.scene.length, 0.30};
    const int seeds = 5, frames = frames_for(p);
    rep.line("| reconstruction believes | tip error mm | shape RMS mm | tip angle deg | damage found | median location error mm | false alarms on healthy |");
    rep.line("|---|---|---|---|---|---|---|");
    for (int f = 0; f < static_cast<int>(Flaw::Count); ++f) {
        Errors mean;
        int found = 0, fa = 0;
        std::vector<double> err;
        for (int s = 0; s < seeds; ++s) {
            Platform d = p;
            const PlatformRun r = run_platform(d, static_cast<Flaw>(f), frames, 100 + static_cast<std::uint64_t>(s), 3.0 * s);
            mean.tip_mm += r.mean.tip_mm / seeds;
            mean.rms_mm += r.mean.rms_mm / seeds;
            mean.tip_angle_deg += r.mean.tip_angle_deg / seeds;
            if (r.detection.found) {
                ++found;
                err.push_back(1000 * std::abs(r.detection.position - d.scene.damage.position));
            }
            d.scene.damage.severity = 0;
            if (run_platform(d, static_cast<Flaw>(f), frames, 200 + static_cast<std::uint64_t>(s), 3.0 * s).detection.found) ++fa;
        }
        rep.line("| %s | %.2f | %.2f | %.2f | %d/%d | %.1f | %d/%d |", kFlawNames[static_cast<std::size_t>(f)], mean.tip_mm,
                 mean.rms_mm, mean.tip_angle_deg, found, seeds, median(err), fa, seeds);
    }
}

void sweep_table(Report& rep, Platform p, int count) {
    const int frames = frames_for(p);
    rep.line("| noise microstrain | healthy: false alarms | 8%% loss | 12%% loss | 20%% loss | 40%% loss |");
    rep.line("|---|---|---|---|---|---|");
    for (double noise : {5.0, 25.0, 100.0}) {
        p.scene.noise_sigma = noise * 1e-6;
        p.detector.noise_sigma = noise * 1e-6;
        const Tally h = trials(p, 0.0, count, 1, frames);
        char row[256];
        int n = std::snprintf(row, sizeof row, "| %.0f | %d/%d |", noise, h.found, h.trials);
        for (double sev : {0.08, 0.12, 0.20, 0.40}) {
            const Tally d = trials(p, sev, count, 2, frames);
            n += std::snprintf(row + n, sizeof row - static_cast<std::size_t>(n), " %d/%d (%.0f mm) |", d.found, d.trials,
                               median(d.err_mm));
        }
        rep.line("%s", row);
    }
}

}  // namespace

int cmd_aero(const std::string& out_dir) {
    Report rep(out_dir + "/aero.md");
    rep.line("# Drone arm and tapered swept wing (simulation)");
    rep.line("%s", "");
    rep.line("All numbers come from a simulated beam with simulated fiber readings. Nothing here is a flight or lab measurement.");
    rep.line("%s", "");
    for (Aircraft a : {Aircraft::Arm, Aircraft::Wing}) {
        const Platform p = make_platform(a);
        rep.line("## %s", p.name);
        rep.line("%s", "");
        const Stiffness& k = p.scene.stiffness;
        rep.line("- length %.2f m, root EI %.1f N m^2, root GJ %.1f N m^2, EI tip/root %.2f, bend-twist coupling %.2f", p.scene.length,
                 k.EI, k.GJ, k.taper_EI, k.coupling);
        rep.line("- frame rate %.0f Hz, strain noise %.0f microstrain per gauge", 1.0 / p.frame_period, p.scene.noise_sigma * 1e6);
        if (a == Aircraft::Arm) {
            const double f1 = first_mode_hz(k.EI, p.scene.length, p.mass_per_length, p.tip_mass);
            rep.line("- first bending mode %.0f Hz (Rayleigh estimate); motor imbalance at %.0f Hz is applied as a force scaled by the mode's amplification factor",
                     f1, p.motor_hz);
        } else {
            rep.line("- elliptical lift, peak %.1f N/m at 1 g, load factor from manoeuvres and 1-cosine gusts; aileron torque about the spar", p.lift_peak);
        }
        rep.line("%s", "");
        rep.line("### Geometry errors (5 runs each; 30%% stiffness loss at 40%% span)");
        rep.line("%s", "");
        flaw_table(rep, p);
        rep.line("%s", "");
        rep.line("### Damage detection: how many of 20 random-position trials were found (median location error)");
        rep.line("%s", "");
        sweep_table(rep, p, 20);
        rep.line("%s", "");
    }

    // The stated limit of the wing detector: it must be told the stiffness profile.
    rep.line("## Limit: the detector must know the stiffness profile");
    rep.line("%s", "");
    rep.line("Wing, 5 microstrain noise. The simulated wing is tapered with bend-twist coupling; the detector is told something different.");
    rep.line("%s", "");
    rep.line("| detector believes | healthy wing: false alarms | 30%% loss: found |");
    rep.line("|---|---|---|");
    const Platform w = wing_platform();
    struct Belief {
        const char* name;
        Stiffness k;
        bool distributed;
    };
    Stiffness uniform = w.scene.stiffness;
    uniform.taper_EI = uniform.taper_GJ = 1.0;
    uniform.coupling = 0.0;
    Stiffness taper_off = w.scene.stiffness;
    taper_off.taper_EI *= 1.15;
    Stiffness no_coupling = w.scene.stiffness;
    no_coupling.coupling = 0.0;
    const Belief beliefs[] = {{"the true profile", w.scene.stiffness, true},
                              {"true profile, but no distributed-load model", w.scene.stiffness, false},
                              {"EI taper 15% off", taper_off, true},
                              {"no bend-twist coupling", no_coupling, true},
                              {"uniform stiffness", uniform, true}};
    for (const Belief& b : beliefs) {
        Platform pw = w;
        pw.detector.distributed_load = b.distributed;
        const Tally h = trials(pw, 0.0, 20, 3, 150, &b.k);
        const Tally d = trials(pw, 0.30, 20, 4, 150, &b.k);
        rep.line("| %s | %d/%d | %d/%d |", b.name, h.found, h.trials, d.found, d.trials);
    }
    return 0;
}

}  // namespace geoedge
