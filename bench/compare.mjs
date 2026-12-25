// Size and speed next to other HTML minifiers, over test/corpus or single pages.
// Sizes are totals; gzip -6 and brotli -5 are typical on-the-fly levels.
// Everything is timed without process start-up: the fastest of `runs` passes,
// for our rows by the core itself (run.mjs).
// Usage: node compare.mjs [page...]
import { readFileSync } from 'node:fs';
import { dir, minify, num, pick, sizes, time, total } from './run.mjs';
import { all, htmlOnly, noComments } from './tools.mjs';

const pages = process.argv.slice(2);
const names = pick(pages);
const docs = names.map((f) => readFileSync(dir + f));
const runs = pages.length ? 7 : 1;

// ours are argument lists, the others functions
const tools = {
  original: null,
  'flickschusterei safe (default)': [],
  'flickschusterei standard': ['--level', 'standard'],
  'flickschusterei max': ['--level', 'max'],
  ...htmlOnly,
  ...all,
  'flickschusterei max, no comments': ['--level', 'max', '--comments', 'all'],
  ...noComments,
};

const table = (...cells) => console.log(cells[0].padEnd(46) + cells.slice(1).map((c) => String(c).padStart(12)).join(''));
console.log(`${names.length} pages, ${num(docs.reduce((n, b) => n + b.length, 0))} bytes\n`);
table('tool', 'raw', 'gzip -6', 'brotli -5', 'failed', 'ms');
for (const [name, tool] of Object.entries(tools)) {
  if (Array.isArray(tool)) {
    table(name, ...sizes(names.map((f) => minify(tool, f))), 0, (total(time([tool], names)[0], 'us') / 1e3).toFixed(2));
    continue;
  }
  let failed = 0, ms = 0;
  const outs = [];
  for (const doc of docs) {
    let out = doc, best = Infinity;
    try {
      for (let i = 0; tool && i < runs; i++) {
        const t0 = performance.now();
        out = await tool(doc);
        best = Math.min(best, performance.now() - t0);
      }
      if (tool) ms += best;
    } catch (e) {
      out = doc; failed++;
      console.error(`${name}: ${String(e).slice(0, 200)}`);
    }
    outs.push(Buffer.from(out));
  }
  table(name, ...sizes(outs), failed, num(Math.round(ms * 10) / 10));
}
