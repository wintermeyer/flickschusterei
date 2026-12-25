// C kernels against the assembler kernels, page by page: the same binary, the
// same input, only `--cpu c` against the best the CPU offers.
// Usage: node kernels.mjs [page...]
import { spawnSync } from 'node:child_process';
import { files, flick, ms, num, time, total } from './run.mjs';

const pages = process.argv.slice(2);
const names = files.filter((f) => !pages.length || pages.includes(f.replace('.html', '')));
const best = spawnSync(flick, ['--cpus']).stdout.toString().trim().split(' ').pop();
const [c, a] = time([['--cpu', 'c'], ['--cpu', best]], names);

const row = (name, x, y) => console.log(`| ${name} | ${num(x.bytes)} | ${((1 - x.out / x.bytes) * 100).toFixed(1)} % | ${ms(x.us)} ms | ${ms(y.us)} ms | ${((x.us / y.us - 1) * 100).toFixed(0)} % |`);
const sum = (r) => ({ bytes: total(r, 'bytes'), out: total(r, 'out'), us: total(r, 'us') });
console.log(`| Page | Bytes | Saved | C | ${best} | Gain |`);
console.log('|---|---:|---:|---:|---:|---:|');
for (const f of names.sort((x, y) => c[y].bytes - c[x].bytes)) row(f.replace('.html', ''), c[f], a[f]);
row(`all ${names.length} pages`, sum(c), sum(a));
console.log(`\n${num(Math.round(sum(c).bytes / sum(c).us))} MB/s in C, ${num(Math.round(sum(a).bytes / sum(a).us))} MB/s with ${best}`);
