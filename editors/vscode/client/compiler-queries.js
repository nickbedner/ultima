'use strict';
// Experimental bridge to the native compiler. See IDE-PROTOCOL.md.
const { CompilerSession, MAX_INPUT, MAX_OUTPUT } = require('./compiler-session');
const { execFile } = require('node:child_process');
const { TextDecoder } = require('node:util');
const fs = require('node:fs');
const path = require('node:path');
const { pathToFileURL, fileURLToPath } = require('node:url');
const { find_compiler } = require('../diagnostics');
const { managedCompiler } = require('../toolchain');
const hierarchy = require('./compiler-hierarchy');
const { validateCodeLenses } = require('./compiler-codelens');
const { validateInlayHints } = require('./compiler-inlay');
const { validateDiagnostics } = require('./compiler-diagnostics');
const { Lines } = require('../server/documents');
const PROTOCOL = 'ultima.ide';
const VERSION = 1;
const { legend, validate_tokens } = require('../semantic');
const { valid_name } = require('../occurrences');
const METHODS = new Set(['hover', 'definition', 'completion', 'signatureHelp', 'semanticTokens/full', 'references', 'documentHighlight', 'prepareRename', 'rename', 'diagnostics', 'inlayHint', 'codeLens', ...hierarchy.METHODS]);
const positional = method => !hierarchy.isFollow(method) && !['semanticTokens/full', 'diagnostics', 'inlayHint', 'codeLens'].includes(method);
const renameMethod = method => method === 'prepareRename' || method === 'rename';
const supportsLegend = cap => JSON.stringify(cap.semanticTokensLegend?.tokenTypes) === JSON.stringify(legend.tokenTypes) &&
  JSON.stringify(cap.semanticTokensLegend?.tokenModifiers) === JSON.stringify(legend.tokenModifiers);
const local = d => d.languageId === 'ultima' && d.uri.scheme === 'file' && path.isAbsolute(d.uri.fsPath);
const uriOf = d => pathToFileURL(d.uri.fsPath).href;
const envelope = v => v?.protocol === PROTOCOL && v.version === VERSION;
// The editor and the compiler-side conformance probe use the same negotiation.
function negotiateCapabilities(cap) {
  if (!envelope(cap) || cap.positionEncoding !== 'utf-16' || cap.overlays !== true || !Array.isArray(cap.methods)) return null;
  const methods = [...new Set(cap.methods.filter(m => METHODS.has(m) &&
    (m !== 'semanticTokens/full' || supportsLegend(cap)) &&
    (!renameMethod(m) || (cap.methods.includes('prepareRename') && cap.methods.includes('rename'))) &&
    (!hierarchy.isFollow(m) || cap.methods.includes(m.startsWith('callHierarchy/') ? 'prepareCallHierarchy' : 'prepareTypeHierarchy'))))];
  const persistent = cap.sessionTransport === 'ndjson-v1';
  return { methods, persistent, delta: persistent && cap.sessionOverlays === 'delta-v1' };
}
function splitsPair(text, offset) {
  const a = text.charCodeAt(offset - 1), b = text.charCodeAt(offset);
  return a >= 0xd800 && a <= 0xdbff && b >= 0xdc00 && b <= 0xdfff;
}

