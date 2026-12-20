// Compile one generated C TU into a guest wasm image with the upstream
// clang.wasm toolchain (NOT emcc: the guest is a standalone wasm32 shared
// object linked by wasm-ld with --allow-undefined, and does not define
// __EMSCRIPTEN__).
//
// Usage: node jit_compile.mjs <in.c> <out.wasm>
import fs from 'node:fs';
import { createToolchain } from '@live-codes/clang-wasm/toolchain';

const [, , inC, outWasm] = process.argv;
if (!inC || !outWasm) {
  console.error('usage: node jit_compile.mjs <in.c> <out.wasm>');
  process.exit(64);
}

const src = fs.readFileSync(inC, 'utf8');
const base = inC.split('/').pop().replace(/\.c$/, '');
const tc = await createToolchain({ onProgress() {} });
try {
  const rt = tc.runtime;
  const obj = base + '.pic.o';
  const cap = await tc.captureCompilerOutput(() => rt.compile({
    input: base + '.c',
    code: src,
    obj,
    language: 'C',
    opt: '2',
    // -DFAKELUA_JIT_TYPE=3 == JIT_WASM (must match include/fakelua.h).
    compileArgs: ['-mrelocation-model', 'pic', '-pic-level', '2', '-DFAKELUA_JIT_TYPE=3'],
  }));
  if (cap.error) {
    console.error(cap.raw.slice(-6000));
    process.exit(2);
  }

  const lld = await rt.getModule(rt.assetUrls.lld);
  const wasm = base + '.dl.wasm';
  const lc = await tc.captureCompilerOutput(() => rt.run(
    lld, true, 'wasm-ld',
    '--shared', '--no-entry', '--allow-undefined', '--export-dynamic',
    obj, '-o', wasm,
  ));
  const bytes = rt.memfs.getFileContents(wasm);
  if (lc.error || !bytes) {
    console.error(lc.raw.slice(-6000));
    process.exit(3);
  }
  fs.writeFileSync(outWasm, Buffer.from(bytes));
  console.log('OK', outWasm, bytes.length);
} finally {
  await tc.dispose();
}
process.exit(0);
