"""The browser build of the viewer is held together by names that live in four files: the C++ entry points, the Emscripten
link line, the JavaScript that calls them, and the page's controls. Nothing compiles them together before a deploy, so
this checks they agree. (Whether the WebAssembly really matches the native code was checked by hand: the first frame and
frame 90 were identical; see docs/HOSTING.md.)"""
import re
import unittest

import helpers  # noqa: F401
from helpers import ROOT

ENTRY_POINTS = {"geoedge_mesh", "geoedge_set", "geoedge_step"}


def read(rel):
    return (ROOT / rel).read_text()


class SiteBuild(unittest.TestCase):
    def test_entry_points_agree_between_cpp_link_line_and_javascript(self):
        cpp = set(re.findall(r"EMSCRIPTEN_KEEPALIVE\s+[\w\s\*]*?\b(geoedge_\w+)\(", read("src/wasm_viewer.cpp")))
        self.assertEqual(cpp, ENTRY_POINTS)
        link = re.search(r"-sEXPORTED_FUNCTIONS=(\S+)", read("scripts/build_site.sh")).group(1).split(",")
        self.assertEqual(set(link), {"_" + n for n in ENTRY_POINTS})
        js = read("web/geoedge-wasm.js")
        for name in ENTRY_POINTS:
            self.assertIn(name, js)

    def test_the_page_has_the_place_where_the_build_inserts_its_scripts(self):
        self.assertEqual(read("web/index.html").count("<script>\n'use strict';"), 1)
        self.assertIn("GeoEdgeModule", read("web/geoedge-wasm.js"))
        self.assertIn("-sEXPORT_NAME=GeoEdgeModule", read("scripts/build_site.sh"))

    def test_every_page_control_is_a_field_the_world_accepts(self):
        header = read("include/geoedge/viewer_world.hpp")
        fields = set(re.findall(r'\{"(\w+)", &Params::', header))
        html = read("web/index.html")
        controls = set(re.findall(r"const controls = \[(.*?)\];", html, flags=re.S)[0].replace("'", "").replace(" ", "").split(","))
        self.assertEqual(controls | {"autoload"}, fields)

    def test_the_server_and_the_browser_build_share_one_world(self):
        self.assertIn("geoedge/viewer_world.hpp", read("src/server.cpp"))
        self.assertIn("geoedge/viewer_world.hpp", read("src/wasm_viewer.cpp"))
        self.assertNotIn("class World", read("src/server.cpp"))

    def test_the_page_workflow_builds_with_the_same_script_and_deploys_with_pages(self):
        wf = read(".github/workflows/pages.yml")
        self.assertIn("sh scripts/build_site.sh", wf)
        self.assertIn("actions/deploy-pages", wf)
        self.assertIn("path: build/site", wf)


if __name__ == "__main__":
    unittest.main()
