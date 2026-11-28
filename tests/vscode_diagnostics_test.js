'use strict';

// Plain Node.js tests: do not require the VS Code extension host or npm install.
const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');
const { spawnSync } = require('node:child_process');

const { parse_diagnostics, utf8_byte_to_utf16, find_compiler } =
  require('../editors/vscode/diagnostics');

test('parses compiler error and the full underlined expression', () => {
  const src = 'i64 main() {\n  i32 value = true;\n  return 0;\n}\n';
  const err = 'C:\\Projects\\ultima check\\editor.ult:2:15: error: cannot implicitly convert bool to integer\n' +
    '   2 |   i32 value = true;\n' +
    '     |               ^~~~\n';
  assert.deepEqual(parse_diagnostics(err, src), [{
    line: 1, start: 14, end: 18, severity: 'error',
    message: 'cannot implicitly convert bool to integer'
  }]);
});

test('recognizes multiple errors and warnings; ignores unrelated stderr', () => {
  const src = 'foo\nbar\n';
  const err = 'Noise, not a diagnostic\n' +
    'x.ult:1:1: warning: first\n' +
    'x.ult:2:2: error: second\n';
  const found = parse_diagnostics(err, src);
  assert.equal(found.length, 2);
  assert.equal(found[0].severity, 'warning');
  assert.equal(found[1].line, 1);
  assert.equal(found[1].start, 1);
});

test('converts UTF-8 byte columns to UTF-16 including emoji', () => {
  const src = 'aé🙂z\n';
  // a = 1 byte, é = 2 bytes, 🙂 = 4 bytes; z begins at 8th byte.
  assert.equal(utf8_byte_to_utf16('aé🙂z', 7), 4);
  assert.equal(utf8_byte_to_utf16('aé🙂z', 2), 1);
  assert.equal(utf8_byte_to_utf16('aé🙂z', 2, true), 2);
  assert.deepEqual(parse_diagnostics('test.ult:1:8: error: bad z\n', src)[0], {
    line: 0, start: 4, end: 5, severity: 'error', message: 'bad z'
  });
});

test('handles Windows CRLF and missing underline gracefully', () => {
  const src = 'i64 main() {\r\n  i32 x = true;\r\n}\r\n';
  const diagnostics = parse_diagnostics('C:\\dir\\file.ult:2:11: error: bad\r\n', src);
  assert.equal(diagnostics[0].line, 1);
  assert.equal(diagnostics[0].start, 10);
  assert.equal(diagnostics[0].end, 11);
});

test('finds compiler in standard build folders and accepts an override', () => {
  const temp = fs.mkdtempSync(path.join(os.tmpdir(), 'ultima-discovery-test-'));
  try {
    const build = path.join(temp, 'build-release-tests');
    fs.mkdirSync(build);
    const executable = path.join(build, process.platform === 'win32' ? 'Ultima.exe' : 'Ultima');
    fs.writeFileSync(executable, '');
    const folder = { uri: { fsPath: temp } };
    assert.equal(find_compiler([folder], path.join(temp, 'editors', 'vscode'), '', ''), executable);
    assert.equal(find_compiler([folder], temp, '${workspaceFolder}/build-release-tests/' + path.basename(executable), ''), executable);
    assert.equal(find_compiler([folder], temp, 'missing.exe', ''), null);
  } finally {
    fs.rmSync(temp, { recursive: true, force: true });
  }
});

