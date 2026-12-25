'use strict';

const MAX_DOC_LINES = 64, MAX_DOC_TEXT = 8192, MAX_GENERATE_SOURCE = 1024 * 1024;
// Bound each backwards line scan; avoid repeated whole-document lastIndexOf
// searches on LF-only files and pathological single-line inputs.
function line_start(source, offset) {
  const floor = Math.max(0, offset - MAX_DOC_TEXT - 1);
  for (let i = offset - 1; i >= floor; i--) {
    if (source[i] === '\n' || source[i] === '\r') return i + 1;
  }
  return floor === 0 ? 0 : null;
}
// Only contiguous standalone triple-slash lines immediately preceding a declaration.
function preceding(source, start) {
  if (start === 0) return null;
  const lineStart = line_start(source, start);
  if (lineStart === null || !/^[ \t]*$/.test(source.slice(lineStart, start))) return null;
  let end = lineStart, lines = [], size = 0;
  while (end > 0) {
    if (source[end - 1] === '\n') end--;
    if (source[end - 1] === '\r') end--;
    const begin = line_start(source, end);
    if (begin === null) return { oversized: true };
    const match = /^[ \t]*\/\/\/(?!\/)[ \t]?(.*)$/.exec(source.slice(begin, end));
    if (!match) break;
    size += match[1].length + 1;
    if (size > MAX_DOC_TEXT || lines.length >= MAX_DOC_LINES) return { oversized: true };
    lines.push(match[1].trim()); end = begin;
  }
  return lines.length ? { lines: lines.reverse() } : null;
}

function read_documentation(source, start) {
  const block = preceding(source, start);
  if (!block || block.oversized) return undefined;
  const summary = [], parameters = Object.create(null), returns = [];
  let section = summary;
  for (const line of block.lines) {
    const param = /^@param[ \t]+([A-Za-z_][A-Za-z_0-9]*)(?:[ \t]+(.*))?$/.exec(line);
    const ret = /^@returns?(?:[ \t]+(.*))?$/.exec(line);
    if (param) { section = parameters[param[1]] ??= []; section.push(param[2] || ''); }
    else if (ret) { section = returns; section.push(ret[1] || ''); }
    else if (line.startsWith('@')) { section = summary; section.push(line); }
    else section.push(line);
  }
  const join = lines => lines.join('\n').trim();
  return { summary: join(summary), parameters: Object.fromEntries(Object.entries(parameters).map(([k,v]) => [k,join(v)])), returns: join(returns) };
}
function parameter_documentation(symbol, parameter) {
  const params = symbol.documentation?.parameters;
  return parameter.name && params && Object.hasOwn(params, parameter.name) ? params[parameter.name] || undefined : undefined;
}
function documentation_text(symbol, includeParameters = true) {
  const doc = symbol.documentation;
  if (!doc) return undefined;
  return [doc.summary, ...(includeParameters ? Object.entries(doc.parameters).filter(([,text]) => text).map(([name,text]) => `${name}: ${text}`) : []),
    doc.returns ? `Returns: ${doc.returns}` : ''].filter(Boolean).join('\n\n') || undefined;
}
function signature_documentation(symbol) {
  return [documentation_text(symbol, false), symbol.detail.includes('[conditional]') ? 'Conditional declaration; not evaluated.' : ''].filter(Boolean).join('\n\n') || undefined;
}

function documentation_plan(source, offset, index) {
  if (typeof source !== 'string' || source.length > MAX_GENERATE_SOURCE || !Number.isSafeInteger(offset) || offset < 0 || offset > source.length) return null;
  const functions = index.symbols.flatMap(s => [s, ...s.children]).filter(s => ['Function','Method'].includes(s.kind) &&
    s.start <= offset && offset <= (s.bodyStart ?? s.parameterEnd) && (s.declaration || s.bodyStart !== undefined));
  if (functions.length !== 1) return null;
  const s = functions[0];
  if (!s.parameters || source[s.parameterEnd - 1] !== ')' || s.parameters.some(p => !p.name || !p.typeShape) || new Set(s.parameters.map(p => p.name)).size !== s.parameters.length || !s.returnShape) return null;
  const start = line_start(source, s.start);
  if (start === null) return null;
  const indent = source.slice(start, s.start);
  if (!/^[ \t]*$/.test(indent) || preceding(source, s.start)) return null;
  const newline = /\r\n|\n|\r/.exec(source)?.[0] || '\n';
  const lines = ['/// Describe '+s.name+'.', ...s.parameters.map(p => '/// @param '+p.name+' Describe this parameter.' )];
  if (s.returnShape.name !== 'void' || s.returnShape.layers.length) lines.push('/// @return Describe the result.');
  const text = lines.map(line => indent + line + newline).join('');
  if (lines.length > MAX_DOC_LINES || text.length > MAX_DOC_TEXT) return null;
  return { offset: start, text };
}
function register_documentation(vscode, context) {
  context.subscriptions.push(vscode.commands.registerCommand('ultima.generateDocumentation', async () => {
    const editor = vscode.window.activeTextEditor;
    if (!editor || editor.document.languageId !== 'ultima' || editor.selections.length !== 1) return;
    const doc = editor.document, version = doc.version, source = doc.getText();
    const analysis = require('./assistance').analyze(source);
    const plan = analysis && documentation_plan(source, doc.offsetAt(editor.selection.active), analysis.index);
    if (!plan || doc.version !== version) { vscode.window.showInformationMessage('Place the cursor in an undocumented, supported Ultima function declaration.'); return; }
    const applied = await editor.edit(edit => edit.insert(doc.positionAt(plan.offset), plan.text));
    if (!applied) vscode.window.showInformationMessage('Documentation was not inserted because the document changed.');
  }));
}
module.exports = { read_documentation, parameter_documentation, documentation_text, signature_documentation, documentation_plan, register_documentation };
