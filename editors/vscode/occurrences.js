'use strict';
const path = require('node:path');
const { pathToFileURL } = require('node:url');
const { symbol_reference } = require('./references');
const { TYPES, KEYWORDS, BUILTINS, ATTRIBUTES } = require('./assistance');
const namePattern = /^[A-Za-z_][A-Za-z_0-9]*$/;
const key = (uri, filename) => filename ? pathToFileURL(process.platform === 'win32' ? path.normalize(filename).toLowerCase() : path.normalize(filename)).href : uri;
const locationKey = (doc, target) => {
  const h = target.header;
  return `${h ? key(h.document?.uri, h.filename) : key(doc.uri, doc.filename)}:${target.symbol.selectionStart}:${target.symbol.selectionEnd}`;
};
const MAX_TOKENS = 50000, MAX_MATCHES = 256;
const tick = () => new Promise(resolve => setImmediate(resolve));
function matching_tokens(a, name, cancelled = () => false) {
  const out = [], stack = [a.tokens]; let visited = 0;
  while (stack.length) {
    for (const t of stack.pop()) {
      if (++visited > MAX_TOKENS || (visited % 512 === 0 && cancelled())) return null;
      if (t.text === name) { out.push(t); if (out.length > MAX_MATCHES) return null; }
      if (t.children) stack.push(t.children);
    }
  }
  return out.sort((x, y) => x.start - y.start);
}
function select(doc, a, offset, headers) {
  const found = symbol_reference(a, offset, headers);
  if (!found || found.targets.length !== 1) return null;
  const t = found.targets[0];
  if (t.symbol.detail.includes('[conditional]')) return null;
  return { name: found.name, start: found.start, end: found.end, target: t, id: locationKey(doc, t) };
}
async function scan(doc, a, headers, selected, cancelled) {
  const tokens = matching_tokens(a, selected.name, cancelled);
  if (!tokens) return null;
  const hits = [];
  for (let i = 0; i < tokens.length; i++) {
    if (i % 16 === 0) await tick();
    if (cancelled()) return null;
    const t = tokens[i];
    const match = select(doc, a, t.start, headers);
    if (match?.id === selected.id) {
      const declaration = `${key(doc.uri, doc.filename)}:${t.start}:${t.end}` === selected.id;
      hits.push({ uri: doc.uri, range: doc.lines.range(t.start, t.end), declaration });
    }
  }
  return hits;
}
// Rename deliberately supports only simple scalar locals in straight-line functions.
// No global edits, parameter renaming, overload selection or speculative receiver typing.
const scalar = new Set(TYPES.filter(t => !['simd', 'mask', 'void', 'str'].includes(t)));
const reserved = new Set([...TYPES, ...KEYWORDS, ...BUILTINS, ...ATTRIBUTES,
  'vec2','vec3','vec4','dvec2','dvec3','dvec4','ivec2','ivec3','ivec4','uvec2','uvec3','uvec4','mat2','mat3','mat4','dmat2','dmat3','dmat4',
  'align','typedef','sizeof','assert','volatile','restrict']);
const valid_name = name => typeof name === 'string' && namePattern.test(name) && name.length <= 128 && !reserved.has(name);
// Only a deliberately narrow subset is recognized: scalar declarations, assignments,
// return and scalar expressions. Exclude calls, nested blocks, member access, asm,
// conditional compilation, complex declarators and malformed tokens.
function expression(ts) {
  if (!ts.length) return false;
  return ts.every(t => !t.children && (namePattern.test(t.text) && (!reserved.has(t.text) || ['true','false','null'].includes(t.text)) ||
    /^[0-9][0-9A-Za-z_.]*$/.test(t.text) || /^[+*/%&|^!~<>=?-]$/.test(t.text)));
}
function rename_plan(doc, a, offset, newName, cancelled = () => false) {
  const picked = select(doc, a, offset, []);
  if (!picked || picked.target.header || !picked.target.symbol.detail.endsWith(' (local)') || !valid_name(picked.name)) return null;
  const s = picked.target.symbol;
  const fn = a.index.symbols.find(f => f.kind === 'Function' && f.bodyStart < s.selectionStart && s.selectionEnd < f.end && !f.detail.includes('[conditional]'));
  if (!fn) return null;
  const prefix = a.tokens.filter(t => t.start >= fn.start && t.start < fn.bodyStart);
  if (prefix.length !== 3 || !(scalar.has(prefix[0].text) || prefix[0].text === 'void') || prefix[1].text !== fn.name || prefix[2].text !== '(' || !prefix[2].closed) return null;
  const params = prefix[2].children;
  const names = new Set();
  for (let i = 0; i < params.length; i += 3) {
    if (!scalar.has(params[i].text) || !valid_name(params[i+1]?.text) || names.has(params[i+1].text) || (i + 2 < params.length && (params[i+2].text !== ',' || i + 3 === params.length))) return null;
    names.add(params[i+1].text);
  }
  const body = a.tokens.find(t => t.start === fn.bodyStart);
  if (!body?.closed || body.children.length > 4096 || a.trivia.some(t => t.start >= fn.start && t.end <= fn.end && t.kind === 'string' && !t.closed)) return null;
  let statement = [], declared = false;
  for (const t of body.children) {
    if (cancelled()) return null;
    if (t.text !== ';') { statement.push(t); continue; }
    if (statement.length) {
      const [first, second, third] = statement;
      if (scalar.has(first.text)) {
        if (!valid_name(second?.text) || names.has(second.text) || (statement.length > 2 && (third.text !== '=' || !expression(statement.slice(3))))) return null;
        names.add(second.text);
        if (second.start === s.selectionStart) declared = true;
      } else if (first.text === 'return') {
        if (statement.length > 1 && !expression(statement.slice(1))) return null;
      } else if (!expression(statement)) return null;
    }
    statement = [];
  }
  if (statement.length || !declared) return null;
  const tokens = body.children.filter(t => t.text === picked.name);
  if (tokens.length > MAX_MATCHES || tokens.some(t => select(doc, a, t.start, [])?.id !== picked.id)) return null;
  if (newName !== undefined && (!valid_name(newName) || (newName !== picked.name && (names.has(newName) || fn.name === newName || body.children.some(t => t.text === newName))))) return null;
  return { range: doc.lines.range(picked.start, picked.end), placeholder: picked.name,
    edits: tokens.map(t => ({ range: doc.lines.range(t.start, t.end), newText: newName })) };
}
module.exports = { select, scan, rename_plan, key, valid_name };
