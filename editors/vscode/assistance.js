'use strict';

const fs = require('node:fs/promises');
const { constants } = require('node:fs');
const path = require('node:path');
const { documentation_text, parameter_documentation, signature_documentation } = require('./documentation');
const { tokenize, index_document, resolve_include, declared_type } = require('./navigation');

const TYPES = 'i8 i16 i32 i64 u8 u16 u32 u64 usize isize r32 r64 f32 f64 char str bool void simd mask'.split(' ');
const COMPATIBILITY_TYPES = 'vec2 vec3 vec4 dvec2 dvec3 dvec4 ivec2 ivec3 ivec4 uvec2 uvec3 uvec4 mat2 mat3 mat4 dmat2 dmat3 dmat4'.split(' ');
const KEYWORDS = 'return if else while for switch case default break continue struct union enum alias extern const global internal persist thread_local callback include view soa aosoa aosoa_components uninitialized true false null'.split(' ');
const ATTRIBUTES = 'comptime nodiscard expression inline noinline optimize naked cpu unroll nounroll vectorize novectorize'.split(' ');
const BUILTINS = 'print size alignment align offset bitcast layout_size layout_alignment asm asm_outputs atomic_load atomic_store atomic_exchange atomic_add atomic_sub atomic_and atomic_or atomic_xor atomic_compare_exchange atomic_fence'.split(' ');
const isName = t => !!t && /^[A-Za-z_][A-Za-z_0-9]*$/.test(t.text);
const MAX_SOURCE = 1024 * 1024;
const MAX_HEADERS = 32;
const MAX_HEADER_BYTES = 2 * 1024 * 1024;

function analyze(source, cancelled = () => false) {
  if (source.length > MAX_SOURCE || cancelled()) return null;
  const trivia = [];
  const tokens = tokenize(source, cancelled, trivia);
  if (!tokens || cancelled()) return null;
  const index = index_document(source, cancelled, tokens);
  return cancelled() ? null : { source, tokens, trivia, index };
}

function cursor_path(tokens, offset) {
  const result = [];
  let ts = tokens;
  while (true) {
    const i = ts.findIndex(t => t.children && t.start < offset && (offset < t.end || (!t.closed && offset === t.end)));
    if (i < 0) return result;
    result.push({ tokens: ts, i, group: ts[i] });
    ts = ts[i].children;
  }
}

function in_trivia(analysis, offset, strings = true) {
  return analysis.trivia.some(t => (strings || t.kind === 'comment') && t.start < offset &&
    (offset < t.end || (!t.closed && offset === t.end)));
}

function context_symbols(analysis, headers) {
  return [...analysis.index.symbols, ...headers.flatMap(h => h.symbols)];
}

function type_aliases(symbol) {
  const match = /\balias ([A-Za-z_][A-Za-z_0-9]*)/.exec(symbol.detail);
  return match ? [match[1]] : [];
}

// Only recognized declaration shapes are accepted, never arbitrary expressions.
function local_declaration(ts, known, source) {
  let i = 0;
  if (ts[i]?.text === 'persist' || ts[i]?.text === 'thread_local') i++;
  if (ts[i]?.text === 'align' && ts[i + 1]?.text === '(') i += 2;
  if (ts[i]?.text === 'const') {
    const name = ts[i + 1];
    return isName(name) && ts[i + 2]?.text === '=' ? { name: name.text, kind: 'Constant', detail: 'local const', selectionStart: name.start, selectionEnd: name.end } : null;
  }
  const typeStart = i;
  if (['view', 'soa', 'simd', 'struct', 'union'].includes(ts[i]?.text)) i++;
  if (!known.has(ts[i]?.text)) return null;
  i++;
  while (ts[i]?.text === '*' || ts[i]?.text === '[') i++;
  const name = ts[i];
  if (!isName(name) || (i + 1 < ts.length && ts[i + 1].text !== '=')) return null;
  return { name: name.text, kind: 'Variable', typeShape: declared_type(ts.slice(typeStart, i)), detail: source.slice(ts[0].start, name.start).trim() + ' (local)', selectionStart: name.start, selectionEnd: name.end };
}

