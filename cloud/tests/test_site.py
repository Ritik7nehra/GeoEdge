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
        controls = set(re.findall(r"const controls = \[(.*?)\];", html, flags=re.S)[0].replace("'", "").replace(" ", "").replace("\n", "").split(","))
        self.assertEqual(controls | {"autoload", "guard"}, fields)  # the two checkboxes are wired by hand

    def test_every_element_the_script_looks_up_exists_in_the_page(self):
        html = read("web/index.html")
        script = html[html.index("<script>\n'use strict';"):]
        used = set(re.findall(r"\$\('(\w+)'\)", script)) | set(re.findall(r"getElementById\('(\w+)'\)", script))
        declared = set(re.findall(r'\bid="(\w+)"', html[:html.index("<script>")]))
        # ids built at run time: fib0 to fib4 (the five fiber chips)
        built = {f"fib{i}" for i in range(5)}
        self.assertEqual(sorted(used - declared - built), [])
        self.assertTrue({"health", "events", "tel", "guard", "fault", "fibers"} <= declared)

    def test_the_page_reads_only_fields_the_world_emits(self):
        """The page parses one JSON object per frame; a key it reads that the World does not write is undefined at run time."""
        header = read("include/geoedge/viewer_world.hpp")
        emitted = set(re.findall(r'\\"(\w+)\\":', header)) | set(re.findall(r'append\(s, "(\w+)"', header))
        html = read("web/index.html")
        script = html[html.index("<script>\n'use strict';"):]
        read_keys = set(re.findall(r"\b(?:frame|data)\.(\w+)", script))
        read_keys |= set(re.findall(r"\b(?:frame|data|f)\.guard\.(\w+)", script)) | set(re.findall(r"\b(?:frame|data|f)\.fault\.(\w+)", script))
        js_only = {"latency_us", "guard_us"}  # smoothed in the page; the World also sends them
        self.assertEqual(sorted(read_keys - emitted - js_only), [])
        for key in ("guard", "fault", "tip_alt_mm", "seq", "t", "status", "best_a", "second_a", "alarm_z", "restarts"):
            self.assertIn(key, emitted)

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
