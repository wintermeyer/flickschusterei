// Canonical form of a parsed document, used to prove that minified and
// original HTML build the same DOM.
import { parse } from 'parse5';
import * as acorn from 'acorn';
import * as csstree from 'css-tree';
import { scriptForm } from './scope.mjs';

const BOOL = new Set(('allowfullscreen async autofocus autoplay checked controls default defer ' +
  'disabled formnovalidate hidden inert ismap itemscope loop multiple muted nomodule novalidate ' +
  'open playsinline readonly required reversed selected').split(' '));
const JS_MIME = new Set(['text/javascript', 'application/javascript']);
const JS_TYPES = new Set(['', 'module', 'text/javascript', 'application/javascript',
  'text/ecmascript', 'application/ecmascript', 'application/x-javascript', 'text/jscript',
  'text/livescript', 'text/x-javascript']);
const JSON_TYPES = new Set(['application/json', 'application/ld+json', 'importmap', 'speculationrules']);
const WS = /[ \t\n\f\r]+/g;

// The same scripts and styles come by once per mode and configuration.
function memo(f) {
  const seen = new Map();
  return (src, arg) => {
    const key = (arg ? 'm' : 's') + src;
    if (!seen.has(key)) {
      if (seen.size > 2000) seen.clear();
      seen.set(key, f(src, arg));
    }
    return seen.get(key);
  };
}

export const jsCanon = memo((src, module) => {
  for (const sourceType of module ? ['module'] : ['script', 'module']) {
    let ast;
    try {
      ast = acorn.parse(src, { ecmaVersion: 'latest', sourceType, ranges: true, allowReturnOutsideFunction: true, allowHashBang: true });
    } catch { continue; }
    return 'ast:' + scriptForm(ast, sourceType === 'module');
  }
  try {
    const out = [];
    for (const t of acorn.tokenizer(src, { ecmaVersion: 'latest' })) {
      out.push(t.type.label + ':' + (t.value && t.value.pattern ? t.value.pattern + '/' + t.value.flags : t.value));
    }
    for (let i = 1; i < out.length; i++) if (out[i].startsWith(':')) out[i - 1] = out[i - 1].replace(/^(string|name):/, 'key:');
    return 'tok:' + out.join('\u0001');
  } catch { /* not JS we can judge */ }
  return 'raw:' + src;
});

// Token stream without whitespace and comments; a ";" right before "}" or
// at the very end carries no meaning either.
export const cssCanon = memo((src) => {
  const out = [];
  try {
    csstree.tokenize(src, (type, start, end) => {
      const name = csstree.tokenNames[type];
      if (name === 'whitespace-token' || name === 'comment-token') return;
      let t = src.slice(start, end);
      // whitespace around the address in url( x ) is not part of it
      if (name === 'url-token' || name === 'bad-url-token') t = t.replace(/^(url\()[ \t\n\f\r]+|[ \t\n\f\r]+(\))$/gi, '$1$2');
      // the space that ends a hex escape says nothing where the token ends anyway
      t = t.replace(/(\\[0-9a-f]{1,6})[ \t\n\f\r]$/i, '$1');
      if ((t === '}' || t === ';') && out[out.length - 1] === ';') out.pop();
      out.push(t);
    });
  } catch {
    return src;
  }
  if (out[out.length - 1] === ';') out.pop();
  return out.join('\u0001');
});

// Path data as a flat list: every command spelled out, every number a number.
const PATH_ARGS = { m: 2, l: 2, h: 1, v: 1, c: 6, s: 4, q: 4, t: 2, a: 7, z: 0 };
export function pathCanon(d) {
  const out = [];
  const re = /[\s,]*(?:([a-z])|([+-]?(?:\d+\.\d+|\.\d+|\d+)))/giy;
  const flag = /[\s,]*([01])/y;
  let cmd = null, args = [], pos = 0;
  const next = (r) => {
    r.lastIndex = pos;
    const m = r.exec(d);
    if (m) pos = r.lastIndex;
    return m;
  };
  for (;;) {
    if (cmd && cmd.toLowerCase() === 'a' && (args.length === 3 || args.length === 4)) {
      const m = next(flag);
      if (!m) return 'raw:' + d;
      args.push(m[1]);
      continue;
    }
    const m = next(re);
    if (!m) break;
    if (m[1]) {
      if (args.length || !(m[1].toLowerCase() in PATH_ARGS)) return 'raw:' + d;
      cmd = m[1];
      if (cmd === 'z' || cmd === 'Z') out.push(cmd);
      continue;
    }
    if (!cmd || cmd === 'z' || cmd === 'Z') return 'raw:' + d;
    args.push(Number(m[2]) + 0);
    if (args.length === PATH_ARGS[cmd.toLowerCase()]) {
      out.push(cmd + args.join(' '));
      args = [];
      cmd = cmd === 'M' ? 'L' : cmd === 'm' ? 'l' : cmd;
    }
  }
  return args.length || d.slice(pos).trim() ? 'raw:' + d : out.join(';');
}

const SVG = 'http://www.w3.org/2000/svg';

