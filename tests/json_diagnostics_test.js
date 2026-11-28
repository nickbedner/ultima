'use strict';

// Integration tests for the public machine-readable diagnostic protocol.
// Run: node tests/json_diagnostics_test.js /path/to/Ultima
const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');
const { spawnSync } = require('node:child_process');
const { parse_json_diagnostics } = require('../editors/vscode/diagnostics');

const compiler = process.argv[2];

function with_file(name, source, callback) {
  const folder = fs.mkdtempSync(path.join(os.tmpdir(), 'ultima-json-protocol-'));
  try {
    const file = path.join(folder, name);
    fs.writeFileSync(file, source, 'utf8');
    return callback(file, folder);
  } finally {
    fs.rmSync(folder, { recursive: true, force: true });
  }
}

function run(file, cwd, flags = ['--check', '--diagnostic-format=json']) {
  return spawnSync(compiler, [...flags, file], {
    cwd, encoding: 'utf8', timeout: 15000, maxBuffer: 1024 * 1024
  });
}

function require_compiler(t) {
  if (!compiler)
    t.skip('Pass the Ultima compiler executable path for integration tests');
}

test('successful check emits one complete empty diagnostic document', t => {
  require_compiler(t);
  if (!compiler) return;
  with_file('valid.ult', 'i64 main() { return 0; }\n', (file, folder) => {
    const result = run(file, folder);
    assert.equal(result.status, 0, result.stderr);
    assert.equal(result.stderr, '');
    assert.deepEqual(JSON.parse(result.stdout), { version: 1, diagnostics: [] });
    assert.deepEqual(parse_json_diagnostics(result.stdout, 'i64 main() { return 0; }\n'), []);
    assert.equal(fs.existsSync(path.join(folder, 'main.obj')), false);
  });
});

test('type errors contain exact 1-based byte ranges and filename', t => {
  require_compiler(t);
  if (!compiler) return;
  const source = 'i64 main() {\n  i32 value = true;\n  return 0;\n}\n';
  with_file('wrong.ult', source, (file, folder) => {
    const result = run(file, folder);
    assert.equal(result.status, 1, result.stderr);
    assert.equal(result.stderr, '');
    const payload = JSON.parse(result.stdout);
    assert.equal(payload.version, 1);
    assert.deepEqual(payload.diagnostics, [{
      file, severity: 'error', message: 'cannot implicitly convert bool to integer',
      range: { start: { line: 2, column: 15 }, end: { line: 2, column: 19 } }
    }]);
    assert.deepEqual(parse_json_diagnostics(result.stdout, source), [{
      line: 1, start: 14, endLine: 1, end: 18,
      severity: 'error', message: 'cannot implicitly convert bool to integer'
    }]);
  });
});

test('lexical error in first character retains actual filename', t => {
  require_compiler(t);
  if (!compiler) return;
  with_file('first_invalid.ult', '@', (file, folder) => {
    const result = run(file, folder);
    assert.equal(result.status, 1, result.stderr);
    const item = JSON.parse(result.stdout).diagnostics[0];
    assert.equal(item.file, file);
    assert.match(item.message, /Unexpected character/);
    assert.deepEqual(item.range, {
      start: { line: 1, column: 1 }, end: { line: 1, column: 2 }
    });
  });
});

test('parsing errors still return a valid JSON document', t => {
  require_compiler(t);
  if (!compiler) return;
  with_file('parse.ult', 'i64 main() { return 0 }\n', (file, folder) => {
    const result = run(file, folder);
    assert.equal(result.status, 1, result.stderr);
    assert.match(JSON.parse(result.stdout).diagnostics[0].message, /Parse error/);
  });
});

test('CRLF line endings keep correct line and byte columns', t => {
  require_compiler(t);
  if (!compiler) return;
  const source = 'i64 main() {\r\n  i32 value = true;\r\n  return 0;\r\n}\r\n';
  with_file('crlf.ult', source, (file, folder) => {
    const result = run(file, folder);
    assert.equal(result.status, 1, result.stderr);
    const problem = parse_json_diagnostics(result.stdout, source)[0];
    assert.equal(problem.line, 1);
    assert.equal(problem.start, 14);
    assert.equal(problem.end, 18);
  });
});

test('JSON correctly escapes path separators and quotes', t => {
  require_compiler(t);
  if (!compiler) return;
  // Windows prohibits double quotes in filenames; its backslashes still
  // exercise JSON escaping. Unix supports both a quote and a backslash.
  const name = process.platform === 'win32' ? 'invalid.ult' : 'bad"\\source.ult';
  with_file(name, '@', (file, folder) => {
    const result = run(file, folder);
    assert.equal(result.status, 1, result.stderr);
    assert.equal(JSON.parse(result.stdout).diagnostics[0].file, file);
  });
});

test('diagnostic flags work in either order', t => {
  require_compiler(t);
  if (!compiler) return;
  with_file('valid.ult', 'i64 main() { return 0; }\n', (file, folder) => {
    const result = run(file, folder, ['--diagnostic-format=json', '--check']);
    assert.equal(result.status, 0, result.stderr);
    assert.deepEqual(JSON.parse(result.stdout).diagnostics, []);
  });
});

test('readable --check output is preserved', t => {
  require_compiler(t);
  if (!compiler) return;
  with_file('legacy.ult', 'i64 main() { i32 value = true; return 0; }\n', (file, folder) => {
    const result = run(file, folder, ['--check']);
    assert.equal(result.status, 1, result.stderr);
    assert.match(result.stderr, /legacy\.ult:1:\d+: error:/);
    assert.match(result.stderr, /\^~~~/);
    assert.equal(result.stdout, '');
  });
});

test('VS Code range conversion handles UTF-8 emoji and multi-line ranges', () => {
  const source = 'aé🙂z\nhello world\n';
  const response = JSON.stringify({ version: 1, diagnostics: [{
    file: 'C:\\Projects\\ultima\\editor.ult', severity: 'warning', message: 'example',
    range: { start: { line: 1, column: 8 }, end: { line: 2, column: 6 } }
  }] });
  assert.deepEqual(parse_json_diagnostics(response, source), [{
    line: 0, start: 4, endLine: 1, end: 5, severity: 'warning', message: 'example'
  }]);
});

test('malformed or unsupported JSON is rejected instead of creating fake squiggles', () => {
  assert.throws(() => parse_json_diagnostics('not json', 'abc'), SyntaxError);
  assert.throws(() => parse_json_diagnostics('{"version":2,"diagnostics":[]}', 'abc'), /protocol/);
  assert.throws(() => parse_json_diagnostics('{"version":1,"diagnostics":[{}]}', 'abc'), /Malformed/);
});
