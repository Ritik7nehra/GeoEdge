#!/bin/sh
# Builds the public viewer into build/site/: the C++ simulation compiled to WebAssembly (src/wasm_viewer.cpp), the same
# web/index.html with the two extra scripts it needs, and nothing else. Needs Emscripten (`brew install emscripten`, or emsdk).
# Serve the folder with any static file server:  python3 -m http.server -d build/site 8000
set -eu
cd "$(dirname "$0")/.."
command -v em++ >/dev/null 2>&1 || { echo "em++ not found: install Emscripten (brew install emscripten)" >&2; exit 1; }

OUT=build/site
rm -rf "$OUT"
mkdir -p "$OUT"

em++ -std=c++17 -O2 -Wall -Wextra -Iinclude src/wasm_viewer.cpp -o "$OUT/geoedge.js" \
  --no-entry -sENVIRONMENT=web -sMODULARIZE=1 -sEXPORT_NAME=GeoEdgeModule \
  -sEXPORTED_FUNCTIONS=_geoedge_mesh,_geoedge_set,_geoedge_step -sEXPORTED_RUNTIME_METHODS=ccall,UTF8ToString \
  -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=1048576

cp web/geoedge-wasm.js "$OUT/"
python3 - "$OUT" <<'PY'
import pathlib, sys
src = pathlib.Path("web/index.html").read_text()
marker = "<script>\n'use strict';"
assert src.count(marker) == 1, "index.html changed: cannot find where to load the WebAssembly scripts"
tags = '<script src="geoedge.js"></script>\n<script src="geoedge-wasm.js"></script>\n'
pathlib.Path(sys.argv[1], "index.html").write_text(src.replace(marker, tags + marker))
PY
: > "$OUT/.nojekyll"      # GitHub Pages: serve files as they are
ls -l "$OUT"
