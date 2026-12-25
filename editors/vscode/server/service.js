'use strict';
const { pathToFileURL } = require('node:url');
const { Document, Lines } = require('./documents');
const { resolve_include } = require('../navigation');
const { collect_includes, HeaderCache, completion_candidates, call_context, in_trivia } = require('../assistance');
const { symbol_reference, hover_text } = require('../references');
const { select, scan, rename_plan, key } = require('../occurrences');
const manifest = require('../package.json');
const { folding_ranges, selection_ranges, MAX_POSITIONS } = require('../structure');
const { include_context, path_candidates } = require('../includes');
const { WorkspaceIndex, rootsFrom } = require('./workspace');
const { legend, semantic_tokens, encode_tokens } = require('../semantic');

// LSP enum values are not the same as VS Code's zero-based enums.
const symbols = Object.fromEntries('File Module Namespace Package Class Method Property Field Constructor Enum Interface Function Variable Constant String Number Boolean Array Object Key Null EnumMember Struct Event Operator TypeParameter'.split(' ').map((v, i) => [v, i + 1]));
const completions = Object.fromEntries('Text Method Function Constructor Field Variable Class Interface Module Property Unit Value Enum Keyword Snippet Color File Reference Folder EnumMember Constant Struct Event Operator TypeParameter'.split(' ').map((v, i) => [v, i + 1]));
const methods = new Set(['workspace/symbol', 'textDocument/documentSymbol', 'textDocument/documentLink', 'textDocument/completion', 'textDocument/signatureHelp', 'textDocument/hover', 'textDocument/definition', 'textDocument/semanticTokens/full', 'textDocument/references', 'textDocument/documentHighlight', 'textDocument/prepareRename', 'textDocument/rename', 'textDocument/foldingRange', 'textDocument/selectionRange']);
class RpcError extends Error { constructor(code, message) { super(message); this.code = code; } }
const invalid = () => new RpcError(-32602, 'Invalid params');
const stale = () => new RpcError(-32801, 'Document content modified');
const cancellation = () => new RpcError(-32800, 'Request cancelled');
const validId = id => typeof id === 'string' || Number.isSafeInteger(id);
const validDocument = d => d && typeof d.uri === 'string' && Number.isSafeInteger(d.version);
const { documentation_text, parameter_documentation, signature_documentation } = require('../documentation');
const plain = value => value ? { kind: 'plaintext', value } : undefined;
const escapeText = text => text.replace(/[\\`*_{}\[\]()<>#+\-.!|&]/g, '\\$&');
function markdown(entries) {
  return entries.map(entry => {
    let value = '';
    if (entry.code) {
      const longest = Math.max(2, ...(entry.code.match(/`+/g) || []).map(s => s.length));
      const fence = '`'.repeat(longest + 1);
      value += `${fence}ultima\n${entry.code}\n${fence}\n\n`;
    }
    if (entry.text) value += escapeText(entry.text) + '\n\n';
    return value;
  }).join('').trimEnd();
}

