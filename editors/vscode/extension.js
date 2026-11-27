const vscode = require('vscode');

function count_braces(line) {
  let opening = 0;
  let closing = 0;
  let in_string = false;

  for (let i = 0; i < line.length; i++) {
    const c = line[i];

    if (in_string && c === '\\') {
      i++;
      continue;
    }

    if (c === '"') {
      in_string = !in_string;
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
  const punctuation = '=!<>+-*/%&|^~?:';

  for (let i = 0; i < line.length; i++) {
    const c = line[i];

    if (in_string) {
      result += c;

      if (c === '\\' && i + 1 < line.length) {
        result += line[++i];
      } else if (c === '"') {
        in_string = false;
      }

      continue;
    }

    if (c === '/' && line[i + 1] === '/') {
      result += line.slice(i);
      break;
    }

    if (c === '"') {
      in_string = true;
      result += c;
      continue;
    }

    const two = line.slice(i, i + 2);
    const op = ['==', '!=', '<=', '>='].includes(two)
      ? two
      : '=+*<>'.includes(c) ? c : null;

    if (op === null) {
      result += c;
      continue;
    }

    const before = line[i - 1] || '';
    const after = line[i + op.length] || '';

    // Preserve unfamiliar compound operators.
    if ((before && punctuation.includes(before)) ||
      (after && punctuation.includes(after))) {
      result += op;
      i += op.length - 1;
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

function activate(context) {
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
}

module.exports = { activate };