function run(compiler, flag, input, signal) {
  return new Promise((resolve, reject) => {
    if (signal.aborted) return reject(new Error('Cancelled'));
    const child = execFile(compiler, [flag], { cwd: path.dirname(compiler), windowsHide: true,
      encoding: 'buffer', timeout: 1200, maxBuffer: MAX_OUTPUT, signal, killSignal: 'SIGKILL' },
    (error, stdout) => {
      if (error) return reject(error);
      try { resolve(JSON.parse(new TextDecoder('utf-8', { fatal: true }).decode(stdout))); } catch (e) { reject(e); }
    });
    // EPIPE is normal if an older compiler exits without reading stdin.
    child.stdin.on('error', () => {});
    child.stdin.end(input ?? '');
  });
}
function fileIdentity(file) {
  try {
    const s = fs.statSync(file, { bigint: true });
    return s.isFile() ? `${file}\0${s.dev}:${s.ino}:${s.size}:${s.mtimeNs}:${s.ctimeNs}` : null;
  } catch { return null; }
}
function validPosition(p, lines) {
  return Number.isSafeInteger(p?.line) && p.line >= 0 && p.line <= 8 * 1024 * 1024 &&
    Number.isSafeInteger(p.character) && p.character >= 0 && p.character <= 8 * 1024 * 1024 &&
    (!lines || (p.line < lines.starts.length && p.character <= lines.ends[p.line] - lines.starts[p.line] &&
      !splitsPair(lines.text, lines.starts[p.line] + p.character)));
}
function validRange(r, lines) {
  return validPosition(r?.start, lines) && validPosition(r.end, lines) &&
    (r.start.line < r.end.line || (r.start.line === r.end.line && r.start.character <= r.end.character));
}
const cleanRange = r => ({ start: { line: r.start.line, character: r.start.character }, end: { line: r.end.line, character: r.end.character } });
function canonicalUri(value) {
  if (typeof value !== 'string' || value.length > 8192) return null;
  try {
    const url = new URL(value);
    if (url.protocol !== 'file:' || url.hostname || url.search || url.hash) return null;
    const file = fileURLToPath(url);
    if (!path.isAbsolute(file) || !/\.h?ult$/i.test(file) || file.includes('\0')) return null;
    return pathToFileURL(file).href;
  } catch { return null; }
}
// Only the existing provider's plain-text subset is accepted. No snippets,
// additional edits, commands or arbitrary markup from native output.
const bounded = (v, max, nonempty = false) => typeof v === 'string' && v.length <= max && (!nonempty || !!v.trim()) && !v.includes('\0');
const singleLine = (v, max, nonempty = false) => bounded(v, max, nonempty) && !/[\r\n]/.test(v);
const plain = text => ({ kind: 'plaintext', value: text });
const index = (n, count) => Number.isSafeInteger(n) && n >= 0 && n < Math.max(1, count);
function completion(result, request, lines) {
  if (!Array.isArray(result) || result.length > 512) return undefined;
  const items = [];
  for (const s of result) {
    if (!singleLine(s?.label, 512, true) || !Number.isInteger(s.kind) || s.kind < 1 || s.kind > 25 || s.kind === 15 ||
        (s.detail !== undefined && !bounded(s.detail, 4096)) ||
        (s.sortText !== undefined && !singleLine(s.sortText, 512))) return undefined;
    const item = { label: s.label, kind: s.kind };
    if (s.detail !== undefined) item.detail = s.detail;
    if (s.sortText !== undefined) item.sortText = s.sortText;
    // Explicit edit required so insertion is deterministic. Single line, and
    // the edit must contain the request cursor (including its endpoints).
    const e = s.textEdit, p = request.position, r = e?.range;
    if (!p || !validRange(r, lines) || r.start.line !== p.line || r.end.line !== p.line ||
        r.start.character > p.character || r.end.character < p.character ||
        !singleLine(e.newText, 4096, true)) return undefined;
    item.textEdit = { range: cleanRange(r), newText: e.newText };
    items.push(item);
  }
  return items;
}
function signatureHelp(result) {
  if (!Array.isArray(result?.signatures) || !result.signatures.length || result.signatures.length > 32 ||
      !index(result.activeSignature, result.signatures.length)) return undefined;
  const signatures = [];
  for (const s of result.signatures) {
    if (!singleLine(s?.label, 8192, true) || !Array.isArray(s.parameters) || s.parameters.length > 128 ||
        (s.documentation !== undefined && !bounded(s.documentation, 8192)) ||
        (s.activeParameter !== undefined && !index(s.activeParameter, s.parameters.length))) return undefined;
    const parameters = [];
    for (const p of s.parameters) {
      const l = p?.label;
      if (!(singleLine(l, 4096, true) && s.label.includes(l)) && !(Array.isArray(l) && l.length === 2 &&
          l.every(Number.isSafeInteger) && l[0] >= 0 && l[0] < l[1] && l[1] <= s.label.length && !splitsPair(s.label, l[0]) && !splitsPair(s.label, l[1]))) return undefined;
      if (p.documentation !== undefined && !bounded(p.documentation, 8192)) return undefined;
      parameters.push({ label: Array.isArray(l) ? [...l] : l, ...(p.documentation !== undefined ? { documentation: plain(p.documentation) } : {}) });
    }
    signatures.push({ label: s.label, parameters, ...(s.documentation !== undefined ? { documentation: plain(s.documentation) } : {}),
      ...(s.activeParameter !== undefined ? { activeParameter: s.activeParameter } : {}) });
  }
  if (!index(result.activeParameter, signatures[result.activeSignature].parameters.length)) return undefined;
  return { signatures, activeSignature: result.activeSignature, activeParameter: result.activeParameter };
}
// Require the entire identifier, not a substring, and verify against the
// exact UTF-16 overlay. Semantic binding and collision checks are the compiler's job.
function identifierAt(range, lines) {
  if (!lines || !validRange(range, lines) || range.start.line !== range.end.line) return null;
  const start = lines.offset(range.start), end = lines.offset(range.end), name = lines.text.slice(start, end);
  if (!/^[A-Za-z_][A-Za-z_0-9]*$/.test(name) || name.length > 128 ||
      /[A-Za-z_0-9]/.test(lines.text[start - 1] || '') || /[A-Za-z_0-9]/.test(lines.text[end] || '')) return null;
  return { start, end, name };
}
function contains(range, position, lines) {
  return validPosition(position, lines) && range.start.line === position.line &&
    range.start.character <= position.character && position.character <= range.end.character;
}
function validateRename(result, request) {
  const docs = new Map(request.documents.map(d => [d.uri, d]));
  const changes = result?.documentChanges;
  if (!valid_name(request.newName) || !Array.isArray(changes) || !changes.length || changes.length > 64 ||
      Object.hasOwn(result, 'changes') || Object.hasOwn(result, 'changeAnnotations')) return undefined;
  let count = 0, selected = false, oldName;
  const seen = new Set(), clean = [];
  for (const change of changes) {
    const uri = canonicalUri(change?.textDocument?.uri), doc = docs.get(uri);
    if (!uri || uri !== change.textDocument.uri || !doc || seen.has(uri) ||
        !Number.isSafeInteger(doc.version) || doc.version < 0 || change.textDocument.version !== doc.version ||
        Object.hasOwn(change, 'kind') || !Array.isArray(change.edits) || !change.edits.length ||
        (count += change.edits.length) > 2048) return undefined;
    seen.add(uri);
    const lines = new Lines(doc.text), edits = [];
    let last = -1;
    for (const e of change.edits) {
      const id = identifierAt(e?.range, lines);
      if (!id || e.newText !== request.newName || id.start < last ||
          (oldName !== undefined && oldName !== id.name)) return undefined;
      oldName = id.name; last = id.end;
      if (uri === request.uri && contains(e.range, request.position, lines)) selected = true;
      edits.push({ range: cleanRange(e.range), newText: e.newText });
    }
    clean.push({ textDocument: { uri, version: doc.version }, edits });
  }
  return selected && valid_name(oldName) ? { documentChanges: clean } : undefined;
}
const hierarchyHelpers = { canonicalUri, validRange, cleanRange, identifierAt };
function validateHierarchyResult(method, result, request) {
  return hierarchy.validateHierarchy(result, { ...request, method }, hierarchyHelpers);
}
function response(method, value, request) {
  if (!METHODS.has(method) || !envelope(value) || value.id !== request.id || value.status !== 'ok' || !Object.hasOwn(value, 'result')) return undefined;
  // Null is an authoritative "no symbol"; unsupported/incomplete must be
  // reported as status != ok, allowing the syntax provider to answer instead.
  if (value.result === null && ['diagnostics', 'inlayHint', 'codeLens'].includes(method)) return undefined;
  if (value.result === null) return method === 'semanticTokens/full' ? { data: [] } : null;
  const result = value.result;
  if (hierarchy.METHODS.includes(method)) return validateHierarchyResult(method, result, request);
  if (method === 'diagnostics') return validateDiagnostics(result, request, { canonicalUri, validRange, cleanRange, bounded });
  if (method === 'codeLens') return validateCodeLenses(result, request, hierarchyHelpers);
  if (method === 'inlayHint') return validateInlayHints(result, request, { validRange, validPosition });
  const documents = new Map(request.documents.map(d => [d.uri, d.text]));
  const linesFor = uri => documents.has(uri) ? new Lines(documents.get(uri)) : undefined;
  if (method === 'hover') {
    if (typeof result?.text !== 'string' || !result.text.trim() || result.text.length > 16384 ||
        (result.range !== undefined && !validRange(result.range, linesFor(request.uri)))) return undefined;
    return { contents: { kind: 'plaintext', value: result.text }, ...(result.range ? { range: cleanRange(result.range) } : {}) };
  }
  if (method === 'completion') {
    const lines = linesFor(request.uri);
    return lines && validPosition(request.position, lines) ? completion(result, request, lines) : undefined;
  }
  if (method === 'signatureHelp') return signatureHelp(result);
  if (method === 'semanticTokens/full') {
    const lines = linesFor(request.uri);
    const doc = lines && { lineCount: lines.starts.length, lineAt: i => ({ text: lines.text.slice(lines.starts[i], lines.ends[i]) }) };
    return doc && validate_tokens(result?.data, doc) ? { data: result.data.slice() } : undefined;
  }
  if (method === 'prepareRename') {
    const lines = linesFor(request.uri), id = identifierAt(result?.range, lines);
    return id && valid_name(id.name) && result.placeholder === id.name && contains(result.range, request.position, lines) ?
      { range: cleanRange(result.range), placeholder: id.name } : undefined;
  }
  if (method === 'rename') return validateRename(result, request);
  if (method === 'documentHighlight') {
    const lines = linesFor(request.uri);
    if (!Array.isArray(result) || result.length > 2048) return undefined;
    const highlights = []; let last = -1;
    for (const h of result) {
      const id = identifierAt(h?.range, lines);
      if (!id || id.start < last || ![1, 2, 3].includes(h.kind)) return undefined;
      last = id.end; highlights.push({ range: cleanRange(h.range), kind: h.kind });
    }
    return highlights;
  }
  if (!Array.isArray(result) || result.length > (method === 'references' ? 2048 : 64)) return undefined;
  const locations = [];
  for (const entry of result) {
    const uri = canonicalUri(entry?.uri);
    if (!uri || !validRange(entry.range, linesFor(uri))) return undefined;
    locations.push({ uri, range: cleanRange(entry.range) });
  }
  return locations;
}

