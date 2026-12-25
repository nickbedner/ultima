'use strict';

const path = require('node:path');
const { read_documentation } = require('./documentation');

// A tolerant, syntax-only index. Offsets are UTF-16, as required by VS Code.
// Delimiter groups keep expressions and function bodies out of declaration scans.
function tokenize(source, cancelled = () => false, trivia = null) {
  const root = [];
  const stack = [{ children: root }];
  const re = /\s+|\/\/[^\r\n]*|"(?:\\[^\r\n]|[^"\\\r\n])*"?|\'(?:\\[^\r\n]|[^\'\\\r\n])*\'?|[A-Za-z_][A-Za-z_0-9]*|[0-9][A-Za-z_0-9.]*|[^]/gy;
  const closes = { '(': ')', '[': ']', '{': '}' };
  let m, count = 0;
  while ((m = re.exec(source))) {
    if ((++count & 1023) === 0 && cancelled()) return null;
    const text = m[0];
    if (/^\s/.test(text)) continue;
    if (text.startsWith('//')) {
      if (trivia) trivia.push({ start: m.index, end: re.lastIndex, kind: 'comment', closed: false });
      continue;
    }
    if (trivia && (text[0] === '"' || text[0] === "'")) {
      const closed = text.length > 1 && /^(?:"(?:\\[^\r\n]|[^"\\\r\n])*"|'(?:\\[^\r\n]|[^'\\\r\n])*')$/.test(text);
      trivia.push({ start: m.index, end: re.lastIndex, kind: 'string', closed });
    }
    const token = { text, start: m.index, end: re.lastIndex };
    const current = stack[stack.length - 1];
    if (Object.hasOwn(closes, text)) {
      token.children = [];
      token.closed = false;
      current.children.push(token);
      stack.push(token);
    } else if (stack.length > 1 && text === closes[current.text]) {
      current.end = token.end;
      current.closed = true;
      stack.pop();
    } else {
      current.children.push(token);
    }
  }
  for (const group of stack.slice(1)) group.end = source.length;
  return root;
}

const ident = t => t && /^[A-Za-z_][A-Za-z_0-9]*$/.test(t.text);
const at = (ts, i, value) => ts[i]?.text === value;
const group = (t, value) => t?.text === value && Array.isArray(t.children);
const storage = new Set(['global', 'persist', 'thread_local']);

// Preserve only simple nominal type shapes. Array bounds are not evaluated.
// Layers are outermost first; consecutive array suffixes retain source order.
function declared_type(tokens) {
  let i = 0, tag = null;
  if (tokens[i]?.text === 'align' && group(tokens[i + 1], '(')) i += 2;
  if (['struct', 'union'].includes(tokens[i]?.text)) tag = tokens[i++].text;
  const simd = tokens[i]?.text === 'simd';
  if (simd) i++;
  const name = tokens[i++]?.text;
  if (!name || !/^[A-Za-z_][A-Za-z_0-9]*$/.test(name) ||
      ['simd', 'mask', 'view', 'soa', 'aosoa', 'aosoa_components'].includes(name)) return null;
  let width = null;
  if (simd) {
    const n = tokens[i++];
    if (tag || !/^(?:[iu](?:8|16|32|64|size)|[fr](?:32|64))$/.test(name) || !group(n, '[') || !n.closed || n.children.length !== 1 || !/^[234]$/.test(n.children[0].text)) return null;
    width = Number(n.children[0].text);
  }
  let layers = [];
  while (i < tokens.length) {
    if (tokens[i].text === '*') { layers.unshift('pointer'); i++; }
    else if (group(tokens[i], '[') && tokens[i].closed && tokens[i].children.length) {
      const dims = [];
      while (group(tokens[i], '[') && tokens[i].closed && tokens[i].children.length) { dims.push('array'); i++; }
      layers = [...dims, ...layers];
    } else return null;
    if (layers.length > 16) return null;
  }
  return { name, tag, layers, ...(simd ? { width } : {}) };
}

function decode_include(text) {
  if (!/^"(?:[^"\\\r\n]|\\[^\r\n])*"$/.test(text)) return null;
  let result = '';
  const escapes = { n: '\n', r: '\r', t: '\t', '\\': '\\', "'": "'", '"': '"' };
  for (let i = 1; i < text.length - 1; i++) {
    if (text[i] === '\\') {
      const e = text[++i];
      if (!Object.hasOwn(escapes, e)) return null;
      result += escapes[e];
    } else result += text[i];
  }
  return result && !result.includes('\0') ? result : null;
}

