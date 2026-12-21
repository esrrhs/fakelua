#!/usr/bin/env node
// flweb_generate_bytecode checks: listing format for file-level definitions and
// imperative snippets, constants/line numbers/opcodes, error protocol, built-in
// playground examples, and that generating bytecode never touches the shared
// runtime state. Exits non-zero on any failed assertion (CI gate).
const fs = require('fs');
const path = require('path');
const { Module } = require('./lib/module');

let failures = 0;
function check(name, cond, extra) {
  if (!cond) failures++;
  console.log((cond ? 'PASS' : 'FAIL') + ' | ' + name + (cond || extra === undefined ? '' : ' | ' + extra));
}
function bytecode(code) {
  return Module.ccall('flweb_generate_bytecode', 'string', ['string'], [code]) || '';
}
function evalLua(code) {
  return Module.ccall('flweb_eval', 'string', ['string'], [code]) || '';
}

const DEFS = [
  'local function fib(n)',
  '  if n < 2 then return n end',
  '  return fib(n - 1) + fib(n - 2)',
  'end',
  '',
  'function greet(name)',
  '  print("hi", name)',
  'end',
  '',
].join('\n');

function run() {
  Module.ccall('flweb_reset', null, [], []);

  // 1. File-level definitions compile verbatim.
  const defs = bytecode(DEFS);
  check('definitions: OK prefix', defs.startsWith('OK\n'), JSON.stringify(defs.slice(0, 200)));
  check('definitions: no wrapper note', !defs.includes('implicit wrapper'));
  check('definitions: proto fib', /== proto #\d+ fib ==/.test(defs));
  check('definitions: proto greet', /== proto #\d+ greet ==/.test(defs));
  check('definitions: chunk initializer', defs.includes('(chunk initializer, runs at compile time)'));
  check('definitions: params line', /params: 1\s+registers: \d+/.test(defs));
  check('definitions: constants section', /constants \(\d+\):/.test(defs) && /K0\s+2\b/.test(defs));
  check('definitions: string constant quoted', defs.includes('"hi"'));
  check('definitions: instruction header', defs.includes('pc  line  opcode     operands'));
  check('definitions: LT opcode with line 2', /\n\s+\d+\s+2\s+LT\s+R\d+ := \(R0 < R1\)/.test(defs), defs);
  check('definitions: conditional jump target', /TESTJMP\s+if not R\d+ then -> \d+/.test(defs));
  check('definitions: recursive call by name', /CALLNAME\s+R\d+ := call fib\(/.test(defs));
  check('definitions: RETURN', /RETURN\s+return R\d+/.test(defs));

  // 2. Imperative snippet goes through the implicit wrapper.
  const imp = bytecode([
    'local sum = 0',
    'for i = 1, 10 do sum = sum + i end',
    'print("sum", sum)',
    '',
  ].join('\n'));
  check('imperative: OK prefix', imp.startsWith('OK\n'), JSON.stringify(imp.slice(0, 200)));
  check('imperative: wrapper note', imp.includes('implicit wrapper function'));
  check('imperative: FORPREP/FORLOOP', /FORPREP\s+for prep/.test(imp) && /FORLOOP\s+for loop/.test(imp));
  check('imperative: print call', /call print\(/.test(imp));
  check('imperative: temp source path hidden', !imp.includes('/tmp/'));

  // 3. Closures expose upvalues and child protos.
  const clo = bytecode([
    'local function counter()',
    '  local n = 0',
    '  return function()',
    '    n = n + 1',
    '    return n',
    '  end',
    'end',
    'local c = counter()',
    'print(c())',
    '',
  ].join('\n'));
  check('closure: OK prefix', clo.startsWith('OK\n'));
  check('closure: upvalue listed', /upvalues \(1\): UV0=parent-reg:0/.test(clo), clo);
  check('closure: GETUPVAL/SETUPVAL', /GETUPVAL\s+R\d+ := UV0/.test(clo) && /SETUPVAL\s+UV0 := R\d+/.test(clo));
  check('closure: CLOSURE operand names child', /CLOSURE\s+R\d+ := closure child\[\d+\]/.test(clo));
  check('closure: boxes flag', clo.includes('captured locals (boxes): yes'));

  // 4. Errors use the ERROR protocol and report the user's own diagnostic.
  const syn = bytecode('local x = ');
  check('syntax error: ERROR prefix', syn.startsWith('ERROR\n'), JSON.stringify(syn));
  check('syntax error: message', syn.includes('syntax error'));
  const sem = bytecode('print(undefined_var)');
  check('semantic error: ERROR prefix', sem.startsWith('ERROR\n'), JSON.stringify(sem));
  check('semantic error: original diagnostic', sem.includes("unknown variable 'undefined_var'"), JSON.stringify(sem));
  check('semantic error: no wrapper noise', !sem.includes('unsupported file-level statement'));

  // 5. Generating bytecode has no side effects on the shared runtime state.
  Module.ccall('flweb_reset', null, [], []);
  evalLua('function keep(a, b) return a + b end');
  bytecode('function keep(a, b) return a * b end\n');
  bytecode('print("side effect probe")\nfunction extra() return 1 end\nextra()\n');
  const kept = evalLua('print("keep", keep(2, 3))').replace(/\t/g, ' ');
  check('no side effect: existing global unchanged', kept.includes('keep 5'), JSON.stringify(kept));
  const extra = evalLua('print(extra())');
  check('no side effect: generated definitions not registered', extra.includes('[error]'), JSON.stringify(extra));

  // 6. Every built-in playground example compiles and runs on the interpreter.
  const shell = fs.readFileSync(path.join(__dirname, '..', 'shell.html'), 'utf8');
  const m = /<script id="examples-data" type="application\/json">([\s\S]*?)<\/script>/.exec(shell);
  let examples = [];
  try {
    examples = m ? JSON.parse(m[1]) : [];
  } catch (e) {
    check('examples: JSON parses', false, String(e));
  }
  check('examples: twelve built-in examples', examples.length === 12, 'count=' + examples.length);
  for (const ex of examples) {
    Module.ccall('flweb_reset', null, [], []);
    const out = evalLua(ex.code);
    check('example runs on interpreter: ' + ex.name, out.length > 0 && !out.includes('[error]'), JSON.stringify(out.slice(0, 200)));
    const bc = bytecode(ex.code);
    check('example bytecode: ' + ex.name, bc.startsWith('OK\n'), JSON.stringify(bc.slice(0, 200)));
    const c = Module.ccall('flweb_generate_c', 'string', ['string'], [ex.code]) || '';
    check('example C code: ' + ex.name, c.startsWith('OK\n'), JSON.stringify(c.slice(0, 200)));
  }

  console.log(failures === 0 ? '\nBYTECODE CHECKS PASSED' : '\n' + failures + ' CHECK(S) FAILED');
  process.exit(failures === 0 ? 0 : 1);
}

Module.onRuntimeInitialized = run;
setTimeout(() => {
  console.error('TIMEOUT');
  process.exit(2);
}, 60000);
