#!/usr/bin/env node
// Every switch by itself: only it on, and everything but it. The DOM has to
// stay the same, and what is switched off has to stay byte for byte.
// Usage: node test/switches.mjs
import { readdirSync, readFileSync } from 'node:fs';
import { canon, firstDiff } from './dom.mjs';
import { BIN, runAll } from './util.mjs';

const dir = new URL('./corpus/', import.meta.url).pathname;
const header = readFileSync(new URL('../src/flick.h', import.meta.url), 'utf8');
const features = [...header.matchAll(/^ {4}X\((\w+),/gm)].map((m) => m[1].replace(/_/g, '-'));
const pages = readdirSync(dir).filter((f) => f.endsWith('.html')).map((f) => readFileSync(dir + f, 'utf8')).filter((s) => s.length < 150000);
pages.push('<script> var a = "x" ; function f ( long ) { return true + long } </script><script type=application/ld+json> { "a" : 1 } </script>'
  + '<style> a { b : c } </style><p  style=" a : b " onclick=" f( 1 ) " class="  b  a ">x &amp; y<svg xmlns="http://www.w3.org/2000/svg"><path d="M 1 , 2 L 3 , 4"></path></svg>');

let bad = 0;
const fail = (msg) => { bad++; console.log(`FAIL ${msg}`); };
if (features.length < 20) fail('the features are no longer where this test looks for them');

const parts = (html, re) => [...html.matchAll(re)].map((m) => m[1]).filter((s) => s.trim());
const SCRIPT = /<script\b[^>]*>([^]*?)<\/script/gi;
// what a list of switches leaves alone once it is off
const untouched = {
  'js,json': SCRIPT,
  css: /<style\b[^>]*>([^]*?)<\/style/gi,
  'attr-js': /\son\w+="([^"&]*)"/g,
};

const known = pages.map(() => ({}));
const original = (i, mode) => (known[i][mode] ??= canon(pages[i], mode));
function check(name, args, mode) {
  runAll(BIN, args, pages).forEach((out, i) => {
    if (out.length > pages[i].length) fail(`${name}: page ${i} grew`);
    const d = firstDiff(original(i, mode), canon(out, mode));
    if (d) fail(`${name}: page ${i}: DOM differs at ${d}`);
  });
}

if (runAll(BIN, ['--level', 'none'], pages).some((out, i) => out !== pages[i])) fail('level none changes something');
for (const f of features) {
  check(`only ${f}`, ['--level', 'none', '--enable', f], 'exact');
  check(`all but ${f}`, ['--level', 'max', '--disable', f], 'aggressive');
}
for (const [list, re] of Object.entries(untouched)) {
  const out = runAll(BIN, ['--level', 'max', '--disable', list, '--disable', 'attr-quotes'], pages);
  pages.forEach((src, i) => {
    const page = (s) => parts(s, re).join('\u0001');
    if (page(src) !== page(out[i])) fail(`${list} off: page ${i} has other code`);
  });
}
console.log(bad ? `switches: ${bad} FAILURES` : `switches: ${features.length} features on and off, ${pages.length} pages ok`);
process.exit(bad ? 1 : 0);
