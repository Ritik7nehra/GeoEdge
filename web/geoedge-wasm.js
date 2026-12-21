// Browser backend for web/index.html: the simulation runs here, in WebAssembly, instead of in `geoedge serve`.
// geoedge.js and geoedge.wasm are built from src/wasm_viewer.cpp (the same C++ as the server; `make site`).
// Nothing is sent anywhere: every visitor has their own simulation.
(function () {
  const FRAME_MS = 33;                       // about 30 frames per second, as the server does
  let mod = null, t = 0;
  const pending = [];                        // controls moved before the module finished loading

  function set(query) {
    if (!mod) { pending.push(query); return; }
    mod.ccall('geoedge_set', null, ['string'], [query]);
  }

  window.geoedgeBackend = {
    set,
    async start(h) {
      mod = await GeoEdgeModule();
      const note = document.getElementById('modeNote');
      if (note) note.textContent = 'Running in your browser: the C++ code compiled to WebAssembly, nothing is sent to a server. ' +
        'Simulated data. The pipeline time is measured in your browser, whose clock is coarse.';
      h.onMesh(JSON.parse(mod.UTF8ToString(mod._geoedge_mesh())));
      for (const q of pending.splice(0)) set(q);
      setInterval(() => {
        if (document.hidden) return;         // do not burn CPU in a background tab
        h.onFrame(JSON.parse(mod.UTF8ToString(mod._geoedge_step(t))));
        t += 1 / 30;
      }, FRAME_MS);
    },
  };
})();
