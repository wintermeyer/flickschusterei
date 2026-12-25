#!/usr/bin/env node
// Token soup for the CSS and JavaScript lexers: random strings of tokens,
// comments and whitespace inside <style>, <script> and style="". The token
// stream (css-tree) or the syntax tree (acorn) has to stay the same.
// Usage: node test/lexsoup.mjs [count] [seed]
import { execFileSync } from 'node:child_process';
import { mkdtempSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { cssCanon, jsCanon } from './dom.mjs';

const BIN = new URL('../build/flickschusterei', import.meta.url).pathname;
const tmp = join(mkdtempSync(join(tmpdir(), 'flick-lexsoup-')), 'in.html');
const count = Number(process.argv[2] ?? 60000);
let seed = Number(process.argv[3] ?? 1) >>> 0;
const rnd = (n) => {
  seed = (Math.imul(seed, 1664525) + 1013904223) >>> 0;
  return Math.floor((seed / 4294967296) * n);
};
const pick = (a) => a[rnd(a.length)];

const CSS = ['a', 'b', 'and', 'url', 'ur', 'l', 'not', '(', ')', '(x)', '{', '}', '[', ']', ':', ';', ',', '.', '#', '@media', '@',
  '5', '%', 'px', '.5', '+', '-', '--x', '*', '>', '~', '=', '|', '!important', '"s;  /*"', "'q'", 'url(a  b)', 'url( x;y )',
  '\\', '\\41 ', '\\{', ' ', ' ', '  ', '\n', '/**/', '/* c */', '/*;*/', '/', '<', 'color', 'red', 'calc(1px + 2px)', '1e3', 'u+a'];
// Not in here: "of", "yield" and "let c" without a semicolon. A slash after them
// is a division or a regex depending on the grammar, which a lexer cannot see.
const JS = ['a', 'b', 'x1', '1', '1.', '.5', '0x1f', 'return', 'typeof', 'if(a)', 'while(b)', 'else', 'in', 'let c;', 'new', 'async',
  '(', ')', '[', ']', '{', '}', ';', ';', ',', '.', '?.', '=>', '=', '==', '+', '+', '++', '-', '-', '--', '*', '/', '%', '<', '>', '!', '&&', '?', ':',
  '"s  //"', "'q\\'  '", '`t  ${', '}  `', '`u  /**/`', '/re  [/]"/g', '/=x/', '//c\n', '/* c */', '/*\n*/', ' ', ' ', '  ', '\n', '\n', '\r\n', '\u2028', '\u00a0', '\ufeff', '\u3000', 'é', 'こ', '$', '#p'];

// Many snippets share one document, so that one process checks a lot of them.
const PER = 400;
let bad = 0, judged = 0;
for (let i = 0; i < count && bad < 10; i += PER) {
  const items = [];
  for (let k = 0; k < PER; k++) {
    const kind = rnd(3);
    let src = '', tries = 0;
    do {
      src = '';
      for (let n = 1 + rnd(kind === 1 ? 7 : 9); n > 0; n--) src += pick(kind === 1 ? JS : CSS);
      // only programs that parse can be judged
    } while (kind === 1 && ++tries < 200 && !jsCanon(src, false).startsWith('ast:'));
    // these would swallow the snippets after it
    if (/<!--|<\/s/.test(src)) src = 'a';
    if (kind === 2) src = src.replace(/"/g, "'");
    items.push([kind, src]);
  }
  writeFileSync(tmp, items.map(([kind, src]) =>
    kind === 0 ? `<style>${src}</style>` : kind === 1 ? `<script>${src}</script>` : `<b style="${src}">x</b>`).join('<hr>'));
  const flags = pick([[], ['--cpu', 'c'], ['--chunk', '7']]);
  const out = execFileSync(BIN, ['--disable', 'attr-quotes', ...flags, tmp]).toString('utf8').split('<hr>');
  if (out.length !== items.length) { console.log('FAIL the document fell apart'); bad++; continue; }
  items.forEach(([kind, src], k) => {
    const m = /^<(?:style|script)>([^]*)<\/(?:style|script)>$/.exec(out[k]) || /^<b(?: style(?:="([^]*)")?)?>x<\/b>$/.exec(out[k]);
    const got = m ? m[1] ?? '' : null;
    const canon = kind === 1 ? (s) => jsCanon(s, false) : cssCanon;
    if (kind === 1 && !canon(src).startsWith('ast:')) return;
    judged++;
    if (got === null || canon(src) !== canon(got)) {
      if (bad++ < 10) console.log(`FAIL [${flags.join(' ')}] ${['style', 'script', 'style=""'][kind]}\n   in:  ${JSON.stringify(src)}\n   out: ${JSON.stringify(got ?? out[k])}`);
    }
  });
}
console.log(bad ? `lexsoup: ${bad} differences` : `lexsoup: ${judged} snippets ok`);
process.exit(bad ? 1 : 0);
