'use strict';
const { supported, uriOf } = require('./session');
const { performance } = require('node:perf_hooks');
const { Document } = require('../server/documents');
const { entriesFor, ranked, LIMITS } = require('../server/workspace');

function convert(vscode, item) {
  const r = item.location.range;
  return new vscode.SymbolInformation(item.name, item.kind - 1, item.containerName || '',
    new vscode.Location(vscode.Uri.parse(item.location.uri, true),
      new vscode.Range(r.start.line, r.start.character, r.end.line, r.end.character)));
}
function register_workspace(vscode, context, session) {
  context.subscriptions.push(vscode.languages.registerWorkspaceSymbolProvider({
    async provideWorkspaceSymbols(query, token) {
      if (query.length > 256 || token?.isCancellationRequested) return [];
      const response = await session.workspaceSymbols(query, token);
      if (response.stale || token?.isCancellationRequested) return [];
      let entries = response.result;
      if (response.fallback) {
        // No disk traversal on the extension host. Retain open-document search.
        const found = [], deadline = performance.now() + LIMITS.ms;
        const cancelled = () => token?.isCancellationRequested === true || performance.now() >= deadline;
        let bytes = 0, files = 0;
        for (const doc of vscode.workspace.textDocuments.filter(supported)) {
          if (cancelled() || found.length >= LIMITS.symbols || files >= LIMITS.files) break;
          const text = doc.getText(), uri = uriOf(doc);
          if (text.length > LIMITS.source || text.length * 2 > LIMITS.bytes - bytes || uri.length > 4096) continue;
          files++; bytes += text.length * 2;
          const entries = entriesFor(new Document(uri, doc.version, text), cancelled, LIMITS.symbols - found.length);
          if (!cancelled()) found.push(...entries);
        }
        entries = ranked(found, query);
      }
      return token?.isCancellationRequested ? [] : (entries || []).map(s => convert(vscode, s));
    }
  }));
  // File events invalidate the short-lived disk snapshot. Never launch the server just for a watcher event.
  const watcher = vscode.workspace.createFileSystemWatcher('**/*.{ult,hult}');
  const invalidate = type => uri => {
    if (uri.scheme !== 'file' || !session.connection || session.connection.dead) return;
    try { session.connection.notify('workspace/didChangeWatchedFiles', { changes: [{ uri: uri.toString(), type }] }); } catch { /* disconnected */ }
  };
  context.subscriptions.push(watcher, watcher.onDidCreate(invalidate(1)), watcher.onDidChange(invalidate(2)), watcher.onDidDelete(invalidate(3)));
}
module.exports = { register_workspace, convert };