test('actual Ultima --check diagnostic is parseable and has correct range', t => {
  const compiler = process.argv[2];
  if (!compiler) {
    t.skip('Pass Ultima compiler executable path to run native integration check');
    return;
  }
  const temp = fs.mkdtempSync(path.join(os.tmpdir(), 'ultima-native-editor-test-'));
  try {
    const src = 'i64 main() {\n  i32 value = true;\n  return 0;\n}\n';
    const file = path.join(temp, 'unsaved.ult');
    fs.writeFileSync(file, src);
    const result = spawnSync(compiler, ['--check', file], {
      encoding: 'utf8', cwd: temp, timeout: 15000
    });
    assert.equal(result.status, 1, result.stderr);
    const diagnostics = parse_diagnostics(result.stderr, src);
    assert.equal(diagnostics.length, 1, result.stderr);
    assert.equal(diagnostics[0].line, 1);
    assert.equal(diagnostics[0].start, 14);
    assert.equal(diagnostics[0].end, 18);
    assert.match(diagnostics[0].message, /cannot implicitly convert bool/);
    // Token debugging is disabled in --check mode for responsiveness.
    assert.doesNotMatch(result.stdout, /Token kind:/);

    fs.writeFileSync(file, 'i64 main() { return 0; }\n');
    const valid = spawnSync(compiler, ['--check', file], { encoding: 'utf8', cwd: temp });
    assert.equal(valid.status, 0, valid.stderr);
    assert.deepEqual(parse_diagnostics(valid.stderr, 'i64 main() { return 0; }\n'), []);
  } finally {
    fs.rmSync(temp, { recursive: true, force: true });
  }
});

test('VS Code diagnostics provider checks unsaved text and clears errors', async t => {
  const compiler = process.argv[2];
  if (!compiler) {
    t.skip('Pass Ultima compiler executable path to run extension-provider integration check');
    return;
  }

  const { create_checker } = require('../editors/vscode/checker');
  let current_source = 'i64 main() { i32 value = true; return 0; }\n';
  const uri = { scheme: 'untitled', fsPath: '', toString: () => 'untitled:Ultima-Test.ult' };
  const document = { languageId: 'ultima', uri, getText: () => current_source };
  let change_handler;
  let latest_diagnostics = null;
  const disposed = [];
  const context = { extensionPath: process.cwd(), subscriptions: disposed };

  const listeners = () => ({ dispose() {} });
  const messages = [];
  const vscode = {
    languages: {
      createDiagnosticCollection() {
        return {
          set(_uri, diagnostics) { latest_diagnostics = diagnostics; },
          delete() { latest_diagnostics = null; },
          dispose() {}
        };
      }
    },
    window: {
      createOutputChannel() { return { appendLine: message => messages.push(message), dispose() {} }; },
      showWarningMessage: message => messages.push(message),
      showErrorMessage: message => messages.push(message),
      showInformationMessage: message => messages.push(message),
      activeTextEditor: { document }
    },
    workspace: {
      workspaceFolders: [],
      textDocuments: [document],
      getConfiguration() {
        return { get(key, fallback) {
          if (key === 'compilerPath') return compiler;
          if (key === 'debounceMs') return 0;
          if (key === 'enabled') return true;
          return fallback;
        } };
      },
      onDidOpenTextDocument: listeners,
      onDidChangeTextDocument(callback) { change_handler = callback; return listeners(); },
      onDidSaveTextDocument: listeners,
      onDidCloseTextDocument: listeners,
      onDidChangeConfiguration: listeners
    },
    commands: { registerCommand() { return listeners(); } },
    DiagnosticSeverity: { Error: 0, Warning: 1 },
    Position: class { constructor(line, character) { this.line = line; this.character = character; } },
    Range: class { constructor(start, end) { this.start = start; this.end = end; } },
    Diagnostic: class { constructor(range, message, severity) {
      this.range = range; this.message = message; this.severity = severity;
    } }
  };

  async function until(predicate) {
    const start = Date.now();
    while (!predicate()) {
      if (Date.now() - start > 3000)
        throw new Error('Timed out waiting for VS Code diagnostics: ' + messages.join('; '));
      await new Promise(resolve => setTimeout(resolve, 25));
    }
  }

  create_checker(vscode, context);
  try {
    await until(() => Array.isArray(latest_diagnostics) && latest_diagnostics.length === 1);
    assert.equal(latest_diagnostics[0].range.start.line, 0);
    assert.match(latest_diagnostics[0].message, /cannot implicitly convert bool/);

    current_source = 'i64 main() { i32 value = 1; return 0; }\n';
    change_handler({ document });
    await until(() => Array.isArray(latest_diagnostics) && latest_diagnostics.length === 0);
  } finally {
    for (const disposable of disposed)
      disposable.dispose();
  }
});
