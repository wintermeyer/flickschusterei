#!/usr/bin/env node
// Whole programs for js_rename and js_syntax: the scripts of the corpus and of
// the npm packages the tests use, then random programs from a small grammar,
// some with a character missing. Compared as in scope.mjs.
// Usage: node test/scripts.mjs [programs] [seed]
import { readdirSync, readFileSync } from 'node:fs';
import { jsCanon } from './dom.mjs';
import { BIN, random, runAll } from './util.mjs';

const count = Number(process.argv[2] ?? 20000);
const rnd = random(process.argv[3] ?? 1);
let bad = 0;

/** Minify the scripts, compare; returns how many became shorter by the two. */
function check(items) {
  const page = ([src, module]) => `<script${module ? ' type=module' : ''}>${src}</script>`;
  const text = (o) => o.replace(/^<script[^>]*>|<\/script>$/g, '');
  const out = runAll(BIN, ['--level', 'max'], items.map(page)).map(text);
  const plain = runAll(BIN, ['--level', 'max', '--disable', 'js-rename,js-syntax'], items.map(page)).map(text);
  let changed = 0;
  items.forEach(([src, module, name], i) => {
    if (out[i] !== plain[i]) changed++;
    const a = jsCanon(src, module), b = jsCanon(out[i], module);
    // What does not parse must not start to. Only "a - = b" may: the lexer
    // has always put that together, and no valid script has it.
    if (a.startsWith('ast:') ? a === b : !b.startsWith('ast:') || jsCanon(plain[i], module).startsWith('ast:')) return;
    if (bad++ < 10) {
      let k = 0;
      while (a[k] === b[k]) k++;
      console.log(`FAIL ${name ?? JSON.stringify(src)}\n   out: ${name ? '' : JSON.stringify(out[i])}\n   ${a.slice(Math.max(0, k - 80), k + 60)}\n   ${b.slice(Math.max(0, k - 80), k + 60)}`);
    }
  });
  return changed;
}

// The yardstick first: it has to see a wrong name and accept a right one.
for (const [a, b, same] of [
  ['function f(x){return x+y}', 'function f(e){return e+y}', true],
  ['function f(x){return x+y}', 'function f(y){return y+y}', false],
  ['function f(x){return()=>{let z=x;return z+x}}', 'function f(e){return()=>{let t=e;return t+e}}', true],
  ['function f(x){return()=>{let z=x;return z+x}}', 'function f(e){return()=>{let e=e;return e+e}}', false],
  ['var a=1', 'var b=1', false],
  ['if(a){b()}else c()', 'if(a)b();else c()', true],
  ['if(a){if(b)c()}else d()', 'if(a)if(b)c();else d()', false],
  ['a=true', 'a=!1', false],
]) if ((jsCanon(a, false) === jsCanon(b, false)) !== same) { console.log(`FAIL the comparison is wrong about ${b}`); bad++; }

