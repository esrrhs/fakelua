#!/usr/bin/env node
// Lifecycle smoke for fakelua_web.js: demo output, persistent globals,
// compile/runtime errors, state survival and flweb_reset semantics.
// Exits non-zero on any failed assertion (CI gate).
const { Module } = require('./lib/module');

let failures = 0;
function evalLua(code) {
  return Module.ccall('flweb_eval', 'string', ['string'], [code]);
}
function reset() {
  Module.ccall('flweb_reset', null, [], []);
}
function check(name, code, needles, forbid) {
  const out = evalLua(code) || '';
  const norm = out.replace(/\t/g, ' ');
  const missing = needles.filter(n => !norm.includes(n));
  const bad = (forbid || []).filter(f => norm.includes(f));
  const ok = missing.length === 0 && bad.length === 0;
  if (!ok) failures++;
  console.log((ok ? 'PASS' : 'FAIL') + ' | ' + name);
  if (!ok) {
    if (missing.length) console.log('   missing: ' + JSON.stringify(missing));
    if (bad.length) console.log('   forbidden present: ' + JSON.stringify(bad));
    console.log('   output: ' + JSON.stringify(out.trimEnd()));
  }
  return out;
}

function run() {
  reset();

  check('imperative demo', `
local function fib(n)
  if n < 2 then return n end
  return fib(n - 1) + fib(n - 2)
end
print("hello from FakeLua wasm")
print("fib(15) =", fib(15))
local langs = { "lua", "c++", "wasm" }
for i, v in ipairs(langs) do print("lang", i, v) end
local sum = 0
for i = 1, 100 do sum = sum + i end
print("sum 1..100 =", sum)
local t = { x = 10, y = 20 }
print("table:", t.x, t.y, t.x + t.y)
`, [
    'hello from FakeLua wasm',
    'fib(15) = 610',
    'lang 1 lua', 'lang 2 c++', 'lang 3 wasm',
    'sum 1..100 = 5050',
    'table: 10 20 30',
  ], ['[error]', 'Aborted']);

  check('named function + call in one run', `function greet()
  print("hi-greet")
end
greet()`, ['hi-greet'], ['[error]', 'Aborted']);

  check('pure global definition', `function add(a, b)
  return a + b
end`, [], ['[error]', 'Aborted']);

  check('global persists across eval', `print("add(2,3) =", add(2,3))`,
    ['add(2,3) = 5'], ['[error]', 'Aborted']);

  check('use global inside loop', `local total = 0
for i = 1, 5 do total = add(total, i) end
print("total =", total)`, ['total = 15'], ['[error]']);

  check('compile error captured', `print(undefined_var)`,
    ['[error]', 'unknown variable'], ['Aborted']);

  check('runtime error via pcall', `local ok, err = pcall(function() error("boom") end)
print("pcall-ok =", ok)`, ['pcall-ok = false'], ['Aborted']);

  check('state still alive after errors', `print(6 * 7)`, ['42'], ['[error]', 'Aborted']);

  reset();

  check('reset clears globals', `print(add(2,3))`,
    ['[error]', 'not found'], ['Aborted']);

  check('works after reset', `print("reborn")`, ['reborn'], ['[error]']);

  console.log(failures === 0 ? '\nALL NODE CHECKS PASSED' : `\n${failures} CHECK(S) FAILED`);
  process.exit(failures === 0 ? 0 : 1);
}

Module.onRuntimeInitialized = run;
setTimeout(() => {
  console.error('TIMEOUT');
  process.exit(2);
}, 30000);
