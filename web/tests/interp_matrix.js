#!/usr/bin/env node
// Run the 126-case Lua feature matrix through flweb_eval (JIT_INTERP).
//
//   node interp_matrix.js           print the full status table and summary
//   node interp_matrix.js --check   CI gate: counts must match BASELINE
//
// The baseline describes the current wasm feature surface (including the
// intentionally missing whole-platform libraries). When a change moves the
// numbers, review the printed STATUS table and update BASELINE deliberately.
const { Module } = require('./lib/module');
const { CASES } = require('./lua_cases');
const { runInterpMatrix } = require('./lib/matrix');

const BASELINE = { PASS: 84, MISSING: 39, MISMATCH: 3 };
const checkMode = process.argv.includes('--check');

Module.onRuntimeInitialized = () => {
  const { rows, counts } = runInterpMatrix(Module, CASES);

  console.log('STATUS\tID\tACTUAL');
  for (const r of rows) {
    console.log(`${r.status}\t${r.id}\t${r.actual}`);
  }
  console.log('\n=== SUMMARY ===');
  console.log(JSON.stringify(counts), 'total=' + rows.length);

  if (!checkMode) {
    process.exit(0);
    return;
  }

  const keys = new Set([...Object.keys(counts), ...Object.keys(BASELINE)]);
  const same = [...keys].every(k => (counts[k] || 0) === (BASELINE[k] || 0));
  if (same) {
    console.log('INTERP MATRIX BASELINE OK ' + JSON.stringify(BASELINE));
    process.exit(0);
  }

  console.error('\nINTERP MATRIX BASELINE CHANGED');
  console.error('expected ' + JSON.stringify(BASELINE));
  console.error('actual   ' + JSON.stringify(counts));
  console.error('Review the STATUS table above; if the change is intentional,');
  console.error('update BASELINE in web/tests/interp_matrix.js.');
  process.exit(1);
};

setTimeout(() => {
  console.error('TIMEOUT');
  process.exit(2);
}, 120000);
