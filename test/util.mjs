// What the test scripts share: the binaries and a repeatable random number.
import { execFileSync } from 'node:child_process';
import { existsSync, mkdtempSync, readdirSync, readFileSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

export const BIN = new URL('../build/flickschusterei', import.meta.url).pathname;
export const ASAN = new URL('../build/flickschusterei-asan', import.meta.url).pathname;
export const CORPUS = new URL('./corpus/', import.meta.url).pathname;
/** The names of the pages in test/corpus. */
export const corpus = () => (existsSync(CORPUS) ? readdirSync(CORPUS).filter((f) => f.endsWith('.html')) : []);

const dir = mkdtempSync(join(tmpdir(), 'flick-test-'));
const exec = (bin, args) => execFileSync(bin, args, {
  maxBuffer: 1 << 28, timeout: 300000, stdio: ['ignore', 'pipe', 'pipe'],
  env: { ...process.env, ASAN_OPTIONS: 'detect_leaks=0' },
});

/**
 * One document. It goes through a file: piping megabytes into a child's stdin
 * from execFileSync has left the child waiting for end-of-file on macOS.
 */
export function run(bin, args, input) {
  const file = join(dir, 'in.html');
  writeFileSync(file, input);
  return exec(bin, [...args, file]);
}

/** Many small documents in one process; returns the results as strings. */
export function runAll(bin, args, inputs) {
  const names = inputs.map((_, i) => join(dir, `${i}.html`));
  names.forEach((f, i) => writeFileSync(f, inputs[i]));
  exec(bin, ['-i', ...args, ...names]);
  return names.map((f) => readFileSync(f, 'utf8'));
}

/** Scripts as [source, module]: each at level max, and without js_rename and js_syntax. */
export function minifyScripts(items) {
  const pages = items.map(([src, module]) => `<script${module ? ' type=module' : ''}>${src}</script>`);
  return [[], ['--disable', 'js-rename,js-syntax']].map((off) => runAll(BIN, ['--level', 'max', ...off], pages)
    .map((o) => o.replace(/^<script[^>]*>|<\/script>$/g, '')));
}

/** Returns rnd(n), a number from 0 to n - 1. */
export function random(seed) {
  let s = Number(seed) >>> 0;
  return (n) => {
    s = (Math.imul(s, 1664525) + 1013904223) >>> 0;
    return Math.floor((s / 4294967296) * n);
  };
}
