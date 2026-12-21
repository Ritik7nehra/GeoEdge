// WebAssembly entry points for the browser viewer: the same World as `geoedge serve` (include/geoedge/viewer_world.hpp),
// called from web/geoedge-wasm.js instead of over HTTP. Built with Emscripten by `make site`; not part of the native build.
#include <emscripten/emscripten.h>

#include <string>

#include "geoedge/viewer_world.hpp"

namespace {
geoedge::viewer::World& world() {
    static geoedge::viewer::World w;
    return w;
}
std::string out;  // the returned pointers stay valid until the next call
}  // namespace

extern "C" {

// Rod description for the page: the mesh index list, as JSON.
EMSCRIPTEN_KEEPALIVE const char* geoedge_mesh() {
    out = world().mesh_json();
    return out.c_str();
}

// "key=value&key=value" from the controls; same keys, ranges and clamping as the server's /set.
EMSCRIPTEN_KEEPALIVE void geoedge_set(const char* query) {
    world().apply(geoedge::viewer::parse_query(query, world().params));
}

// One frame at simulated time t (seconds), as JSON.
EMSCRIPTEN_KEEPALIVE const char* geoedge_step(double t) {
    out = world().step(t);
    return out.c_str();
}

}  // extern "C"
