// Size and speed of flick next to other HTML minifiers, over test/corpus.
// Sizes are corpus totals; gzip -6 and brotli -5 are typical on-the-fly levels.
import { execFileSync, spawnSync } from 'node:child_process';
import { readdirSync, readFileSync } from 'node:fs';
import { gzipSync, brotliCompressSync, constants } from 'node:zlib';
import minifyHtml from '@minify-html/node';
import { minify as hmt } from 'html-minifier-terser';

const dir = new URL('../test/corpus/', import.meta.url).pathname;
const flick = new URL('../build/flickschusterei', import.meta.url).pathname;
const files = readdirSync(dir).filter((f) => f.endsWith('.html')).map((f) => [f, readFileSync(dir + f)]);
const gz = (b) => gzipSync(b, { level: 6 }).length;
const br = (b) => brotliCompressSync(b, { params: { [constants.BROTLI_PARAM_QUALITY]: 5 } }).length;

const flickRun = (args) => async (buf) => execFileSync(flick, args, { input: buf, maxBuffer: 1 << 28 });
const tools = {
  'original': async (b) => b,
  'flickschusterei (default)': flickRun([]),
  'flickschusterei (comments all)': flickRun(['--comments', 'all']),
  'flickschusterei (collapse, DOM-exact)': flickRun(['--whitespace', 'collapse']),
  'minify-html (html only)': async (b) => minifyHtml.minify(b, {}),
  'minify-html (+css +js)': async (b) => minifyHtml.minify(b, { minify_css: true, minify_js: true }),
  'html-minifier-terser (html only)': async (b) => Buffer.from(await hmt(b.toString(), {
    collapseWhitespace: true, removeComments: true, removeAttributeQuotes: true, removeOptionalTags: true,
    collapseBooleanAttributes: true, removeRedundantAttributes: true, removeScriptTypeAttributes: true,
    removeStyleLinkTypeAttributes: true, sortAttributes: true, continueOnParseError: true })),
  'html-minifier-terser (+css +js)': async (b) => Buffer.from(await hmt(b.toString(), {
    collapseWhitespace: true, removeComments: true, removeAttributeQuotes: true, removeOptionalTags: true,
    collapseBooleanAttributes: true, removeRedundantAttributes: true, removeScriptTypeAttributes: true,
    removeStyleLinkTypeAttributes: true, sortAttributes: true, minifyCSS: true, minifyJS: true,
    continueOnParseError: true })),
};

const fmt = (n) => n.toLocaleString('en-US');
console.log(`${files.length} pages\n`);
console.log('tool'.padEnd(34) + 'raw'.padStart(12) + 'gzip -6'.padStart(12) + 'brotli -5'.padStart(12) + 'failed'.padStart(8) + 'ms'.padStart(9));
for (const [name, fn] of Object.entries(tools)) {
  let raw = 0, g = 0, b = 0, failed = 0, ms = 0;
  for (const [, buf] of files) {
    let out;
    const t0 = performance.now();
    try { out = await fn(buf); } catch { out = buf; failed++; }
    ms += performance.now() - t0;
    raw += out.length; g += gz(out); b += br(out);
  }
  console.log(name.padEnd(34) + fmt(raw).padStart(12) + fmt(g).padStart(12) + fmt(b).padStart(12) + String(failed).padStart(8) + fmt(Math.round(ms)).padStart(9));
}

// in-process throughput of the core, without process start-up
let bytes = 0, sec = 0;
for (const [f] of files) {
  const m = /(\d+) -> \d+ bytes, (\d+) MB\/s/.exec(spawnSync(flick, ['--bench', '50', '--chunk', '16384', dir + f]).stderr.toString());
  bytes += +m[1]; sec += +m[1] / (+m[2] * 1e6);
}
console.log(`\ncore throughput (16 KiB chunks, one core): ${Math.round(bytes / sec / 1e6)} MB/s`);
