'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const { analyze } = require('../assistance');
const { legend, semantic_tokens, encode_tokens } = require('../semantic');
const { Lines } = require('../server/documents');
const { Service } = require('../server/service');
const { validate, provider } = require('../client/semantic');
const { manifest } = { manifest: require('../package.json') };
const read = (source, headers = []) => semantic_tokens(analyze(source), headers).map(t => ({ name: source.slice(t.start, t.end), at: t.start, type: legend.tokenTypes[t.type], mods: t.modifiers }));
const named = (tokens, name) => tokens.filter(t => t.name === name).map(t => [t.type, t.mods]);
test('declaration categories, member scope, aliases, constants and builtins', () => {
  const s = 'struct Body alias B { i32 x; const ZERO = 0; i32 total(i32 a) @nodiscard { i32 n = x; return n+a; }} enum Mode { Idle, Run } i32 f(B b){ const c = 1; print(B.ZERO); return Mode.Idle+c; }';
  const tokens = read(s);
  assert.deepEqual(named(tokens, 'Body'), [['struct', 1]]);
  assert.deepEqual(named(tokens, 'B'), [['type', 1], ['type', 0], ['type', 0]]);
  assert.deepEqual(named(tokens, 'x'), [['property', 1], ['property', 0]]);
  assert.deepEqual(named(tokens, 'total'), [['method', 1]]);
  assert.deepEqual(named(tokens, 'a'), [['parameter', 1], ['parameter', 0]]);
  assert.deepEqual(named(tokens, 'n'), [['variable', 1], ['variable', 0]]);
  assert.deepEqual(named(tokens, 'ZERO'), [['variable', 3], ['variable', 2]]);
  assert.deepEqual(named(tokens, 'Idle'), [['enumMember', 3], ['enumMember', 2]]);
  assert.deepEqual(named(tokens, 'c'), [['variable', 3], ['variable', 2]]);
  assert.deepEqual(named(tokens, 'nodiscard'), [['decorator', 4]]);
  assert.deepEqual(named(tokens, 'print'), [['function', 4]]);
  assert.ok(named(tokens, 'i32').every(([type, mods]) => type === 'type' && mods === 4));
});
test('lexical shadowing, initializers and unknown receiver members', () => {
  const s = 'i32 work(); i32 f(i32 p){ work(); { i32 work = p; work; } work(); i32[2] arr = {1,2}; arr; obj.work; obj->work; unknown; }';
  const tokens = read(s);
  assert.deepEqual(named(tokens, 'work'), [['function', 1], ['function', 0], ['variable', 1], ['variable', 0], ['function', 0]]);
  assert.deepEqual(named(tokens, 'arr'), [['variable', 1], ['variable', 0]]);
  assert.deepEqual(named(tokens, 'unknown'), []);
});
test('comments, strings, malformed input and UTF-16 relative encoding', () => {
  const s = '// fake f\r\ni32 f(){ print("😀 f"); f();\r\n i32 unfinished';
  const a = analyze(s); const tokens = semantic_tokens(a); const lines = new Lines(s);
  assert.equal(tokens.filter(t => s.slice(t.start,t.end) === 'f').length, 2);
  const {data} = encode_tokens(tokens, lines);
  assert.ok(validate(data, {lineCount: lines.starts.length, lineAt: i => ({text: s.slice(lines.starts[i],lines.ends[i])})}));
  let line = 0, col = 0;
  for (let i = 0; i < data.length; i += 5) {
    if (data[i]) { line += data[i]; col = data[i+1]; } else col += data[i+1];
    assert.equal(lines.starts[line] + col, tokens[i/5].start);
  }
  assert.deepEqual(semantic_tokens(a, [], () => true), []);
  assert.deepEqual(semantic_tokens(analyze('i32 f(){'+'x;'.repeat(26000)+'}')), []);
});
test('header declarations and ambiguous categories', () => {
  const header = s => ({ symbols: analyze(s).index.symbols });
  const source = 'i32 main(){ imported(); mixed; }';
  const tokens = read(source, [header('i32 imported(); const mixed = 0;'), header('global i32 mixed = 0;')]);
  assert.deepEqual(named(tokens, 'imported'), [['function', 0]]);
  assert.deepEqual(named(tokens, 'mixed'), []);
  assert.deepEqual(named(read(source), 'imported'), []);
});
test('LSP negotiates legend, serves full tokens and rejects stale requests', async () => {
  const messages = []; const service = new Service(m => messages.push(m), () => {});
  let id = 0;
  const req = async (method, params) => { const n = ++id; await service.receive({jsonrpc:'2.0', id:n, method, params}); return messages.find(m=>m.id===n); };
  const notify = (method, params) => service.receive({jsonrpc:'2.0', method, params});
  const uri = 'untitled:semantic.ult', textDocument = {uri};
  const init = await req('initialize', {capabilities:{}});
  assert.deepEqual(init.result.capabilities.semanticTokensProvider, {legend, full:true, range:false});
  await notify('textDocument/didOpen', {textDocument:{uri, version:1, languageId:'ultima', text:'i32 f();'}});
  const out = await req('textDocument/semanticTokens/full', {textDocument});
  assert.deepEqual(out.result.data, [0,0,3,0,4,0,4,1,3,1]);
  const pending = req('textDocument/semanticTokens/full', {textDocument});
  await notify('textDocument/didChange', {textDocument:{uri,version:2},contentChanges:[{text:'i32 fresh();'}]});
  assert.equal((await pending).error.code, -32801);
  assert.equal((await req('textDocument/semanticTokens/full', {textDocument})).result.data[7], 5);
});
test('client validates tokens and falls back to TextMate on failure or stale results', async () => {
  const doc = {version:1, lineCount:1,lineAt:()=>({text:'i32 f();'})};
  const valid = [0,0,3,0,4,0,4,1,3,1];
  assert.ok(validate(valid, doc));
  for (const bad of [[0], [0,0,0,0,0], [0,0,9,0,0], [1,0,1,0,0], [0,0,1,99,0], [0,0,1,0,8], [0,0,3,0,0,0,2,1,0,0], [0,-1,1,0,0]]) assert.equal(validate(bad,doc),false);
  let result = {result:{data:valid}}, logs = 0;
  const p = provider({SemanticTokens:class {constructor(data){this.data=data;}}}, {feature:async()=>result,log:()=>logs++});
  assert.deepEqual([...((await p.provideDocumentSemanticTokens(doc)).data)],valid);
  result={fallback:true}; assert.equal(await p.provideDocumentSemanticTokens(doc),undefined);
  result={stale:true}; assert.equal(await p.provideDocumentSemanticTokens(doc),undefined);
  result={result:{data:[0]}}; assert.equal(await p.provideDocumentSemanticTokens(doc),undefined); assert.equal(logs,1);
  assert.equal(manifest.contributes.configurationDefaults['[ultima]']['editor.semanticHighlighting.enabled'],true);
});
