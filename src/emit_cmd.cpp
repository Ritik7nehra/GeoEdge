// emit: one simulated device writes telemetry messages (JSON lines) to stdout.
//
//   geoedge emit [--device ID] [--platform arm|wing] [--loss F] [--pos F] [--seed N] [--period S] [--burst N]
//                [--messages N] [--t0 UNIX_MS] [--realtime]
//
// This is the device side of the cloud layer: the fleet simulator (cloud/fleet/fleet.py) starts one of these per virtual
// device and forwards each line to MQTT (AWS IoT Core) or to a file.
//
// Every message covers one burst of `burst` sensor frames (default 20 frames = 40 ms at 500 Hz) processed by the same
// reconstruction and damage detection as the edge pipeline; messages are `period` simulated seconds apart (default 1 s).
// The detector's memory carries over from burst to burst, but the frames in between are not simulated: this is burst
// sampling, chosen so that a laptop can run dozens of devices. With --realtime the process sleeps so that messages are
// also `period` seconds apart on the wall clock; without it messages come as fast as they can be computed and only their
// timestamps are spaced (useful for filling a data lake).
//
// Message fields: device_id, ts (Unix ms), seq, platform, fw, schema_version, tip_mm[x,y,z], force_n[3], moment_nm[3],
// damage_found, damage_pos_m, damage_loss, damage_z, status ("ok" or "alert"), and only when the solver did not converge,
// warn. The Glue table in cloud/terraform/lake.tf must list the same fields (cloud/tests/test_contract.py checks it);
// change schema_version when a field is removed, renamed or changes meaning.
// Simulation only: the "device" has no sensors, and `loss`/`pos` set the simulated damage the detector must find.
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <thread>

#include "geoedge/aero.hpp"
#include "geoedge/cli.hpp"
#include "geoedge/experiment.hpp"

namespace geoedge {
namespace {

struct EmitArgs {
    std::string device = "device-001";
    std::string platform = "arm";
    double loss = 0.0;
    double pos = 0.45;  // fraction of the length
    std::uint64_t seed = 1;
    double period = 1.0;
    int burst = 20;
    long long messages = 10;  // 0 = until stopped
    long long t0_ms = -1;     // -1: now
    bool realtime = false;
};

bool parse(int argc, char** argv, EmitArgs& a) {
    for (int i = 2; i < argc; ++i) {
        const std::string k = argv[i];
        auto next = [&](const char* name) -> const char* {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "emit: %s needs a value\n", name);
                return nullptr;
            }
            return argv[++i];
        };
        const char* v = nullptr;
        if (k == "--realtime") {
            a.realtime = true;
        } else if (k == "--device" && (v = next("--device"))) {
            a.device = v;
        } else if (k == "--platform" && (v = next("--platform"))) {
            a.platform = v;
        } else if (k == "--loss" && (v = next("--loss"))) {
            a.loss = std::atof(v);
        } else if (k == "--pos" && (v = next("--pos"))) {
            a.pos = std::atof(v);
        } else if (k == "--seed" && (v = next("--seed"))) {
            a.seed = std::strtoull(v, nullptr, 10);
        } else if (k == "--period" && (v = next("--period"))) {
            a.period = std::atof(v);
        } else if (k == "--burst" && (v = next("--burst"))) {
            a.burst = std::atoi(v);
        } else if (k == "--messages" && (v = next("--messages"))) {
            a.messages = std::atoll(v);
        } else if (k == "--t0" && (v = next("--t0"))) {
            a.t0_ms = std::atoll(v);
        } else {
            std::fprintf(stderr, "emit: unknown or incomplete option %s\n", k.c_str());
            return false;
        }
        if (!v && k != "--realtime") return false;
    }
    if (a.platform != "arm" && a.platform != "wing") {
        std::fputs("emit: --platform must be arm or wing\n", stderr);
        return false;
    }
    if (a.loss < 0 || a.loss > 0.9 || a.pos < 0.05 || a.pos > 0.95 || a.period <= 0 || a.burst < 1 || a.burst > 500 || a.messages < 0) {
        std::fputs("emit: value out of range (loss 0..0.9, pos 0.05..0.95, period > 0, burst 1..500, messages >= 0)\n", stderr);
        return false;
    }
    // The device id ends up inside a JSON string and an MQTT topic: allow only plain characters.
    if (a.device.empty()) {
        std::fputs("emit: --device must not be empty\n", stderr);
        return false;
    }
    for (char c : a.device) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
        if (!ok || a.device.size() > 64) {
            std::fputs("emit: --device may contain only letters, digits, - and _ (at most 64 characters)\n", stderr);
            return false;
        }
    }
    return true;
}

}  // namespace

int cmd_emit(int argc, char** argv) {
    EmitArgs a;
    if (!parse(argc, argv, a)) return 2;
    Platform pl = a.platform == "arm" ? arm_platform() : wing_platform();
    if (a.loss > 0) pl.scene.damage = {a.pos * pl.scene.length, 0.08 * pl.scene.length, a.loss};
    auto sim = std::make_unique<BeamSim<kN>>(pl.scene);
    auto rec = std::make_unique<Reconstructor<kN>>(pl.scene.length, options_for(Flaw::None, pl.scene.layout));
    auto det = std::make_unique<DamageDetector<kN>>(pl.scene.stiffness, pl.detector);
    det->prepare(*rec);
    Rng rng(a.seed);
    std::array<Strain4, kN> eps{};
    const long long t0 = a.t0_ms >= 0 ? a.t0_ms
                                      : std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    const auto wall0 = std::chrono::steady_clock::now();
    double t_sim = 0;
    for (long long m = 0; a.messages == 0 || m < a.messages; ++m) {
        Detection d;
        Load load;
        bool solved = true;
        for (int f = 0; f < a.burst; ++f) {
            load = platform_load(pl, t_sim + f * pl.frame_period);
            if (sim->solve(load) < 0) solved = false;
            sim->measure(rng, eps);
            rec->update(eps);
            d = det->update(*rec);
        }
        const Vec3 tip = rec->node_position()[kN];
        const Vec3 F = det->fitted_force(), M = det->fitted_moment();
        const long long ts = t0 + static_cast<long long>(t_sim * 1000.0 + 0.5);
        std::printf(
            "{\"device_id\":\"%s\",\"ts\":%lld,\"seq\":%lld,\"platform\":\"%s\",\"fw\":\"geoedge-0.3\",\"schema_version\":1,"
            "\"tip_mm\":[%.3f,%.3f,%.3f],\"force_n\":[%.4f,%.4f,%.4f],\"moment_nm\":[%.5f,%.5f,%.5f],"
            "\"damage_found\":%s,\"damage_pos_m\":%.4f,\"damage_loss\":%.4f,\"damage_z\":%.2f,\"status\":\"%s\"%s}\n",
            a.device.c_str(), ts, m, a.platform.c_str(), 1000 * tip.x, 1000 * tip.y, 1000 * tip.z, F.x, F.y, F.z, M.x, M.y, M.z,
            d.found ? "true" : "false", d.found ? d.position : 0.0, d.found ? d.loss : 0.0, d.z, d.found ? "alert" : "ok",
            solved ? "" : ",\"warn\":\"solver_not_converged\"");
        std::fflush(stdout);
        t_sim += a.period;
        if (a.realtime) std::this_thread::sleep_until(wall0 + std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(t_sim)));
    }
    return 0;
}

}  // namespace geoedge
