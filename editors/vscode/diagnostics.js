'use strict';

const fs = require('node:fs');
const path = require('node:path');

// Ultima's source columns are 1-based UTF-8 byte offsets. VS Code uses
// zero-based UTF-16 offsets. Convert without splitting surrogate pairs.
function utf8_byte_to_utf16(line, byte_offset, round_up = false) {
  const target = Math.max(0, byte_offset);
  let bytes = 0;
  let utf16 = 0;

  for (const character of line) {
    if (target === bytes)
      return utf16;

    const next_bytes = bytes + Buffer.byteLength(character, 'utf8');
    const next_utf16 = utf16 + character.length;

    if (target < next_bytes)
      return round_up ? next_utf16 : utf16;

    bytes = next_bytes;
    utf16 = next_utf16;
  }

  return utf16;
}

// Kept for compatibility with earlier compiler versions and existing tests.
// The live diagnostics provider now uses parse_json_diagnostics instead.
function parse_diagnostics(stderr, source) {
  const results = [];
  const source_lines = source.split(/\r?\n/);
  const output_lines = stderr.split(/\r?\n/);
  const header = /^(.+?):(\d+):(\d+):\s*(error|warning):\s*(.+)$/;

  for (let i = 0; i < output_lines.length; i++) {
    const match = output_lines[i].match(header);
    if (!match)
      continue;

    const line_number = Number(match[2]);
    const column_number = Number(match[3]);
    if (!Number.isSafeInteger(line_number) || !Number.isSafeInteger(column_number))
      continue;

    const line_index = Math.max(0, Math.min(source_lines.length - 1, line_number - 1));
    const line = source_lines[line_index] || '';

    // The compiler prints an underline on the second line after the header:
    //  3 |   i32 value = true;
    //    |               ^~~~
    let byte_length = 1;
    if (i + 2 < output_lines.length && /^\s*\d+\s*\|/.test(output_lines[i + 1])) {
      const caret = output_lines[i + 2].match(/\^~*/);
      if (caret)
        byte_length = caret[0].length;
    }

    const byte_start = Math.max(0, column_number - 1);
    const start = utf8_byte_to_utf16(line, byte_start);
    let end = utf8_byte_to_utf16(line, byte_start + byte_length, true);
    if (end <= start && start < line.length)
      end = start + 1;

    results.push({
      line: line_index,
      start,
      end,
      severity: match[4],
      message: match[5].trim()
    });
  }

  return results;
}

// Version 1 protocol: one JSON object on stdout, even when --check fails.
// Source ranges use one-based UTF-8 byte columns and exclusive end positions.
// Convert both endpoints to zero-based UTF-16 positions for VS Code.
function parse_json_diagnostics(stdout, source) {
  const packet = JSON.parse(stdout);
  if (!packet || packet.version !== 1 || !Array.isArray(packet.diagnostics))
    throw new Error('Unsupported Ultima diagnostic protocol (expected version 1)');

  const lines = source.split(/\r?\n/);
  const results = [];

  for (const item of packet.diagnostics) {
    if (!item || typeof item.message !== 'string' ||
        (item.severity !== 'error' && item.severity !== 'warning') ||
        typeof item.file !== 'string' || !item.range ||
        !item.range.start || !item.range.end)
      throw new Error('Malformed Ultima diagnostic');

    const from = item.range.start;
    const to = item.range.end;
    if (![from.line, from.column, to.line, to.column].every(value =>
        Number.isSafeInteger(value) && value >= 1) ||
        from.line > to.line ||
        (from.line === to.line && from.column > to.column))
      throw new Error('Invalid Ultima diagnostic source range');

    const line = Math.max(0, Math.min(lines.length - 1, from.line - 1));
    const endLine = Math.max(line, Math.min(lines.length - 1, to.line - 1));
    const start = utf8_byte_to_utf16(lines[line], from.column - 1);
    let end = utf8_byte_to_utf16(lines[endLine], to.column - 1, true);

    // A zero-length error at an existing character should still underline it.
    if (line === endLine && end <= start && start < lines[line].length)
      end = start + 1;

    results.push({ line, start, endLine, end,
      severity: item.severity, message: item.message });
  }

  return results;
}

function find_compiler(workspace_folders, extension_path, configured_path, document_path) {
  const roots = [];
  for (const folder of workspace_folders || []) {
    if (folder && folder.uri && folder.uri.fsPath)
      roots.push(folder.uri.fsPath);
  }

  const owning_workspace = (workspace_folders || []).find(folder =>
    folder && folder.uri && document_path &&
    (document_path === folder.uri.fsPath ||
      document_path.startsWith(folder.uri.fsPath + path.sep))
  );
  const primary = owning_workspace ? owning_workspace.uri.fsPath : roots[0];

  if (configured_path) {
    const expanded = configured_path.replace(/\$\{workspaceFolder\}/g, primary || '');
    const candidate = path.isAbsolute(expanded)
      ? expanded : path.resolve(primary || extension_path, expanded);
    return fs.existsSync(candidate) ? candidate : null;
  }

  // The extension lives in <repository>/editors/vscode, even when launched
  // with F5 from that folder rather than from the Ultima repository root.
  roots.push(path.resolve(extension_path, '../..'));
  const executable = process.platform === 'win32' ? 'Ultima.exe' : 'Ultima';
  const builds = ['build-release-tests', 'build', 'build-release', 'build-relwithdebinfo'];

  for (const root of roots) {
    for (const folder of builds) {
      const candidate = path.join(root, folder, executable);
      if (fs.existsSync(candidate))
        return candidate;
    }
  }

  return null;
}

module.exports = { utf8_byte_to_utf16, parse_diagnostics, parse_json_diagnostics, find_compiler };