class Service {
  constructor(send, exit) {
    this.send = send;
    this.exit = exit;
    this.phase = 'new';
    this.documents = new Map();
    this.pending = new Map();
    this.epoch = 0;
    this.trusted = false;
    this.hierarchical = false;
    this.workspace = new WorkspaceIndex();
    this.headers = new HeaderCache();
  }
  reply(id, result) { this.send({ jsonrpc: '2.0', id, result: result ?? null }); }
  error(id, code, message) { this.send({ jsonrpc: '2.0', id, error: { code, message } }); }
  notification(method, p) {
    if (method === 'exit') { this.exit(this.phase === 'shutdown' ? 0 : 1); return; }
    if (method === '$/cancelRequest') { const token = this.pending.get(p?.id); if (token) token.cancelled = true; return; }
    if (this.phase !== 'running') return;
    if (method === 'workspace/didChangeWatchedFiles') { this.workspace.invalidate(); this.headers.clear(); this.epoch++; return; }
    if (method === 'workspace/didChangeWorkspaceFolders') {
      const remove = new Set(rootsFrom({ workspaceFolders: p?.event?.removed || [] }));
      const added = rootsFrom({ workspaceFolders: p?.event?.added || [] });
      this.workspace.configure([...new Set([...this.workspace.roots.filter(r => !remove.has(r)), ...added])].slice(0, 32));
      this.headers.clear(); this.epoch++; return;
    }
    const d = p?.textDocument;
    if (method === 'textDocument/didOpen' && validDocument(d) && typeof d.text === 'string') {
      if (d.languageId !== 'ultima') return;
      this.documents.set(d.uri, new Document(d.uri, d.version, d.text)); this.epoch++;
    } else if (method === 'textDocument/didChange' && validDocument(d)) {
      const old = this.documents.get(d.uri);
      if (!old || d.version <= old.version || !Array.isArray(p.contentChanges) || !p.contentChanges.length ||
          p.contentChanges.length > 4096) return;
      const next = old.update(d.version, p.contentChanges);
      if (!next) return;
      this.documents.set(d.uri, next); this.epoch++;
    } else if (method === 'textDocument/didClose' && typeof d?.uri === 'string') {
      if (this.documents.delete(d.uri)) this.epoch++;
    }
  }
  async receive(m) {
    if (!m || m.jsonrpc !== '2.0' || typeof m.method !== 'string' || (Object.hasOwn(m, 'id') && !validId(m.id))) {
      this.error(null, -32600, 'Invalid Request'); return;
    }
    const { method, id, params: p } = m;
    if (!Object.hasOwn(m, 'id')) { this.notification(method, p); return; }
    if (this.pending.has(id)) { this.error(id, -32600, 'Duplicate in-flight request id'); return; }
    if (method === 'initialize') {
      if (this.phase !== 'new') { this.error(id, -32600, 'Already initialized'); return; }
      const encodings = p?.capabilities?.general?.positionEncodings;
      if (!p || typeof p !== 'object' || Array.isArray(p) || (encodings && !Array.isArray(encodings))) { this.error(id, -32602, 'Invalid params'); return; }
      // UTF-16 is mandatory for LSP clients; it is the only encoding we advertise.
      this.trusted = p.initializationOptions?.trustedIncludes === true;
      this.workspace.configure(rootsFrom(p));
      this.hierarchical = p.capabilities?.textDocument?.documentSymbol?.hierarchicalDocumentSymbolSupport === true;
      this.phase = 'running';
      this.reply(id, { serverInfo: { name: 'Ultima Language Server', version: manifest.version }, capabilities: {
        positionEncoding: 'utf-16', textDocumentSync: { openClose: true, change: 2 },
        workspaceSymbolProvider: true, workspace: { workspaceFolders: { supported: true, changeNotifications: true } },
        documentSymbolProvider: true, foldingRangeProvider: true, selectionRangeProvider: true, documentLinkProvider: { resolveProvider: false },
        completionProvider: { triggerCharacters: ['@', '.', '>', '"', '/'] }, signatureHelpProvider: { triggerCharacters: ['(', ','] },
        hoverProvider: true, definitionProvider: true, referencesProvider: true, documentHighlightProvider: true, renameProvider: { prepareProvider: true },
        semanticTokensProvider: { legend, full: true, range: false }
      } }); return;
    }
    if (this.phase === 'new') { this.error(id, -32002, 'Server not initialized'); return; }
    if (this.phase !== 'running') { this.error(id, -32600, 'Server shut down'); return; }
    if (method === 'shutdown') {
      this.phase = 'shutdown';
      for (const token of this.pending.values()) token.cancelled = true;
      this.documents.clear(); this.workspace.configure([]); this.headers.clear(); this.epoch++;
      this.reply(id, null); return;
    }
    if (!methods.has(method)) { this.error(id, -32601, 'Method not found'); return; }
    if (this.pending.size >= 64) { this.error(id, -32603, 'Too many pending requests'); return; }
    const token = { cancelled: false };
    this.pending.set(id, token);
    try {
      // Yield so batched cancellation/changes can be observed before parsing.
      const epoch = this.epoch;
      await new Promise(resolve => setImmediate(resolve));
      if (token.cancelled) throw cancellation();
      if (epoch !== this.epoch) throw stale();
      const result = await this.feature(method, p, () => token.cancelled || epoch !== this.epoch);
      if (token.cancelled) throw cancellation();
      if (epoch !== this.epoch) throw stale();
      this.reply(id, result);
    } catch (e) {
      this.error(id, e instanceof RpcError ? e.code : -32603, e instanceof RpcError ? e.message : 'Internal error');
    } finally { this.pending.delete(id); }
  }
  async feature(method, p, cancelled) {
    if (method === 'workspace/symbol') {
      if (typeof p?.query !== 'string' || p.query.length > 256) throw invalid();
      return this.workspace.search(p.query, [...this.documents.values()], cancelled, this.trusted);
    }
    if (typeof p?.textDocument?.uri !== 'string') throw invalid();
    const doc = this.documents.get(p.textDocument.uri);
    const array = ['textDocument/documentSymbol', 'textDocument/documentLink', 'textDocument/completion', 'textDocument/references', 'textDocument/documentHighlight', 'textDocument/foldingRange', 'textDocument/selectionRange'].includes(method);
    if (!doc) return array ? [] : null;
    const a = doc.analysis(cancelled);
    if (!a) return array ? [] : null;
    const range = (start, end) => doc.lines.range(start, end);
    if (method === 'textDocument/foldingRange') return folding_ranges(a, doc.lines, cancelled);
    if (method === 'textDocument/selectionRange') {
      if (!Array.isArray(p.positions) || p.positions.length > MAX_POSITIONS || p.positions.some(pos =>
        doc.lines.offset(pos) === null || pos.line >= doc.lines.starts.length || pos.character > doc.lines.ends[pos.line] - doc.lines.starts[pos.line])) throw invalid();
      return selection_ranges(a, doc.lines, p.positions, cancelled);
    }
    if (method === 'textDocument/documentSymbol') {
      if (this.hierarchical) {
        const convert = s => ({ name: s.name, detail: s.detail, kind: symbols[s.kind] || 13,
          range: range(s.start, s.end), selectionRange: range(s.selectionStart, s.selectionEnd), children: s.children.map(convert) });
        return a.index.symbols.map(convert);
      }
      const flatten = (s, containerName) => [{ name: s.name, kind: symbols[s.kind] || 13,
        location: { uri: doc.uri, range: range(s.start, s.end) }, ...(containerName ? { containerName } : {}) }, ...s.children.flatMap(c => flatten(c, s.name))];
      return a.index.symbols.flatMap(s => flatten(s));
    }
    if (method === 'textDocument/documentLink') {
      if (!doc.filename) return [];
      return a.index.includes.flatMap(i => {
        const target = resolve_include(doc.filename, i.name);
        return target ? [{ range: range(i.start, i.end), target: pathToFileURL(target).href,
          tooltip: i.conditional ? 'Open conditional include (not evaluated)' : 'Open Ultima include' }] : [];
      });
    }
    if (method === 'textDocument/semanticTokens/full') {
      const documents = [...this.documents.values()].filter(d => d.filename).map(d => ({ filename: d.filename, document: d }));
      const headers = await collect_includes({ trusted: this.trusted, filename: doc.filename, documents }, a, cancelled, this.headers.read);
      return cancelled() ? null : encode_tokens(semantic_tokens(a, headers, cancelled), doc.lines);
    }
    const offset = doc.lines.offset(p.position);
    if (offset === null) throw invalid();
    if (method === 'textDocument/completion') {
      const include = include_context(a, offset);
      if (include) return (await path_candidates(include, doc.filename, this.workspace.roots, this.trusted, cancelled)).map((s,i) => ({
        label: s.text, kind: completions[s.kind], sortText: String(i).padStart(6,'0'),
        textEdit: {range: range(include.start,include.end), newText:s.text}
      }));
    }
    if (in_trivia(a, offset, method !== 'textDocument/signatureHelp')) return array ? [] : null;
    if (method === 'textDocument/prepareRename' || method === 'textDocument/rename') {
      if (method === 'textDocument/rename' && typeof p.newName !== 'string') throw invalid();
      const plan = rename_plan(doc, a, offset, method === 'textDocument/rename' ? p.newName : undefined, cancelled);
      if (!plan) return null;
      return method === 'textDocument/prepareRename' ? { range: plan.range, placeholder: plan.placeholder } :
        { documentChanges: [{ textDocument: { uri: doc.uri, version: doc.version }, edits: plan.edits }] };
    }
    const lead = a.source.slice(0, offset).replace(/[A-Za-z_][A-Za-z_0-9]*$/, '').trimEnd();
    const documents = [...this.documents.values()].filter(d => d.filename).map(d => ({ filename: d.filename, document: d }));
    const headers = method === 'textDocument/completion' && /@$/.test(lead) ? [] : await collect_includes({ trusted: this.trusted, filename: doc.filename, documents }, a, cancelled, this.headers.read);
    if (cancelled()) return null;
    if (method === 'textDocument/completion') {
      const start = offset - (/\w+$/.exec(a.source.slice(0, offset))?.[0].length || 0);
      const end = offset + (/^\w+/.exec(a.source.slice(offset))?.[0].length || 0);
      return completion_candidates(a, offset, headers).map((s, i) => ({ label: s.name, kind: completions[s.kind] || 1,
        detail: s.signature ? s.signature + (s.detail.includes('[conditional]') ? ' [conditional]' : '') : s.detail,
        documentation: plain(documentation_text(s)), sortText: String(i).padStart(6, '0'), textEdit: { range: range(start, end), newText: s.name } }));
    }
    if (method === 'textDocument/signatureHelp') {
      const call = call_context(a, offset, headers);
      if (!call?.signatures.length) return null;
      const signatures = call.signatures.map(s => ({ label: s.signature, parameters: s.parameters.map(p => ({ label: p.label, documentation: plain(parameter_documentation(s, p)) })),
        ...(s.parameters.length ? { activeParameter: Math.min(call.argument, s.parameters.length - 1) } : {}),
        documentation: plain(signature_documentation(s)) }));
      const activeSignature = Math.max(0, signatures.findIndex(s => s.parameters.length > call.argument));
      return { signatures, activeSignature, activeParameter: signatures[activeSignature].activeParameter ?? 0 };
    }
    if (method === 'textDocument/references' || method === 'textDocument/documentHighlight') {
      const picked = select(doc, a, offset, headers);
      if (!picked) return [];
      const current = await scan(doc, a, headers, picked, cancelled);
      if (cancelled() || !current) return [];
      if (method === 'textDocument/documentHighlight') return current.map(h => ({ range: h.range, kind: 1 }));
      const hits = [...current];
      if (!picked.target.header && / \((?:local|parameter)\)$/.test(picked.target.symbol.detail))
        return hits.filter(h => p.context?.includeDeclaration === true || !h.declaration).map(({ uri, range }) => ({ uri, range }));
      // Search the current include closure and a bounded set of open documents.
      // Each candidate is resolved in its own include context, never by spelling alone.
      const seen = new Set([key(doc.uri, doc.filename)]);
      const candidates = [...this.documents.values(), ...headers.map(h => h.document || new Document(pathToFileURL(h.filename).href, 0, h.source))];
      let budget = 2 * 1024 * 1024, count = 0;
      for (const other of candidates) {
        if (cancelled()) return [];
        const k = key(other.uri, other.filename);
        if (seen.has(k)) continue;
        seen.add(k);
        if (!other.text.includes(picked.name) || other.text.length > budget) continue;
        if (++count > 16) break;
        budget -= other.text.length;
        const oa = other.analysis(cancelled);
        if (!oa) continue;
        const oh = await collect_includes({ trusted: this.trusted, filename: other.filename, documents }, oa, cancelled, this.headers.read);
        const found = await scan(other, oa, oh, picked, cancelled);
        if (found) hits.push(...found);
      }
      if (cancelled()) return [];
      return hits.filter(h => p.context?.includeDeclaration === true || !h.declaration).map(({ uri, range }) => ({ uri, range }));
    }
    const found = symbol_reference(a, offset, headers);
    if (!found) return null;
    if (method === 'textDocument/hover') return { contents: { kind: 'markdown', value: markdown(hover_text(found)) }, range: range(found.start, found.end) };
    return found.targets.map(({ symbol: s, header }) => ({
      uri: header ? header.document?.uri || pathToFileURL(header.filename).href : doc.uri,
      range: header ? new Lines(header.source).range(s.selectionStart, s.selectionEnd) : range(s.selectionStart, s.selectionEnd)
    }));
  }
}
module.exports = { Service };
