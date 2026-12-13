#pragma once
#include <string>

namespace geoedge {
int cmd_compare(const std::string& out_dir);
int cmd_sweep(const std::string& out_dir);
int cmd_bench(const std::string& out_dir);
int cmd_record(int frames);
int cmd_stream();
int cmd_export(const std::string& path);
int cmd_serve(int port, const std::string& argv0);
}  // namespace geoedge
