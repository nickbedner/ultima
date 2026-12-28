'use strict';
const { TYPES, KEYWORDS, BUILTINS, ATTRIBUTES, local_declaration, create_member_resolver, member_operator } = require('./assistance');
const tokenTypes = ['type', 'struct', 'enum', 'function', 'method', 'parameter', 'variable', 'property', 'enumMember', 'decorator'];
const tokenModifiers = ['declaration', 'readonly', 'defaultLibrary'];
const legend = { tokenTypes, tokenModifiers };
const DECL = 1, READONLY = 2, LIBRARY = 4;
const kinds = { Struct: 'struct', Enum: 'enum', TypeParameter: 'type', Function: 'function', Method: 'method', Variable: 'variable', Constant: 'variable', Field: 'property', EnumMember: 'enumMember', Parameter: 'parameter' };
const types = new Set(TYPES), keywords = new Set(KEYWORDS), builtins = new Set(BUILTINS), attributes = new Set(ATTRIBUTES);
const identifier = /^[A-Za-z_][A-Za-z_0-9]*$/;
const MAX_TOKENS = 50000;
function classification(s) {
  const type = kinds[s.kind];
  return type ? { type, mods: ['Constant', 'EnumMember'].includes(s.kind) ? READONLY : 0 } : null;
}
function agreed(entries) {
  if (!entries?.length) return null;
  const first = classification(entries[0]);
  return first && entries.every(s => { const c = classification(s); return c && c.type === first.type && c.mods === first.mods; }) ? first : null;
}

// A single bounded walk, not a separate hover lookup for every identifier.
// Only color bindings whose category is known; TextMate owns everything else.
function semantic_tokens(a, headers = [], cancelled = () => false) {
  if (!a || cancelled()) return [];
  const globals = new Map(), declarations = new Map(), functions = new Map(), known = new Set(types);
  const add = (map, name, s) => { if (!map.has(name)) map.set(name, []); map.get(name).push(s); };
  const alias = s => ({ ...s.alias, kind: 'TypeParameter' });
  function index(s, owner, local) {
    if (local) {
      declarations.set(s.selectionStart, s);
      if (s.alias) declarations.set(s.alias.selectionStart, alias(s));
      if (s.bodyStart !== undefined) functions.set(s.bodyStart, { s, owner });
      for (const p of s.parameters || []) if (p.name) declarations.set(p.selectionStart, { ...p, kind: 'Parameter' });
      for (const c of s.children || []) index(c, s, true);
    }
    if (!owner) {
      add(globals, s.name, s);
      if (s.alias) add(globals, s.alias.name, s);
      if (['Struct', 'Enum', 'TypeParameter'].includes(s.kind)) {
        known.add(s.name); if (s.alias) known.add(s.alias.name);
      }
    }
  }
  for (const s of a.index.symbols) index(s, null, true);
  for (const h of headers) for (const s of h.symbols) index(s, null, false);
  // Aggregate alias references are type aliases, not a second struct declaration.
  const classifications = new Map();
  for (const [name, entries] of globals) classifications.set(name, agreed(entries.map(s => s.alias?.name === name && s.name !== name ? alias(s) : s)));
  const resolver = create_member_resolver(a, headers);
  const out = [];
  let visited = 0, aborted = false;
  const emit = (t, c, declaration = false) => {
    if (c) out.push({ start: t.start, end: t.end, type: tokenTypes.indexOf(c.type), modifiers: c.mods | (declaration ? DECL : 0) });
  };
  function lookup(scopes, name) {
    for (let i = scopes.length - 1; i >= 0; i--) if (scopes[i].has(name)) return scopes[i].get(name);
    return null;
  }
  function member(ts, i, scopes) {
    return agreed(resolver.members(ts, i, name => lookup(scopes, name)).filter(t => t.symbol.name === ts[i].text).map(t => t.symbol));
  }
  function walk(ts, scopes, isBlock, depth) {
    if (depth > 64) return;
    const scope = isBlock ? new Map() : null;
    if (scope) scopes = [...scopes, scope];
    let statement = 0, pending = null;
    for (let i = 0; i < ts.length; i++) {
      if ((++visited & 511) === 0 && cancelled() || visited > MAX_TOKENS) { aborted = true; return; }
      const t = ts[i], name = t.text;
      if (scope && i === statement) {
        // Inspect a simple semicolon-terminated declaration once per statement.
        // A control block or an oversized statement is left to TextMate.
        let end = i, initializer = false;
        while (end < ts.length && end - i < 256 && ts[end].text !== ';') {
          if (ts[end].text === '{' && !initializer) break;
          if (ts[end].text === '=') initializer = true;
          end++;
        }
        pending = ts[end]?.text === ';' ? local_declaration(ts.slice(i, end), known, a.source) : null;
      }
      if (identifier.test(name)) {
        const prev = ts[i - 1]?.text;
        const decl = declarations.get(t.start) || (pending?.selectionStart === t.start ? pending : null);
        if (decl) emit(t, classification(decl), true);
        else if (prev === '@') { if (attributes.has(name)) emit(t, { type: 'decorator', mods: LIBRARY }); }
        else if (member_operator(ts, i)) emit(t, member(ts, i, scopes));
        else if (!keywords.has(name)) {
          const local = lookup(scopes, name);
          if (local) emit(t, classification(local));
          else if (globals.has(name)) emit(t, classifications.get(name));
          else if (types.has(name)) emit(t, { type: 'type', mods: LIBRARY });
          else if (builtins.has(name) && ts[i + 1]?.text === '(') emit(t, { type: 'function', mods: LIBRARY });
        }
      }
      if (t.children) {
        const fn = functions.get(t.start);
        if (fn) {
          const bindings = new Map();
          for (const s of fn.owner?.children || []) if (s.kind !== 'Method') bindings.set(s.name, s);
          for (const p of fn.s.parameters || []) if (p.name) bindings.set(p.name, { ...p, kind: 'Parameter' });
          walk(t.children, [bindings], true, depth + 1);
        } else walk(t.children, scopes, t.text === '{' && scopes.length > 0, depth + 1);
        if (aborted) return;
      }
      if (scope && name === ';') {
        if (pending) scope.set(pending.name, pending);
        pending = null; statement = i + 1;
      } else if (scope && name === '{' && !pending) { pending = null; statement = i + 1; }
    }
  }
  walk(a.tokens, [], false, 0);
  return aborted || cancelled() ? [] : out;
}

