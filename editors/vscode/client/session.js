'use strict';
const { pathToFileURL } = require('node:url');
const { Connection, Cancelled } = require('./connection');
const { MAX_MESSAGE } = require('../server/transport');
const { legend } = require('../semantic');
const { Lines } = require('../server/documents');
const { CompilerQueries, METHODS } = require('./compiler-queries');
const supported = d => d.languageId === 'ultima' && ['file', 'untitled'].includes(d.uri.scheme);
const uriOf = d => d.uri.scheme === 'file' ? pathToFileURL(d.uri.fsPath).href : d.uri.toString();

// Coalesce any number of edits into one replacement against the last sent
// snapshot. Fall back to full sync if the changed span is not economical.
function contentChange(before, after) {
  if (typeof before !== 'string') return { text: after };
  let start = 0, end = before.length, tail = after.length;
  while (start < end && start < tail && before.charCodeAt(start) === after.charCodeAt(start)) start++;
  while (end > start && tail > start && before.charCodeAt(end - 1) === after.charCodeAt(tail - 1)) { end--; tail--; }
  const splits = (text, i) => i > 0 && i < text.length &&
    ((text.charCodeAt(i-1) === 13 && text.charCodeAt(i) === 10) ||
     (text.charCodeAt(i-1) >= 0xd800 && text.charCodeAt(i-1) <= 0xdbff && text.charCodeAt(i) >= 0xdc00 && text.charCodeAt(i) <= 0xdfff));
  while (splits(before, start) || splits(after, start)) start--;
  while (splits(before, end) || splits(after, tail)) { end++; tail++; }
  const lines = new Lines(before);
  const delta = { range: lines.range(start, end), text: after.slice(start, tail) };
  const size = Buffer.byteLength(JSON.stringify(delta));
  return size < after.length || size < Buffer.byteLength(JSON.stringify({ text: after })) ? delta : { text: after };
}

