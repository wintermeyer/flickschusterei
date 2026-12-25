// node diff.mjs <file> <mode> [flick args...]: show where the DOM of the minified file differs
import { readFileSync } from 'node:fs';
import { canon, firstDiff } from './dom.mjs';
import { BIN, run } from './util.mjs';
const [file, mode, ...args] = process.argv.slice(2);
const src = readFileSync(file);
const out = run(BIN, args, src);
console.log(firstDiff(canon(src.toString(), mode), canon(out.toString(), mode)) ?? 'same DOM');