// LSP full-document, relative UTF-16 positions; tokens never span lines.
function encode_tokens(tokens, lines) {
  const data = [];
  let line = 0, character = 0;
  for (const t of tokens) {
    const p = lines.position(t.start), end = lines.position(t.end);
    if (p.line !== end.line || end.character <= p.character) continue;
    data.push(p.line - line, p.line === line ? p.character - character : p.character, end.character - p.character, t.type, t.modifiers);
    line = p.line; character = p.character;
  }
  return { data };
}
function validate_tokens(data, doc) {
  if (!Array.isArray(data) || data.length % 5 || data.length > 250000) return false;
  let line = 0, column = 0, end = 0;
  for (let i = 0; i < data.length; i += 5) {
    const tuple = data.slice(i, i + 5);
    if (tuple.some(n => !Number.isSafeInteger(n) || n < 0 || n > 0x7fffffff)) return false;
    const [dl, dc, length, type, mods] = tuple;
    if (dl) { line += dl; column = dc; end = 0; } else column += dc;
    if (!length || type >= legend.tokenTypes.length || mods >= 2 ** legend.tokenModifiers.length || column < end || line >= doc.lineCount) return false;
    const text = doc.lineAt(line).text;
    const splits = n => text.charCodeAt(n-1) >= 0xd800 && text.charCodeAt(n-1) <= 0xdbff &&
      text.charCodeAt(n) >= 0xdc00 && text.charCodeAt(n) <= 0xdfff;
    if (column + length > text.length || splits(column) || splits(column + length)) return false;
    end = column + length;
  }
  return true;
}
module.exports = { legend, semantic_tokens, encode_tokens, validate_tokens };
