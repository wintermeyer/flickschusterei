// Test runner: unit cases with exact expectations, then the corpus:
// chunk-size invariance (under ASan), DOM equivalence, idempotence.
import { execFileSync } from 'node:child_process';
import { readdirSync, readFileSync, existsSync, mkdtempSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { canon, firstDiff } from './dom.mjs';
import { cases } from './cases.mjs';

const BIN = new URL('../build/flickschusterei', import.meta.url).pathname;
const ASAN = new URL('../build/flickschusterei-asan', import.meta.url).pathname;
// The input goes through a file: piping megabytes into a child's stdin from
// execFileSync has left the child waiting for end-of-file on macOS.
const tmp = join(mkdtempSync(join(tmpdir(), 'flick-test-')), 'in.html');
const run = (bin, args, input) => {
  writeFileSync(tmp, input);
  return execFileSync(bin, [...args, tmp], {
    maxBuffer: 1 << 28, timeout: 300000, stdio: ['ignore', 'pipe', 'pipe'],
    env: { ...process.env, ASAN_OPTIONS: 'detect_leaks=0' },
  });
};

let failed = 0, passed = 0;
const fail = (msg) => { failed++; console.log('FAIL ' + (msg.length > 1500 ? msg.slice(0, 1500) + ' …' : msg)); };

for (const [name, args, input, expected] of cases) {
  const src = Buffer.from(input, 'utf8');
  let ok = true;
  for (const chunk of [0, 1, 2, 3, 5, 13, -1]) {
    // -1: the whole input once more with the C kernels only
    const out = run(ASAN, chunk > 0 ? [...args, '--chunk', String(chunk)] : chunk ? [...args, '--cpu', 'c'] : args, src).toString('utf8');
    if (out !== expected) {
      fail(`${name} (chunk ${chunk})\n   in:  ${JSON.stringify(input)}\n   got: ${JSON.stringify(out)}\n   exp: ${JSON.stringify(expected)}`);
      ok = false;
      break;
    }
  }
  if (ok) passed++;
}
console.log(`cases: ${passed} passed, ${failed} failed`);

const dir = new URL('./corpus/', import.meta.url).pathname;
const only = process.argv[2];
const files = existsSync(dir) ? readdirSync(dir).filter((f) => f.endsWith('.html') && (!only || f.includes(only))) : [];
const variants = [
  ['default', [], 'aggressive'],
  ['collapse', ['--whitespace', 'collapse'], 'collapse'],
  ['all-comments', ['--comments', 'all', '--enable', 'keep-newlines'], 'aggressive'],
  ['tags-only', ['--whitespace', 'off', '--disable', 'js', '--disable', 'css', '--disable', 'json'], 'exact'],
];
let tin = 0, tout = 0;
for (const f of files) {
  const src = readFileSync(dir + f);
  for (const [vname, args, mode] of variants) {
    const label = `${f} [${vname}]`;
    let out;
    try {
      out = run(BIN, args, src);
      if (!run(BIN, [...args, '--cpu', 'c'], src).equals(out)) fail(`${label}: C and assembler kernels differ`);
      for (const chunk of src.length < 40000 ? [1, 7, 4096] : [977, 4096]) {
        const o2 = run(ASAN, [...args, '--chunk', String(chunk)], src);
        if (!o2.equals(out)) { fail(`${label}: chunk ${chunk} differs`); break; }
      }
    } catch (e) {
      fail(`${label}: crashed: ${String(e.stderr || e).slice(0, 2000)}`);
      continue;
    }
    if (out.length > src.length) fail(`${label}: output grew`);
    const again = run(BIN, args, out);
    if (!again.equals(out)) {
      let i = 0;
      while (i < out.length && out[i] === again[i]) i++;
      fail(`${label}: not idempotent at ${i}: ${JSON.stringify(out.subarray(Math.max(0, i - 80), i + 80).toString())} -> ${JSON.stringify(again.subarray(Math.max(0, i - 80), i + 80).toString())}`);
    }
    const d = firstDiff(canon(src.toString('utf8'), mode), canon(out.toString('utf8'), mode));
    if (d) fail(`${label}: DOM differs at ${d}`);
    if (vname === 'default') { tin += src.length; tout += out.length; }
  }
}
if (files.length) console.log(`corpus: ${files.length} files, ${tin} -> ${tout} bytes (${(100 - 100 * tout / tin).toFixed(1)} % smaller)`);
console.log(failed ? `${failed} FAILURES` : 'all good');
process.exit(failed ? 1 : 0);
