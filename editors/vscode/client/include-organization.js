'use strict';
const { tokenize } = require('../navigation');
const { Lines } = require('../server/documents');
const MAX_SOURCE = 256 * 1024, MAX_INCLUDES = 512;
const command = 'ultima.organizeIncludes';
const fixCommand = 'ultima.removeRepeatedInclude';
const code = 'duplicate-include';
const sourceName = 'Ultima includes';

// Ultima includes each file identity once per translation unit. Only exact
// literal repeats in the leading unconditional include block are considered.
// Never normalize paths, sort headers, remove a first occurrence, or delete
// lines containing comments or other code. No disk access is required.
function repeated_includes(source) {
  if (typeof source !== 'string' || source.length > MAX_SOURCE) return [];
  const tokens = tokenize(source), lines = new Lines(source), seen = new Set(), repeats = [];
  for (let i = 0; i < tokens.length && i < MAX_INCLUDES * 3; i += 3) {
    const [first, literal, semi] = tokens.slice(i, i + 3);
    if (first?.text !== 'include' || semi?.text !== ';' || !/^"[^"\\\x00-\x1f\x7f]+\.hult"$/.test(literal?.text || '')) break;
    const line = lines.position(first.start).line;
    if (lines.position(semi.end).line !== line) break;
    const start = lines.starts[line], end = lines.ends[line];
    // Do not remove a BOM, comments, multiple directives or any other text.
    const before = source.slice(start, first.start), after = source.slice(semi.end, end);
    if (!/^[ \t]*$/.test(before) || !/^[ \t]*$/.test(after)) break;
    if (seen.has(literal.text)) repeats.push({ start, end: lines.starts[line + 1] ?? end,
      name: literal.text.slice(1,-1), selectionStart: first.start, selectionEnd: semi.end });
    seen.add(literal.text);
  }
  return repeats;
}

function register_include_organization(vscode, context) {
  const collection = vscode.languages.createDiagnosticCollection('ultima-includes');
  const timers = new Map(), tickets = new Map(); let serial = 0, disposed = false;
  const enabled = doc => doc?.languageId === 'ultima' && vscode.workspace.getConfiguration('ultima.diagnostics', doc.uri).get('duplicateIncludes', true);
  const range = (doc,a,b) => new vscode.Range(doc.positionAt(a),doc.positionAt(b));
  const refresh = doc => {
    if (disposed) return;
    if (!enabled(doc)) { collection.delete(doc.uri); return; }
    collection.set(doc.uri, repeated_includes(doc.getText()).map(r => {
      const d = new vscode.Diagnostic(range(doc,r.selectionStart,r.selectionEnd),
        `Repeated include ${JSON.stringify(r.name)} (Ultima includes each file once).`,vscode.DiagnosticSeverity.Hint);
      d.source = sourceName; d.code = code; d.tags = [vscode.DiagnosticTag.Unnecessary]; return d;
    }));
  };
  const cancel = doc => { const key=doc.uri.toString(); clearTimeout(timers.get(key)); timers.delete(key); };
  const schedule = doc => {
    if (doc.languageId !== 'ultima') return;
    cancel(doc); collection.delete(doc.uri);
    const key=doc.uri.toString(); timers.set(key,setTimeout(()=>{timers.delete(key);refresh(doc);},200));
  };
  const apply = async (editor, expected, start) => {
    const doc=editor?.document;
    if (!doc || doc.languageId !== 'ultima' || doc.version !== expected) return false;
    const all=repeated_includes(doc.getText());
    const edits=start===undefined?all:all.filter(r=>r.selectionStart===start);
    if (!edits.length) return false;
    // VS Code rejects concurrent changes to the editor's document.
    return editor.edit(builder=>{for(const r of edits) builder.delete(range(doc,r.start,r.end));});
  };
  context.subscriptions.push(collection,
    vscode.workspace.onDidOpenTextDocument(schedule),
    vscode.workspace.onDidChangeTextDocument(e=>schedule(e.document)),
    vscode.workspace.onDidCloseTextDocument(doc=>{cancel(doc);collection.delete(doc.uri);}),
    vscode.workspace.onDidChangeConfiguration(e=>{
      if(e.affectsConfiguration('ultima.diagnostics.duplicateIncludes')) for(const doc of vscode.workspace.textDocuments) schedule(doc);
    }),
    vscode.languages.registerCodeActionsProvider('ultima',{
      provideCodeActions(doc,selection,ctx,token) {
        if (!enabled(doc) || token?.isCancellationRequested || (ctx.only && !ctx.only.contains(vscode.CodeActionKind.QuickFix))) return [];
        const actions=[];
        for(const r of repeated_includes(doc.getText())) {
          const span=range(doc,r.selectionStart,r.selectionEnd);
          const diagnostic=ctx.diagnostics.find(d=>d.source===sourceName && d.code===code && d.range.isEqual(span));
          if(!diagnostic || !span.intersection(selection)) continue;
          const title=`Remove repeated include "${r.name}"`, id=++serial;
          tickets.set(id,{doc,version:doc.version,start:r.selectionStart});
          while(tickets.size>128) tickets.delete(tickets.keys().next().value);
          const action=new vscode.CodeAction(title,vscode.CodeActionKind.QuickFix);
          action.diagnostics=[diagnostic]; action.command={title,command:fixCommand,arguments:[id]};actions.push(action);
        }
        return actions;
      }
    },{providedCodeActionKinds:[vscode.CodeActionKind.QuickFix]}),
    vscode.commands.registerCommand(fixCommand,async id=>{
      const t=tickets.get(id); tickets.delete(id);
      const editor=vscode.window.activeTextEditor;
      if(!t || editor?.document!==t.doc || !enabled(t.doc) || !await apply(editor,t.version,t.start))
        vscode.window.showWarningMessage('Ultima repeated include suggestion is no longer current.');
    }),
    vscode.commands.registerCommand(command,async()=>{
      const editor=vscode.window.activeTextEditor;
      if(editor?.document.languageId!=='ultima') return;
      const doc=editor.document, version=doc.version;
      const count=repeated_includes(doc.getText()).length;
      if(!count) return vscode.window.showInformationMessage('No exact repeated includes in the leading header block.');
      const answer=await vscode.window.showWarningMessage(`Remove ${count} exact repeated include(s)? Header order and first occurrences will be preserved.`,{modal:true},'Remove');
      if(answer==='Remove' && (vscode.window.activeTextEditor!==editor || !await apply(editor,version)))
        vscode.window.showWarningMessage('Ultima include cleanup was not applied because the document changed.');
    }), {dispose(){disposed=true;for(const timer of timers.values())clearTimeout(timer);timers.clear();tickets.clear();}});
  for(const doc of vscode.workspace.textDocuments) schedule(doc);
}
module.exports={repeated_includes,register_include_organization};
