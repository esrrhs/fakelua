#!/usr/bin/env node
// Full browser-JIT matrix in node:
//   1. run every feature case through the INTERP matrix and keep PASS cases
//   2. group them into chunks of BATCH (large single chunks hit the wasm
//      instruction-operand-range limit; file-level locals + one IIFE drive)
//   3. Lua -> C via flweb_generate_c, C -> guest.wasm via clang.wasm,
//      guest.wasm -> flweb_attach_jit via jit_e2e.js
//   4. require every case to report J@@ <id> P, its returned value to contain
//      the case's expect substring from lua_cases.js, and the chunk to finish
//      with JMATRIX_DONE <batch-size> 0
//
// Usage: node jit_matrix.js
// Env:   FAKELUA_WEB_JS (see lib/module.js), JIT_BATCH_SIZE (default 12)
const fs = require('fs');
const os = require('os');
const path = require('path');
const { spawnSync } = require('child_process');
const { Module } = require('./lib/module');
const { CASES } = require('./lua_cases');
const { runInterpMatrix } = require('./lib/matrix');

const BATCH = Number(process.env.JIT_BATCH_SIZE || 12);
const HERE = __dirname;

function run(cmd, args, opts = {}) {
  const r = spawnSync(cmd, args, {
    encoding: 'utf8',
    maxBuffer: 64 * 1024 * 1024,
    ...opts,
  });
  return { code: r.status, out: (r.stdout || '') + (r.stderr || '') };
}

