// runner.mjs — runs the wasm core tests in Node (no game, no compiler runtime).
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const wasmPath = path.join(here, 'core_tests.wasm');
const bytes = fs.readFileSync(wasmPath);
const mod = new WebAssembly.Module(bytes);
const inst = new WebAssembly.Instance(mod, {});

const tests = [
  ['math_basic', 'test_math_basic'],
  ['w2s_row', 'test_w2s_row'],
  ['w2s_col', 'test_w2s_col'],
  ['pattern', 'test_pattern'],
  ['aim_pick', 'test_aim'],
  ['esp_box', 'test_esp'],
  ['json', 'test_json'],
  ['config', 'test_config'],
  ['license', 'test_license'],
  ['combo', 'test_combo'],
  ['heroes', 'test_heroes'],
  ['radar', 'test_radar'],
];

let pass = 0, fail = 0;
for (const [name, fn] of tests) {
  const f = inst.exports[fn];
  if (typeof f !== 'function') {
    console.log(`FAIL ${name} (missing export ${fn})`);
    fail++;
    continue;
  }
  const rc = f();
  if (rc === 0) {
    console.log(`PASS ${name}`);
    pass++;
  } else {
    console.log(`FAIL ${name} (code ${rc})`);
    fail++;
  }
}
console.log(`\n${pass} passed, ${fail} failed`);
process.exit(fail === 0 ? 0 : 1);