function index_document(source, cancelled = () => false, pretokenized = null) {
  const tokens = pretokenized || tokenize(source, cancelled);
  const includes = [];
  if (!tokens || cancelled()) return { symbols: [], includes: [] };
  const make = (name, kind, first, last, detail = '', children = []) => ({
    name: name.text, kind, detail, start: first.start, end: last.end,
    selectionStart: name.start, selectionEnd: name.end, children,
    documentation: read_documentation(source, first.start)
  });
  const compact = (first, last) => first && last
    ? source.slice(first.start, Math.min(last.end, first.start + 240)).replace(/\s+/g, ' ').trim() : '';

  function skip_attributes(ts, i) {
    while (at(ts, i, '@') && ident(ts[i + 1])) {
      i += 2;
      if (group(ts[i], '(')) i++;
    }
    return i;
  }

  function scope(ts, member = false, conditional = false, depth = 0) {
    const symbols = [];
    if (depth > 64) return symbols;
    const note = conditional ? ' [conditional]' : '';
    for (let i = 0; i < ts.length;) {
      if (cancelled()) return [];
      const first = ts[i];
      if (first.text === ';') { i++; continue; }
      // Both branches are indexed; only the compiler can evaluate @comptime.
      if (!member && at(ts, i, '@') && at(ts, i + 1, 'comptime') &&
          at(ts, i + 2, 'if') && group(ts[i + 3], '(') && group(ts[i + 4], '{')) {
        for (const symbol of scope(ts[i + 4].children, false, true, depth + 1)) symbols.push(symbol);
        i += 5;
        if (at(ts, i, 'else') && group(ts[i + 1], '{')) {
          for (const symbol of scope(ts[i + 1].children, false, true, depth + 1)) symbols.push(symbol);
          i += 2;
        }
        continue;
      }
      if (!member && first.text === 'include') {
        const literal = ts[i + 1];
        if (literal && at(ts, i + 2, ';')) {
          const name = decode_include(literal.text);
          if (name !== null) includes.push({ name, start: literal.start + 1, end: literal.end - 1, conditional });
          i += 3;
          continue;
        }
      }
      let p = skip_attributes(ts, i);
      if (at(ts, p, 'internal') || at(ts, p, 'extern')) p = skip_attributes(ts, p + 1);
      if (at(ts, p, 'align') && group(ts[p + 1], '(')) p += 2;
      const head = ts[p]?.text;
      const name = ts[p + 1];
      if (!member && ['struct', 'union', 'enum'].includes(head) && ident(name)) {
        let b = p + 2, detail = head;
        if (at(ts, b, 'alias') && ident(ts[b + 1])) {
          detail += ' alias ' + ts[b + 1].text;
          b += 2;
        }
        if (head === 'enum' && at(ts, b, ':') && ident(ts[b + 1])) {
          detail += ' : ' + ts[b + 1].text; b += 2;
        }
        if (group(ts[b], '{')) {
          const body = ts[b];
          const children = head === 'enum' ? enum_members(body.children) : scope(body.children, true, conditional, depth + 1);
          i = b + 1;
          if (at(ts, i, ';')) i++;
          const symbol = make(name, head === 'enum' ? 'Enum' : 'Struct', first, ts[i - 1], detail + note, children);
          if (at(ts, p + 2, 'alias') && ident(ts[p + 3])) {
            const alias = ts[p + 3];
            symbol.alias = { name: alias.text, selectionStart: alias.start, selectionEnd: alias.end };
          }
          symbols.push(symbol);
          continue;
        }
      }
      const isValue = head === 'const' || storage.has(head);
      // Value initializers can contain braces and calls, so only semicolons end them.
      let end = p;
      while (end < ts.length && !at(ts, end, ';') && (isValue || !group(ts[end], '{'))) end++;
      const terminator = ts[end];
      const last = terminator || ts[ts.length - 1];
      if (!last) break;
      const header = ts.slice(p, end);
      if (head === 'alias' && !member && ident(header.at(-1))) {
        const n = header.at(-1);
        if (header.length >= 3) symbols.push({ ...make(n, 'TypeParameter', first, last, compact(header[1], header.at(-2)) + note), typeShape: declared_type(header.slice(1, -1)) });
      } else if (isValue) {
        const eq = header.findIndex(t => t.text === '=');
        const before = header.slice(1, eq === -1 ? undefined : eq);
        const n = before.at(-1);
        if (ident(n)) symbols.push({ ...make(n, head === 'const' ? 'Constant' : 'Variable', first, last, head + note), typeShape: declared_type(before.slice(0, -1)) });
      } else {
        // A function's parameter list is the final top-level parenthesis group
        // before optional suffix attributes. Attribute/align/aosoa groups are not parameters.
        let fn = -1;
        for (let j = 2; j < header.length; j++) {
          if (group(header[j], '(') && ident(header[j - 1]) && skip_attributes(header, j + 1) === header.length) {
            fn = j; break;
          }
        }
        if (fn !== -1 && !header.slice(0, fn).some(t => ['=', ',', '.', '@'].includes(t.text))) {
          const n = header[fn - 1];
          const kind = head === 'callback' ? 'TypeParameter' : member ? 'Method' : 'Function';
          const symbol = make(n, kind, first, last, compact(first, header[fn]) + (terminator?.text === ';' ? ' (declaration)' : '') + note);
          const params = header[fn];
          symbol.parameterStart = params.start;
          symbol.parameterEnd = params.end;
          symbol.parameters = [];
          symbol.returnShape = declared_type(header.slice(kind === 'TypeParameter' ? 1 : 0, fn - 1));
          let begin = 0;
          for (let k = 0; k <= params.children.length; k++) {
            if (k !== params.children.length && params.children[k].text !== ',') continue;
            const part = params.children.slice(begin, k);
            if (part.length) {
              const tail = part.at(-1);
              const named = kind !== 'TypeParameter' && part.length >= 2 && ident(tail);
              symbol.parameters.push({ label: compact(part[0], tail),
                name: named ? tail.text : null,
                typeShape: named ? declared_type(part.slice(0, -1)) : kind === 'TypeParameter' ? declared_type(part) : null,
                ...(named ? { selectionStart: tail.start, selectionEnd: tail.end } : {}) });
            }
            begin = k + 1;
          }
          symbol.signature = compact(first, n) + '(' + symbol.parameters.map(p => p.label).join(', ') + ')';
          symbol.declaration = terminator?.text === ';';
          if (group(terminator, '{')) symbol.bodyStart = terminator.start;
          symbols.push(symbol);
        } else if (member && terminator?.text === ';') {
          // Fields may share one type: i32 x, y; index each name separately.
          let start = 0, type = '', typeShape = null;
          for (let j = 0; j <= header.length; j++) {
            if (j !== header.length && header[j].text !== ',') continue;
            const n = header[j - 1];
            if (ident(n) && (start > 0 || j >= 2)) {
              if (start === 0) { type = compact(header[0], header[j - 2]); typeShape = declared_type(header.slice(0, j - 1)); }
              symbols.push({ ...make(n, 'Field', start === 0 ? first : header[start], j === header.length ? last : n, type + note), typeShape });
            }
            start = j + 1;
          }
        }
      }
      i = Math.max(i + 1, end + 1);
      if (group(terminator, '{') && at(ts, i, ';')) i++;
    }
    return symbols;
  }

  function enum_members(ts) {
    const out = [];
    let start = 0;
    for (let j = 0; j <= ts.length; j++) {
      if (j !== ts.length && ts[j].text !== ',') continue;
      if (ident(ts[start])) out.push(make(ts[start], 'EnumMember', ts[start], ts[j - 1]));
      start = j + 1;
    }
    return out;
  }

  const symbols = scope(tokens);
  return cancelled() ? { symbols: [], includes: [] } : { symbols, includes };
}

