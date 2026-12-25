// What `entities` and `lenient` buy and what they cost: corpus totals with
// each of them switched off, and the time the core needs.
import { execFileSync } from 'node:child_process';
import { gzipSync, brotliCompressSync, constants } from 'node:zlib';
import { dir, files, flick, ms, num, time, total } from './run.mjs';

const off = (...names) => names.flatMap((n) => ['--disable', n]);
const configs = [
  ['defaults', []],
  ['without `lenient`', off('lenient')],
  ['without `entities`', off('entities')],
  ['without both', off('lenient', 'entities')],
];

const times = time(configs.map(([, args]) => args));
console.log('| | raw | gzip -6 | brotli -5 | time | throughput |');
console.log('|---|---:|---:|---:|---:|---:|');
configs.forEach(([name, args], i) => {
  let raw = 0, gz = 0, br = 0;
  for (const f of files) {
    const out = execFileSync(flick, [...args, dir + f], { maxBuffer: 1 << 28 });
    raw += out.length;
    gz += gzipSync(out, { level: 6 }).length;
    br += brotliCompressSync(out, { params: { [constants.BROTLI_PARAM_QUALITY]: 5 } }).length;
  }
  const us = total(times[i], 'us');
  console.log(`| ${name} | ${num(raw)} | ${num(gz)} | ${num(br)} | ${ms(us)} ms | ${num(Math.round(total(times[i], 'bytes') / us))} MB/s |`);
});
