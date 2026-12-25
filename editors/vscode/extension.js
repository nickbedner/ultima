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

  return { opening, closing };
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

function format_ultima(source, newline) {
  let depth = 0;
  const result = [];

  for (const line of source.split(/\r?\n/)) {
    const text = format_operators(line.trim());

    if (text === '') {
      result.push('');
      continue;
    }

    const leading_closings = (text.match(/^}+/) || [''])[0].length;
    const line_depth = Math.max(0, depth - leading_closings);

    result.push('  '.repeat(line_depth) + text);

    const { opening, closing } = count_braces(text);
    depth = Math.max(0, depth + opening - closing);
  }

  return result.join(newline);
}

let languageClient;
function activate(context) {
  const { create_checker } = require('./checker');
  const provider = vscode.languages.registerDocumentFormattingEditProvider(
    'ultima',
    {
      provideDocumentFormattingEdits(document) {
        const original = document.getText();
        const newline = document.eol === vscode.EndOfLine.CRLF
          ? '\r\n' : '\n';

        const formatted = format_ultima(original, newline);

        if (original === formatted)
          return [];

        const range = new vscode.Range(
          document.positionAt(0),
          document.positionAt(original.length)
        );

        return [vscode.TextEdit.replace(range, formatted)];
      }
    }
  );

  context.subscriptions.push(provider);
  require('./editing').register_editing(vscode, context);
  languageClient = require('./client/providers').createClient(vscode, context);
  require('./navigation').register_navigation(vscode, context, languageClient.route);
  require('./client/structure').register_structure(vscode, context, languageClient.session);
  require('./assistance').register_assistance(vscode, context, languageClient.route);
  require('./client/compiler-inlay').register_inlay(vscode, context, languageClient.session);
  require('./client/compiler-hierarchy').register_hierarchy(vscode, context, languageClient.session);
  require('./client/compiler-codelens').register_codelens(vscode, context, languageClient.session);
  require('./client/semantic').register_semantic(vscode, context, languageClient.session);
  require('./client/occurrences').register_occurrences(vscode, context, languageClient.session);
  require('./client/workspace').register_workspace(vscode, context, languageClient.session);
  const refreshChecks = create_checker(vscode, context, languageClient.session.compilerQueries);
  require('./toolchain').register_toolchain(vscode, context, refreshChecks);
  require('./debugger').create_debugger(vscode, context);
  require('./build-run').register_build(vscode, context);
  require('./projects').register_projects(vscode, context);
}

async function deactivate() { await languageClient?.session.dispose(); languageClient = undefined; }
module.exports = { activate, deactivate };
