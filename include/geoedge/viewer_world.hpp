// The simulation behind the live 3D viewer: a rod with a movable load and damage, reconstructed and scanned by the
// real GeoEdge code, one JSON frame per call to World::step. Shared by the local server (src/server.cpp) and the
// WebAssembly build that runs in the browser (src/wasm_viewer.cpp), so both show the same thing.
// Heap use is fine here: this is not the per-frame pipeline, it only reports what the pipeline computed.
#pragma once
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

#include "geoedge/cli.hpp"
#include "geoedge/experiment.hpp"
#include "geoedge/sensorguard.hpp"

namespace geoedge::viewer {

inline constexpr double kDrawRadius = 0.024;  // rod drawn 3x thicker than it is
inline constexpr int kSides = 16;
inline constexpr int kHelixSamples = 6;  // per segment, so the drawn helix is smooth

// The sensor guard's alarm threshold and noise floor for a continuous stream. The experiment's threshold (7.8, the 99th percentile of the
// largest statistic over 400 healthy 40-frame runs at 5 microstrain, results/sensor_guard.md) does not hold for a live stream: the
// residual the straight-gauge model leaves grows with the strain, so at a steady 90 N the statistic sits around 22 to 28 on a healthy rod,
// and below 5 microstrain of noise it is in the hundreds. So the viewer uses 40 and never assumes less than 5 microstrain of noise.
// Measured in results/guard_stream.md. The price is sensitivity: in single runs of the default scene an offset of 25 microstrain or a gain error
// of 2 % was flagged within 10 frames, an offset of 10 microstrain only after about 170 frames and in a third of the frames.
inline constexpr double kGuardAlarmZ = 40.0;
inline constexpr double kGuardMinSigma = 5e-6;

struct Params {
    double autoload = 1, force = 45, direction = -90, torque = 3;
    double damage_pos = 0.35, severity = 0.30, noise_ue = 5, temp_ue = 0, weight = 0;
    double flaw = 0;
    // A sensor fault injected into the five fiber readings (the guard's own test cases), and whether the guard's diagnosis is acted on.
    double fault = 0;                      // 0 none, 1 two fibers swapped, 2 fiber dead, 3 fiber offset, 4 fiber gain error
    double fiber_a = 0, fiber_b = 1;       // 0-2 straight, 3 helix, 4 the extra (opposite-handed) helix; b only for a swap
    double offset_ue = 800, gain_pct = -30;
    double guard = 1;                      // 1: reconstruct from the cleaned readings; 0: from the raw ones (the guard still reports)
};

struct Field {
    const char* name;
    double Params::*member;
    double lo, hi;
};
inline constexpr Field kFields[] = {
    {"autoload", &Params::autoload, 0, 1},       {"force", &Params::force, 0, 90},
    {"direction", &Params::direction, -180, 180}, {"torque", &Params::torque, -20, 20},
    {"damage_pos", &Params::damage_pos, 0.02, 0.98}, {"severity", &Params::severity, 0, 0.7},
    {"noise_ue", &Params::noise_ue, 0, 300},     {"temp_ue", &Params::temp_ue, -300, 300},
    {"weight", &Params::weight, 0, 100},         {"flaw", &Params::flaw, 0, static_cast<int>(Flaw::Count) - 1},
    {"fault", &Params::fault, 0, 4},             {"fiber_a", &Params::fiber_a, 0, 4},
    {"fiber_b", &Params::fiber_b, 0, 4},         {"offset_ue", &Params::offset_ue, -2000, 2000},
    {"gain_pct", &Params::gain_pct, -60, 60},    {"guard", &Params::guard, 0, 1},
};

inline void append(std::string& s, const char* key, const std::vector<double>& v, int decimals) {
    s += '"';
    s += key;
    s += "\":[";
    char buf[32];
    for (std::size_t i = 0; i < v.size(); ++i) {
        std::snprintf(buf, sizeof buf, "%s%.*f", i ? "," : "", decimals, v[i]);
        s += buf;
    }
    s += "],";
}

inline void push(std::vector<double>& v, const Vec3& p, double scale) {
    v.push_back(p.x * scale);
    v.push_back(p.y * scale);
    v.push_back(p.z * scale);
}

class World {
public:
    World() { rebuild(); }

    Params params;

    // For experiments: turn the guard's onset restart off (guard.hpp, GuardConfig::onset_sections) to measure what it buys.
    void set_onset_restart(bool on) {
        onset_restart_ = on;
        rebuild();
    }

