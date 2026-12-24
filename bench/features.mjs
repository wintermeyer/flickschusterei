// What `entities` and `lenient` buy and what they cost: corpus totals with
// each of them switched off, and the time the core needs (16 KiB chunks, one
// core, fastest of five runs per page).
import { execFileSync, spawnSync } from 'node:child_process';
import { readdirSync } from 'node:fs';
import { gzipSync, brotliCompressSync, constants } from 'node:zlib';

const dir = new URL('../test/corpus/', import.meta.url).pathname;
const flick = new URL('../build/flickschusterei', import.meta.url).pathname;
const files = readdirSync(dir).filter((f) => f.endsWith('.html'));
const off = (...names) => names.flatMap((n) => ['--disable', n]);
const configs = [
  ['defaults', []],
  ['without `lenient`', off('lenient')],
  ['without `entities`', off('entities')],
  ['without both', off('lenient', 'entities')],
];
const num = (n) => n.toLocaleString('en-US');

console.log('| | raw | gzip -6 | brotli -5 | time | throughput |');
console.log('|---|---:|---:|---:|---:|---:|');
for (const [name, args] of configs) {
  let raw = 0, gz = 0, br = 0, bytes = 0, sec = 0;
  for (const f of files) {
    const out = execFileSync(flick, [...args, dir + f], { maxBuffer: 1 << 28 });
    raw += out.length;
    gz += gzipSync(out, { level: 6 }).length;
    br += brotliCompressSync(out, { params: { [constants.BROTLI_PARAM_QUALITY]: 5 } }).length;
    let best = 0, n = 0;
    for (let i = 0; i < 5; i++) {
      const m = /(\d+) -> \d+ bytes, (\d+) MB\/s/.exec(
        spawnSync(flick, [...args, '--bench', '60', '--chunk', '16384', dir + f]).stderr.toString());
      n = +m[1];
      if (+m[2] > best) best = +m[2];
    }
    bytes += n;
    sec += n / (best * 1e6);
  }
  console.log(`| ${name} | ${num(raw)} | ${num(gz)} | ${num(br)} | ${(sec * 1e3).toFixed(2)} ms | ${num(Math.round(bytes / sec / 1e6))} MB/s |`);
}
