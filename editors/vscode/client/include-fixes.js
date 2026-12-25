'use strict';
const path = require('node:path');
const { analyze, included_indexes, HeaderCache, in_trivia, visible_locals, context_symbols } = require('../assistance');
const { missing_name, header_candidates, include_edit, MAX_SOURCE } = require('../includes');
const command = 'ultima.applyIncludeSuggestion';
function register_include_fixes(vscode, context, session) {
  const tickets = new Map(); let serial = 0;
  const cache = new HeaderCache();
  const allowed = doc => vscode.workspace.isTrusted === true && doc.uri.scheme === 'file' &&
    !!vscode.workspace.getWorkspaceFolder(doc.uri) && doc.languageId === 'ultima';
  async function suggestions(doc, diagnostic, token, onlyFile) {
    if (!allowed(doc) || token?.isCancellationRequested) return [];
    const version = doc.version, source = doc.getText();
    if (source.length > MAX_SOURCE) return [];
    const start = doc.offsetAt(diagnostic.range.start), end = doc.offsetAt(diagnostic.range.end);
    const missing = missing_name(diagnostic,source,start,end);
    if (!missing) return [];
    const snapshot = vscode.workspace.textDocuments.filter(d=>d.languageId==='ultima').map(d=>[d,d.version]);
    const cancelled = () => !allowed(doc) || doc.version !== version || token?.isCancellationRequested ||
      snapshot.some(([d,v])=>d.version!==v || !vscode.workspace.textDocuments.includes(d)) ||
      snapshot.length!==vscode.workspace.textDocuments.filter(d=>d.languageId==='ultima').length;
    const a = analyze(source,cancelled);
    if (!a || in_trivia(a,start+1)) return [];
    const headers = await included_indexes(vscode,doc,a,cancelled,cache.read);
    if (cancelled() || visible_locals(a,start,context_symbols(a,headers)).some(s=>s.name===missing.name)) return [];
    const result = await session.workspaceSymbols(missing.name,token);
    if (result.stale || result.fallback || cancelled()) return [];
    const roots = [vscode.workspace.getWorkspaceFolder(doc.uri).uri.fsPath];
    const entries = (result.result || []).filter(e=>!onlyFile || e.location?.uri===vscode.Uri.file(onlyFile).toString());
    const candidates = await header_candidates({a, filename:doc.uri.fsPath, roots, entries, ...missing, headers, cancelled,
      read: async file => {
        const open = vscode.workspace.textDocuments.find(d=>d.uri.scheme==='file' && path.resolve(d.uri.fsPath)===file);
        const data = open ? {source:open.getText()} : await cache.read(file,MAX_SOURCE,cancelled);
        return data && analyze(data.source,cancelled);
      }});
    return cancelled() ? [] : candidates;
  }
  context.subscriptions.push(vscode.languages.registerCodeActionsProvider('ultima',{
    async provideCodeActions(doc, selection, ctx, token) {
      if (!allowed(doc) || (ctx.only && !ctx.only.contains(vscode.CodeActionKind.QuickFix))) return [];
      const version = doc.version, actions=[];
      for (const d of ctx.diagnostics.slice(0,8)) {
        if (!d.range.intersection(selection)) continue;
        for (const candidate of await suggestions(doc,d,token)) {
          if (doc.version!==version || token?.isCancellationRequested) return [];
          const title=`Include "${candidate.relative}" (suggested header)`;
          const id=++serial; tickets.set(id,{doc,version,d,candidate});
          while(tickets.size>128) tickets.delete(tickets.keys().next().value);
          const action=new vscode.CodeAction(title,vscode.CodeActionKind.QuickFix);
          action.diagnostics=[d]; action.command={title,command,arguments:[id]}; actions.push(action);
        }
      }
      return actions;
    }
  },{providedCodeActionKinds:[vscode.CodeActionKind.QuickFix]}),vscode.commands.registerCommand(command,async id=>{
    const ticket=tickets.get(id); tickets.delete(id);
    const refuse=()=>vscode.window.showWarningMessage('Ultima include suggestion is no longer current. Run the check again.');
    if(!ticket) return refuse();
    const {doc,version,d,candidate}=ticket;
    if(!allowed(doc) || doc.version!==version || !vscode.workspace.textDocuments.includes(doc)) return refuse();
    const stillReported=()=>vscode.languages.getDiagnostics(doc.uri).some(item=>item.source===d.source && item.message===d.message && item.range.isEqual(d.range));
    if(!stillReported()) return refuse();
    const current=await suggestions(doc,d,undefined,candidate.file);
    if(doc.version!==version || !allowed(doc) || !stillReported() || !current.some(c=>c.file===candidate.file && c.relative===candidate.relative)) return refuse();
    const edit=include_edit(doc.getText(),candidate.relative);
    const workspaceEdit=new vscode.WorkspaceEdit();
    workspaceEdit.insert(doc.uri,doc.positionAt(edit.offset),edit.text);
    if(!await vscode.workspace.applyEdit(workspaceEdit)) return refuse();
  }),{dispose(){tickets.clear();cache.clear();}});
}
module.exports={register_include_fixes};
