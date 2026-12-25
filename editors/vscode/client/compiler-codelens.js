'use strict';
const { Lines } = require('../server/documents');
const { randomUUID } = require('node:crypto');
const COMMAND = 'ultima.openCodeLensLocations';
const KINDS = ['references', 'callers'];
const supported = d => d?.languageId === 'ultima' && d.uri.scheme === 'file';
const only = (o, keys) => !!o && typeof o === 'object' && !Array.isArray(o) && Object.keys(o).every(k => keys.includes(k));
const locKey = (uri, range) => JSON.stringify([uri, range]);

// Counts are derived from validated, unique navigation targets. Do not accept
// compiler-provided command names, display labels, arbitrary URIs or counts.
function validateCodeLenses(result, request, { canonicalUri, cleanRange, identifierAt }) {
  if (!Array.isArray(result) || result.length > 512) return undefined;
  const sources = new Map(request.documents.map(d => [d.uri, d.text]));
  if (!sources.has(request.uri)) return undefined;
  const lines = new Map();
  const forUri = uri => {
    if (!sources.has(uri)) return undefined;
    if (!lines.has(uri)) lines.set(uri, new Lines(sources.get(uri)));
    return lines.get(uri);
  };
  const seen = new Set(), clean = [];
  let total = 0;
  for (const lens of result) {
    if (!only(lens, ['range', 'kind', 'locations']) || !KINDS.includes(lens.kind) || !Array.isArray(lens.locations) ||
        lens.locations.length > 512 || (total += lens.locations.length) > 2048) return undefined;
    const anchor = identifierAt(lens.range, forUri(request.uri));
    if (!anchor) return undefined;
    const range = cleanRange(lens.range), anchorKey = locKey(request.uri, range);
    const lensKey = JSON.stringify([anchorKey, lens.kind]);
    if (seen.has(lensKey)) return undefined;
    seen.add(lensKey);
    const targets = new Set(), locations = [];
    for (const loc of lens.locations) {
      if (!only(loc, ['uri', 'range'])) return undefined;
      const uri = canonicalUri(loc.uri), id = identifierAt(loc.range, forUri(uri));
      if (!uri || uri !== loc.uri || !id || (lens.kind === 'references' && id.name !== anchor.name)) return undefined;
      const r = cleanRange(loc.range), key = locKey(uri, r);
      // References exclude the declaration; recursive callers may be the anchor.
      if (targets.has(key) || (lens.kind === 'references' && key === anchorKey)) return undefined;
      targets.add(key); locations.push({ uri, range: r });
    }
    clean.push({ range, kind: lens.kind, locations });
  }
  return clean;
}

function provider(vscode, session, event) {
  const bridge = session.compilerQueries, batches = new Map();
  let revision = 0;
  const settings = doc => {
    const c = vscode.workspace.getConfiguration('ultima.intellisense', doc.uri);
    return { references: c.get('codeLens.references', true) === true, callers: c.get('codeLens.callers', true) === true };
  };
  const stateFor = doc => ({ doc, version: doc.version, epoch: session.epoch, generation: bridge.generation, revision });
  const stale = (s, token) => session.disposed || token?.isCancellationRequested || !supported(s.doc) ||
    !vscode.workspace.textDocuments.includes(s.doc) || s.doc.version !== s.version || session.epoch !== s.epoch ||
    bridge.generation !== s.generation || s.revision !== revision || !bridge.enabled(s.doc);
  const range = r => new vscode.Range(r.start.line, r.start.character, r.end.line, r.end.character);
  const position = p => new vscode.Position(p.line, p.character);
  function clear() { revision++; batches.clear(); }
  return {
    onDidChangeCodeLenses: event,
    clear,
    async provideCodeLenses(doc, token) {
      if (!supported(doc)) return [];
      const s = stateFor(doc), invalid = () => stale(s, token);
      if (invalid()) return [];
      const enabled = settings(doc);
      if (!enabled.references && !enabled.callers) return [];
      const result = await bridge.query('codeLens', doc, undefined, token, invalid);
      if (invalid() || !Array.isArray(result)) return [];
      const current = settings(doc), entries = result.filter(l => current[l.kind]);
      if (!entries.length) return [];
      // Bound retained data across documents and reject expired click handles.
      for (const [id, batch] of batches) if (stale(batch.state)) batches.delete(id);
      const id = randomUUID();
      batches.set(id, { state: s, entries });
      while (batches.size > 16) batches.delete(batches.keys().next().value);
      return entries.map((l, i) => {
        const n = l.locations.length, noun = l.kind === 'callers' ? 'caller' : 'reference';
        // Always label scope: this is not a whole-workspace reference count.
        const title = `${n} ${noun}${n === 1 ? '' : 's'} (open files)`;
        return new vscode.CodeLens(range(l.range), { title, command: COMMAND, arguments: [id, i] });
      });
    },
    async open(id, index) {
      if (typeof id !== 'string' || !Number.isSafeInteger(index) || index < 0) return;
      const batch = batches.get(id), lens = batch?.entries[index];
      if (!batch || !lens || stale(batch.state) || !settings(batch.state.doc)[lens.kind]) return;
      // Requery on click to account for disk dependency or compiler changes
      // since rendering. Do not navigate with a stale set of locations.
      const invalid = () => stale(batch.state) || !settings(batch.state.doc)[lens.kind];
      const latest = await bridge.query('codeLens', batch.state.doc, undefined, undefined, invalid);
      if (invalid() || !Array.isArray(latest)) return;
      const refreshed = latest.find(l => l.kind === lens.kind && JSON.stringify(l.range) === JSON.stringify(lens.range));
      if (!refreshed) return;
      if (!refreshed.locations.length) {
        await vscode.window.showInformationMessage(`No ${lens.kind} in open Ultima files for this translation unit.`);
        return;
      }
      const locations = refreshed.locations.map(l => new vscode.Location(vscode.Uri.parse(l.uri, true), range(l.range)));
      await vscode.commands.executeCommand('editor.action.peekLocations', batch.state.doc.uri, position(lens.range.start), locations, 'peek');
    }
  };
}
function register_codelens(vscode, context, session) {
  const changed = new vscode.EventEmitter(), p = provider(vscode, session, changed.event);
  let timer;
  const refresh = () => { p.clear(); clearTimeout(timer); timer = setTimeout(() => changed.fire(), 250); };
  const onDoc = doc => { if (supported(doc)) refresh(); };
  context.subscriptions.push(changed, { dispose() { clearTimeout(timer); p.clear(); } },
    vscode.workspace.onDidOpenTextDocument(onDoc), vscode.workspace.onDidCloseTextDocument(onDoc),
    vscode.workspace.onDidChangeTextDocument(e => onDoc(e.document)), vscode.workspace.onDidSaveTextDocument(onDoc),
    vscode.workspace.onDidGrantWorkspaceTrust(refresh), vscode.workspace.onDidChangeWorkspaceFolders(refresh),
    vscode.workspace.onDidChangeConfiguration(e => {
      if (e.affectsConfiguration('ultima.intellisense') || e.affectsConfiguration('ultima.diagnostics')) refresh();
    }),
    vscode.commands.registerCommand(COMMAND, (id, index) => p.open(id, index)),
    vscode.languages.registerCodeLensProvider({ language: 'ultima', scheme: 'file' }, p));
}
module.exports = { COMMAND, provider, register_codelens, validateCodeLenses };
