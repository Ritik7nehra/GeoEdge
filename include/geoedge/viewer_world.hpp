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
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

#include "geoedge/cli.hpp"
#include "geoedge/experiment.hpp"

namespace geoedge::viewer {

inline constexpr double kDrawRadius = 0.024;  // rod drawn 3x thicker than it is
inline constexpr int kSides = 16;
inline constexpr int kHelixSamples = 6;  // per segment, so the drawn helix is smooth

struct Params {
    double autoload = 1, force = 45, direction = -90, torque = 3;
    double damage_pos = 0.35, severity = 0.30, noise_ue = 5, temp_ue = 0, weight = 0;
    double flaw = 0;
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

        // Only this block is "the pipeline"; it is what gets timed.
        const auto t0 = std::chrono::steady_clock::now();
        rec_->update(eps_);
        const Detection d = det_->update(*rec_);
        mesh_->update(rec_->node_position(), rec_->node_frame(), kDrawRadius);
        const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();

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
        char buf[512];
        std::snprintf(buf, sizeof buf,
                      "\"tip_mm\":%.3f,\"rms_mm\":%.3f,\"ang_deg\":%.3f,\"latency_us\":%.1f,\"solved\":%s,"
                      "\"found\":%s,\"found_pos\":%.4f,\"found_loss\":%.3f,\"damage_pos\":%.3f,\"severity\":%.2f,"
                      "\"load\":[%.1f,%.1f,%.2f]}",
                      e.tip_mm, e.rms_mm, e.tip_angle_deg, us, solved ? "true" : "false", d.found ? "true" : "false",
                      d.position, d.loss, params.damage_pos, params.severity, load.force.x, load.force.y, load.moment.z);
        return s + buf;
    }

private:
    void rebuild() {
        const Scene sc;
        rec_ = std::make_unique<Reconstructor<kN>>(sc.length,
                                                  options_for(static_cast<Flaw>(static_cast<int>(params.flaw)), sc.layout));
        DetectorConfig cfg;
        cfg.noise_sigma = std::max(params.noise_ue * 1e-6, 1e-6);
        det_ = std::make_unique<DamageDetector<kN>>(sc.stiffness, cfg);
        det_->prepare(*rec_);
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
    std::array<Strain4, kN> eps_{};
    Rng rng_{1};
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
    p.flaw = std::floor(p.flaw);
    return p;
}

}  // namespace geoedge::viewer
