// node diff.mjs <file> <mode> [flick args...]: show where the DOM of the minified file differs
import { execFileSync } from 'node:child_process';
import { readFileSync } from 'node:fs';
import { canon, firstDiff } from './dom.mjs';
const [file, mode, ...args] = process.argv.slice(2);
const src = readFileSync(file);
const out = execFileSync(new URL('../build/flickschusterei', import.meta.url).pathname, args, { input: src, maxBuffer: 1 << 28 });
console.log(firstDiff(canon(src.toString(), mode), canon(out.toString(), mode)) ?? 'same DOM');