function visible_locals(a, offset, symbols, declarationToken = null) {
  const chain = cursor_path(a.tokens, offset);
  const declarations = a.index.symbols.flatMap(s => [s, ...s.children]);
  const fn = declarations.find(s => s.bodyStart !== undefined && chain.some(c => c.group.start === s.bodyStart));
  if (!fn) return [];
  const known = new Set([...TYPES, ...COMPATIBILITY_TYPES]);
  for (const s of symbols) if (['Struct', 'Enum', 'TypeParameter'].includes(s.kind)) {
    known.add(s.name); for (const alias of type_aliases(s)) known.add(alias);
  }
  const locals = new Map();
  // Struct fields and constants are visible in the method body.
  const owner = a.index.symbols.find(s => s.children.includes(fn));
  if (owner) for (const child of owner.children) if (child.kind !== 'Method') locals.set(child.name, child);
  for (const p of fn.parameters) if (p.name) locals.set(p.name, { ...p, kind: 'Variable', detail: p.label + ' (parameter)' });
  for (const c of chain.slice(chain.findIndex(c => c.group.start === fn.bodyStart))) {
    if (c.group.text !== '{') break;
    let statement = [];
    for (const [i, t] of c.group.children.entries()) {
      if (t.end > offset) {
        // A complete simple declaration can be hovered at its own name,
        // even though it is not yet visible to ordinary references.
        if (declarationToken && t.start === declarationToken.start) {
          const rest = c.group.children.slice(i);
          const end = rest.findIndex(x => x.text === ';');
          if (end >= 0) {
            const candidate = local_declaration([...statement, ...rest.slice(0, end)], known, a.source);
            if (candidate?.selectionStart === declarationToken.start) locals.set(candidate.name, candidate);
          }
        }
        break;
      }
      if (t.text === ';') {
        const local = local_declaration(statement, known, a.source);
        if (local) locals.set(local.name, local);
        statement = [];
      } else if (t.text === '{' && !statement.some(x => x.text === '=')) {
        statement = []; // completed control block, not its inner declarations
      } else statement.push(t);
    }
  }
  return [...locals.values()];
}

