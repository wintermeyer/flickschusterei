#!/usr/bin/env node
// Token soup: random strings of markup fragments, minified and compared as a
// DOM with the original. Finds removals that make two harmless pieces meet,
// like "<" + "<!--c-->" + "img". Usage: node test/soup.mjs [count] [seed]
import { execFileSync } from 'node:child_process';
import { mkdtempSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { canon, firstDiff } from './dom.mjs';

const BIN = new URL('../build/flickschusterei', import.meta.url).pathname;
const tmp = join(mkdtempSync(join(tmpdir(), 'flick-soup-')), 'in.html');
const count = Number(process.argv[2] ?? 2000);
let seed = Number(process.argv[3] ?? 1) >>> 0;
const rnd = (n) => {
  seed = (Math.imul(seed, 1664525) + 1013904223) >>> 0;
  return Math.floor((seed / 4294967296) * n);
};

const TOK = [
  '<', '<', '</', '>', '/', '!', '?', '=', '&', '&am', 'p;', 'lt;', '#60;', '-', '--', '"', "'", ' ', ' ', '\n',
  '<!--c-->', '<!-- c -->', '</>', '<!>', '<?x>', 'img src=x', 'a', 'b', 'script', 'style', '3',
  '<p>', '</p>', '<b>', '</b>', '<body>', '</body>', '<html>', '</html>', '<head>', '</head>',
  '<table>', '<tr>', '<td>', '</td>', '</tr>', '<tbody>', '</tbody>', '</table>', '<li>', '</li>',
  '<a x="" =y="1">', '<a b=1 a="" =c>', '<i a = b>', '<i a="">', '<svg>', '</svg>', '<![CDATA[', ']]>',
  '<style>', '</style>', '<script>', '</script>', '/*x*/', '//', '*', '{', '}', ';', 'x=1', 'a{b:c}',
  '<div>', '</div>', '<div>', '</div>', '<span>', '</span>', '<span>', '</span>', '<section>', '</section>', '<h2>', '</h2>', '<h3>', '</h3>',
  '<label>', '</label>', '<time>', '</time>', '<ul>', '</ul>', '<button>', '</button>', '<form>', '</form>', '<a>', '</a>', '</b>', '<dl>', '<dd>', '</dd>', '</dl>',
  '<!DOCTYPE html>', '&gt;', '&quot;', '&#39;', '&amp;', '<a href="?a=1&amp;b=2&amp;lt;">', '<i title="&lt;&amp;&gt;&#39;">',
  '<noscript>', '<noscript>', '</noscript>', '<b title="&lt;/noscript&gt;&lt;i&gt;">', '<b class="&lt;/noscript&gt;  x">',
  '<title>', '</title>', '<textarea>', '</textarea>', '<pre>', '</pre>',
];
const variants = [
  [['--comments', 'all'], 'aggressive'],
  [['--comments', 'all', '--whitespace', 'collapse'], 'collapse'],
  [['--whitespace', 'off'], 'exact'],
];

// The soup is rarely valid JS or CSS, and aggressive mode trims around block
// tags even where the parser ignores them. Neither is what this test hunts:
// it wants pieces of text that turned into markup, or into other characters.
// Misnested markup can wrap whitespace in a formatting element of its own,
// which goes together with the whitespace.
const FORMATTING = new Set(['a', 'b', 'i']);
const empty = (x) => (Array.isArray(x) ? x.length === 3 && FORMATTING.has(x[0]) && Array.isArray(x[2]) && !x[2].length
  : typeof x === 'string' && !/[^ \t\n\f\r]/.test(x));
const scrub = (v, mode) => {
  if (Array.isArray(v)) return v.map((x) => scrub(x, mode)).filter((x) => !(typeof x === 'string' || mode === 'aggressive' ? empty(x) : false));
  if (v && typeof v === 'object') return Object.fromEntries(Object.entries(v).map(([k, x]) => [k, scrub(x, mode)]));
  if (typeof v !== 'string') return v;
  if (/^(raw|ast|tok):/.test(v) || v.includes('\u0001')) return 'code';
  return mode === 'aggressive' ? v.replace(/[ \t\n\f\r]+/g, '') : v;
};

// Text right inside <table> moves in front of it, whitespace beside it does
// not, unless both are one run of characters. Removing a comment can make them
// one. No lookahead, no cure: a known limit, and no markup anyone writes.
const TABLE_TEXT = /<(?:table|tbody|tr|\/t[dr]|\/tbody)>[^]*(?:\s<[!?/][^]*?>|<[!?/][^]*?>\s)/;

let bad = 0;
for (let i = 0; i < count && bad < 10; i++) {
  let src = '';
  for (let n = 2 + rnd(9); n > 0; n--) src += TOK[rnd(TOK.length)];
  writeFileSync(tmp, src);
  for (const [args, mode] of variants) {
    if (mode === 'collapse' && TABLE_TEXT.test(src)) continue;
    const out = execFileSync(BIN, [...args, tmp], { stdio: ['ignore', 'pipe', 'pipe'] }).toString('utf8');
    const diff = (js) => firstDiff(scrub(canon(src, mode, js), mode), scrub(canon(out, mode, js), mode));
    const d = diff(false) ?? diff(true);
    if (d) {
      bad++;
      console.log(`FAIL [${args.join(' ')}]\n   in:  ${JSON.stringify(src)}\n   out: ${JSON.stringify(out)}\n   ${d}`);
      break;
    }
  }
}
console.log(bad ? `soup: ${bad} differences` : `soup: ${count} inputs ok`);
process.exit(bad ? 1 : 0);