    // Call after params change.
    void apply(const Params& next) {
        const bool new_model = next.flaw != params.flaw || next.noise_ue != params.noise_ue;
        const bool new_damage = next.damage_pos != params.damage_pos || next.severity != params.severity ||
                                next.temp_ue != params.temp_ue || next.weight != params.weight;
        params = next;
        if (new_model) rebuild();
        else if (new_damage) det_->reset();
    }

    std::string mesh_json() const {
        std::string s = "{\"segments\":" + std::to_string(kN) + ",\"sides\":" + std::to_string(kSides) + ",\"index\":[";
        for (std::size_t i = 0; i < mesh_->index.size(); ++i) s += (i ? "," : "") + std::to_string(mesh_->index[i]);
        return s + "]}";
    }

    std::string step(double t) {
        Scene& sc = sim_->scene();
        sc.damage = {params.damage_pos, 0.08, params.severity};
        sc.noise_sigma = params.noise_ue * 1e-6;
        sc.temperature = params.temp_ue * 1e-6;
        sc.self_weight = params.weight;

        Load load;
        if (params.autoload >= 0.5) {
            load = moving_load(t);
        } else {
            const double a = params.direction * kPi / 180;
            load = {{params.force * std::cos(a), params.force * std::sin(a), 0}, {0, 0, params.torque}};
        }
        const bool solved = sim_->solve(load) >= 0;
        if (!solved) sim_->reset();
        sim_->measure(rng_, eps_);
        sim_->measure_extra(rng5_, extra_truth_, e5_);
        for (int k = 0; k < kN; ++k) {
            Strain5& y = y_[static_cast<std::size_t>(k)];
            for (std::size_t i = 0; i < 4; ++i) y[i] = eps_[static_cast<std::size_t>(k)][i];
            y[4] = e5_[static_cast<std::size_t>(k)];
        }
        const SensorFault fault = current_fault();
        inject_fault<kN>(y_, fault, sim_->scene().length, std::max(params.noise_ue * 1e-6, 1e-6), frng_);
        for (int k = 0; k < kN; ++k)
            for (std::size_t i = 0; i < 4; ++i) raw_[static_cast<std::size_t>(k)][i] = y_[static_cast<std::size_t>(k)][i];

        // The guard looks at all five readings and says what it thinks is wrong; cleaning applies that diagnosis.
        const auto tg = std::chrono::steady_clock::now();
        const Assessment g = guard_->update(y_);
        guard_->clean(y_, g, clean_);
        const double guard_us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - tg).count();

        // Only this block is "the pipeline"; it is what gets timed. rec_ is what the page shows; rec_alt_ is the other choice,
        // reconstructed only to report how far its tip is off.
        const bool use_clean = params.guard >= 0.5;
        const auto t0 = std::chrono::steady_clock::now();
        rec_->update(use_clean ? clean_ : raw_);
        const Detection d = det_->update(*rec_);
        mesh_->update(rec_->node_position(), rec_->node_frame(), kDrawRadius);
        const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
        rec_alt_->update(use_clean ? raw_ : clean_);
        const double tip_alt = shape_errors(*sim_, *rec_alt_).tip_mm;
        ++seq_;

        const Errors e = shape_errors(*sim_, *rec_);
        std::vector<double> verts, truth, nodes, fibers, helix, loss, strain;
        for (const Vec3& v : mesh_->vertex) push(verts, v, 1000);
        for (int k = 0; k <= kN; ++k) {
            push(truth, sim_->node_position(k), 1000);
            push(nodes, rec_->node_position()[static_cast<std::size_t>(k)], 1000);
        }
        draw_fibers(fibers, helix);
        for (double v : det_->loss_profile()) loss.push_back(v);
        for (std::size_t f = 0; f < kFibers; ++f)
            for (std::size_t k = 0; k < kN; ++k) strain.push_back(eps_[k][f] * 1e6);

