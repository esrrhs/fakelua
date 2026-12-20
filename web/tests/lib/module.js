// Resolve the Emscripten-produced fakelua_web.js glue.
//
// Local default: <repo>/build-web/web/fakelua_web.js
// CI injects the absolute path via FAKELUA_WEB_JS (see build_with_wasm.yml).
// The emscripten glue locates its sibling fakelua_web.wasm relative to the
// glue file itself, so requiring an absolute path is sufficient.
const fs = require('fs');
const path = require('path');

const webJs = process.env.FAKELUA_WEB_JS
  ? path.resolve(process.env.FAKELUA_WEB_JS)
  : path.resolve(__dirname, '..', '..', '..', 'build-web', 'web', 'fakelua_web.js');

if (!fs.existsSync(webJs)) {
  console.error(`fakelua_web.js not found: ${webJs}`);
  console.error('Build the web target first:');
  console.error('  emcmake cmake -S . -B build-web -DFAKELUA_BUILD_WEB=ON \\');
  console.error('      -DFAKELUA_BUILD_TESTS=OFF -DFAKELUA_BUILD_BENCHMARKS=OFF');
  console.error('  cmake --build build-web --target fakelua_web -j4');
  process.exit(2);
}

const Module = require(webJs);

module.exports = { Module, webJs };