// One process per extension host. Never resolve a server executable from the workspace.
class Session {
  constructor(vscode, context, { connect = options => new Connection(options), now = Date.now, compilerQueries } = {}) {
    this.vscode = vscode; this.connect = connect; this.now = now;
    this.connection = null; this.ready = null; this.sent = new Map();
    this.epoch = 0; this.failures = 0; this.retryAt = 0; this.disposed = false;
    this.output = vscode.window.createOutputChannel('Ultima Language Server');
    this.compilerQueries = compilerQueries || new CompilerQueries(vscode, context, { log: s => this.log(s) });
    context.subscriptions.push(this.output, { dispose: () => { void this.dispose(); } });
    const changed = d => {
      if (!supported(d)) return;
      this.epoch++;
      // Synchronize immediately before the next request, coalescing edits when idle.
      // In-flight results are discarded by the epoch guard below.
    };
    context.subscriptions.push(vscode.workspace.onDidOpenTextDocument(changed),
      vscode.workspace.onDidChangeTextDocument(e => changed(e.document)),
      vscode.workspace.onDidCloseTextDocument(changed),
      vscode.workspace.onDidGrantWorkspaceTrust(() => this.restart()),
      vscode.commands.registerCommand('ultima.restartLanguageServer', () => this.restart()));
    if (vscode.workspace.onDidChangeConfiguration) context.subscriptions.push(vscode.workspace.onDidChangeConfiguration(e => {
      if (e.affectsConfiguration('ultima.intellisense') || e.affectsConfiguration('ultima.diagnostics')) {
        this.epoch++; this.compilerQueries.reset();
      }
    }));
    if (vscode.workspace.onDidChangeWorkspaceFolders) context.subscriptions.push(vscode.workspace.onDidChangeWorkspaceFolders(() => this.restart()));
  }
  log(message) { if (!this.disposed) this.output.appendLine(message); }
  failed(connection, error) {
    if (this.connection !== connection) return;
    this.connection = null; this.ready = null; this.sent.clear(); this.epoch++;
    this.retryAt = this.now() + Math.min(30000, 1000 * 2 ** Math.min(this.failures++, 5));
    this.log(`${error.message}; using local providers until the next restart attempt.`);
    // Also terminate a server which rejected initialization without exiting.
    connection.fail(error);
  }
  async start() {
    if (this.disposed || this.now() < this.retryAt) return null;
    if (this.ready) return this.ready;
    let connection;
    try {
      connection = this.connect({ log: s => this.log(s), onFailure: e => this.failed(connection, e) });
    } catch (e) {
      this.retryAt = this.now() + 1000; this.log(e.message); return null;
    }
    this.connection = connection;
    this.ready = (async () => {
      try {
        const init = await connection.request('initialize', {
          processId: process.pid, rootUri: null,
          workspaceFolders: (this.vscode.workspace.workspaceFolders || []).filter(f => f.uri.scheme === 'file')
            .map(f => ({ uri: pathToFileURL(f.uri.fsPath).href, name: f.name })),
          capabilities: { workspace: { workspaceFolders: true }, general: { positionEncodings: ['utf-16'] }, textDocument: {
            semanticTokens: { ...legend, requests: { full: true }, formats: ['relative'], overlappingTokenSupport: false, multilineTokenSupport: false },
            documentSymbol: { hierarchicalDocumentSymbolSupport: true }, hover: { contentFormat: ['markdown', 'plaintext'] }
          } }, initializationOptions: { trustedIncludes: this.vscode.workspace.isTrusted === true }
        });
        if (this.connection !== connection || this.disposed) return null;
        const c = init?.capabilities;
        if (!c || (c.positionEncoding && c.positionEncoding !== 'utf-16') || ![1, 2].includes(c.textDocumentSync?.change) ||
            !c.workspaceSymbolProvider || !c.documentSymbolProvider || !c.documentLinkProvider || !c.completionProvider || !c.signatureHelpProvider || !c.hoverProvider || !c.definitionProvider || !c.referencesProvider || !c.documentHighlightProvider || !c.renameProvider?.prepareProvider || !c.semanticTokensProvider?.full ||
            JSON.stringify(c.semanticTokensProvider.legend?.tokenTypes) !== JSON.stringify(legend.tokenTypes) ||
            JSON.stringify(c.semanticTokensProvider.legend?.tokenModifiers) !== JSON.stringify(legend.tokenModifiers))
          throw new Error('Incompatible Ultima language server capabilities');
        this.incremental = c.textDocumentSync.change === 2;
        connection.notify('initialized', {});
        this.log('Ultima language server ready.');
        return connection;
      } catch (e) { this.failed(connection, e); return null; }
    })();
    return this.ready;
  }
  sync(connection, requested) {
    const documents = new Map(this.vscode.workspace.textDocuments.filter(supported).map(d => [uriOf(d), d]));
    if (requested) documents.set(uriOf(requested), requested);
    const changes = [];
    for (const [uri, d] of documents) {
      const old = this.sent.get(uri);
      if (old?.doc === d && old.version === d.version) continue;
      const text = d.getText();
      // JSON escaping may expand control characters; check actual serialized message size.
      if (Buffer.byteLength(JSON.stringify(text)) > MAX_MESSAGE - 4096) return false;
      changes.push({ uri, d, old, text });
    }
    for (const uri of this.sent.keys()) if (!documents.has(uri)) {
      connection.notify('textDocument/didClose', { textDocument: { uri } }); this.sent.delete(uri);
    }
    for (const { uri, d, old, text } of changes) {
      if (old && (old.doc !== d || old.version >= d.version)) connection.notify('textDocument/didClose', { textDocument: { uri } });
      if (!old || old.doc !== d || old.version >= d.version) connection.notify('textDocument/didOpen', { textDocument: { uri, languageId: 'ultima', version: d.version, text } });
      else connection.notify('textDocument/didChange', { textDocument: { uri, version: d.version },
        contentChanges: [this.incremental ? contentChange(old.text, text) : { text }] });
      // Bound retained snapshots; large files still use full sync.
      this.sent.delete(uri);
      this.sent.set(uri, { doc: d, version: d.version, text: text.length <= 1024 * 1024 ? text : undefined });
    }
    // Retain at most 8 MiB of UTF-16 snapshot payload across open files.
    let retained = 0;
    for (const entry of [...this.sent.values()].reverse()) {
      retained += (entry.text?.length || 0) * 2;
      if (retained > 8 * 1024 * 1024) { retained -= (entry.text?.length || 0) * 2; entry.text = undefined; }
    }
    return true;
  }
  async feature(method, document, position, token, extra = {}) {
    if (token?.isCancellationRequested) return { stale: true };
    if (!supported(document) || this.disposed) return { fallback: true };
    const epoch = this.epoch, version = document.version;
    const changed = () => this.disposed || token?.isCancellationRequested || document.version !== version;
    // A restart increments the epoch as well; distinguish failure from real text edits.
    const snapshot = () => this.vscode.workspace.textDocuments.filter(supported).map(d => [d, d.version]);
    const docs = snapshot();
    const textsChanged = () => changed() || docs.length !== snapshot().length || docs.some(([d, v]) => d.version !== v || !this.vscode.workspace.textDocuments.includes(d));
    // Compiler results are preferred only after explicit opt-in and successful
    // version negotiation. Every other request uses the existing LSP.
    if (METHODS.has(method) && this.compilerQueries.enabled(document)) {
      const native = await this.compilerQueries.query(method, document, position, token, () => textsChanged() || epoch !== this.epoch, extra);
      if (textsChanged()) return { stale: true };
      if (native !== undefined && epoch === this.epoch) return { result: native, ...(method === 'rename' ? { native: true } : {}) };
      if ((method === 'rename' || method === 'prepareRename') && epoch !== this.epoch) return { stale: true };
    }
    const connection = await this.start();
    if (textsChanged()) return { stale: true };
    if (!connection || this.connection !== connection) return { fallback: true };
    try {
      if (!this.sync(connection, document)) return { fallback: true };
      const activeEpoch = this.epoch;
      const params = { ...extra, textDocument: { uri: uriOf(document) } };
      if (position) params.position = { line: position.line, character: position.character };
      const result = await connection.request(`textDocument/${method}`, params, token);
      if (textsChanged() || activeEpoch !== this.epoch || this.connection !== connection) return { stale: true };
      this.failures = 0;
      return { result };
    } catch (e) {
      if (e instanceof Cancelled || textsChanged() || (this.connection === connection && epoch !== this.epoch)) return { stale: true };
      this.log(`${method}: ${e.message}`);
      return { fallback: true };
    }
  }
  async workspaceSymbols(query, token) {
    if (token?.isCancellationRequested || this.disposed) return { stale: true };
    const before = this.vscode.workspace.textDocuments.filter(supported).map(d => [d, d.version]);
    const changed = () => this.disposed || token?.isCancellationRequested ||
      this.vscode.workspace.textDocuments.filter(supported).length !== before.length ||
      before.some(([d, version]) => d.version !== version || !this.vscode.workspace.textDocuments.includes(d));
    const connection = await this.start();
    if (changed()) return { stale: true };
    if (!connection || this.connection !== connection) return { fallback: true };
    try {
      if (!this.sync(connection)) return { fallback: true };
      const epoch = this.epoch;
      const result = await connection.request('workspace/symbol', { query }, token);
      if (changed() || epoch !== this.epoch || this.connection !== connection) return { stale: true };
      this.failures = 0;
      return { result };
    } catch (e) {
      if (e instanceof Cancelled || changed()) return { stale: true };
      this.log(`workspace/symbol: ${e.message}`); return { fallback: true };
    }
  }
  async restart() {
    this.compilerQueries.reset();
    const old = this.connection;
    this.connection = null; this.ready = null; this.sent.clear(); this.epoch++;
    this.failures = 0; this.retryAt = 0;
    if (old) await old.stop();
    if (!this.disposed) await this.start();
  }
  async dispose() {
    if (this.disposed) return;
    this.disposed = true; this.epoch++; this.compilerQueries.reset();
    const old = this.connection; this.connection = null; this.ready = null; this.sent.clear();
    if (old) await old.stop();
  }
}
module.exports = { Session, supported, uriOf, contentChange };
