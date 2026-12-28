const vscode = require('vscode');

function count_braces(line) {
  let opening = 0;
  let closing = 0;
  let in_string = false;
  let quote = '';

  for (let i = 0; i < line.length; i++) {
    const c = line[i];

    if (in_string && c === '\\') {
      i++;
      continue;
    }

    if (c === '"' || c === "'") {
      if (!in_string) { in_string = true; quote = c; }
      else if (quote === c) in_string = false;
      continue;
    }

    if (in_string)
      continue;

    if (c === '/' && line[i + 1] === '/')
      break;

    if (c === '{') opening++;
    if (c === '}') closing++;
  }

  return { opening, closing, unterminated: in_string };
}

function format_operators(line) {
  let result = '';
  let in_string = false;
  let quote = '';
  const punctuation = '=!<>+-*/%&|^~?:';

  for (let i = 0; i < line.length; i++) {
    const c = line[i];

    if (in_string) {
      result += c;

      if (c === '\\' && i + 1 < line.length) {
        result += line[++i];
      } else if (c === quote) {
        in_string = false;
      }

      continue;
    }

    if (c === '/' && line[i + 1] === '/') {
      result += line.slice(i);
      break;
    }

    if (c === '"' || c === "'") {
      in_string = true;
      quote = c;
      result += c;
      continue;
    }

    // Preserve numeric literals, especially exponent signs such as 1.25e-3.
    // Without this, the operator formatter could corrupt valid source code.
    if ((/[0-9]/.test(c) || (c === '.' && /[0-9]/.test(line[i + 1] || ''))) &&
        !/[A-Za-z0-9_]/.test(line[i - 1] || '')) {
      const number = line.slice(i).match(/^(?:[0-9]+(?:\.[0-9]*)?|\.[0-9]+)(?:[eE][+-]?[0-9]+)?/);
      if (number) {
        result += number[0];
        i += number[0].length - 1;
        continue;
      }
    }

    const three = line.slice(i, i + 3);
    const two = line.slice(i, i + 2);
    const op = ['<<=', '>>='].includes(three) ? three : ['==', '!=', '<=', '>=', '++', '--', '+=', '-=', '*=', '/=', '%=', '&&', '||', '<<', '>>', '&=', '|=', '^='].includes(two)
      ? two
      : '=!+*<>-/%|^'.includes(c) ? c : null;

    if (op === null) {
      result += c;
      continue;
    }

    const before = line[i - 1] || '';
    const after = line[i + op.length] || '';

    // Don't split unfamiliar operator sequences (for example << or ->).
    // '=' and arithmetic operators may precede unary '-' in valid Ultima.
    const unary_before = op === '-' && '=+*/%<>(-'.includes(before);
    const unary_after = (after === '!' && op === '=') ||
      (after === '-' && ['=', '+', '*', '/', '%', '<', '>'].includes(op));
    if (op.length === 1 &&
        ((before && punctuation.includes(before) && !unary_before) ||
         (after && punctuation.includes(after) && !unary_after))) {
      result += op;
      continue;
    }

    // Logical negation binds to its operand: !ready, !!ready.
    if (op === '!') {
      result += '!';
      continue;
    }

    // Postfix updates don't contain spaces: i++ and i--.
    if (op === '++' || op === '--') {
      result += op;
      i += op.length - 1;
      continue;
    }

    // A unary minus belongs directly to its operand (e.g. x = -5).
    const previous = result.trimEnd();
    const unary_minus = op === '-' &&
      (previous === '' || /[=+*\-/%<>(]$/.test(previous) || /\breturn$/.test(previous));

    if (unary_minus) {
      result += '-';
      continue;
    }

    result = result.trimEnd() + ' ' + op + ' ';
    i += op.length - 1;

    while (line[i + 1] === ' ' || line[i + 1] === '\t')
      i++;
  }

  return result.trimEnd();
}

// Explicit formatting and paste share one context-aware line engine. Only
// horizontal whitespace outside literals is changed; no line breaks are edited.
const MAX_FORMAT_SOURCE = 1024 * 1024;
const MAX_FORMAT_LINES = 20000;
const MAX_FORMAT_LINE = 16384;
const MAX_FORMAT_DEPTH = 512;

function formatting_options(options = {}, style = {}) {
  const size = Number.isInteger(options.tabSize) && options.tabSize >= 1 && options.tabSize <= 32
    ? options.tabSize : 2;
  return {
    indent: options.insertSpaces === false ? '\t' : ' '.repeat(size),
    operators: style.spaceAroundOperators !== false,
    trim: style.trimTrailingWhitespace !== false
  };
}

function format_lines(source, selection, options, style, cancelled = () => false) {
  if (typeof source !== 'string' || source.length > MAX_FORMAT_SOURCE || cancelled()) return [];
  const lines = source.split(/\r\n|\n|\r/);
  if (lines.length > MAX_FORMAT_LINES) return [];
  const start = selection?.start ?? {line:0,character:0};
  const end = selection?.end ?? {line:lines.length-1,character:lines.at(-1).length};
  for (const pos of [start,end]) {
    if (!Number.isInteger(pos.line) || !Number.isInteger(pos.character) || pos.line < 0 ||
        pos.line >= lines.length || pos.character < 0 || pos.character > lines[pos.line].length) return [];
  }
  if (start.line > end.line || (start.line === end.line && start.character >= end.character)) return [];
  const settings = formatting_options(options,style);
  let depth = 0, output = 0;
  const changes = [];
  const last = selection && end.character === 0 ? end.line - 1 : end.line;
  for (let i = 0; i <= last; i++) {
    if (cancelled()) return [];
    const original = lines[i];
    if (original.length > MAX_FORMAT_LINE) return [];
    const braces = count_braces(original);
    if (braces.unterminated) return []; // ambiguous context while typing
    const leading = original.match(/^[ \t]*/)[0];
    const trailing = original.match(/[ \t]*$/)[0];
    const body = original.slice(leading.length,Math.max(leading.length,original.length-trailing.length));
    const closings = (body.match(/^(?:}[ \t]*)+/)?.[0].match(/}/g) || []).length;
    const lineDepth = Math.max(0,depth-closings);
    depth = Math.max(0,depth+braces.opening-braces.closing);
    if (depth > MAX_FORMAT_DEPTH || lineDepth > MAX_FORMAT_DEPTH) return [];
    // Include boundary lines only when the unselected portions contain no code.
    // An end at column zero is exclusive, including a blank line.
    if (i < start.line || (i === start.line && start.character > leading.length) ||
        (i === end.line && selection && (end.character === 0 || end.character < original.length-trailing.length))) continue;
    let formatted = body ? settings.indent.repeat(lineDepth) +
      (settings.operators ? format_operators(body) : body) : '';
    if (!settings.trim) formatted += trailing;
    if (formatted !== original) {
      output += formatted.length;
      if (output > 2 * MAX_FORMAT_SOURCE) return [];
      changes.push({line:i,length:original.length,text:formatted});
    }
  }
  return cancelled() ? [] : changes;
}

