#!/usr/bin/env node
// Generic node E2E bridge: host fakelua_web.wasm + a clang.wasm produced
// guest wasm sharing the host memory/table.
//
// Usage: node jit_e2e.js <guest.wasm> <lua-source.lua> <needle> [<needle>...]
//
// The Lua source is regenerated to C through the host so the manifest stays
// in lock-step with the guest the caller compiled from the same source.
const fs = require('fs');
const { Module } = require('./lib/module');
const { parseManifest } = require('./lib/manifest');

const [, , guestPath, luaPath, ...needles] = process.argv;
if (!guestPath || !luaPath) {
  console.error('usage: node jit_e2e.js <guest.wasm> <lua-source.lua> [needle...]');
  process.exit(64);
}
const luaSrc = fs.readFileSync(luaPath, 'utf8');

Module.onRuntimeInitialized = async () => {
  let failures = 0;
  const check = (name, cond, extra) => {
    console.log((cond ? 'PASS' : 'FAIL') + ' | ' + name + (extra ? ' | ' + extra : ''));
    if (!cond) failures++;
  };
  try {
    Module.ccall('flweb_reset', null, [], []);

    // Host front-end: Lua -> C (the same text the guest was compiled from).
    const gen = Module.ccall('flweb_generate_c', 'string', ['string'], [luaSrc]);
    if (!gen.startsWith('OK\n')) throw new Error('generate C failed: ' + gen.slice(0, 800));
    const cText = gen.slice(3);
    const { entries, count } = parseManifest(cText);
    check('manifest parsed', entries.length > 0 && count === entries.length,
      `entries=${entries.length} count=${count}`);

    const memory = Module.wasmMemory;
    const table = Module.wasmTable;

    // Guest static data + dedicated descending stack live in one host-malloc
    // region. Host ABI calls use the host's own stack global.
    const REGION = 8 * 1024 * 1024;
    const memBase = Module._malloc(REGION);
    const stackGlobal = new WebAssembly.Global({ value: 'i32', mutable: true },
      memBase + REGION - 16);
    const tableBase = table.length;
    table.grow(256); // headroom for the guest elem segment

    const memU8 = () => new Uint8Array(memory.buffer);
    const libc = {
      memcpy: (d, s, n) => { memU8().copyWithin(d, s, s + n); return d; },
      memmove: (d, s, n) => { memU8().copyWithin(d, s, s + n); return d; },
      memset: (d, c, n) => { memU8().fill(c & 0xff, d, d + n); return d; },
      memcmp: (a, b, n) => {
        const u = memU8();
        for (let i = 0; i < n; i++) if (u[a + i] !== u[b + i]) return u[a + i] - u[b + i];
        return 0;
      },
      __builtin_clzll: (x) => {
        const s = BigInt.asUintN(64, BigInt(x)).toString(2).padStart(64, '0');
        const i = s.indexOf('1');
        return i < 0 ? 64 : i;
      },
      abort: () => { throw new Error('guest abort()'); },
      __assert_fail: (assertion, file, line, func) => {
        throw new Error('guest assertion failed at ' + line);
      },
      modf: (x, intPtr) => {
        const i = Math.trunc(x);
        new DataView(memory.buffer).setFloat64(intPtr, i, true);
        return x - i;
      },
    };

    const guestBytes = fs.readFileSync(guestPath);
    const wmod = new WebAssembly.Module(guestBytes);
    const imports = WebAssembly.Module.imports(wmod);
    const env = { memory, __indirect_function_table: table };
    const gotFuncImports = [];
    for (const imp of imports) {
      if (imp.kind === 'memory' || imp.kind === 'table') {
        if (imp.module === 'env') env[imp.name] = imp.kind === 'memory' ? memory : table;
        continue;
      }
      if (imp.module === 'GOT.func' && imp.kind === 'global') {
        const g = new WebAssembly.Global({ value: 'i32', mutable: true }, 0);
        env[imp.name] = g; // keyed by bare name inside the GOT.func module object
        gotFuncImports.push({ module: imp.module, name: imp.name, global: g });
        continue;
      }
      if (imp.module !== 'env') throw new Error('unexpected import module ' + imp.module + '.' + imp.name);
      if (imp.kind === 'global') {
        if (imp.name === '__memory_base') {
          env[imp.name] = new WebAssembly.Global({ value: 'i32' }, memBase);
        } else if (imp.name === '__table_base') {
          env[imp.name] = new WebAssembly.Global({ value: 'i32' }, tableBase);
        } else if (imp.name === '__stack_pointer') {
          env[imp.name] = stackGlobal;
        } else {
          throw new Error('unknown global import: ' + imp.name);
        }
      } else if (imp.kind === 'function') {
        if (libc[imp.name]) { env[imp.name] = libc[imp.name]; continue; }
        const hostFn = Module['_' + imp.name];
        if (typeof hostFn !== 'function') throw new Error('missing host ABI export: ' + imp.name);
        env[imp.name] = hostFn;
      } else {
        throw new Error('unsupported import kind ' + imp.kind + ' for ' + imp.name);
      }
    }
    // GOT.func globals live in their own import namespace.
    const importObject = { env };
    for (const gi of gotFuncImports) {
      (importObject[gi.module] ??= {})[gi.name] = gi.global;
    }

    const inst = new WebAssembly.Instance(wmod, importObject);

    // GOT.func globals need the final table indices of guest exports.
    for (const gi of gotFuncImports) {
      const sym = gi.name;
      const fn = inst.exports[sym];
      if (typeof fn !== 'function') throw new Error('GOT target missing export: ' + sym);
      const idx = table.length;
      table.grow(1);
      table.set(idx, fn);
      gi.global.value = idx;
    }
    // Apply PIC relocations after GOT globals are populated (wasm-ld dylink).
    if (typeof inst.exports.__wasm_apply_data_relocs === 'function') {
      inst.exports.__wasm_apply_data_relocs();
    }
    if (typeof inst.exports.__tinyc_dylink_init === 'function') {
      const rc = inst.exports.__tinyc_dylink_init(0);
      check('tinyc dylink init rc=0', rc === 0, `rc=${rc}`);
    }

    // Bind entry in a dedicated table slot.
    const bindSlot = table.length;
    table.grow(1);
    table.set(bindSlot, inst.exports.__fakelua_bind);

    // Build host-memory FlAotFunction[] descriptors pointing at our slots.
    const slotBySym = new Map();
    const slotFor = (sym) => {
      if (slotBySym.has(sym)) return slotBySym.get(sym);
      const fn = inst.exports[sym];
      if (typeof fn !== 'function') throw new Error('manifest symbol not exported: ' + sym);
      const idx = table.length;
      table.grow(1);
      table.set(idx, fn);
      slotBySym.set(sym, idx);
      return idx;
    };
    const manifestPtr = Module._malloc(entries.length * 16);
    entries.forEach((e, i) => {
      const nameBuf = Buffer.from(e.name + '\0', 'utf8');
      const namePtr = Module._malloc(nameBuf.length);
      memU8().set(nameBuf, namePtr);
      const p = manifestPtr + i * 16;
      const dv = new DataView(memory.buffer);
      dv.setUint32(p, namePtr, true);
      dv.setUint32(p + 4, slotFor(e.sym), true);
      dv.setInt32(p + 8, e.params, true);
      dv.setInt32(p + 12, e.vararg, true);
    });

    const out = Module.ccall('flweb_attach_jit', 'string',
      ['number', 'number', 'number'], [bindSlot, manifestPtr, count]);
    check('attach no [error]', !out.includes('[error]'), JSON.stringify(out.slice(0, 500)));
    for (const needle of needles) {
      check('output contains ' + JSON.stringify(needle), out.includes(needle),
        JSON.stringify(out.trim().slice(0, 300)));
    }
    console.log('--- captured guest output ---\n' + out.trimEnd());
    console.log(failures === 0 ? '\nJIT E2E PASSED: ' + guestPath : `\n${failures} CHECK(S) FAILED`);
    process.exit(failures === 0 ? 0 : 1);
  } catch (e) {
    console.error('HARNESS ERROR:', e && e.stack || e);
    process.exit(2);
  }
};

setTimeout(() => {
  console.error('TIMEOUT');
  process.exit(3);
}, 120000);