// The index describes syntax, not compiler types. Never select one of several
// candidate nominal declarations, evaluate a conditional, or guess a type.
function member_operator(ts, i) {
  if (ts[i - 1]?.text === '.') return { receiver: i - 2, arrow: false };
  if (ts[i - 1]?.text === '>' && ts[i - 2]?.text === '-') return { receiver: i - 3, arrow: true };
  return null;
}
function create_member_resolver(a, headers = []) {
  const entries = new Map();
  const add = (name, entry) => {
    if (!entries.has(name)) entries.set(name, []);
    if (!entries.get(name).includes(entry)) entries.get(name).push(entry);
  };
  for (const [symbols, header] of [[a.index.symbols, null], ...headers.map(h => [h.symbols, h])]) {
    for (const symbol of symbols) {
      const entry = { symbol, header }; add(symbol.name, entry);
      if (symbol.alias) add(symbol.alias.name, entry);
    }
  }
  const conditional = s => s.detail?.includes('[conditional]');
  function nominal(shape, seen = new Set()) {
    if (!shape || seen.size >= 16) return null;
    if (shape.width) return { simd: shape, layers: shape.layers, qualified: false };
    if (TYPES.includes(shape.name) || COMPATIBILITY_TYPES.includes(shape.name) && !entries.has(shape.name)) return null;
    const candidates = (entries.get(shape.name) || []).filter(e => !shape.tag ||
      e.symbol.name === shape.name && e.symbol.kind === 'Struct' && (e.symbol.detail === shape.tag || e.symbol.detail.startsWith(shape.tag + ' ')));
    if (candidates.length !== 1) return null;
    const owner = candidates[0], s = owner.symbol;
    if (conditional(s) || seen.has(s)) return null;
    if (s.kind === 'Struct' || s.kind === 'Enum') return { owner, layers: shape.layers, qualified: false };
    if (s.kind === 'TypeParameter' && s.parameters) return { callback: owner, layers: shape.layers, qualified: false };
    if (s.kind !== 'TypeParameter') return null;
    seen.add(s);
    const base = nominal(s.typeShape, seen);
    return base && shape.layers.length + base.layers.length <= 16 ? { ...base, layers: [...shape.layers, ...base.layers] } : null;
  }
  function candidates(value, arrow, prefix = '') {
    if (!value) return [];
    const { owner, layers, qualified } = value;
    if (qualified ? arrow || layers.length : arrow ? layers.length !== 1 || !['array', 'pointer'].includes(layers[0]) : layers.length !== 0) return [];
    if (value.simd && !qualified) {
      const { name, width } = value.simd;
      const out = [];
      for (const alphabet of ['xyzw', 'rgba'].map(s => s.slice(0, width))) {
        if ([...prefix].some(c => !alphabet.includes(c)) || prefix.length > 4) continue;
        // Empty prefix offers lanes; typing a lane offers matching swizzles.
        const add = n => out.push({ symbol: { name: n, kind: 'Field', synthetic: true,
          detail: n.length === 1 ? `${name} SIMD lane` : `simd ${name}[${n.length}] swizzle`,
          typeShape: { name, tag: null, layers: [], ...(n.length > 1 ? { width: n.length } : {}) } }, header: null });
        const walk = n => { if (n.length) add(n); if (n.length < 4) for (const c of alphabet) walk(n+c); };
        if (prefix) walk(prefix); else for (const c of alphabet) add(c);
      }
      return out;
    }
    if (!owner) return [];
    const kinds = qualified ? ['Constant', 'EnumMember'] : ['Field', 'Method'];
    if (!qualified && owner.symbol.kind !== 'Struct') return [];
    return owner.symbol.children.filter(s => kinds.includes(s.kind) && !conditional(s)).map(symbol => ({ symbol, header: owner.header }));
  }
  function receiver(ts, i, lookup, depth) {
    if (depth > 24 || i < 0) return null;
    const t = ts[i];
    if (t.text === '[' && t.closed && t.children.length) {
      const value = receiver(ts, i - 1, lookup, depth + 1);
      return value && !value.qualified && value.layers.length ? { ...value, layers: value.layers.slice(1) } : null;
    }
    if (t.text === '(' && t.closed) {
      if (call_like(ts[i - 1])) {
        const calls = callable(ts, i - 1, lookup, depth + 1);
        // No overload selection: only a unique unconditional callable with matching arity.
        const count = t.children.length ? 1 + t.children.filter(x => x.text === ',').length : 0;
        return calls.length === 1 && calls[0].parameters.length === count ? nominal(calls[0].returnShape) : null;
      }
      if (['(', '.', '>'].includes(ts[i - 1]?.text)) return null;
      const inner = t.children;
      if (inner[0]?.text === '*' && inner.length === 2 && isName(inner[1])) {
        const value = receiver(inner, 1, lookup, depth + 1);
        return value && !value.qualified && value.layers[0] === 'pointer' ? { ...value, layers: value.layers.slice(1) } : null;
      }
      // Explicit, parenthesized pointer cast: ((Node*)p). No aggregate casts,
      // arbitrary expression parsing or evaluation of cast operands.
      if (inner.length === 2 && inner[0].text === '(' && inner[0].closed && isName(inner[1])) {
        const shape = declared_type(inner[0].children);
        const operand = lookup(inner[1].text) || unique(inner[1].text)?.symbol;
        const value = nominal(shape);
        const operandShape = operand?.typeShape;
        const sourceValue = nominal(operandShape);
        const pointerOrInteger = operandShape?.layers[0] === 'pointer' || sourceValue?.layers[0] === 'pointer' ||
          operandShape && !operandShape.width && !operandShape.layers.length && /^(?:[iu](?:8|16|32|64|size))$/.test(operandShape.name);
        if (operand && ['Variable', 'Field'].includes(operand.kind) && pointerOrInteger && value?.layers[0] === 'pointer' && !lookup(shape.name)) return value;
      }
      return null;
    }
    if (!isName(t)) return null;
    const op = member_operator(ts, i);
    if (op) {
      const matches = candidates(receiver(ts, op.receiver, lookup, depth + 1), op.arrow, t.text).filter(e => e.symbol.name === t.text);
      return matches.length === 1 && matches[0].symbol.kind === 'Field' ? nominal(matches[0].symbol.typeShape) : null;
    }
    const local = lookup(t.text);
    if (local) return nominal(local.typeShape);
    const matches = entries.get(t.text) || [];
    if (matches.length !== 1 || conditional(matches[0].symbol)) return null;
    const s = matches[0].symbol;
    if (['Variable', 'Constant'].includes(s.kind)) return nominal(s.typeShape);
    const value = nominal({ name: t.text, tag: null, layers: [] });
    return value && value.owner && { ...value, qualified: true };
  }
  const unique = name => {
    const matches = entries.get(name) || [];
    return matches.length === 1 && !conditional(matches[0].symbol) ? matches[0] : null;
  };
  const call_like = t => !!t && (isName(t) && !KEYWORDS.includes(t.text) || ['(', '['].includes(t.text) && t.closed);
  const callback_signature = value => value?.callback && !value.layers.length && !value.qualified ? [value.callback.symbol] : [];
  function callable(ts, i, lookup, depth = 0) {
    if (depth > 24 || i < 0) return [];
    const t = ts[i];
    if (!isName(t)) return callback_signature(receiver(ts, i, lookup, depth + 1));
    if (KEYWORDS.includes(t.text) || ts[i-1]?.text === '@') return [];
    const op = member_operator(ts, i);
    if (op) {
      const matches = candidates(receiver(ts, op.receiver, lookup, depth + 1), op.arrow, t.text).filter(e => e.symbol.name === t.text);
      if (matches.length !== 1) return [];
      const s = matches[0].symbol;
      return s.kind === 'Method' ? [s] : callback_signature(nominal(s.typeShape));
    }
    const local = lookup(t.text);
    if (local) return callback_signature(nominal(local.typeShape));
    const s = unique(t.text)?.symbol;
    if (s?.kind === 'Function') return [s];
    return s?.kind === 'Variable' ? callback_signature(nominal(s.typeShape)) : [];
  }
  return { callable, members(ts, i, lookup, prefix = ts[i]?.text || '') {
    const op = member_operator(ts, i);
    if (!op) return [];
    return candidates(receiver(ts, op.receiver, lookup, 0), op.arrow, prefix);
  } };
}

