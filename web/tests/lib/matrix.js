// Shared INTERP matrix execution/classification.
//
// Every Lua case body is wrapped in pcall and evaluated through
// flweb_eval (the browser/wasm bytecode interpreter). The classification
// mirrors the historical node harness:
//   PASS     - pcall ok and (when given) the expected substring is present
//   MISMATCH - pcall ok but expected substring missing
//   MISSING  - pcall failed with a not-found/nil/attempt error
//   RTERR    - any other runtime error
//   COMPILE  - the chunk did not compile
function evalCase(Module, body) {
  const wrapped =
    `local __ok, __r1 = pcall(function()\n${body}\nend)\n` +
    `print("@@", tostring(__ok), tostring(__r1))\n`;
  return Module.ccall('flweb_eval', 'string', ['string'], [wrapped]) || '';
}

function classifyOutput(out, expect) {
  const marker = out.split('\n').find(l => l.startsWith('@@\t') || l.startsWith('@@ '));
  if (marker) {
    // print joins with tabs; tolerate space-joined builds too.
    const seg = marker.includes('\t') ? marker.split('\t') : marker.split(/\s+/);
    const ok = seg[1];
    const actual = seg.slice(2).join('\t');
    if (ok === 'true') {
      return {
        status: (!expect || actual.includes(expect)) ? 'PASS' : 'MISMATCH',
        actual: actual.replace(/\s+/g, ' ').slice(0, 150),
      };
    }
    if (/not found|nil value|attempt to/.test(actual)) {
      return { status: 'MISSING', actual: actual.replace(/\s+/g, ' ').slice(0, 150) };
    }
    return { status: 'RTERR', actual: actual.replace(/\s+/g, ' ').slice(0, 150) };
  }
  const errLine = out.split('\n').find(l => l.includes('error:') || l.includes('Error')) || out.trim();
  return {
    status: 'COMPILE',
    actual: errLine.replace(/^\[error\]\s*/, '').replace(/\s+/g, ' ').slice(0, 140),
  };
}

function runInterpMatrix(Module, cases) {
  Module.ccall('flweb_reset', null, [], []);
  const rows = [];
  for (const [id, body, expect] of cases) {
    const out = evalCase(Module, body);
    const result = classifyOutput(out, expect || '');
    rows.push({ id, expect: expect || '', ...result });
  }
  const counts = {};
  for (const r of rows) counts[r.status] = (counts[r.status] || 0) + 1;
  return { rows, counts };
}

module.exports = { evalCase, classifyOutput, runInterpMatrix };
