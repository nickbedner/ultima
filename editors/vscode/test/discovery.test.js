'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');
const { find_compiler } = require('../diagnostics');

test('discovery is workspace-local, explicit overrides win, and PATH is a fallback', () => {
  const root = fs.mkdtempSync(path.join(os.tmpdir(), 'ultima-extension-'));
  try {
    const file = (dir, name) => { fs.mkdirSync(dir, { recursive: true }); const f = path.join(dir, name); fs.writeFileSync(f, '', { mode: 0o755 }); return f; };
    const name = process.platform === 'win32' ? 'Ultima.exe' : 'Ultima';
    const a = path.join(root, 'a'), b = path.join(root, 'b'), loose = path.join(root, 'loose');
    const extension = path.join(root, 'installed', 'extension');
    const x = file(path.join(a, 'build'), name), y = file(path.join(b, 'build'), name);
    const bin = path.join(root, 'bin'), global = file(bin, name);
    const folders = [a, b].map(fsPath => ({uri: {fsPath}}));
    const env = { PATH: bin };
    assert.equal(find_compiler(folders, extension, '', path.join(b, 'game.ult'), env), y);
    assert.equal(find_compiler(folders, extension, '${workspaceFolder}/build/' + name, path.join(a, 'main.ult'), env), x);
    assert.equal(find_compiler(folders, extension, 'missing', path.join(b, 'main.ult'), env), null);
    assert.equal(find_compiler(folders, extension, '', path.join(loose, 'main.ult'), env), global);
    assert.equal(find_compiler([], extension, '${workspaceFolder}/build/' + name, path.join(loose, 'main.ult'), env), null);
    fs.unlinkSync(y);
    assert.equal(find_compiler(folders, extension, '', path.join(b, 'game.ult'), env), global);
    assert.equal(find_compiler(folders, extension, '', path.join(b, 'game.ult'), {PATH: '.:'}), null);
    assert.equal(find_compiler([], extension, bin, '', env), null);
    const dev = path.join(a, 'editors', 'vscode');
    assert.equal(find_compiler([], dev, '', '', {}), x);
    assert.equal(find_compiler([], extension, '', '', {Path: bin}), global);
  } finally { fs.rmSync(root, {recursive:true, force:true}); }
});
