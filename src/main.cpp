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
    if (cmd == "sweep") return cmd_sweep("results");
    if (cmd == "bench") return cmd_bench("results");
    if (cmd == "record") return cmd_record(arg.empty() ? 90 : std::atoi(arg.c_str()));
    if (cmd == "stream") return cmd_stream();
    if (cmd == "export") return cmd_export(arg.empty() ? "beam.obj" : arg);
    return usage();
}
