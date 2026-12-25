// What the levels and the bolder features buy and what they cost: corpus
// totals and the time the core needs.
import { files, minify, ms, num, sizes, time, total } from './run.mjs';

const configs = [
  ['`safe`', []],
  ['`standard`', ['--level', 'standard']],
  ['`max`', ['--level', 'max']],
  ...['js_rename', 'js_syntax', 'js_rewrite', 'svg_path', 'lenient', 'entities'].map((f) => [`\`max\` without \`${f}\``, ['--level', 'max', '--disable', f.replace(/_/g, '-')]]),
];

const times = time(configs.map(([, args]) => args));
console.log('| | raw | gzip -6 | brotli -5 | time | throughput |');
console.log('|---|---:|---:|---:|---:|---:|');
configs.forEach(([name, args], i) => {
  const us = total(times[i], 'us');
  console.log(`| ${name} | ${sizes(files.map((f) => minify(args, f))).join(' | ')} | ${ms(us)} ms | ${num(Math.round(total(times[i], 'bytes') / us))} MB/s |`);
});
