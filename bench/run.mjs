// Times the core over the corpus: 16 KiB chunks, one core. The pages take turns
// and the fastest pass of each counts. Several configurations are measured in
// alternation, so that a slow moment of the machine hits all of them.
import { spawnSync } from 'node:child_process';
import { readdirSync } from 'node:fs';

export const dir = new URL('../test/corpus/', import.meta.url).pathname;
export const flick = new URL('../build/flickschusterei', import.meta.url).pathname;
export const files = readdirSync(dir).filter((f) => f.endsWith('.html'));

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
