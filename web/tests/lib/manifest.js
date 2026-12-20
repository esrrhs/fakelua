// Parse the __fakelua_aot_manifest[] table emitted by the C code generator.
// Each entry in the generated C has the shape:
//   { "lua_name", (const void *)c_symbol, params_count, is_vararg }
// and the parser returns { name, sym, params, vararg } records.
function parseManifest(cText) {
  const start = cText.indexOf('__fakelua_aot_manifest[]');
  if (start < 0) throw new Error('manifest block not found');
  const end = cText.indexOf('};', start);
  if (end < 0) throw new Error('manifest block terminator not found');
  const re = /\{\s*"((?:[^"\\]|\\.)*)"\s*,\s*\(const void \*\)\s*([A-Za-z_]\w*)\s*,\s*(-?\d+)\s*,\s*(\d+)\s*\}/g;
  const entries = [];
  let m;
  while ((m = re.exec(cText.slice(start, end)))) {
    entries.push({ name: m[1], sym: m[2], params: +m[3], vararg: +m[4] });
  }
  const cm = /__fakelua_aot_manifest_count\s*=\s*(\d+)/.exec(cText);
  return { entries, count: cm ? +cm[1] : entries.length };
}

module.exports = { parseManifest };
