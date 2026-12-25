// The pages on which another minifier gives a smaller download than ours, after
// brotli -5: first with the comments that frameworks need, then without any.
// A size jumps by some bytes when a text merely moves, so each is the mean over
// six copies with a comment of another length in front.
import { readFileSync } from 'node:fs';
import { brotli, dir, files, minify, num } from './run.mjs';
import { all, noComments } from './tools.mjs';

const COPIES = 6;
function size(doc) {
  let n = 0;
  for (let i = 0; i < COPIES; i++) n += brotli(Buffer.concat([Buffer.from(`<!--${'x'.repeat(i * 7)}-->`), doc])).length;
  return Math.round(n / COPIES);
}

for (const [what, args, tools] of [['comments kept', [], all], ['no comments', ['--comments', 'all'], noComments]]) {
  let behind = 0;
  for (const f of files) {
    const ours = size(minify(['--level', 'max', ...args], f));
    const better = [];
    for (const [name, tool] of Object.entries(tools)) {
      const n = ours - size(Buffer.from(await tool(readFileSync(dir + f))));
      if (n > 0) better.push(`${name} ${num(n)} smaller`);
    }
    if (better.length) { behind++; console.log(`${f}: ${num(ours)} bytes; ${better.join(', ')}`); }
  }
  console.log(`${what}: smallest on ${files.length - behind} of ${files.length} pages\n`);
}
