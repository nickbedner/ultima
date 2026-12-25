'use strict';
const { Lines } = require('../server/documents');

// Native diagnostics refer only to exact supplied overlays. Fixes are plain
// text edits to the requested document, never commands or filesystem changes.
function validateDiagnostics(result, request, { canonicalUri, validRange, cleanRange, bounded }) {
  if (!Array.isArray(result) || result.length > 256) return undefined;
  const docs = new Map(request.documents.map(d => [d.uri, new Lines(d.text)]));
  const root = docs.get(request.uri);
  if (!root) return undefined;
  const rangeOK = (r, lines) => {
    if (!lines || !validRange(r, lines)) return false;
    return [r.start, r.end].every(p => {
      const n = lines.offset(p), a = lines.text.charCodeAt(n-1), b = lines.text.charCodeAt(n);
      return !(a >= 0xd800 && a <= 0xdbff && b >= 0xdc00 && b <= 0xdfff);
    });
  };
  let totalEdits = 0;
  const clean = [];
  for (const d of result) {
    if (!rangeOK(d?.range, root) || !['error','warning','information','hint'].includes(d.severity) ||
        !bounded(d.message, 8192, true) || (d.code !== undefined && !bounded(d.code, 128, true))) return undefined;
    const tags = d.tags;
    if (tags !== undefined && (!Array.isArray(tags) || tags.length > 2 ||
        tags.some(t => !['unnecessary','deprecated'].includes(t)) || new Set(tags).size !== tags.length)) return undefined;
    const related = d.relatedInformation === undefined ? [] : d.relatedInformation;
    const fixes = d.fixes === undefined ? [] : d.fixes;
    if (!Array.isArray(related) || related.length > 16 || !Array.isArray(fixes) || fixes.length > 8) return undefined;
    const relatedInformation = [];
    for (const r of related) {
      const uri = canonicalUri(r?.uri);
      if (!uri || uri !== r.uri || !rangeOK(r.range, docs.get(uri)) || !bounded(r.message, 4096, true)) return undefined;
      relatedInformation.push({ uri, range: cleanRange(r.range), message: r.message });
    }
    const cleanFixes = [];
    for (const fix of fixes) {
      if (!fix || Object.keys(fix).some(k => !['title', 'edits'].includes(k)) || !bounded(fix?.title, 256, true) || /[\r\n]/.test(fix.title) || !Array.isArray(fix.edits) ||
          !fix.edits.length || fix.edits.length > 32 || (totalEdits += fix.edits.length) > 256) return undefined;
      const edits = [];
      let lastStart = -1, lastEnd = -1;
      for (const e of fix.edits) {
        if (!e || Object.keys(e).some(k => !['range', 'newText'].includes(k)) || !rangeOK(e?.range, root) || !bounded(e.newText, 8192)) return undefined;
        const start = root.offset(e.range.start), end = root.offset(e.range.end);
        if (start < lastEnd || start === lastStart || root.text.slice(start,end) === e.newText) return undefined;
        lastStart = start; lastEnd = end;
        edits.push({ range: cleanRange(e.range), newText: e.newText });
      }
      cleanFixes.push({ title: fix.title, edits });
    }
    clean.push({ range: cleanRange(d.range), severity: d.severity, message: d.message,
      ...(d.code !== undefined ? { code: d.code } : {}), relatedInformation, fixes: cleanFixes, ...(tags !== undefined ? { tags: [...tags] } : {}) });
  }
  return clean;
}

const command = 'ultima.applyCompilerFix';
const range = (vscode, r) => new vscode.Range(r.start.line, r.start.character, r.end.line, r.end.character);
function toDiagnostic(vscode, item) {
  const severity = { error: 'Error', warning: 'Warning', information: 'Information', hint: 'Hint' }[item.severity];
  const d = new vscode.Diagnostic(range(vscode, item.range), item.message, vscode.DiagnosticSeverity[severity]);
  d.source = 'Ultima';
  if (item.code !== undefined) d.code = item.code;
  if (item.tags?.length) d.tags = item.tags.map(t => t === 'unnecessary' ? vscode.DiagnosticTag.Unnecessary : vscode.DiagnosticTag.Deprecated);
  d.relatedInformation = item.relatedInformation.map(r => new vscode.DiagnosticRelatedInformation(
    new vscode.Location(vscode.Uri.parse(r.uri, true), range(vscode, r.range)), r.message));
  return d;
}

// An action contains only an opaque ticket. Never accept edits from command
// arguments. Requery before applying to catch changed closed dependencies.
function registerFixes(vscode, context, bridge, states, current) {
  let serial = 0;
  const tickets = new Map();
  const clear = () => tickets.clear();
  const provider = {
    provideCodeActions(doc, selection, ctx, token) {
      const state = states.get(doc.uri.toString()), record = state?.native;
      if (!record || token?.isCancellationRequested || !current(doc, state, record) ||
          (ctx.only && !ctx.only.contains(vscode.CodeActionKind.QuickFix))) return [];
      const actions = [];
      for (let i = 0; i < record.items.length; i++) {
        const d = record.diagnostics[i];
        if (!d.range.intersection(selection)) continue;
        for (const fix of record.items[i].fixes) {
          const id = ++serial;
          tickets.set(id, { doc, state, record, index: i, fix });
          while (tickets.size > 256) tickets.delete(tickets.keys().next().value);
          const action = new vscode.CodeAction(fix.title, vscode.CodeActionKind.QuickFix);
          action.diagnostics = [d];
          action.command = { command, title: fix.title, arguments: [id] };
          actions.push(action);
          if (actions.length >= 64) return actions;
        }
      }
      return actions;
    }
  };
  context.subscriptions.push(vscode.languages.registerCodeActionsProvider('ultima', provider,
    { providedCodeActionKinds: [vscode.CodeActionKind.QuickFix] }),
    vscode.commands.registerCommand(command, async id => {
      const ticket = tickets.get(id); tickets.delete(id);
      const refuse = () => vscode.window.showWarningMessage('Ultima Quick Fix is no longer current. Run the check again.');
      if (!ticket) return refuse();
      const { doc, state, record, index, fix } = ticket;
      const editor = vscode.window.activeTextEditor;
      const valid = () => current(doc, state, record) && vscode.window.activeTextEditor === editor && editor?.document === doc;
      if (!valid()) return refuse();
      const fresh = await bridge.query('diagnostics', doc, undefined, undefined, () => !valid());
      if (!valid() || !Array.isArray(fresh) || JSON.stringify(fresh[index]) !== JSON.stringify(record.items[index])) return refuse();
      // The editor edit API rejects concurrent document modifications. No await
      // between the final version check and constructing the edit transaction.
      try {
        if (!await editor.edit(builder => { for (const e of fix.edits) builder.replace(range(vscode, e.range), e.newText); })) return refuse();
      } catch { return refuse(); }
    }), { dispose: clear });
  return clear;
}
module.exports = { validateDiagnostics, toDiagnostic, registerFixes };