function resolve_include(filename, name, paths = path) {
  // The compiler uses the including file's directory, not the workspace root.
  // Reject ambiguous drive-relative/root-relative Windows paths rather than guessing.
  if (paths.sep === '\\' && (/^[A-Za-z]:(?![\\/])/.test(name) || /^[\\/](?![\\/])/.test(name))) return null;
  return paths.resolve(paths.dirname(filename), name);
}

function register_navigation(vscode, context, route = (_method, provider) => provider) {
  const cache = new WeakMap();
  function index(document, token) {
    if (token?.isCancellationRequested) return { symbols: [], includes: [] };
    const old = cache.get(document);
    if (old?.version === document.version) return old.index;
    const result = index_document(document.getText(), () => !!token?.isCancellationRequested);
    if (!token?.isCancellationRequested) cache.set(document, { version: document.version, index: result });
    return result;
  }
  const range = (doc, start, end) => new vscode.Range(doc.positionAt(start), doc.positionAt(end));
  function convert(doc, s) {
    const result = new vscode.DocumentSymbol(s.name, s.detail, vscode.SymbolKind[s.kind],
      range(doc, s.start, s.end), range(doc, s.selectionStart, s.selectionEnd));
    result.children = s.children.map(child => convert(doc, child));
    return result;
  }
  context.subscriptions.push(vscode.languages.registerDocumentSymbolProvider('ultima', route('documentSymbol', {
    provideDocumentSymbols(document, token) {
      return index(document, token).symbols.map(s => convert(document, s));
    }
  }), { label: 'Ultima' }));
  context.subscriptions.push(vscode.languages.registerDocumentLinkProvider({ language: 'ultima', scheme: 'file' }, route('documentLink', {
    provideDocumentLinks(document, token) {
      if (document.uri.scheme !== 'file') return [];
      return index(document, token).includes.flatMap(item => {
        const target = resolve_include(document.uri.fsPath, item.name);
        if (!target) return [];
        const link = new vscode.DocumentLink(range(document, item.start, item.end), vscode.Uri.file(target));
        link.tooltip = item.conditional ? 'Open conditional include (not evaluated)' : 'Open Ultima include';
        return [link];
      });
    }
  })));
}

module.exports = { declared_type, tokenize, index_document, resolve_include, register_navigation };