function completion_candidates(a, offset, headers = []) {
  if (!a || in_trivia(a, offset)) return [];
  const before = a.source.slice(0, offset);
  const prefix = /[A-Za-z_][A-Za-z_0-9]*$/.exec(before)?.[0] || '';
  const lead = before.slice(0, before.length - prefix.length).trimEnd();
  if (/(?:\.|->)$/.test(lead)) {
    const start = offset - prefix.length;
    const ts = cursor_path(a.tokens, start).at(-1)?.group.children || a.tokens;
    let i = ts.findIndex(t => t.end > start);
    if (i < 0) i = ts.length;
    const locals = visible_locals(a, offset, context_symbols(a, headers));
    return create_member_resolver(a, headers).members(ts, i, n => locals.find(s => s.name === n), prefix)
      .map(t => t.symbol).filter(s => s.name.toLowerCase().startsWith(prefix.toLowerCase()));
  }
  const attribute = /@$/.test(lead);
  const out = new Map();
  const add = s => { if (s.name.toLowerCase().startsWith(prefix.toLowerCase()) && !out.has(s.name)) out.set(s.name, s); };
  if (attribute) {
    for (const name of ATTRIBUTES) add({ name, kind: 'Keyword', detail: 'Ultima attribute' });
    return [...out.values()];
  }
  const symbols = context_symbols(a, headers);
  for (const s of visible_locals(a, offset, symbols)) add(s);
  for (const s of symbols) {
    add(s);
    if (s.kind === 'Struct') for (const name of type_aliases(s)) add({ ...s, name, kind: 'TypeParameter', detail: 'alias of ' + s.name });
  }
  for (const name of TYPES) add({ name, kind: 'TypeParameter', detail: 'Ultima core type' });
  // Legacy math names are not offered as core types. Included aliases come from source.
  for (const name of KEYWORDS) add({ name, kind: 'Keyword', detail: 'Ultima keyword' });
  for (const name of BUILTINS) add({ name, kind: 'Function', detail: 'Ultima builtin' });
  return [...out.values()];
}

