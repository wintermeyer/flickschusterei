// What `entities` and `lenient` buy and what they cost: corpus totals with
// each of them switched off, and the time the core needs.
import { files, minify, ms, num, sizes, time, total } from './run.mjs';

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
  const us = total(times[i], 'us');
  console.log(`| ${name} | ${sizes(files.map((f) => minify(args, f))).join(' | ')} | ${ms(us)} ms | ${num(Math.round(total(times[i], 'bytes') / us))} MB/s |`);
});
