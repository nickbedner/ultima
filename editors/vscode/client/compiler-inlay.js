'use strict';
const { Lines } = require('../server/documents');
const supported = d => d.languageId === 'ultima' && ['file', 'untitled'].includes(d.uri.scheme);

function provider(vscode, session, event) {
  const settings = doc => {
    const c = vscode.workspace.getConfiguration('ultima.intellisense', doc.uri);
    return { type: c.get('inlayHints.types', true) === true, parameter: c.get('inlayHints.parameters', true) === true };
  };
  return {
    onDidChangeInlayHints: event,
    async provideInlayHints(doc, range, token) {
      const bridge = session.compilerQueries;
      if (!supported(doc) || session.disposed || token?.isCancellationRequested || !bridge.enabled(doc)) return [];
      const enabled = settings(doc);
      if (!enabled.type && !enabled.parameter) return [];
      const version = doc.version, epoch = session.epoch, generation = bridge.generation;
      const stale = () => session.disposed || token?.isCancellationRequested || doc.version !== version ||
        session.epoch !== epoch || bridge.generation !== generation || !bridge.enabled(doc);
      const result = await bridge.query('inlayHint', doc, undefined, token, stale, { range });
      if (stale() || !Array.isArray(result)) return [];
      const current = settings(doc);
      return result.filter(h => current[h.kind]).map(h => {
        const hint = new vscode.InlayHint(new vscode.Position(h.position.line, h.position.character), h.label,
          h.kind === 'type' ? vscode.InlayHintKind.Type : vscode.InlayHintKind.Parameter);
        hint.paddingLeft = h.paddingLeft;
        hint.paddingRight = h.paddingRight;
        // Plain string only. No Markdown, commands, links or text edits.
        if (h.tooltip !== undefined) hint.tooltip = h.tooltip;
        return hint;
      });
    }
  };
}
function register_inlay(vscode, context, session) {
  const changed = new vscode.EventEmitter();
  let timer;
  const refresh = () => { clearTimeout(timer); timer = setTimeout(() => changed.fire(), 200); };
  const onDoc = doc => { if (supported(doc)) refresh(); };
  context.subscriptions.push(changed, { dispose() { clearTimeout(timer); } },
    vscode.workspace.onDidOpenTextDocument(onDoc), vscode.workspace.onDidCloseTextDocument(onDoc),
    vscode.workspace.onDidChangeTextDocument(e => onDoc(e.document)), vscode.workspace.onDidSaveTextDocument(onDoc),
    vscode.workspace.onDidGrantWorkspaceTrust(refresh),
    vscode.workspace.onDidChangeConfiguration(e => {
      if (e.affectsConfiguration('ultima.intellisense') || e.affectsConfiguration('ultima.diagnostics')) refresh();
    }),
    vscode.workspace.onDidChangeWorkspaceFolders(refresh),
    vscode.languages.registerInlayHintsProvider({ language: 'ultima', scheme: 'file' }, provider(vscode, session, changed.event)));
}

// Positions are insertion points, so the requested end point is included.
function validateInlayHints(result, request, { validRange, validPosition }) {
  const root = request.documents.find(d => d.uri === request.uri);
  if (!root || !Array.isArray(result) || result.length > 512) return undefined;
  const lines = new Lines(root.text);
  if (!validRange(request.range, lines)) return undefined;
  const start = lines.offset(request.range.start), end = lines.offset(request.range.end);
  const splits = offset => {
    const a = root.text.charCodeAt(offset-1), b = root.text.charCodeAt(offset);
    return a >= 0xd800 && a <= 0xdbff && b >= 0xdc00 && b <= 0xdfff;
  };
  if (splits(start) || splits(end)) return undefined;
  const plain = (s, max) => typeof s === 'string' && s.length <= max && !!s.trim() &&
    !/[\u0000-\u001f\u007f-\u009f\u061c\u200e\u200f\u2028-\u202e\u2066-\u2069]/u.test(s);
  const clean = [];
  let last = -1;
  const kinds = new Set();
  for (const h of result) {
    if (!h || Object.keys(h).some(k => !['position','label','kind','paddingLeft','paddingRight','tooltip'].includes(k)) ||
        !validPosition(h.position, lines) || !plain(h.label, 256) || !['type','parameter'].includes(h.kind) ||
        (h.tooltip !== undefined && !plain(h.tooltip, 1024)) ||
        (h.paddingLeft !== undefined && typeof h.paddingLeft !== 'boolean') ||
        (h.paddingRight !== undefined && typeof h.paddingRight !== 'boolean')) return undefined;
    const offset = lines.offset(h.position);
    if (offset < start || offset > end || offset < last ||
        splits(offset)) return undefined;
    if (offset !== last) kinds.clear();
    if (kinds.has(h.kind)) return undefined;
    kinds.add(h.kind); last = offset;
    clean.push({ position: { line: h.position.line, character: h.position.character }, label: h.label, kind: h.kind,
      paddingLeft: h.paddingLeft ?? false, paddingRight: h.paddingRight ?? false,
      ...(h.tooltip !== undefined ? { tooltip: h.tooltip } : {}) });
  }
  return clean;
}
module.exports = { provider, register_inlay, validateInlayHints };
