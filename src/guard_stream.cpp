// Sensor guard on live streams (protocol and hypotheses: docs/SENSOR_GUARD.md, "Live streams", written before the full run).
//
//   build/guard_stream [output.md] [scale]
//
// Runs the viewer's own World (include/geoedge/viewer_world.hpp), the pipeline the dashboard shows, frame by frame, as the browser would:
//   A. healthy rods for a long time, under different loads, noise levels and damage: how often does the guard's statistic exceed the
//      experiment's threshold (7.8) and the viewer's (40), and how many alarm episodes (30 flagged frames in a row) would a user see?
//   B. a fault that starts in the middle of a stream (the case results/sensor_guard.md did not cover: there every fault was present from
//      the first frame): how many frames until it is flagged, until the culprit is named, and what the tip error does afterwards,
//      with the guard's onset restart on and off.
// scale multiplies the number of frames in A. Simulation only: the physics, the faults and the noise are all simulated.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "geoedge/viewer_world.hpp"

using namespace geoedge;
using namespace geoedge::viewer;

namespace {

double num(const std::string& s, const char* key) {
    const std::string k = std::string("\"") + key + "\":";
    const auto at = s.find(k);
    return at == std::string::npos ? NAN : std::atof(s.c_str() + at + k.size());
}
std::string str(const std::string& s, const char* key) {
    const std::string k = std::string("\"") + key + "\":\"";
    const auto at = s.find(k);
    if (at == std::string::npos) return "";
    const auto b = at + k.size();
    return s.substr(b, s.find('"', b) - b);
}
bool flag(const std::string& s) { return s.find("\"flag\":true") != std::string::npos; }

struct Report {
    std::ostringstream out;
    void line(const char* fmt, ...) __attribute__((format(printf, 2, 3))) {
        char buf[4096];
        va_list ap;
        va_start(ap, fmt);
        std::vsnprintf(buf, sizeof buf, fmt, ap);
        va_end(ap);
        out << buf << "\n";
        std::fputs(buf, stdout);
        std::fputc('\n', stdout);
    }
};

// ---------------------------------------------------------------- A: healthy streams
struct Condition {
    const char* name;
    const char* query;
};

struct Healthy {
    long frames = 0, above_t = 0, above_viewer = 0, episodes = 0, episodes_t = 0;
    std::vector<double> z;
};

Healthy run_healthy(const Condition& c, long frames, int starts) {
    Healthy h;
    for (int s = 0; s < starts; ++s) {
        World w;
        w.apply(parse_query(c.query, w.params));
        int run = 0, run_t = 0;
        for (long f = 0; f < frames; ++f) {
            const std::string j = w.step(37.0 * s + static_cast<double>(f) / 30.0);
            if (f < 10) continue;  // the memory is empty at first
            const double z = num(j, "z");
            h.z.push_back(z);
            ++h.frames;
            h.above_t += z > 7.8;
            h.above_viewer += flag(j);
            run = flag(j) ? run + 1 : 0;
            h.episodes += run == 30;
            run_t = z > 7.8 ? run_t + 1 : 0;
            h.episodes_t += run_t == 30;
        }
    }
    return h;
}

// ---------------------------------------------------------------- B: faults that start mid-stream
struct Fault {
    std::string name, query;
    std::string truth;  // hypothesis name the guard should arrive at
    bool visible = true;
    bool twin = false;  // offsets on the helices: a tie is the right answer
};

struct Onset {
    int first_flag = -1, first_named = -1;
    double tip_shown = 0, tip_other = 0;
    int restarts = 0;
};

Onset run_onset(const Fault& ft, bool restart, int pre, int post) {
    World w;
    w.set_onset_restart(restart);
    double t = 11.0;
    for (int f = 0; f < pre; ++f, t += 1.0 / 30) w.step(t);
    w.apply(parse_query(ft.query, w.params));
    Onset o;
    double shown = 0, other = 0;
    int n = 0;
    std::string j;
    for (int f = 0; f < post; ++f, t += 1.0 / 30) {
        j = w.step(t);
        if (o.first_flag < 0 && flag(j)) o.first_flag = f;
        const std::string st = str(j, "status"), best = str(j, "best"), second = str(j, "second");
        const bool named = (st == "identified" && best == ft.truth) || (st == "ambiguous" && (best == ft.truth || second == ft.truth));
        if (o.first_named < 0 && named) o.first_named = f;
        if (f >= 30 && f < 120) {
            shown += num(j, "tip_mm");
            other += num(j, "tip_alt_mm");
            ++n;
        }
    }
    o.tip_shown = shown / n;
    o.tip_other = other / n;
    o.restarts = static_cast<int>(num(j, "restarts"));
    return o;
}

std::vector<Fault> faults() {
    std::vector<Fault> v;
    char q[128], nm[64];
    for (int a = 0; a < 5; ++a)
        for (int b = a + 1; b < 5; ++b) {
            std::snprintf(q, sizeof q, "fault=1&fiber_a=%d&fiber_b=%d", a, b);
            std::snprintf(nm, sizeof nm, "fibers %d and %d swapped", a, b);
            v.push_back({nm, q, nm, !(a == 3 && b == 4), false});
        }
    for (int a = 0; a < 5; ++a) {
        std::snprintf(q, sizeof q, "fault=2&fiber_a=%d", a);
        std::snprintf(nm, sizeof nm, "fiber %d dead", a);
        v.push_back({nm, q, nm, true, false});
    }
    for (int a = 0; a < 5; ++a) {
        std::snprintf(q, sizeof q, "fault=3&fiber_a=%d&offset_ue=800", a);
        std::snprintf(nm, sizeof nm, "fiber %d offset", a);
        v.push_back({nm, q, nm, true, a >= 3});
    }
    for (int a = 0; a < 5; ++a) {
        std::snprintf(q, sizeof q, "fault=4&fiber_a=%d&gain_pct=-30", a);
        std::snprintf(nm, sizeof nm, "fiber %d gain", a);
        v.push_back({nm, q, nm, true, false});
    }
    return v;
}

}  // namespace

