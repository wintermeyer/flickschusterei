// Times the core over the corpus: 16 KiB chunks, one core. The pages take turns
// and the fastest pass of each counts. Several configurations are measured in
// alternation, so that a slow moment of the machine hits all of them.
import { execFileSync, spawnSync } from 'node:child_process';
import { readdirSync } from 'node:fs';
import { gzipSync, brotliCompressSync, constants } from 'node:zlib';

export const dir = new URL('../test/corpus/', import.meta.url).pathname;
export const flick = new URL('../build/flickschusterei', import.meta.url).pathname;
export const files = readdirSync(dir).filter((f) => f.endsWith('.html'));

/** The pages named on the command line, without .html, or all. */
export function pick(pages) {
  const unknown = pages.find((p) => !files.includes(`${p}.html`));
  if (unknown) throw new Error(`no page ${unknown} in test/corpus`);
  return pages.length ? pages.map((p) => `${p}.html`) : files;
}

export const minify = (args, file) => execFileSync(flick, [...args, dir + file], { maxBuffer: 1 << 28 });

/** Brotli at quality 5, a usual setting for pages compressed on the fly. */
export const brotli = (d) => brotliCompressSync(d, { params: { [constants.BROTLI_PARAM_QUALITY]: 5 } });

/** Sizes of a list of documents: raw, and at typical on-the-fly levels. */
export function sizes(docs) {
  const sum = (f) => num(docs.reduce((n, d) => n + f(d).length, 0));
  return [sum((d) => d), sum((d) => gzipSync(d, { level: 6 })),
    sum(brotli)];
}

/** configs: argument lists. Returns, per config, a map file -> { bytes, out, us }. */
export function time(configs, names = files, repeats = 5) {
  const best = configs.map(() => ({}));
  for (let i = 0; i < repeats; i++) {
    configs.forEach((args, c) => {
      const r = spawnSync(flick, [...args, '--bench', '40', '--chunk', '16384', ...names], { cwd: dir });
      if (r.status !== 0) throw new Error(r.stderr.toString());
      for (const m of r.stdout.toString().matchAll(/^(.+): (\d+) -> (\d+) bytes, ([\d.]+) us$/gm)) {
        const x = { bytes: +m[2], out: +m[3], us: +m[4] };
        if (!(best[c][m[1]]?.us <= x.us)) best[c][m[1]] = x;
      }
    });
  }
  return best;
}

export const total = (r, key) => Object.values(r).reduce((n, x) => n + x[key], 0);
export const num = (n) => n.toLocaleString('en-US');
export const ms = (us) => (us / 1e3).toFixed(2);