        std::string s = "{";
        append(s, "verts", verts, 1);
        append(s, "truth", truth, 1);
        append(s, "nodes", nodes, 1);
        append(s, "fibers", fibers, 1);
        append(s, "helix", helix, 1);
        append(s, "loss", loss, 3);
        append(s, "strain", strain, 0);
        char buf[1024];
        std::snprintf(buf, sizeof buf,
                      "\"tip_mm\":%.3f,\"rms_mm\":%.3f,\"ang_deg\":%.3f,\"latency_us\":%.1f,\"solved\":%s,"
                      "\"found\":%s,\"found_pos\":%.4f,\"found_loss\":%.3f,\"damage_pos\":%.3f,\"severity\":%.2f,"
                      "\"load\":[%.1f,%.1f,%.2f],\"t\":%.3f,\"seq\":%llu,\"tip_alt_mm\":%.3f,\"guard_us\":%.1f,",
                      e.tip_mm, e.rms_mm, e.tip_angle_deg, us, solved ? "true" : "false", d.found ? "true" : "false",
                      d.position, d.loss, params.damage_pos, params.severity, load.force.x, load.force.y, load.moment.z, t,
                      static_cast<unsigned long long>(seq_), tip_alt, guard_us);
        s += buf;
        s += guard_json(g, fault);
        return s + "}";
    }

private:
    void rebuild() {
        const Scene sc;
        const ReconstructOptions opt = options_for(static_cast<Flaw>(static_cast<int>(params.flaw)), sc.layout);
        rec_ = std::make_unique<Reconstructor<kN>>(sc.length, opt);
        rec_alt_ = std::make_unique<Reconstructor<kN>>(sc.length, opt);
        DetectorConfig cfg;
        cfg.noise_sigma = std::max(params.noise_ue * 1e-6, 1e-6);
        det_ = std::make_unique<DamageDetector<kN>>(sc.stiffness, cfg);
        det_->prepare(*rec_);
        // The guard believes the same layout the reconstruction does, so a layout error shows up as inconsistency it cannot explain.
        ExtraFiber believed;
        if (static_cast<Flaw>(static_cast<int>(params.flaw)) == Flaw::Clocking) believed.theta0 += 10.0 * kPi / 180.0;
        GuardConfig g;
        g.noise_sigma = std::max(cfg.noise_sigma, kGuardMinSigma);
        g.alarm_z = g.fit_z = kGuardAlarmZ;
        if (!onset_restart_) g.onset_sections = 0;
        guard_ = std::make_unique<SensorGuard<kN>>(opt.layout, believed, sc.length, g);
    }

    SensorFault current_fault() const {
        SensorFault f;
        const int a = static_cast<int>(params.fiber_a), b = static_cast<int>(params.fiber_b);
        f.a = a;
        f.b = b;
        switch (static_cast<int>(params.fault)) {
            case 1: if (a != b) f.kind = FaultKind::Swap; break;  // a fiber "swapped" with itself is no fault
            case 2: f.kind = FaultKind::Dead; break;
            case 3: f.kind = FaultKind::Offset; f.value = params.offset_ue * 1e-6; break;
            case 4: f.kind = FaultKind::Gain; f.value = 1.0 + params.gain_pct / 100.0; break;
            default: break;
        }
        return f;
    }

    static const char* kind_word(HypKind k) {
        switch (k) {
            case HypKind::Dead: return "dead";
            case HypKind::Offset: return "offset";
            case HypKind::Gain: return "gain";
            case HypKind::Swap: return "swap";
            default: return "healthy";
        }
    }

    // The guard's verdict and what was injected, as a JSON fragment (no leading or trailing comma). Names come from fixed tables.
    std::string guard_json(const Assessment& g, const SensorFault& f) const {
        static const char* status[] = {"healthy", "identified", "ambiguous", "unexplained"};
        const Hypothesis best = hypothesis(g.best), second = hypothesis(g.second);
        const int truth = true_hypothesis(f);
        const char* note = "";
        if (f.kind == FaultKind::Swap && !guard_->swap_visible(f.a, f.b))
            note = "invisible by construction: the two helices carry the same twist information, so no consistency check can see this swap";
        else if (f.kind == FaultKind::Offset && f.a >= 3)
            note = "an offset on one helix looks identical to the same offset on the other: expect a tie";
        char desc[96] = "none";
        if (f.kind == FaultKind::Offset) std::snprintf(desc, sizeof desc, "fiber %d offset by %+.0f microstrain", f.a, f.value * 1e6);
        else if (f.kind == FaultKind::Gain) std::snprintf(desc, sizeof desc, "fiber %d gain x%.2f", f.a, f.value);
        else if (f.kind != FaultKind::None) std::snprintf(desc, sizeof desc, "%s", hypothesis_name(truth));
        char buf[1024];
        std::snprintf(buf, sizeof buf,
                      "\"guard\":{\"on\":%s,\"alarm_z\":%.0f,\"status\":\"%s\",\"flag\":%s,\"z\":%.2f,\"confidence\":%.3f,\"fit_z\":%.2f,"
                      "\"frames\":%d,\"restarts\":%d,\"masked\":%d,\"best\":\"%s\",\"best_kind\":\"%s\",\"best_a\":%d,\"best_b\":%d,"
                      "\"second\":\"%s\",\"second_kind\":\"%s\",\"second_a\":%d,\"second_b\":%d,\"second_confidence\":%.3f},"
                      "\"fault\":{\"kind\":%d,\"description\":\"%s\",\"truth_hypothesis\":\"%s\",\"note\":\"%s\"}",
                      params.guard >= 0.5 ? "true" : "false", kGuardAlarmZ, status[static_cast<int>(g.status)], g.flag ? "true" : "false", g.z,
                      g.confidence, g.fit_z, g.frames, guard_->restarts(), g.masked, hypothesis_name(g.best), kind_word(best.kind), best.a, best.b,
                      hypothesis_name(g.second), kind_word(second.kind), second.a, second.b, g.second_confidence,
                      static_cast<int>(f.kind), desc, f.kind == FaultKind::None ? "healthy" : hypothesis_name(truth), note);
        return buf;
    }

