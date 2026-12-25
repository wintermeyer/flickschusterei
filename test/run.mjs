// Test runner: unit cases with exact expectations, then the corpus:
// chunk-size invariance (under ASan), DOM equivalence, idempotence.
// `node run.mjs [page]` splits the work over several processes; JOBS=1 does not.
import { spawn } from 'node:child_process';
import { readdirSync, readFileSync, existsSync, statSync } from 'node:fs';
import { availableParallelism } from 'node:os';
import { canon, firstDiff } from './dom.mjs';
import { cases } from './cases.mjs';
import { ASAN, BIN, run } from './util.mjs';

const dir = new URL('./corpus/', import.meta.url).pathname;
const only = process.argv[2];
const pages = existsSync(dir) ? readdirSync(dir).filter((f) => f.endsWith('.html') && (!only || f.includes(only))) : [];
// biggest first, so that dealing them out in turn gives even shares
pages.sort((a, b) => statSync(dir + b).size - statSync(dir + a).size);

if (!process.env.SHARD) {
  const jobs = Number(process.env.JOBS) || Math.max(1, Math.floor(availableParallelism() / 2));
  const parts = await Promise.all(Array.from({ length: jobs }, (_, i) => new Promise((resolve) => {
    const child = spawn(process.execPath, [new URL(import.meta.url).pathname, ...process.argv.slice(2)], {
      env: { ...process.env, SHARD: `${i}/${jobs}` }, stdio: ['ignore', 'pipe', 'inherit'],
    });
    let text = '';
    child.stdout.on('data', (d) => { text += d; });
    child.on('close', (code) => {
      const lines = text.trimEnd().split('\n');
      const last = lines.pop();
      if (lines.length) console.log(lines.join('\n'));
      // a part that died without its result line has not tested anything
      if (code !== 0 || !last.startsWith('{')) {
        if (!last.startsWith('{')) console.log(last);
        console.log(`FAIL part ${i} ended with status ${code} and no result`);
        resolve({ failed: 1, passed: 0, files: 0, tin: 0, tout: 0 });
      } else resolve(JSON.parse(last));
    });
  })));
  const sum = (k) => parts.reduce((n, p) => n + p[k], 0);
  const tin = sum('tin'), tout = sum('tout'), failures = sum('failed');
  const bad = failures || sum('passed') !== cases.length || sum('files') !== pages.length;
  console.log(`cases: ${sum('passed')} of ${cases.length} passed`);
  if (pages.length) console.log(`corpus: ${sum('files')} files, ${tin} -> ${tout} bytes at level max (${(100 - 100 * tout / tin).toFixed(1)} % smaller)`);
  console.log(bad ? `${failures} FAILURES` : 'all good');
  process.exit(bad ? 1 : 0);
}

const [shard, shards] = process.env.SHARD.split('/').map(Number);
const MAX = ['--level', 'max'];
const mine = (_, i) => i % shards === shard;
let failed = 0, passed = 0;
const fail = (msg) => { failed++; console.log('FAIL ' + (msg.length > 1500 ? msg.slice(0, 1500) + ' …' : msg)); };

for (const [name, extra, input, expected] of cases.filter(mine)) {
  const args = [...MAX, ...extra];   // the last level counts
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

const files = pages.filter(mine);
const variants = [
  ['max', MAX, 'aggressive'],
  ['standard', ['--level', 'standard'], 'collapse'],
  ['safe', [], 'collapse'],
  ['all-comments', [...MAX, '--comments', 'all', '--enable', 'keep-newlines'], 'aggressive'],
  ['tags-only', [...MAX, '--whitespace', 'off', '--disable', 'js', '--disable', 'css', '--disable', 'json'], 'exact'],
];
let tin = 0, tout = 0;
for (const f of files) {
  const src = readFileSync(dir + f);
  const known = {};
  const original = (mode, js) => (known[mode + js] ??= canon(src.toString('utf8'), mode, js));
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
    for (const js of [false, true]) {
      const d = firstDiff(original(mode, js), canon(out.toString('utf8'), mode, js));
      if (d) fail(`${label}: DOM${js ? ' with scripting' : ''} differs at ${d}`);
    }
    if (vname === 'max') { tin += src.length; tout += out.length; }
  }
}
console.log(JSON.stringify({ failed, passed, files: files.length, tin, tout }));
