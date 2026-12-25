'use strict';
const { legend, validate_tokens: validate } = require('../semantic');
const { supported } = require('./session');
function provider(vscode, session, event) {
  return {
    onDidChangeSemanticTokens: event,
    async provideDocumentSemanticTokens(doc, token) {
      const version = doc.version;
      const result = await session.feature('semanticTokens/full', doc, undefined, token);
      if (result.stale || result.fallback || token?.isCancellationRequested || doc.version !== version || !result.result) return undefined;
      if (!validate(result.result.data, doc)) { session.log('Invalid semantic token data'); return undefined; }
      return new vscode.SemanticTokens(Uint32Array.from(result.result.data));
    }
  };
}
function register_semantic(vscode, context, session) {
  const changed = new vscode.EventEmitter();
  let timer;
  // VS Code already invalidates the edited document; coalesce changes that
  // may affect other documents through their includes. No workspace scan.
  const refresh = () => { clearTimeout(timer); timer = setTimeout(() => changed.fire(), 200); };
  const onDoc = doc => { if (supported(doc)) refresh(); };
  context.subscriptions.push(changed, { dispose() { clearTimeout(timer); } },
    vscode.workspace.onDidOpenTextDocument(onDoc), vscode.workspace.onDidCloseTextDocument(onDoc),
    vscode.workspace.onDidChangeTextDocument(e => onDoc(e.document)),
    vscode.workspace.onDidSaveTextDocument(onDoc), vscode.workspace.onDidGrantWorkspaceTrust(refresh),
    vscode.languages.registerDocumentSemanticTokensProvider(
      [{ language: 'ultima', scheme: 'file' }, { language: 'ultima', scheme: 'untitled' }],
      provider(vscode, session, changed.event), new vscode.SemanticTokensLegend(legend.tokenTypes, legend.tokenModifiers)));
}
module.exports = { validate, provider, register_semantic };
