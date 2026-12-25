// Test runner: unit cases with exact expectations, then the corpus:
// chunk-size invariance (under ASan), DOM equivalence, idempotence.
// `node run.mjs [page]` splits the work over several processes; JOBS=1 does not.
import { execFileSync, spawn } from 'node:child_process';
import { readdirSync, readFileSync, existsSync, mkdtempSync, statSync, writeFileSync } from 'node:fs';
import { availableParallelism, tmpdir } from 'node:os';
import { join } from 'node:path';
import { canon, firstDiff } from './dom.mjs';
import { cases } from './cases.mjs';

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
  if (pages.length) console.log(`corpus: ${sum('files')} files, ${tin} -> ${tout} bytes (${(100 - 100 * tout / tin).toFixed(1)} % smaller)`);
  console.log(bad ? `${failures} FAILURES` : 'all good');
  process.exit(bad ? 1 : 0);
}

const [shard, shards] = process.env.SHARD.split('/').map(Number);
const mine = (_, i) => i % shards === shard;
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

for (const [name, args, input, expected] of cases.filter(mine)) {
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
    const ds = firstDiff(canon(src.toString('utf8'), mode, true), canon(out.toString('utf8'), mode, true));
    if (ds) fail(`${label}: DOM with scripting differs at ${ds}`);
    if (vname === 'default') { tin += src.length; tout += out.length; }
  }
}
console.log(JSON.stringify({ failed, passed, files: files.length, tin, tout }));
