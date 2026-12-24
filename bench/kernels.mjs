// C kernels against the assembler kernels, page by page: the same binary, the
// same input, only `--cpu c` against the best the CPU offers. Each pair is
// measured several times in alternation and the fastest run counts.
import { spawnSync } from 'node:child_process';
import { readdirSync } from 'node:fs';

const dir = new URL('../test/corpus/', import.meta.url).pathname;
const flick = new URL('../build/flickschusterei', import.meta.url).pathname;
const pages = process.argv.slice(2);
const files = readdirSync(dir).filter((f) => f.endsWith('.html'))
  .filter((f) => !pages.length || pages.includes(f.replace('.html', '')));
const cpus = spawnSync(flick, ['--cpus']).stdout.toString().trim().split(' ');
const best = cpus[cpus.length - 1];

function once(file, cpu) {
  const r = spawnSync(flick, ['--cpu', cpu, '--bench', '60', '--chunk', '16384', dir + file]).stderr.toString();
  const m = /(\d+) -> (\d+) bytes, (\d+) MB\/s/.exec(r);
  return { bytes: +m[1], out: +m[2], mbs: +m[3] };
}

const num = (n) => n.toLocaleString('en-US');
const ms = (bytes, mbs) => (bytes / (mbs * 1e6) * 1e3).toFixed(2);
const rows = [];
for (const f of files) {
  let c = { mbs: 0 }, a = { mbs: 0 };
  for (let i = 0; i < 5; i++) {
    const x = once(f, 'c'), y = once(f, best);
    if (x.mbs > c.mbs) c = x;
    if (y.mbs > a.mbs) a = y;
  }
  rows.push({ name: f.replace('.html', ''), bytes: c.bytes, out: c.out, c: c.mbs, a: a.mbs });
}
rows.sort((x, y) => y.bytes - x.bytes);

console.log(`C against ${best}, 16 KiB chunks, one core\n`);
console.log(`| page | bytes | saved | C | ${best} | gain |`);
console.log('|---|---:|---:|---:|---:|---:|');
let tb = 0, tc = 0, ta = 0;
for (const r of rows) {
  tb += r.bytes; tc += r.bytes / r.c; ta += r.bytes / r.a;
  console.log(`| ${r.name} | ${num(r.bytes)} | ${((1 - r.out / r.bytes) * 100).toFixed(1)} % | ${ms(r.bytes, r.c)} ms (${num(r.c)} MB/s) | ${ms(r.bytes, r.a)} ms (${num(r.a)} MB/s) | ${((r.a / r.c - 1) * 100).toFixed(0)} % |`);
}
console.log(`| all ${rows.length} | ${num(tb)} | | ${(tc / 1e3).toFixed(2)} ms (${num(Math.round(tb / tc))} MB/s) | ${(ta / 1e3).toFixed(2)} ms (${num(Math.round(tb / ta))} MB/s) | ${((tc / ta - 1) * 100).toFixed(0)} % |`);