function call_context(a, offset, headers = []) {
  if (!a || in_trivia(a, offset, false)) return null;
  const symbols = context_symbols(a, headers);
  const declarations = a.index.symbols.flatMap(s => [s, ...s.children]);
  const chain = cursor_path(a.tokens, offset);
  for (let j = chain.length - 1; j >= 0; j--) {
    const { tokens, i, group } = chain[j];
    if (group.text !== '(') continue;
    const name = tokens[i - 1];
    if (!name || !isName(name) && !(['(', '['].includes(name.text) && name.closed)) continue;
    if (KEYWORDS.includes(name.text)) continue;
    if (tokens[i - 2]?.text === '@' || declarations.some(s => s.parameterStart === group.start)) return null;
    const locals = visible_locals(a, name.start, symbols);
    const memberCall = member_operator(tokens, i - 1);
    if (!memberCall && tokens[i - 2]?.text === '>') return null;
    const functions = !memberCall && isName(name) && !locals.some(s => s.name === name.text) ?
      symbols.filter(s => s.name === name.text && s.kind === 'Function' && s.parameters) : [];
    const matches = functions.length ? functions : create_member_resolver(a, headers).callable(tokens, i - 1, n => locals.find(s => s.name === n));
    if (!matches.length) return null;
    const signatures = new Map();
    // Prefer a definition over an unconditional prototype of the same arity.
    for (const s of matches) {
      if (s.declaration && !s.detail.includes('[conditional]') && matches.some(m => !m.declaration && !m.detail.includes('[conditional]') && m.parameters.length === s.parameters.length)) continue;
      signatures.set(s.signature + (s.detail.includes('[conditional]') ? ' [conditional]' : ''), s);
    }
    const argument = group.children.filter(t => t.text === ',' && t.start < offset).length;
    return { argument, signatures: [...signatures.values()] };
  }
  return null;
}

// Only trusted, file-backed documents can trigger reads of included files.
// Bound traversal and byte counts; no directory scan, process launch or file writes.
async function read_header(filename, budget) {
  let handle;
  try {
    const stat = await fs.stat(filename);
    if (!stat.isFile() || stat.size > Math.min(MAX_SOURCE, budget)) return null;
    handle = await fs.open(filename, constants.O_RDONLY | (constants.O_NONBLOCK || 0));
    const actual = await handle.stat();
    if (!actual.isFile() || actual.size > Math.min(MAX_SOURCE, budget)) return null;
    const buffer = Buffer.alloc(actual.size + 1);
    let total = 0;
    while (total < buffer.length) {
      const { bytesRead } = await handle.read(buffer, total, buffer.length - total, total);
      if (!bytesRead) break;
      total += bytesRead;
    }
    if (total !== actual.size || headerStamp(await handle.stat()) !== headerStamp(actual)) return null;
    return { source: buffer.subarray(0, total).toString('utf8'), bytes: total, stamp: headerStamp(actual) };
  } catch { return null; }
  finally { if (handle) await handle.close().catch(() => {}); }
}

const headerStamp = st => `${st.dev}:${st.ino}:${st.size}:${st.mtimeMs}:${st.ctimeMs}`;
// Cache only closed-file indexes, not token trees. Validate file metadata on
// every hit, even for headers outside the workspace watcher scope.
class HeaderCache {
  constructor({ maxEntries = 128, maxBytes = 4 * 1024 * 1024 } = {}) {
    this.maxEntries = maxEntries; this.maxBytes = maxBytes;
    this.entries = new Map(); this.bytes = 0; this.generation = 0;
  }
  clear() { this.entries.clear(); this.bytes = 0; this.generation++; }
  remove(name) {
    const old = this.entries.get(name);
    if (old) { this.entries.delete(name); this.bytes -= old.bytes; }
  }
  read = async (name, budget, cancelled = () => false) => {
    if (cancelled()) return null;
    const generation = this.generation;
    let st;
    try { st = await fs.stat(name); } catch { this.remove(name); return null; }
    if (cancelled() || generation !== this.generation) return null;
    if (!st.isFile() || st.size > Math.min(MAX_SOURCE, budget)) { this.remove(name); return null; }
    const stamp = headerStamp(st), old = this.entries.get(name);
    if (old?.stamp === stamp) {
      this.entries.delete(name); this.entries.set(name, old); return old;
    }
    this.remove(name);
    const data = await read_header(name, budget);
    if (!data || cancelled() || generation !== this.generation || data.stamp !== stamp) return null;
    const index = index_document(data.source, cancelled);
    if (cancelled()) return null;
    const result = { ...data, index };
    if (this.maxEntries > 0 && data.bytes <= this.maxBytes) {
      this.remove(name); // another request may have filled the same slot
      this.entries.set(name, result); this.bytes += result.bytes;
      while (this.entries.size > this.maxEntries || this.bytes > this.maxBytes) this.remove(this.entries.keys().next().value);
    }
    return result;
  };
}

