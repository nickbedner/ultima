'use strict';
const { Session } = require('./session');

function converters(vscode) {
  const range = r => new vscode.Range(r.start.line, r.start.character, r.end.line, r.end.character);
  const uri = value => vscode.Uri.parse(value, true);
  const markdown = value => {
    if (typeof value === 'string') return value;
    const content = new vscode.MarkdownString();
    if (value.kind === 'markdown') content.appendMarkdown(value.value);
    else content.appendText(value.value);
    // Never enable commands, HTML or trusted Markdown from source text.
    return content;
  };
  const symbol = s => {
    const value = new vscode.DocumentSymbol(s.name, s.detail || '', s.kind - 1, range(s.range), range(s.selectionRange));
    value.children = (s.children || []).map(symbol); return value;
  };
  return {
    documentSymbol: value => (value || []).map(symbol),
    documentLink: value => (value || []).map(s => {
      const link = new vscode.DocumentLink(range(s.range), uri(s.target)); link.tooltip = s.tooltip; return link;
    }),
    completion: value => (value || []).map(s => {
      const item = new vscode.CompletionItem(s.label, s.kind - 1);
      item.detail = s.detail; item.sortText = s.sortText;
      if (s.documentation) item.documentation = markdown(s.documentation);
      if (s.textEdit) { item.range = range(s.textEdit.range); item.insertText = s.textEdit.newText; }
      return item;
    }),
    signatureHelp: value => {
      if (!value) return undefined;
      const help = new vscode.SignatureHelp();
      help.signatures = value.signatures.map(s => {
        const info = new vscode.SignatureInformation(s.label, s.documentation && markdown(s.documentation));
        info.parameters = s.parameters.map(p => new vscode.ParameterInformation(p.label, p.documentation && markdown(p.documentation)));
        if (s.activeParameter !== undefined) info.activeParameter = s.activeParameter;
        return info;
      });
      help.activeSignature = value.activeSignature; help.activeParameter = value.activeParameter; return help;
    },
    hover: value => value ? new vscode.Hover(markdown(value.contents), value.range && range(value.range)) : undefined,
    definition: value => value?.map(s => new vscode.Location(uri(s.uri), range(s.range)))
  };
}

const providerMethods = { documentSymbol: 'provideDocumentSymbols', documentLink: 'provideDocumentLinks',
  completion: 'provideCompletionItems', signatureHelp: 'provideSignatureHelp', hover: 'provideHover', definition: 'provideDefinition' };
function routeProviders(vscode, session) {
  const convert = converters(vscode);
  return (method, provider) => {
    const name = providerMethods[method];
    return { ...provider, async [name](...args) {
      const doc = args[0], positional = method !== 'documentSymbol' && method !== 'documentLink';
      const position = positional ? args[1] : undefined, token = args[positional ? 2 : 1];
      const version = doc.version;
      const result = await session.feature(method, doc, position, token);
      if (result.stale || token?.isCancellationRequested || version !== doc.version) return undefined;
      if (!result.fallback) {
        try { return convert[method](result.result); }
        catch (e) { session.log(`Invalid ${method} result: ${e.message}`); }
      }
      return provider[name](...args);
    } };
  };
}
function createClient(vscode, context) {
  const session = new Session(vscode, context);
  return { session, route: routeProviders(vscode, session) };
}
module.exports = { converters, routeProviders, createClient };
