'use strict';

// Keep on-type edits local and whitespace-only. Ultima has line comments and
// single-line quoted literals. Never infer a match from a truncated prefix.
const MAX_PREFIX = 256 * 1024;
const MAX_DEPTH = 512;
const CLOSES = { '}': '{', ')': '(', ']': '[' };
const OPENS = new Set(Object.values(CLOSES));

function closing_indent(prefix, ch, cancelled = () => false) {
  if (!Object.hasOwn(CLOSES, ch) || typeof prefix !== 'string' ||
      prefix.length > MAX_PREFIX || !prefix.endsWith(ch) || cancelled()) return null;
  const last = prefix.length - 1;
  const lineStart = Math.max(prefix.lastIndexOf('\n', last - 1), prefix.lastIndexOf('\r', last - 1)) + 1;
  const current = prefix.slice(lineStart, last);
  if (!/^[ \t]*$/.test(current)) return null;
  const stack = [];
  let start = 0, quote = '', comment = false;
  for (let i = 0; i < last; ++i) {
    if ((i & 1023) === 0 && cancelled()) return null;
    const c = prefix[i];
    if (c === '\r' || c === '\n') {
      // Do not use uncertain lexical state from an unterminated literal.
      if (quote) return null;
      comment = false; start = i + 1; continue;
    }
    if (comment) continue;
    if (quote) {
      if (c === '\\') {
        if (prefix[i + 1] === '\r' || prefix[i + 1] === '\n' || i + 1 === last) return null;
        ++i;
      } else if (c === quote) quote = '';
      continue;
    }
    if (c === '/' && prefix[i + 1] === '/') { comment = true; ++i; continue; }
    if (c === '"' || c === "'") { quote = c; continue; }
    if (OPENS.has(c)) {
      if (stack.length >= MAX_DEPTH) return null;
      stack.push({ c, start });
    } else if (Object.hasOwn(CLOSES, c)) {
      if (stack.pop()?.c !== CLOSES[c]) return null;
    }
  }
  const opening = stack.at(-1);
  if (cancelled() || quote || comment || opening?.c !== CLOSES[ch]) return null;
  // Use the actual opening line's indentation, retaining tabs or alignment.
  const indent = /^[ \t]*/.exec(prefix.slice(opening.start))[0];
  return indent === current ? null : { length: current.length, text: indent };
}

function register_editing(vscode, context) {
  const provider = {
    provideOnTypeFormattingEdits(document, position, ch, _options, token) {
      if (token?.isCancellationRequested || !Object.hasOwn(CLOSES, ch) ||
          document.offsetAt(position) > MAX_PREFIX) return [];
      const version = document.version;
      // Read only the prefix ending at the character just typed.
      const prefix = document.getText(new vscode.Range(0, 0, position.line, position.character));
      const edit = closing_indent(prefix, ch, () => !!token?.isCancellationRequested);
      if (!edit || document.version !== version || token?.isCancellationRequested ||
          position.character !== edit.length + 1) return [];
      return [vscode.TextEdit.replace(new vscode.Range(position.line, 0, position.line, edit.length), edit.text)];
    }
  };
  context.subscriptions.push(vscode.languages.registerOnTypeFormattingEditProvider('ultima', provider, '}', ')', ']'));
}

module.exports = { closing_indent, register_editing, MAX_PREFIX, MAX_DEPTH };