int main(int argc, char** argv) {
    const char* path = argc > 1 ? argv[1] : nullptr;
    const double scale = argc > 2 ? std::atof(argv[2]) : 1.0;
    Report R;
    R.line("# Sensor guard on live streams\n");
    R.line("Generated by `build/guard_stream`; do not edit by hand. Protocol and hypotheses are in docs/SENSOR_GUARD.md (\"Live streams\"). "
           "Everything here is simulated: the physics, the noise and the faults. The pipeline is the viewer's own `World`, stepped at 30 frames per "
           "second of simulated time, with the viewer's settings (guard threshold %.0f, noise floor %.0f microstrain).\n",
           kGuardAlarmZ, kGuardMinSigma * 1e6);

    // ---- A
    const long frames = std::max<long>(2000, static_cast<long>(6000 * scale));
    const int starts = 4;
    const std::vector<Condition> conds = {
        {"default: moving load, damage 30 % at 0.35 m, 5 microstrain", ""},
        {"moving load, healthy rod", "severity=0"},
        {"moving load, damage 50 % at 0.50 m", "severity=0.5&damage_pos=0.5"},
        {"moving load, damage 70 % at 0.50 m", "severity=0.7&damage_pos=0.5"},
        {"moving load, damage 50 % at 0.05 m (near the clamp)", "severity=0.5&damage_pos=0.05"},
        {"moving load, damage 50 % at 0.95 m (near the tip)", "severity=0.5&damage_pos=0.95"},
        {"steady 45 N, healthy", "autoload=0&force=45&direction=-90&severity=0"},
        {"steady 90 N, healthy", "autoload=0&force=90&direction=30&severity=0"},
        {"steady 60 N, damage 30 %", "autoload=0&force=60&direction=30"},
        {"steady 10 N, healthy", "autoload=0&force=10&direction=120&severity=0"},
        {"no load, healthy", "autoload=0&force=0&torque=0&severity=0"},
        {"noise 1 microstrain (the guard assumes 5)", "noise_ue=1"},
        {"noise 20 microstrain", "noise_ue=20"},
        {"noise 100 microstrain", "noise_ue=100"},
        {"temperature +250 microstrain on all fibers", "temp_ue=250"},
        {"self-weight 80 N/m (not modelled)", "weight=80"},
    };
    R.line("## A. Healthy rods, %ld frames from each of %d start times (%.0f minutes of simulated time per row)\n", frames, starts,
           static_cast<double>(frames) * starts / 30 / 60);
    R.line("Frames above 7.8 are what the experiment's threshold would flag; the viewer flags above %.0f. An episode is 30 flagged frames in "
           "a row (1 s), which is what the dashboard needs before it raises a sensor alarm. The start times differ, the noise sequence does "
           "not (the World's generator is seeded), so the rows are not independent samples.\n", kGuardAlarmZ);
    R.line("| condition | z p50 | z p99 | z max | frames > 7.8 | frames > viewer | alarm episodes at 7.8 | alarm episodes at viewer |");
    R.line("|---|---|---|---|---|---|---|---|");
    long moving_frames = 0, moving_flagged = 0, moving_eps = 0, default_t_flagged = 0, default_frames = 0;
    for (std::size_t i = 0; i < conds.size(); ++i) {
        Healthy h = run_healthy(conds[i], frames, starts);
        std::sort(h.z.begin(), h.z.end());
        auto q = [&](double p) { return h.z[std::min(h.z.size() - 1, static_cast<std::size_t>(p * static_cast<double>(h.z.size())))]; };
        R.line("| %s | %.1f | %.1f | %.1f | %.2f%% | %.2f%% | %ld | %ld |", conds[i].name, q(0.5), q(0.99), h.z.back(),
               100.0 * static_cast<double>(h.above_t) / static_cast<double>(h.frames),
               100.0 * static_cast<double>(h.above_viewer) / static_cast<double>(h.frames), h.episodes_t, h.episodes);
        if (i == 0) {
            default_t_flagged = h.above_t;
            default_frames = h.frames;
        }
        if (i <= 3) {  // moving load, damage up to 70 %
            moving_frames += h.frames;
            moving_flagged += h.above_viewer;
            moving_eps += h.episodes;
        }
    }
    R.line("");

    // ---- B
    const int pre = 120, post = 240;
    const std::vector<Fault> fl = faults();
    R.line("## B. A fault that starts mid-stream (frame %d), default scene: moving load, 30 %% damage at 0.35 m, 5 microstrain\n", pre);
    R.line("Frames are counted from the onset (30 frames = 1 s). \"named\": status is identified with the right culprit, or ambiguous with the "
           "right culprit as one of the two tied candidates. Tip error is the mean over frames 30 to 120 after the onset: the shown pipeline "
           "(guard acting) against the same data reconstructed raw.\n");
    R.line("| fault | visible to a consistency check | first flag | named (restart on) | named (restart off) | tip error guarded (mm) | tip error raw (mm) |");
    R.line("|---|---|---|---|---|---|---|");
    int vis = 0, named10 = 0, named10_off = 0, named100_off = 0, better = 0, cmp = 0, flagged10 = 0;
    for (const Fault& f : fl) {
        const Onset on = run_onset(f, true, pre, post), off = run_onset(f, false, pre, post);
        auto cell = [](int v) { char b[16]; std::snprintf(b, sizeof b, v < 0 ? "never" : "%d", v); return std::string(b); };
        R.line("| %s%s | %s | %s | %s | %s | %.2f | %.2f |", f.name.c_str(), f.twin ? " (tie expected)" : "", f.visible ? "yes" : "no",
               cell(on.first_flag).c_str(), cell(on.first_named).c_str(), cell(off.first_named).c_str(), on.tip_shown, on.tip_other);
        if (!f.visible) continue;
        ++vis;
        named10 += on.first_named >= 0 && on.first_named <= 10;
        flagged10 += on.first_flag >= 0 && on.first_flag <= 10;
        named10_off += off.first_named >= 0 && off.first_named <= 10;
        named100_off += off.first_named >= 0 && off.first_named <= 100;
        if (on.tip_other > 2.0) {
            ++cmp;
            better += on.tip_shown < on.tip_other;
        }
    }
    R.line("");
    R.line("## Verdicts (rules in docs/SENSOR_GUARD.md)\n");
    const double mov_rate = 100.0 * static_cast<double>(moving_flagged) / static_cast<double>(moving_frames);
    R.line("- **S1** (named within 10 frames of a mid-stream onset in at least 90%% of the visible faults, with the restart; fewer than 50%% "
           "within 100 frames without it): with restart %d of %d (%.0f%%); without it %d of %d within 10 frames and %d of %d within 100. **%s**",
           named10, vis, 100.0 * named10 / vis, named10_off, vis, named100_off, vis,
           (named10 >= 0.9 * vis && named100_off < 0.5 * vis) ? "supported" : "not supported");
    R.line("- **S2** (flagged within 10 frames in at least 90%% of visible faults; the guarded tip error is lower than the raw one in at least "
           "80%% of the faults where the raw error is above 2 mm): flagged %d of %d; guarded better in %d of %d. **%s**", flagged10, vis, better,
           cmp, (flagged10 >= 0.9 * vis && better >= 0.8 * cmp) ? "supported" : "not supported");
    R.line("- **S3** (healthy rods under a moving load, damage up to 70%%: at most 0.2%% of frames flagged at the viewer threshold and no alarm "
           "episode): %.2f%% of %ld frames flagged, %ld episodes. **%s**", mov_rate, moving_frames, moving_eps,
           (mov_rate <= 0.2 && moving_eps == 0) ? "supported" : "not supported");
    R.line("- **S4** (the experiment's threshold of 7.8 is not valid for a stream: at least 1%% of frames above it in the default scene): "
           "%.2f%% of %ld frames. **%s**", 100.0 * static_cast<double>(default_t_flagged) / static_cast<double>(default_frames), default_frames,
           (100.0 * static_cast<double>(default_t_flagged) / static_cast<double>(default_frames) >= 1.0) ? "supported" : "not supported");
    R.line("");
    if (path) {
        std::ofstream f(path);
        f << R.out.str();
    }
    return 0;
}