async function included_indexes(vscode, document, a, cancelled, read = read_header) {
  return collect_includes({ trusted: vscode.workspace.isTrusted,
    filename: document.uri.scheme === 'file' ? document.uri.fsPath : null,
    documents: vscode.workspace.textDocuments.filter(d => d.uri.scheme === 'file')
      .map(d => ({ filename: d.uri.fsPath, document: d })) }, a, cancelled, read);
}

// Editor-independent include traversal. Document handles expose getText() and version.
async function collect_includes({ trusted, filename, documents }, a, cancelled, read = read_header) {
  if (!trusted || !filename || cancelled()) return [];
  const key = f => process.platform === 'win32' ? path.normalize(f).toLowerCase() : path.normalize(f);
  const seen = new Set([key(filename)]);
  const open = new Map(documents.map(d => [key(d.filename), d.document]));
  const pending = a.index.includes.map(i => ({ from: filename, ...i }));
  const results = [];
  let budget = MAX_HEADER_BYTES;
  for (let j = 0; j < pending.length && seen.size <= MAX_HEADERS && budget > 0; j++) {
    if (cancelled()) return [];
    const item = pending[j];
    const filename = resolve_include(item.from, item.name);
    if (!filename || seen.has(key(filename)) || !/\.(?:hult|ult)$/i.test(filename)) continue;
    seen.add(key(filename));
    const doc = open.get(key(filename));
    const version = doc?.version;
    let data;
    if (doc) { const source = doc.getText(); data = { source, bytes: Buffer.byteLength(source) }; }
    else data = await read(filename, budget, cancelled);
    if (cancelled()) return [];
    if (!data || data.bytes > budget || data.source.length > MAX_SOURCE) continue;
    budget -= data.bytes;
    const index = data.index || (typeof doc?.analysis === 'function' ? doc.analysis(cancelled)?.index : null) || index_document(data.source, cancelled);
    if (cancelled()) return [];
    // Never mutate shared indexes when the same header is included from a
    // conditional branch and from an unconditional branch in another file.
    const symbols = item.conditional ? index.symbols.map(s => s.detail.includes('[conditional]') ? s : { ...s, detail: s.detail + ' [conditional]' }) : index.symbols;
    results.push({ ...index, symbols, filename, source: data.source, document: doc, version });
    for (const i of index.includes) pending.push({ from: filename, ...i, conditional: item.conditional || i.conditional });
  }
  return results;
}