// Scripts made to cost time or memory. Each has to be done at once.
const BIG = 1000000;
const many = (n, f) => Array.from({ length: n }, (_, i) => f(i));
const wrap = (n, open, inner, close) => open.repeat(n) + inner + close.repeat(n);
const names = many(60000, (i) => `v${i.toString(16)}`);
const LETTERS = [...'etanbcdfghijklmopqrsuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ'];
const short = LETTERS.flatMap((a) => LETTERS.map((b) => `${a}${b}1`));
// names whose place in the hash table is the same, as map_slot() computes it
const colliding = [];
for (const a of LETTERS) for (const b of LETTERS) for (const c of LETTERS) for (const d of LETTERS) {
  const v = [a, b, c, d].reduce((n, x, i) => n | x.charCodeAt(0) << (8 * i), 0);
  let h = Math.imul(-1, 0x9e3779b1) ^ Math.imul(v, 0x85ebca77);
  h ^= h >>> 15;
  if ((h & 0x3ffff) < 4000) colliding.push(a + b + c + d);
}
for (const [name, src] of Object.entries({
  'names that collide': `function f(first){return first}${colliding.join(';')}`,
  'a string in nested parameters': `x=${wrap(60, '(a=', `"${'x'.repeat(BIG)}"`, ')=>1')}`,
  'a template in nested parameters': `x=${wrap(60, '(a=', `\`${'x'.repeat(BIG)}\``, ')=>1')}`,
  'many names in deep blocks': `function f(${names}){${wrap(240, '{', names.join(';'), '}')}}`,
  'one name in deep blocks': `function f(a){${wrap(240, '{', 'a;'.repeat(BIG / 3), '}')}}`,
  'all short names taken': `${LETTERS.join(';')};${short.join(';')};${'(q=>q);'.repeat(BIG / 7)}`,
  'many small scripts': 'f(function(first){return first})</script><script>'.repeat(BIG / 50),
})) {
  const t0 = performance.now();
  runAll(BIN, ['--level', 'max'], [`<script>${src}</script>`]);
  const s = (performance.now() - t0) / 1000;
  if (s > 2) { console.log(`FAIL ${name}: ${s.toFixed(1)} s`); bad++; }
  if (process.env.VERBOSE) console.log(`${name}: ${s.toFixed(2)} s`);
}

const real = [];
const root = new URL('./', import.meta.url).pathname;
for (const f of readdirSync(`${root}node_modules`, { recursive: true })) {
  if (!/\.[cm]?js$/.test(f)) continue;
  const src = readFileSync(`${root}node_modules/${f}`, 'utf8').replace(/^#!.*/, '');
  if (!/<\/script|<!--/i.test(src) && src.length < 1e6) real.push([src, /^\s*(import|export)\b/m.test(src), f]);
}
for (const f of readdirSync(`${root}corpus`).filter((x) => x.endsWith('.html'))) {
  let n = 0;
  for (const m of readFileSync(`${root}corpus/${f}`, 'utf8').matchAll(/<script\b([^>]*)>([^]*?)<\/script/gi)) {
    if (/type=["']?(?!module|text\/javascript)/i.test(m[1]) || !m[2].trim()) continue;
    real.push([m[2], /type=["']?module/i.test(m[1]), `${f}, script ${++n}`]);
  }
}
const changed = check(real);

// ---- the grammar

const pick = (a) => a[rnd(a.length)];
const list = (n, f) => Array.from({ length: n }, f).join(',');
const w = () => pick(['', '', '', '', ' ', '\n', '/*c*/', '//c\n']);
const name = () => pick(['x', 'y', 'first', 'second', 'third', 'e', 't', 'a', '$', 'undefined']);
const key = () => pick(['"a"', '"b1"', "'c'", '"if"', '"1"', '"d-e"', '""', '"f\\u0061"', 'g', 'first', 'true', '5', '[x]']);
const object = (d) => `{${list(rnd(4), () => pick([
  () => `${w()}${key()}${w()}:${w()}${expr(d - 1)}${w()}`, () => name(), () => `m${rnd(9)}(${params(0)}){${body(d - 1)}}`,
  () => `...${expr(0)}`, () => `get g${rnd(9)}(){${body(d - 1)}}`])())}${pick(['', ''])}}`;
const target = (d) => (d <= 0 || rnd(3) ? name() : pick([
  () => `{${w()}${key()}${w()}:${w()}${target(d - 1)}${pick(['', '=1', `=${expr(0)}`])}${pick(['', ',', `,...${name()}`])}}`,
  () => `{${name()}${pick(['', '=1'])}}`, () => `[${target(d - 1)},,${target(d - 1)}${pick(['', ',', '=x'])}]`])());
const params = (d) => list(rnd(3), () => target(d) + pick(['', '', '=1', `=${expr(0)}`]));
const body = (d) => (d > 0 ? statement(d) : pick(['', ';', 'return x', 'return first', 'var first', 'x']));
function expr(d) {
  if (d <= 0) return pick([name(), name(), '1', '5000', '0.5', '"s"', 'true', 'false', 'undefined', '/r"a":/g', 'this']);
  return pick([
    () => object(d), () => `[${w()}${expr(d - 1)},${w()}${expr(d - 1)}${pick(['', ',', ',,'])}]`,
    () => `(${w()}${expr(d - 1)}${w()})`, () => `(${expr(d - 1)},${expr(d - 1)})`,
    () => `x?${w()}${expr(d - 1)}${w()}:${w()}${expr(d - 1)}`, () => `f(${w()}${expr(d - 1)},${expr(d - 1)}${pick(['', ','])})`,
    () => `${name()}${pick(['&&', '||', '??', '+', '=', '===', '<', ' in ', '-', '**', ',', '+=', '/'])}${w()}${expr(d - 1)}`,
    () => `(function ${pick(['', name(), 'first'])}(${params(1)}){${w()}${body(d - 1)}})`,
    () => `((${params(1)})=>{${w()}${body(d - 1)}})`, () => `(${pick(['', 'async'])}(${name()})=>${w()}(${expr(d - 1)}))`,
    () => `\`\${${w()}${expr(d - 1)}${w()}},"a":\``, () => `(class ${pick(['', 'first'])}{static "a"=${expr(d - 1)};["b"](${params(1)}){${body(d - 1)}}})`,
    () => `(${pick(['typeof ', 'void ', '!', '- ', 'new ', 'delete '])}${expr(d - 1)})`, () => `${name()}${pick(['.true', '?.x', '["a"]', '++', '.x()'])}`,
  ])();
}
const semi = () => pick([';', ';', '\n', ';;', '\n;']);
const block = (d) => {
  const s = rnd(3) ? `{${w()}${body(d)}${w()}}` : statement(d);
  // "if(a)function f(){}" is legacy that eslint-scope puts elsewhere
  return s.startsWith('function') ? `{${s}}` : s;
};
function statement(d) {
  const e = () => { const x = expr(d - 1); return /^[\s/*c]*(\{|class|function|let)/.test(x) ? `(${x})` : x; };
  if (d <= 0) return `${e()};`;
  return pick([
    () => `${e()}${semi()}`, () => `x=${w()}${expr(d)}${semi()}`, () => `{${w()}${body(d - 1)}}`,
    () => `${pick(['var', 'var', 'let', 'const'])} ${name()}=${w()}${expr(d - 1)}${semi()}`,
    () => `var ${target(1)}=${expr(d - 1)}${semi()}var ${name()}${semi()}`, () => `let ${name()}${semi()}let ${name()}${semi()}`,
    () => `if(${expr(d - 1)})${w()}${block(d - 1)}${pick(['', `else ${block(d - 1)}`])}`,
    () => `for(${pick(['var', 'let', 'const'])} ${target(1)} of ${expr(d - 1)})${block(d - 1)}`,
    () => `for(var ${name()}=0;x<1;x++)${block(d - 1)}`, () => `while(x)${block(d - 1)}`, () => `do ${block(d - 1)}while(x)${semi()}`,
    () => `function ${name()}(${params(1)}){${body(d - 1)}}`, () => `function f(${params(2)}){${statement(d - 1)}${statement(d - 1)}${body(0)}}`,
    () => `try{${body(d - 1)}}catch${pick(['', `(${target(1)})`])}{${body(d - 1)}}`,
    () => `switch(${expr(d - 1)}){case ${expr(d - 1)}:${w()}${body(d - 1)}\ndefault:${w()}{}}`,
    () => `l${rnd(1e8)}:${w()}{${body(d - 1)}}`, () => `(()=>{return ${expr(d - 1)}})()${semi()}`,
    () => `class ${name()}{#p=1;m(${params(1)}){return this.#p}static{${body(d - 1)}}}`,
  ])();
}

let valid = 0, shorter = 0, programs = 0;
while (programs < count && bad < 10) {
  const items = [];
  while (items.length < 500) {
    let src = pick(['', '', '', '"use strict";']);
    for (let n = 1 + rnd(3); n > 0; n--) src += statement(3);
    if (src.length > 2000) continue;
    // one in ten is broken on purpose; a few of the others are by chance
    if (!rnd(10)) { const i = rnd(src.length); src = src.slice(0, i) + src.slice(i + 1 + rnd(3)); }
    if (jsCanon(src, false).startsWith('ast:')) valid++;
    items.push([src, false]);
  }
  shorter += check(items);
  programs += items.length;
}
console.log(bad ? `scripts: ${bad} differences` : `scripts: ${real.length} real ones (${changed} rewritten), ${programs} random programs (${valid} valid, ${shorter} rewritten) ok`);
process.exit(bad ? 1 : 0);