    // Fiber paths on the drawn surface, following the reconstructed frames.
    void draw_fibers(std::vector<double>& straight, std::vector<double>& helix) const {
        const FiberLayout f = sim_->scene().layout;
        const double r = kDrawRadius * 1.04, h = rec_->segment_length();
        for (std::size_t i = 0; i < 3; ++i)
            for (std::size_t k = 0; k <= kN; ++k)
                push(straight,
                     rec_->node_position()[k] +
                         rec_->node_frame()[k] * Vec3{r * std::cos(f.theta[i]), r * std::sin(f.theta[i]), 0},
                     1000);
        for (std::size_t k = 0; k < kN; ++k) {
            const Mat3& R = rec_->node_frame()[k];
            const Vec3 phi = rec_->curvature()[k] * h;
            for (int j = 0; j < kHelixSamples; ++j) {
                const double t = static_cast<double>(j) / kHelixSamples;
                const Vec3 p = rec_->node_position()[k] + (R * (left_jacobian(phi * t) * Vec3{0, 0, 1})) * (h * t);
                const double a = f.helix_theta0 + f.helix_rate * (static_cast<double>(k) + t) * h;
                push(helix, p + (R * exp_so3(phi * t)) * Vec3{r * std::cos(a), r * std::sin(a), 0}, 1000);
            }
        }
    }

    std::unique_ptr<BeamSim<kN>> sim_ = std::make_unique<BeamSim<kN>>(Scene{});
    std::unique_ptr<Reconstructor<kN>> rec_;
    std::unique_ptr<DamageDetector<kN>> det_;
    std::unique_ptr<TubeMesh<kN, kSides>> mesh_ = std::make_unique<TubeMesh<kN, kSides>>();
    std::unique_ptr<Reconstructor<kN>> rec_alt_;
    std::unique_ptr<SensorGuard<kN>> guard_;
    std::array<Strain4, kN> eps_{}, raw_{}, clean_{};
    std::array<Strain5, kN> y_{};
    std::array<double, kN> e5_{};
    ExtraFiber extra_truth_;
    std::uint64_t seq_ = 0;
    bool onset_restart_ = true;
    Rng rng_{1}, rng5_{2}, frng_{3};
};

// Applies "k=v&k=v" to `p`: unknown keys and non-numbers are ignored, values are clamped to the field's range.
inline Params parse_query(const std::string& query, Params p) {
    std::size_t at = 0;
    while (at < query.size()) {
        std::size_t end = query.find('&', at);
        if (end == std::string::npos) end = query.size();
        const std::string pair = query.substr(at, end - at);
        const std::size_t eq = pair.find('=');
        if (eq != std::string::npos) {
            const std::string key = pair.substr(0, eq), val = pair.substr(eq + 1);
            char* stop = nullptr;
            const double v = std::strtod(val.c_str(), &stop);
            if (stop != val.c_str() && *stop == '\0' && std::isfinite(v))
                for (const Field& f : kFields)
                    if (key == f.name) p.*(f.member) = std::clamp(v, f.lo, f.hi);
        }
        at = end + 1;
    }
    for (double* whole : {&p.flaw, &p.fault, &p.fiber_a, &p.fiber_b}) *whole = std::floor(*whole);
    return p;
}

}  // namespace geoedge::viewer