function attrs(node) {
  const tag = node.tagName;
  const out = {};
  for (const a of node.attrs) {
    const name = (a.prefix ? a.prefix + ':' : '') + a.name;
    if (name in out) continue;
    let v = a.value;
    const lv = v.trim().toLowerCase();
    // the parser puts an inline <svg> into its namespace with or without these
    if (tag === 'svg' && (name === 'xmlns' ? v === SVG : name === 'xmlns:xlink' && v === 'http://www.w3.org/1999/xlink')) continue;
    if (node.namespaceURI === SVG && tag === 'path' && name === 'd') v = pathCanon(v);
    else if (node.namespaceURI === SVG && name === 'points') v = pathCanon('M' + v);
    else if (name === 'class') v = v.split(WS).filter(Boolean).sort().join(' ');
    else if (name === 'style') v = cssCanon(v);
    else if (/^on./.test(name) && name !== 'open') v = jsCanon(v, false);
    else if (BOOL.has(name) && lv === name) v = '';
    else if (name === 'type' && tag === 'script' && JS_MIME.has(lv)) continue;
    else if (name === 'language' && tag === 'script' && lv === 'javascript') continue;
    else if (name === 'type' && (tag === 'style' || tag === 'link') && lv === 'text/css') continue;
    out[name] = v;
  }
  return Object.keys(out).sort().map((k) => [k, out[k]]);
}

// mode: 'collapse' keeps every whitespace run as one space, 'aggressive'
// additionally ignores leading/trailing whitespace of text nodes.
// With scripting the parser reads <noscript> as raw text. What is in there is
// not compared then, only that nothing got out.
export function canon(html, mode, scripting = false) {
  const doc = parse(html, { scriptingEnabled: scripting });
  const walk = (node, pre) => {
    if (node.nodeName === '#documentType') return ['!', node.name, node.publicId, node.systemId];
    const tag = node.tagName;
    if (scripting && tag === 'noscript') return [tag, attrs(node), []];
    const kids = [];
    let text = null;
    const flush = () => {
      if (text === null) return;
      let t = text;
      text = null;
      if (tag === 'script') {
        const ty = (node.attrs.find((a) => a.name === 'type')?.value ?? '').trim().toLowerCase();
        if (JS_TYPES.has(ty)) { t = jsCanon(t, ty === 'module'); if (/^ast:\{"type":"Program","body":\[\][,}]/.test(t)) t = ''; }
        else if (JSON_TYPES.has(ty)) { try { t = JSON.stringify(JSON.parse(t)); } catch { /* keep */ } }
      } else if (tag === 'style') {
        const ty = (node.attrs.find((a) => a.name === 'type')?.value ?? '').trim().toLowerCase();
        if (ty === '' || ty === 'text/css') t = cssCanon(t);
      } else if (tag === 'title' && node.namespaceURI === 'http://www.w3.org/1999/xhtml') {
        t = t.replace(WS, ' ').trim();
      } else if (!pre && mode !== 'exact') {
        t = t.replace(WS, ' ');
        if (mode === 'aggressive') t = t.trim();
      }
      if (t !== '') kids.push(t);
    };
    const childPre = pre || tag === 'pre' || tag === 'textarea' || tag === 'listing' ||
      tag === 'xmp' || tag === 'plaintext' || tag === 'iframe' || tag === 'noembed' || tag === 'noframes';
    const list = (tag === 'template' && node.content) ? node.content.childNodes : (node.childNodes || []);
    for (const c of list) {
      if (c.nodeName === '#comment') continue;
      if (c.nodeName === '#text') { text = (text ?? '') + c.value; continue; }
      flush();
      kids.push(walk(c, childPre));
    }
    flush();
    return tag ? [tag, attrs(node), kids] : ['#doc', kids];
  };
  return walk(doc, false);
}

export function firstDiff(a, b, path = '') {
  if (typeof a !== typeof b || Array.isArray(a) !== Array.isArray(b)) {
    return `${path}: ${JSON.stringify(a)?.slice(0, 300)}  !=  ${JSON.stringify(b)?.slice(0, 300)}`;
  }
  if (!Array.isArray(a)) {
    if (a === b) return null;
    if (typeof a !== 'string') return `${path}: ${a} != ${b}`;
    let i = 0;
    while (i < a.length && a[i] === b[i]) i++;
    return `${path}: …${JSON.stringify(a.slice(Math.max(0, i - 60), i + 120))}  !=  …${JSON.stringify(b.slice(Math.max(0, i - 60), i + 120))}`;
  }
  const n = Math.min(a.length, b.length);
  for (let i = 0; i < n; i++) {
    const label = Array.isArray(a[i]) && a[i].length === 3 && typeof a[i][0] === 'string' ? a[i][0] : i;
    const d = firstDiff(a[i], b[i], `${path}/${label}`);
    if (d) return d;
  }
  if (a.length !== b.length) {
    return `${path}: length ${a.length} != ${b.length}; extra ${JSON.stringify((a.length > b.length ? a : b)[n])?.slice(0, 300)}`;
  }
  return null;
}
