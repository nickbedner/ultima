'use strict';

const path = require('node:path');
const { documentation_text } = require('./documentation');
const { member_operator, create_member_resolver, visible_locals, cursor_path, context_symbols, TYPES, KEYWORDS, ATTRIBUTES, BUILTINS } = require('./assistance');
const identifier = t => !!t && /^[A-Za-z_][A-Za-z_0-9]*$/.test(t.text);
const conditional = s => s.detail.includes('[conditional]');

function token_at(a, offset) {
  if (offset < 0 || offset > a.source.length || a.trivia.some(t => t.start <= offset && (offset < t.end || (!t.closed && offset === t.end)))) return null;
  const chain = cursor_path(a.tokens, offset);
  const tokens = chain.at(-1)?.group.children || a.tokens;
  let i = tokens.findIndex(t => identifier(t) && t.start <= offset && offset < t.end);
  if (i < 0) i = tokens.findIndex(t => identifier(t) && t.end === offset);
  if (i < 0) return null;
  return { tokens, i, token: tokens[i] };
}

function alias_symbol(s) {
  return { ...s, ...s.alias, kind: 'TypeParameter', detail: 'alias of ' + s.name + (conditional(s) ? ' [conditional]' : '') };
}
function parameter_symbol(p) {
  return { ...p, kind: 'Variable', detail: p.label + ' (parameter)' };
}
function exact_declaration(symbols, token) {
  for (const s of symbols) {
    if (s.selectionStart === token.start && s.selectionEnd === token.end) return s;
    if (s.alias?.selectionStart === token.start) return alias_symbol(s);
    const p = s.parameters?.find(p => p.selectionStart === token.start);
    if (p) return parameter_symbol(p);
    const child = exact_declaration(s.children || [], token);
    if (child) return child;
  }
  return null;
}

// Resolve lexical bindings and conservative nominal receiver shapes.
// Never evaluate active compile-time branches or resolve overloads.
function symbol_reference(a, offset, headers = []) {
  if (!a) return null;
  const hit = token_at(a, offset);
  if (!hit) return null;
  const { token, tokens, i } = hit;
  const name = token.text, previous = tokens[i - 1]?.text;
  const result = (targets, builtin = null) => ({ name, start: token.start, end: token.end, targets, builtin, source: a.source });
  const target = (symbol, header = null) => ({ symbol, header });
  if (previous === '@') return ATTRIBUTES.includes(name) ? result([], 'Ultima attribute') : null;
  const declaration = exact_declaration(a.index.symbols, token);
  if (declaration) return result([target(declaration)]);
  const locals = visible_locals(a, token.start, context_symbols(a, headers), token);
  const entries = [ ...a.index.symbols.map(s => target(s)), ...headers.flatMap(h => h.symbols.map(s => target(s, h))) ];
  const matches = n => entries.flatMap(e => e.symbol.name === n ? [e] :
    e.symbol.alias?.name === n ? [target(alias_symbol(e.symbol), e.header)] : []);
  if (member_operator(tokens, i)) {
    const members = create_member_resolver(a, headers).members(tokens, i, n => locals.find(s => s.name === n))
      .filter(t => t.symbol.name === name);
    if (members.length === 1 && members[0].symbol.synthetic) return result([], members[0].symbol.detail);
    if (members.length) return result(members);
    // Preserve explicit type-qualified conditional/ambiguous constant navigation
    // from earlier releases; this is not inferred instance member resolution.
    const receiver = tokens[i - 2];
    if (previous !== '.' || !identifier(receiver) || ['.', '>'].includes(tokens[i - 3]?.text) || locals.some(s => s.name === receiver.text)) return null;
    const owners = entries.filter(e => e.symbol.name === receiver.text || e.symbol.alias?.name === receiver.text);
    if (!owners.length || owners.some(e => !['Struct', 'Enum'].includes(e.symbol.kind))) return null;
    const explicit = owners.flatMap(e => e.symbol.children.filter(s => s.name === name && ['Constant', 'EnumMember'].includes(s.kind))
      .map(s => target(conditional(e.symbol) && !conditional(s) ? { ...s, detail: s.detail + ' [conditional]' } : s, e.header)));
    return explicit.length ? result(explicit) : null;
  }
  // Lexical bindings take precedence over file-scope names.
  const local = locals.find(s => s.name === name);
  if (local) return result([target(local)]);
  const candidates = matches(name);
  if (candidates.length) {
    // Keep all ambiguous candidates rather than arbitrarily selecting a definition.
    return result(candidates);
  }
  if (TYPES.includes(name)) return result([], 'Ultima core type');
  if (BUILTINS.includes(name)) return result([], 'Ultima builtin');
  if (KEYWORDS.includes(name)) return result([], 'Ultima keyword');
  return null;
}

function hover_text(found) {
  if (found.builtin) return [{ code: found.name, text: found.builtin + '. No source declaration.' }];
  const out = [];
  for (const { symbol: s, header } of found.targets.slice(0, 8)) {
    const source = header?.source ?? found.source;
    let code = s.signature;
    if (!code && ['Constant', 'Variable'].includes(s.kind) && s.start !== undefined && s.end !== undefined) {
      code = source.slice(s.start, Math.min(s.end, s.start + 200)).trim() + (s.end - s.start > 200 ? ' …' : '');
    }
    if (!code) code = s.detail ? s.name + ' — ' + s.detail : s.name;
    out.push({ code, text: (header ? path.basename(header.filename) : 'Current file') + ' · ' + s.kind +
      (conditional(s) ? ' · Conditional declaration (not evaluated)' : '') + (s.declaration ? ' · Prototype' : '') });
    const documentation = documentation_text(s);
    if (documentation) out.push({ text: documentation });
  }
  if (found.targets.length > 8) out.push({ text: `${found.targets.length - 8} more candidates; Go to Definition lists them.` });
  if (found.targets.length > 1) out.push({ text: 'Multiple syntax candidates; not resolved by the compiler.' });
  return out;
}

// VS Code uses UTF-16 offsets. Handle CRLF, LF and lone CR, including astral characters.
function target_range(source, start, end, vscode) {
  const position = offset => {
    let line = 0, lineStart = 0;
    const re = /\r\n|\r|\n/g;
    let m;
    while ((m = re.exec(source)) && re.lastIndex <= offset) { line++; lineStart = re.lastIndex; }
    return new vscode.Position(line, offset - lineStart);
  };
  return new vscode.Range(position(start), position(end));
}

module.exports = { symbol_reference, hover_text, target_range };
