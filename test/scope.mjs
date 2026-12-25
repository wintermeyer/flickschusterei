// Scripts in a form that is the same for all ways to write them that mean the
// same: local variables are numbered instead of named, and what js_syntax
// shortens has one spelling. The syntax tree comes from acorn, the scopes from
// eslint-scope; neither shares a line with the code under test.
import { analyze } from 'eslint-scope';

const lexical = (x) => /^(Function|Class)Declaration$/.test(x.type) || (x.type === 'VariableDeclaration' && x.kind !== 'var');
const HAS_BODY = /^(If|While|DoWhile|For|ForIn|ForOf|Labeled)Statement$/;
const split = (body) => body.filter((x) => x.type !== 'EmptyStatement').flatMap((x) => (
  x.type === 'VariableDeclaration' ? x.declarations.map((d) => ({ ...x, declarations: [d] })) : [x]));

/** Numbers of the variables by the position of their names. */
function variables(ast, module) {
  const { scopes } = analyze(ast, { ecmaVersion: 2024, sourceType: module ? 'module' : 'script' });
  const found = new Map();
  for (const scope of scopes) {
    // globals can be seen from other scripts: they count by name
    if (scope.type === 'global') continue;
    for (const v of scope.variables) {
      if (!v.identifiers.length) continue;   // "arguments"
      for (const id of v.identifiers) found.set(id.start, v);
      for (const r of v.references) found.set(r.identifier.start, v);
    }
  }
  return found;
}

function form(x, names) {
  if (Array.isArray(x)) return x.map((y) => form(y, names));
  if (x === null || typeof x !== 'object') return typeof x === 'bigint' ? `${x}n` : x;
  if (x instanceof RegExp) return String(x);
  if (typeof x.type !== 'string') return x;
  if (x.type === 'Identifier') {
    const v = names.of.get(x.start);
    if (!v) return `name ${x.name}`;
    if (!names.number.has(v)) names.number.set(v, names.number.size);
    return `local ${names.number.get(v)}`;
  }
  if (x.type === 'UnaryExpression' && x.operator === '!' && /^[01]$/.test(x.argument.raw)) return { type: 'Literal', value: x.argument.raw === '0' };
  if (x.type === 'UnaryExpression' && x.operator === 'void' && x.argument.raw === '0') return 'name undefined';
  if (x.type === 'Literal') return { type: 'Literal', value: x.regex ? undefined : form(x.value, names), regex: x.regex };

  const y = {};
  // the name of a function expression, unless somebody uses it
  const skip = x.type === 'FunctionExpression' ? 'id' : null;
  for (const k of Object.keys(x)) {
    if (['start', 'end', 'range', 'shorthand', skip].includes(k)) continue;
    if (k === 'key' && !x.computed) {
      y.key = x.key.type === 'PrivateIdentifier' ? `#${x.key.name}` : `key ${x.key.name ?? x.key.value}`;
    } else if (k === 'property' && !x.computed) {
      y.property = `${x.property.type} ${x.property.name}`;
    } else if (k === 'directive') {
      y.directive = x.directive.replace(/\\u002f/gi, '/').replace(/\\u003c/gi, '<').replace(/\\(["'])/g, '$1');
    } else if (HAS_BODY.test(x.type) && x[k]?.type === 'BlockStatement') {
      const body = split(x[k].body);
      // "{ var a; var b }" may have become "var a,b"
      y[k] = form(body.length && !body.some(lexical) && (x[k].body.length === 1 || body.every((s) => s.type === 'VariableDeclaration'))
        ? { type: 'BlockStatement', body } : { ...x[k], body }, names);
    } else if (HAS_BODY.test(x.type) && ['body', 'consequent', 'alternate'].includes(k) && x[k]) {
      y[k] = form({ type: 'BlockStatement', body: split([x[k]]) }, names);
    } else if (Array.isArray(x[k]) && (k === 'body' || (k === 'consequent' && x.type === 'SwitchCase'))) {
      y[k] = form(split(x[k]), names);
    } else {
      y[k] = form(x[k], names);
    }
  }
  return y;
}

export function scriptForm(ast, module) {
  return JSON.stringify(form(ast, { of: variables(ast, module), number: new Map() }));
}