function format_ultima(source, newline, options, style) {
  const lines = source.split(/\r\n|\n|\r/);
  for (const edit of format_lines(source,null,options,style)) lines[edit.line] = edit.text;
  return lines.join(newline);
}

function register_formatting(vscode, context) {
  function edits(document, selection, options, token) {
    const cancelled = () => !!token?.isCancellationRequested;
    if (cancelled() || document.lineCount > MAX_FORMAT_LINES) return [];
    const version = document.version;
    if (document.offsetAt(document.lineAt(document.lineCount-1).range.end) > MAX_FORMAT_SOURCE) return [];
    const config = vscode.workspace.getConfiguration('ultima.format',document.uri);
    const style = {
      spaceAroundOperators:config.get('spaceAroundOperators',true),
      trimTrailingWhitespace:config.get('trimTrailingWhitespace',true)
    };
    const changes = format_lines(document.getText(),selection,options,style,cancelled);
    if (cancelled() || document.version !== version) return [];
    return changes.map(e => vscode.TextEdit.replace(new vscode.Range(e.line,0,e.line,e.length),e.text));
  }
  context.subscriptions.push(vscode.languages.registerDocumentFormattingEditProvider('ultima',{
    provideDocumentFormattingEdits(document,options,token) { return edits(document,null,options,token); }
  }),vscode.languages.registerDocumentRangeFormattingEditProvider('ultima',{
    provideDocumentRangeFormattingEdits(document,range,options,token) { return edits(document,range,options,token); }
  }));
}

let languageClient, extensionLifetime;
function activate(context) {
  extensionLifetime = require('./lifetime').lifetimeFor(context);
  const { create_checker } = require('./checker');
  register_formatting(vscode, context);
  require('./editing').register_editing(vscode, context);
  languageClient = require('./client/providers').createClient(vscode, context);
  require('./navigation').register_navigation(vscode, context, languageClient.route);
  require('./client/structure').register_structure(vscode, context, languageClient.session);
  require('./documentation').register_documentation(vscode, context);
  require('./assistance').register_assistance(vscode, context, languageClient.route);
  require('./client/compiler-inlay').register_inlay(vscode, context, languageClient.session);
  require('./client/compiler-hierarchy').register_hierarchy(vscode, context, languageClient.session);
  require('./client/compiler-codelens').register_codelens(vscode, context, languageClient.session);
  require('./client/semantic').register_semantic(vscode, context, languageClient.session);
  require('./client/occurrences').register_occurrences(vscode, context, languageClient.session);
  require('./client/workspace').register_workspace(vscode, context, languageClient.session);
  require('./client/include-fixes').register_include_fixes(vscode, context, languageClient.session);
  require('./client/include-organization').register_include_organization(vscode, context);
  const refreshChecks = create_checker(vscode, context, languageClient.session.compilerQueries);
  require('./toolchain').register_toolchain(vscode, context, refreshChecks);
  require('./debugger').create_debugger(vscode, context);
  require('./build-run').register_build(vscode, context);
  require('./projects').register_projects(vscode, context);
  require('./testing').register_testing(vscode, context);
  require('./tooling').registerTooling(vscode, context);
}

async function deactivate() {
  const lifetime=extensionLifetime; extensionLifetime=undefined;
  lifetime?.dispose();
  const client=languageClient; languageClient=undefined;
  await Promise.all([client?.session.dispose(),lifetime?.drain()]);
}
module.exports = { activate, deactivate };