// A delta is relative only to the last acknowledged snapshot on this worker.
// Compare text as well as versions: a reopened document may reuse a version.
function overlayInput(request, base) {
  const full = JSON.stringify({ ...request, overlay: { base: null, revision: request.id } });
  if (!base) return full;
  const previous = new Map(base.documents.map(d => [d.uri, d]));
  const changed = [], removed = [];
  for (const doc of request.documents) {
    const old = previous.get(doc.uri); previous.delete(doc.uri);
    if (!old) { changed.push(doc); continue; }
    if (old.version === doc.version && old.text === doc.text) continue;
    // A single splice in UTF-16 units; never split a surrogate pair.
    let start = 0, end = old.text.length, tail = doc.text.length;
    while (start < end && start < tail && old.text.charCodeAt(start) === doc.text.charCodeAt(start)) start++;
    while (end > start && tail > start && old.text.charCodeAt(end-1) === doc.text.charCodeAt(tail-1)) { end--; tail--; }
    const splits = (s, i) => i > 0 && i < s.length &&
      s.charCodeAt(i-1) >= 0xd800 && s.charCodeAt(i-1) <= 0xdbff &&
      s.charCodeAt(i) >= 0xdc00 && s.charCodeAt(i) <= 0xdfff;
    while (splits(old.text, start) || splits(doc.text, start)) start--;
    while (splits(old.text, end) || splits(doc.text, tail)) { end++; tail++; }
    const edit = { uri: doc.uri, version: doc.version, previousVersion: old.version,
      splice: { start, end, text: doc.text.slice(start, tail) } };
    changed.push(Buffer.byteLength(JSON.stringify(edit)) < Buffer.byteLength(JSON.stringify(doc)) ? edit : doc);
  }
  for (const uri of previous.keys()) removed.push(uri);
  const { documents, ...query } = request;
  const delta = JSON.stringify({ ...query, overlay: { base: base.id, revision: request.id, changed, removed } });
  return Buffer.byteLength(delta) < Buffer.byteLength(full) ? delta : full;
}