function register_assistance(vscode, context, route = (_method, provider) => provider) {
  const cache = new WeakMap();
  const cancelled = token => () => !!token?.isCancellationRequested;
  function current(doc, token) {
    if (cancelled(token)()) return null;
    const old = cache.get(doc);
    if (old?.version === doc.version) return old.analysis;
    const a = analyze(doc.getText(), cancelled(token));
    if (a) cache.set(doc, { version: doc.version, analysis: a });
    return a;
  }
  async function load(doc, token, mode, position) {
    const a = current(doc, token);
    if (!a) return null;
    const offset = doc.offsetAt(position), version = doc.version;
    if (in_trivia(a, offset, mode !== 'signature')) return null;
    const before = a.source.slice(0, offset);
    const lead = before.replace(/[A-Za-z_][A-Za-z_0-9]*$/, '').trimEnd();
    const headers = mode === 'completion' && /@$/.test(lead) ? [] : await included_indexes(vscode, doc, a, cancelled(token));
    return cancelled(token)() || version !== doc.version || headers.some(h => h.document && h.document.version !== h.version) ? null : { a, offset, headers };
  }
  const { symbol_reference, hover_text, target_range } = require('./references');
  async function reference(doc, position, token) {
    const loaded = await load(doc, token, 'reference', position);
    return loaded && symbol_reference(loaded.a, loaded.offset, loaded.headers);
  }
  context.subscriptions.push(vscode.languages.registerHoverProvider('ultima', route('hover', {
    async provideHover(doc, position, token) {
      const found = await reference(doc, position, token);
      if (!found || cancelled(token)()) return undefined;
      const content = new vscode.MarkdownString();
      for (const entry of hover_text(found)) {
        if (entry.code) content.appendCodeblock(entry.code, 'ultima');
        if (entry.text) content.appendText(entry.text + '\n\n');
      }
      return new vscode.Hover(content, new vscode.Range(doc.positionAt(found.start), doc.positionAt(found.end)));
    }
  })));
  context.subscriptions.push(vscode.languages.registerDefinitionProvider('ultima', route('definition', {
    async provideDefinition(doc, position, token) {
      const found = await reference(doc, position, token);
      if (!found || cancelled(token)()) return undefined;
      return found.targets.map(target => {
        const uri = target.header ? vscode.Uri.file(target.header.filename) : doc.uri;
        const source = target.header?.source;
        const s = target.symbol;
        const range = target.header ? target_range(source, s.selectionStart, s.selectionEnd, vscode) :
          new vscode.Range(doc.positionAt(s.selectionStart), doc.positionAt(s.selectionEnd));
        return new vscode.Location(uri, range);
      });
    }
  })));
  const completion = route('completion', {
    async provideCompletionItems(doc, position, token) {
      const loaded = await load(doc, token, 'completion', position);
      if (!loaded) return [];
      const { a, offset, headers } = loaded;
      const start = offset - (/\w+$/.exec(a.source.slice(0, offset))?.[0].length || 0);
      const end = offset + (/^\w+/.exec(a.source.slice(offset))?.[0].length || 0);
      return completion_candidates(a, offset, headers).map((s, i) => {
        const item = new vscode.CompletionItem(s.name, vscode.CompletionItemKind[s.kind] ?? vscode.CompletionItemKind.Text);
        item.detail = s.signature || s.detail;
        const documentation = documentation_text(s);
        if (documentation) item.documentation = documentation;
        if (s.signature && s.detail.includes('[conditional]')) item.detail += ' [conditional]';
        item.sortText = String(i).padStart(6, '0');
        item.range = new vscode.Range(doc.positionAt(start), doc.positionAt(end));
        return item;
      });
    }
  });
  // Path suggestions are independent of native semantic capability negotiation.
  const { include_context, path_candidates } = require('./includes');
  context.subscriptions.push(vscode.languages.registerCompletionItemProvider('ultima', {
    async provideCompletionItems(doc, position, token, trigger) {
      // Ordinary identifier completion stays on the server fast path.
      if (doc.lineAt && !doc.lineAt(position.line).text.slice(0, position.character).includes('"'))
        return completion.provideCompletionItems(doc, position, token, trigger);
      const a = current(doc, token), offset = doc.offsetAt(position);
      const include = include_context(a, offset);
      if (!include) return completion.provideCompletionItems(doc, position, token, trigger);
      const version = doc.version;
      const roots = (vscode.workspace.workspaceFolders || []).filter(f => f.uri.scheme === 'file').map(f => f.uri.fsPath);
      const items = await path_candidates(include, doc.uri.scheme === 'file' ? doc.uri.fsPath : null, roots,
        vscode.workspace.isTrusted === true, cancelled(token));
      if (cancelled(token)() || version !== doc.version || !vscode.workspace.isTrusted) return [];
      return items.map((s,i) => {
        const item = new vscode.CompletionItem(s.text, vscode.CompletionItemKind[s.kind]);
        item.range = new vscode.Range(doc.positionAt(include.start), doc.positionAt(include.end));
        item.insertText = s.text; item.sortText = String(i).padStart(6,'0');
        return item;
      });
    }
  }, '@', '.', '>', '"', '/'));
  context.subscriptions.push(vscode.languages.registerSignatureHelpProvider('ultima', route('signatureHelp', {
    async provideSignatureHelp(doc, position, token) {
      const loaded = await load(doc, token, 'signature', position);
      if (!loaded) return undefined;
      const call = call_context(loaded.a, loaded.offset, loaded.headers);
      if (!call || !call.signatures.length) return undefined;
      const help = new vscode.SignatureHelp();
      help.signatures = call.signatures.map(s => {
        const info = new vscode.SignatureInformation(s.signature, signature_documentation(s));
        info.parameters = s.parameters.map(p => new vscode.ParameterInformation(p.label, parameter_documentation(s, p)));
        info.activeParameter = Math.min(call.argument, Math.max(0, info.parameters.length - 1));
        return info;
      });
      const active = help.signatures.findIndex(s => s.parameters.length > call.argument);
      help.activeSignature = Math.max(0, active);
      help.activeParameter = help.signatures[help.activeSignature].activeParameter;
      return help;
    }
  }), '(', ','));
}

module.exports = { member_operator, create_member_resolver, HeaderCache, analyze, in_trivia, completion_candidates, call_context, included_indexes, collect_includes, register_assistance, visible_locals, cursor_path, context_symbols, local_declaration, TYPES, KEYWORDS, ATTRIBUTES, BUILTINS };