Module.onRuntimeInitialized = () => {
  const t0 = Date.now();

  // 1. Select INTERP-PASS cases in-process (no external baseline file).
  const { rows } = runInterpMatrix(Module, CASES);
  const passIds = new Set(rows.filter(r => r.status === 'PASS').map(r => r.id));
  const picked = CASES.filter(([id]) => passIds.has(id));
  console.log(`[plan] ${picked.length} INTERP-PASS cases, batch=${BATCH}, batches=${Math.ceil(picked.length / BATCH)}`);
  if (picked.length === 0) {
    console.error('JIT MATRIX FAILED: no INTERP-PASS cases to compile');
    process.exit(1);
  }

  const work = fs.mkdtempSync(path.join(os.tmpdir(), 'fl-jit-'));
  console.log('[workdir] ' + work);
  const failures = [];
  let totalPass = 0;

  for (let b = 0; b < picked.length; b += BATCH) {
    const batchNo = Math.floor(b / BATCH);
    const items = picked.slice(b, b + BATCH);
    const luaPath = path.join(work, `jm_${batchNo}.lua`);
    const cPath = path.join(work, `jm_${batchNo}.c`);
    const wasmPath = path.join(work, `jm_${batchNo}.wasm`);

    // Build the chunk Lua: one file-level local function per case and a
    // single IIFE driving them through pcall with two reused locals.
    const lines = [];
    items.forEach(([id, body], i) => {
      lines.push(`local function jc_${i}()`);
      lines.push(body);
      lines.push('end');
    });
    lines.push('local __jm = (function()');
    lines.push('local __p, __f = 0, 0');
    lines.push('local function rec(id, ok, v)');
    lines.push('  if ok then __p = __p + 1; print("J@@", id, "P", tostring(v))');
    lines.push('  else __f = __f + 1; print("J@@", id, "F", tostring(v):gsub("\\n"," "):sub(1,120)) end');
    lines.push('end');
    lines.push('local __ok, __r');
    items.forEach(([id], i) => {
      lines.push(`__ok, __r = pcall(jc_${i}); rec(${JSON.stringify(id)}, __ok, __r)`);
    });
    lines.push('print("JMATRIX_DONE", __p, __f)');
    lines.push('return __p');
    lines.push('end)()');
    fs.writeFileSync(luaPath, lines.join('\n') + '\n');

    // 2. Lua -> C through the host.
    let t = Date.now();
    Module.ccall('flweb_reset', null, [], []);
    const gen = Module.ccall('flweb_generate_c', 'string', ['string'],
      [fs.readFileSync(luaPath, 'utf8')]);
    if (!gen.startsWith('OK\n')) {
      console.log(`[batch ${batchNo}] C-GEN FAIL (${Date.now() - t}ms): ${gen.slice(0, 400)}`);
      for (const [id] of items) failures.push({ id, status: 'CGEN_FAIL', actual: '' });
      continue;
    }
    fs.writeFileSync(cPath, gen.slice(3));
    const genMs = Date.now() - t;

    // 3. C -> guest.wasm with clang.wasm.
    t = Date.now();
    const cr = run(process.execPath,
      [path.join(HERE, 'jit_compile.mjs'), cPath, wasmPath],
      { cwd: HERE });
    if (cr.code !== 0 || !fs.existsSync(wasmPath)) {
      console.log(`[batch ${batchNo}] CLANG FAIL (${Date.now() - t}ms): ${cr.out.slice(-800)}`);
      for (const [id] of items) failures.push({ id, status: 'CLANG_FAIL', actual: '' });
      continue;
    }
    const clangMs = Date.now() - t;

    // 4. Attach and execute in a fresh node bridge process.
    t = Date.now();
    const er = run(process.execPath,
      [path.join(HERE, 'jit_e2e.js'), wasmPath, luaPath, 'JMATRIX_DONE'],
      { cwd: HERE, env: process.env });
    const e2eMs = Date.now() - t;
    const out = er.out;

    const got = new Map();
    for (const line of out.split('\n')) {
      const m = /^J@@\t([^\t]+)\t([PF])\t?(.*)$/.exec(line.trim());
      if (m) {
        got.set(m[1], {
          status: m[2] === 'P' ? 'JIT_PASS' : 'JIT_RTERR',
          actual: (m[3] || '').slice(0, 150),
        });
      }
    }
    const dm = /JMATRIX_DONE\s+(\d+)\s+(\d+)/.exec(out);
    const pN = dm ? +dm[1] : -1;
    const fN = dm ? +dm[2] : -1;
    // pcall 成功还不够：与 interp_matrix 一致，按 lua_cases.js 的 expect 子串核对返回值，
    // 否则 JIT 算出错误结果也会被记为通过。expect 为空的用例只要求 pcall 成功。
    for (const [id, , expect] of items) {
      const g = got.get(id);
      if (g && g.status === 'JIT_PASS' && expect && !g.actual.includes(expect)) {
        g.status = 'JIT_MISMATCH';
        g.actual = ('expect=' + JSON.stringify(expect) + ' actual=' + JSON.stringify(g.actual)).slice(0, 200);
      }
    }
    const passN = items.filter(([id]) => got.get(id) && got.get(id).status === 'JIT_PASS').length;
    totalPass += passN;

    const batchOk = er.code === 0
      && passN === items.length
      && pN === items.length
      && fN === 0;
    console.log(
      `[batch ${batchNo}] ${items.length} cases, C=${fs.statSync(cPath).size}B ` +
      `wasm=${fs.statSync(wasmPath).size}B gen=${genMs}ms ` +
      `clang=${(clangMs / 1000).toFixed(1)}s e2e=${(e2eMs / 1000).toFixed(1)}s ` +
      `p=${pN} f=${fN} parsed=${got.size} jitPass=${passN} e2eCode=${er.code} ` +
      (batchOk ? 'OK' : 'FAIL'));

    if (!batchOk) {
      for (const [id] of items) {
        const g = got.get(id);
        if (g && g.status !== 'JIT_PASS') {
          failures.push({ id, ...g });
        } else if (!g) {
          failures.push({
            id,
            status: er.code === 0 ? 'NO_RESULT' : 'E2E_FAIL',
            actual: out.split('\n').filter(l => /error|Error|HARNESS/.test(l)).slice(-1)[0]
              ?.slice(0, 150) || '',
          });
        }
      }
      console.log('--- e2e output tail ---\n' + out.slice(-2000));
    }
  }

  const elapsed = ((Date.now() - t0) / 1000).toFixed(0);
  if (failures.length === 0 && totalPass === picked.length) {
    console.log(`\nJIT MATRIX OK: ${totalPass}/${picked.length} cases in ` +
      `${Math.ceil(picked.length / BATCH)} batches, elapsed=${elapsed}s`);
    // All batches green: drop the generated C/wasm scratch dir. On failure
    // the directory is intentionally kept (see the FAILED branch below).
    // Cleanup problems must never turn a green gate red.
    try { fs.rmSync(work, { recursive: true, force: true }); } catch { /* ignore */ }
    process.exit(0);
  }
  console.error(`\nJIT MATRIX FAILED: ${failures.length} case(s) failed, ` +
    `${totalPass}/${picked.length} passed, elapsed=${elapsed}s`);
  for (const f of failures) console.error(`${f.status}\t${f.id}\t${f.actual || ''}`);
  console.error('artifacts kept in ' + work);
  process.exit(1);
};

setTimeout(() => {
  console.error('TIMEOUT');
  process.exit(2);
}, 600000);
