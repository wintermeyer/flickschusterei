#!/usr/bin/env node
// Runs the conformance tests of ECMAScript before and after minifying: what
// passes in this Node.js has to pass still, and what is a syntax error has to
// stay one. Usage: node test/test262.mjs <checkout of tc39/test262> [filter]
import { spawn } from 'node:child_process';
import { readdirSync, readFileSync } from 'node:fs';
import { availableParallelism } from 'node:os';
import { join } from 'node:path';
import vm from 'node:vm';
import { BIN, runAll } from './util.mjs';

const [root, filter = ''] = process.argv.slice(2);
const jobs = Math.max(1, Math.floor(availableParallelism() / 2));

// every part is a process of its own: the contexts add up to gigabytes
const PARTS = 64;
// f.name differs after any renaming, and in a few broken scripts the error is a
// comment or a line end in a place where only whitespace may be, or none; the
// last make Node.js 24 abort
const KNOWN = /\bfn-name\b|\/name\.js|class-name-static|class\/definition\/basics|optional-chaining\/member-expression|\/hashbang\/|asi-restriction-invalid|using\/syntax\/(await-)?using-invalid/;

if (!process.env.SHARD) {
  const results = [];
  let next = 0;
  const part = (i) => new Promise((resolve) => {
    const child = spawn(process.execPath, ['--experimental-vm-modules', '--no-warnings', ...process.argv.slice(1)], {
      env: { ...process.env, SHARD: String(i) }, stdio: ['ignore', 'pipe', 'ignore'],
    });
    let text = '';
    child.stdout.on('data', (d) => { text += d; });
    child.on('close', (code, signal) => {
      const lines = text.trimEnd().split('\n');
      const last = lines.pop();
      if (lines.length) console.log(lines.join('\n'));
      if (last.startsWith('{')) resolve(JSON.parse(last));
      else { console.log(`FAIL part ${i} died with status ${code ?? signal}: ${last}`); resolve({ ran: 0, bad: 1, changed: 0 }); }
    });
  });
  await Promise.all(Array.from({ length: jobs }, async () => { while (next < PARTS) results.push(await part(next++)); }));
  const sum = (k) => results.reduce((n, p) => n + p[k], 0);
  console.log(`test262: ${sum('ran')} tests judged, ${sum('changed')} of them changed by js_rename or js_syntax, ${sum('bad')} differences`);
  process.exit(sum('bad') || !sum('ran') ? 1 : 0);
}

const harness = (f) => (harness[f] ??= new vm.Script(readFileSync(join(root, 'harness', f), 'utf8'), { filename: f }));

async function outcome(src, meta) {
  let done;
  const finished = new Promise((r) => { done = r; });
  const context = vm.createContext({ print: (x) => done(String(x)), setTimeout });
  try {
    for (const f of ['assert.js', 'sta.js', 'doneprintHandle.js', ...meta.includes]) harness(f).runInContext(context);
    if (meta.module) {
      const m = new vm.SourceTextModule(src, { context });
      await m.link(() => { throw new Error('import'); });
      const late = new Promise((r) => { setTimeout(r, 500, 'timeout'); });
      if (await Promise.race([m.evaluate({ timeout: 2000 }), late]) === 'timeout') return 'timeout';
    } else {
      vm.runInContext(src, context, { timeout: 2000 });
    }
    if (meta.async) return await Promise.race([finished, new Promise((r) => { setTimeout(r, 500, 'timeout'); })]);
    return 'pass';
  } catch (e) {
    return `${e?.name ?? e?.constructor?.name}`;
  }
}

const files = ['test/language', 'test/annexB/language'].flatMap((d) => readdirSync(join(root, d), { recursive: true })
  .filter((f) => f.endsWith('.js') && !f.includes('_FIXTURE') && f.includes(filter)).map((f) => join(d, f)))
  .filter((_, i) => i % PARTS === Number(process.env.SHARD));
process.on('unhandledRejection', () => {});
process.on('uncaughtException', () => {});
setInterval(() => {}, 1000);   // a test that waits for nothing must not end the process

let ran = 0, bad = 0, changed = 0;
const PER = 250;
for (let i = 0; i < files.length; i += PER) {
  const tests = files.slice(i, i + PER).map((f) => {
    const src = readFileSync(join(root, f), 'utf8');
    const head = /\/\*---([^]*?)---\*\//.exec(src)?.[1] ?? '';
    const list = (k) => (new RegExp(`^${k}:\\s*\\[(.*?)\\]`, 'ms').exec(head)?.[1] ?? '').split(',').map((x) => x.trim()).filter(Boolean);
    const flags = list('flags');
    return { f, src, module: flags.includes('module'), async: flags.includes('async'), includes: list('includes'),
      strict: flags.includes('onlyStrict') };
  // the first would end the script, the second turns the minifier off
  }).filter((t) => !/<\/script|<!--/i.test(t.src) && !KNOWN.test(t.f));
  for (const t of tests) if (t.strict) t.src = `"use strict";\n${t.src}`;
  const doc = (t) => `<script${t.module ? ' type=module' : ''}>${t.src}</script>`;
  const out = runAll(BIN, ['--level', 'max'], tests.map(doc)).map((o) => o.replace(/^<script[^>]*>|<\/script>$/g, ''));
  const plain = runAll(BIN, ['--level', 'max', '--disable', 'js-rename', '--disable', 'js-syntax'], tests.map(doc)).map((o) => o.replace(/^<script[^>]*>|<\/script>$/g, ''));
  for (const [k, t] of tests.entries()) {
    const a = await outcome(t.src, t);
    if (a === 'timeout') continue;
    ran++;
    if (out[k] !== plain[k]) changed++;
    const b = await outcome(out[k], t);
    if (a !== b && bad++ < 60) console.log(`FAIL ${t.f}: ${a} became ${b}`);
  }
}
process.stdout.write(JSON.stringify({ ran, bad, changed }), () => process.exit(0));
