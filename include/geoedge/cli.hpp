#pragma once
#include <string>

namespace geoedge {
int cmd_compare(const std::string& out_dir);
int cmd_aero(const std::string& out_dir);
int cmd_dataset(int argc, char** argv);
int cmd_nn(int argc, char** argv);
int cmd_fatigue(int argc, char** argv);
int cmd_emit(int argc, char** argv);
int cmd_pipeline(int argc, char** argv, const std::string& out_dir);
int cmd_loadkf(const std::string& out_dir);
int cmd_sweep(const std::string& out_dir);
int cmd_bench(const std::string& out_dir);
int cmd_record(int frames);
int cmd_stream();
int cmd_export(const std::string& path);
int cmd_serve(int port, const std::string& argv0);
}  // namespace geoedge