class CompilerQueries {
  constructor(vscode, context, { invoke = run, identity = fileIdentity, now = Date.now, log = () => {},
    connect = (compiler, options) => new CompilerSession(compiler, options),
    resolveCompiler = doc => find_compiler(vscode.workspace.workspaceFolders, context.extensionPath,
      vscode.workspace.getConfiguration('ultima.diagnostics', doc.uri).get('compilerPath', '').trim(),
      doc.uri.fsPath, process.env, managedCompiler(context)) } = {}) {
    Object.assign(this, { vscode, invoke, identity, now, log, resolveCompiler, connect });
    this.worker = null; this.capabilities = new Map(); this.active = new Set(); this.serial = 0; this.generation = 0;
  }
  enabled(doc) {
    try {
      return this.vscode.workspace.isTrusted === true && local(doc) &&
        this.vscode.workspace.getConfiguration?.('ultima.intellisense', doc.uri)?.get('compilerQueries', false) === true;
    } catch { return false; }
  }
  reset() {
    this.generation++;
    for (const controller of this.active) controller.abort();
    this.capabilities.clear();
    this.worker?.session.stop(); this.worker = null;
  }
  // One bounded worker per extension host; replace it on compiler or workspace
  // changes. A failed transport is cooled down before another launch attempt.
  async invokeQuery(compiler, identity, doc, cached, request, input, signal, current) {
    const folder = this.vscode.workspace.getWorkspaceFolder?.(doc.uri)?.uri?.fsPath || path.dirname(doc.uri.fsPath);
    const key = JSON.stringify([compiler, identity, folder]);
    if (this.worker && (this.worker.key !== key || !cached.persistent || this.worker.delta !== (cached.delta === true))) {
      this.worker.session.stop(); this.worker = null;
    }
    if (cached.persistent && (cached.retryAt || 0) <= this.now()) {
      try {
        if (!this.worker || this.worker.session.dead) {
          const session = this.connect(compiler, { onFailure: () => {
            cached.retryAt = this.now() + 30000;
            this.log('Persistent compiler transport failed; using one-shot queries.');
          } });
          this.worker = { key, session, delta: cached.delta === true, base: null, busy: false };
        }
        const worker = this.worker;
        if (!worker.delta) return await worker.session.request(request.id, input, signal);
        // Do not pipeline stateful requests. A concurrent query can still use
        // the independent one-shot protocol without changing this worker's base.
        if (!worker.busy) {
          worker.busy = true;
          try {
            const payload = overlayInput(request, worker.base);
            if (Buffer.byteLength(payload) <= MAX_INPUT) {
              const value = await worker.session.request(request.id, payload, signal);
              if (!envelope(value) || value.id !== request.id || value.overlayRevision !== request.id ||
                  !['ok', 'unavailable'].includes(value.status) || !Object.hasOwn(value, 'result')) {
                throw new Error('Compiler overlay acknowledgement mismatch');
              }
              worker.base = request;
              return value;
            }
          } catch (error) {
            worker.session.stop(); worker.base = null;
            throw error;
          } finally { worker.busy = false; }
        }
      } catch (error) {
        if (!current()) throw error;
        cached.retryAt = this.now() + 30000;
      }
    }
    if (!current()) throw new Error('Stale compiler query');
    return this.invoke(compiler, '--ide-query=json', input, signal);
  }
  async query(method, doc, position, token, stale = () => false, extra = {}) {
    if (!METHODS.has(method) || (positional(method) && !position) || token?.isCancellationRequested || stale() ||
        !this.enabled(doc)) return undefined;
    if (this.active.size >= 2) return renameMethod(method) ? null : undefined;
    if (method === 'rename' && !valid_name(extra.newName)) return null;
    let controller, subscription, nativeRename = false;
    try {
      const compiler = this.resolveCompiler(doc);
      if (!compiler || !path.isAbsolute(compiler)) return undefined;
      const identity = this.identity(compiler);
      if (!identity) return undefined;
      nativeRename = renameMethod(method) && (this.capabilities.get(identity)?.methods.includes(method) ?? false);
      const unavailable = () => nativeRename ? null : undefined;
      const generation = this.generation;
      const current = () => !controller.signal.aborted && !token?.isCancellationRequested && !stale() &&
        generation === this.generation && this.enabled(doc) && this.resolveCompiler(doc) === compiler && this.identity(compiler) === identity;
      const documents = new Map(this.vscode.workspace.textDocuments.filter(local).map(d => [uriOf(d), d]));
      documents.set(uriOf(doc), doc);
      if (documents.size > 128 || [...documents.keys()].some(uri => canonicalUri(uri) !== uri)) return unavailable();
      const snapshots = [];
      let bytes = 0;
      for (const [uri, d] of documents) {
        const text = d.getText(); bytes += Buffer.byteLength(text);
        if (bytes > MAX_INPUT) return unavailable();
        snapshots.push({ uri, version: d.version, text });
      }
      if (positional(method) && !validPosition(position, new Lines(doc.getText()))) return unavailable();
      const request = { protocol: PROTOCOL, version: VERSION, id: ++this.serial, method,
        uri: uriOf(doc), ...(positional(method) ? { position: { line: position.line, character: position.character } } : {}), documents: snapshots };
      if (method === 'inlayHint') {
        if (!validRange(extra.range, new Lines(doc.getText()))) return unavailable();
        request.range = cleanRange(extra.range);
      }
      if (hierarchy.isFollow(method)) {
        request.item = hierarchy.validateHierarchyItem(extra.item, request, hierarchyHelpers);
        if (!request.item) return unavailable();
      }
      if (method === 'references') request.context = { includeDeclaration: extra.context?.includeDeclaration === true };
      if (method === 'rename') request.newName = extra.newName;
      const input = JSON.stringify(request);
      if (Buffer.byteLength(input) > MAX_INPUT) return unavailable();
      controller = new AbortController(); this.active.add(controller);
      subscription = token?.onCancellationRequested?.(() => controller.abort());
      if (!current()) return unavailable();
      let cached = this.capabilities.get(identity);
      if (!cached || cached.until <= this.now()) {
        let methods = [], persistent = false, delta = false;
        try {
          const cap = await this.invoke(compiler, '--ide-capabilities=json', '', controller.signal);
          const negotiated = negotiateCapabilities(cap);
          if (negotiated) ({ methods, persistent, delta } = negotiated);
        } catch { /* old compiler or unavailable interface */ }
        if (!current()) return unavailable();
        cached = { methods, persistent, delta, until: this.now() + (methods.length ? 300000 : 30000) };
        this.capabilities.delete(identity); this.capabilities.set(identity, cached);
        while (this.capabilities.size > 16) this.capabilities.delete(this.capabilities.keys().next().value);
        this.log(methods.length ? `Compiler IntelliSense available: ${methods.join(', ')}` : 'Compiler IDE protocol unavailable; using syntax analysis.');
      }
      if (!cached.methods.includes(method)) return unavailable();
      nativeRename = renameMethod(method);
      if (!current()) return unavailable();
      const value = await this.invokeQuery(compiler, identity, doc, cached, request, input, controller.signal, current);
      if (!current()) return unavailable();
      const result = response(method, value, request);
      // Once the compiler owns a rename decision, do not substitute heuristic
      // edits for a rejection, incomplete analysis or malformed native reply.
      return nativeRename && result === undefined ? null : result;
    } catch { return nativeRename ? null : undefined; }
    finally { subscription?.dispose(); if (controller) this.active.delete(controller); }
  }
}
module.exports = { CompilerQueries, response, run, PROTOCOL, VERSION, METHODS, validateRename, overlayInput, negotiateCapabilities };
