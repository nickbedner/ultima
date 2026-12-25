'use strict';
const { uriOf } = require('./session');
const { Lines } = require('../server/documents');
const { validateRename } = require('./compiler-queries');
const path = require('node:path');
const fs = require('node:fs');
function workspaceFile(vscode, root, doc) {
  try {
    const folder = vscode.workspace.getWorkspaceFolder(root.uri);
    if (!folder || vscode.workspace.getWorkspaceFolder(doc.uri)?.uri.fsPath !== folder.uri.fsPath) return null;
    const base = fs.realpathSync(folder.uri.fsPath), file = fs.realpathSync(doc.uri.fsPath);
    const rel = path.relative(base, file);
    if (!rel || rel === '..' || rel.startsWith('..' + path.sep) || path.isAbsolute(rel)) return null;
    return process.platform === 'win32' ? file.toLowerCase() : file;
  } catch { return null; }
}
function provider(vscode, session) {
  const range = r => new vscode.Range(r.start.line, r.start.character, r.end.line, r.end.character);
  async function request(method, doc, position, token, extra) {
    const version = doc.version;
    const response = await session.feature(method, doc, position, token, extra);
    if (response.stale || response.fallback || token?.isCancellationRequested || doc.version !== version) return undefined;
    return response.result;
  }
  return {
    async provideReferences(doc, position, context, token) {
      const result = await request('references', doc, position, token, { context: { includeDeclaration: context.includeDeclaration === true } });
      return result?.map(h => new vscode.Location(vscode.Uri.parse(h.uri, true), range(h.range)));
    },
    async provideDocumentHighlights(doc, position, token) {
      const result = await request('documentHighlight', doc, position, token);
      return result?.map(h => new vscode.DocumentHighlight(range(h.range), h.kind === 2 ? vscode.DocumentHighlightKind.Read : h.kind === 3 ? vscode.DocumentHighlightKind.Write : vscode.DocumentHighlightKind.Text));
    },
    async prepareRename(doc, position, token) {
      const result = await request('prepareRename', doc, position, token);
      if (token?.isCancellationRequested || result === undefined) return undefined;
      if (!result) throw new Error('Ultima cannot safely rename this symbol with the available analysis.');
      return { range: range(result.range), placeholder: result.placeholder };
    },
    async provideRenameEdits(doc, position, newName, token) {
      const version = doc.version;
      const response = await session.feature('rename', doc, position, token, { newName });
      const result = response.result;
      if (response.stale || response.fallback || doc.version !== version || token?.isCancellationRequested || result === undefined) return undefined;
      if (!result) throw new Error('Rename refused: unsupported binding, conflicting name, invalid name or changed document.');
      if (response.native) {
        if (vscode.workspace?.isTrusted !== true || doc.uri.scheme !== 'file') return undefined;
        const open = new Map(vscode.workspace.textDocuments.filter(d => d.languageId === 'ultima' && d.uri.scheme === 'file').map(d => [uriOf(d), d]));
        if (open.get(uriOf(doc)) !== doc) return undefined;
        const snapshots = [...open].map(([uri, d]) => ({ uri, version: d.version, text: d.getText() }));
        const validated = validateRename(result, { uri: uriOf(doc), position, newName, documents: snapshots });
        if (!validated) return undefined;
        const edit = new vscode.WorkspaceEdit(), files = new Set();
        for (const change of validated.documentChanges) {
          const target = open.get(change.textDocument.uri);
          // Cross-file changes must stay in the same trusted workspace folder,
          // including resolved paths; reject duplicate symlink aliases.
          if (validated.documentChanges.length > 1) {
            const file = workspaceFile(vscode, doc, target);
            if (!file || files.has(file)) return undefined;
            files.add(file);
          }
          if (target.version !== change.textDocument.version) return undefined;
          for (const e of change.edits) edit.replace(target.uri, range(e.range), newName);
        }
        return edit;
      }
      const changes = result.documentChanges;
      // Never accept cross-document, stale, overlapping or out-of-bounds edits.
      if (!Array.isArray(changes) || changes.length !== 1 || changes[0].textDocument?.uri !== uriOf(doc) || changes[0].textDocument?.version !== version || version !== doc.version) return undefined;
      const edits = changes[0].edits, source = doc.getText(), lines = new Lines(source);
      if (!Array.isArray(edits) || edits.length < 1 || edits.length > 256) return undefined;
      let last = -1, oldName;
      const edit = new vscode.WorkspaceEdit();
      for (const e of edits) {
        const valid = p => p && Number.isSafeInteger(p.line) && p.line >= 0 && p.line < lines.starts.length && Number.isSafeInteger(p.character) && p.character >= 0 && p.character <= lines.ends[p.line] - lines.starts[p.line];
        if (!valid(e.range?.start) || !valid(e.range?.end) || e.newText !== newName) return undefined;
        const start = lines.offset(e.range.start), end = lines.offset(e.range.end), text = source.slice(start, end);
        if (start < last || end <= start || !/^[A-Za-z_][A-Za-z_0-9]*$/.test(text) || (oldName !== undefined && oldName !== text)) return undefined;
        oldName = text; last = end;
        edit.replace(doc.uri, range(e.range), newName);
      }
      return edit;
    }
  };
}
function register_occurrences(vscode, context, session) {
  const p = provider(vscode, session);
  const selector = [{ language: 'ultima', scheme: 'file' }, { language: 'ultima', scheme: 'untitled' }];
  context.subscriptions.push(vscode.languages.registerReferenceProvider(selector, p),
    vscode.languages.registerDocumentHighlightProvider(selector, p), vscode.languages.registerRenameProvider(selector, p));
}
module.exports = { provider, register_occurrences };
