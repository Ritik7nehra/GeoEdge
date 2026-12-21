#include <cstdio>
#include <cstdlib>
#include <string>

#include "geoedge/cli.hpp"

static int usage() {
    std::puts(
        "geoedge <command>\n"
        "  serve [port]      live 3D viewer at http://127.0.0.1:8080\n"
        "  compare           how each geometry error changes shape and damage results\n"
        "  sweep             when damage detection works and when it fails\n"
        "  aero              drone arm and tapered swept wing experiments\n"
        "  loadkf            tip-pose error bars and a Kalman filter on the applied load\n"
        "  pipeline [s] [model]  two-thread streaming pipeline: latency and jitter\n"
        "  emit [options]    one simulated device writing JSON telemetry lines (see src/emit_cmd.cpp)\n"
        "  fatigue ...       simulated damage growth over many flights (for ml/remaining_life.py)\n"
        "  nn ...            run the exported network on a dataset in float32 and int8, and time it\n"
        "  dataset ...       simulated runs for training learned detectors (see src/dataset.cpp)\n"
        "  bench             latency, allocations, memory, memory layout\n"
        "  record [frames]   write simulated strain readings (CSV) to stdout\n"
        "  stream            read strain CSV on stdin, write tip position and damage\n"
        "  export [file]     save the reconstructed mesh as an OBJ file\n"
        "compare, sweep and bench also save their tables under results/");
    return 2;
}

int main(int argc, char** argv) {
    if (argc < 2) return usage();
    const std::string cmd = argv[1];
    const std::string arg = argc > 2 ? argv[2] : "";
    using namespace geoedge;
    if (cmd == "serve") return cmd_serve(arg.empty() ? 8080 : std::atoi(arg.c_str()), argv[0]);
    if (cmd == "compare") return cmd_compare("results");
    if (cmd == "loadkf") return cmd_loadkf("results");
    if (cmd == "emit") return cmd_emit(argc, argv);
    if (cmd == "pipeline") return cmd_pipeline(argc, argv, "results");
    if (cmd == "fatigue") return cmd_fatigue(argc, argv);
    if (cmd == "nn") return cmd_nn(argc, argv);
    if (cmd == "dataset") return cmd_dataset(argc, argv);
    if (cmd == "aero") return cmd_aero("results");
    if (cmd == "sweep") return cmd_sweep("results");
    if (cmd == "bench") return cmd_bench("results");
    if (cmd == "record") return cmd_record(arg.empty() ? 90 : std::atoi(arg.c_str()));
    if (cmd == "stream") return cmd_stream();
    if (cmd == "export") return cmd_export(arg.empty() ? "beam.obj" : arg);
    return usage();
}
