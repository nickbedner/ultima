'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const manifest = require('../package.json');
const grammar = require('../syntaxes/ultima.tmLanguage.json');
const snippets = require('../snippets/ultima.json');

test('manifest registers both file types, snippets, grammar and native debugger', () => {
  const c = manifest.contributes;
  assert.deepEqual(c.languages[0].extensions, ['.ult', '.hult']);
  assert.equal(c.languages[0].id, 'ultima');
  assert.equal(c.languages[0].aliases[0], 'Ultima');
  assert.equal(c.grammars[0].scopeName, grammar.scopeName);
  assert.equal(c.snippets[0].language, 'ultima');
  assert.equal(c.debuggers[0].type, 'ultima');
  for (const f of [manifest.main, c.languages[0].configuration, c.grammars[0].path, c.snippets[0].path, 'LICENSE'])
    assert.ok(fs.statSync(path.resolve(__dirname, '..', f)).isFile(), f);
  assert.equal(manifest.capabilities.untrustedWorkspaces.supported, 'limited');
  assert.ok(Object.keys(snippets).length >= 8);
});

test('highlighting keeps SIMD core types distinct from compatibility aliases', () => {
  const rules = Object.fromEntries(grammar.patterns.map(p => [p.name, p.match]));
  const builtin = new RegExp(rules['storage.type.ultima']);
  const compatibility = new RegExp(rules['support.type.ultima']);
  assert.ok(builtin.test('simd f32[4]'));
  assert.ok(builtin.test('mask[4]'));
  assert.ok(!builtin.test('vec3'));
  assert.ok(compatibility.test('vec3'));
  assert.ok(compatibility.test('mat4'));
  assert.ok(new RegExp(rules['storage.modifier.attribute.ultima']).test('@comptime'));
  assert.ok(!new RegExp(rules['storage.modifier.attribute.ultima']).test('@123'));
});
