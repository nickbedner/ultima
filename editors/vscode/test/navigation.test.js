'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const path = require('node:path');
const { index_document, resolve_include, register_navigation } = require('../navigation');

const source = `// i32 fake() { }
include "nested/math.hult";
alias simd f32[3] Vec;
callback i32 operation(i32, i32);
align(64) struct Body alias PublicBody {
  align(32) i32 x, y;
  const ZERO = {0, 0};
  @nodiscard i32 total() @expression { x + y; }
}
union Word { u32 bits; f32 value; }
enum Mode : u8 { Idle, Run = 5, End }
const f32 SCALE = sqrt(4.0);
global Body[2] bodies = {{1,2},{3,4}};
thread_local i32 local_count = 0;
@cpu("+sse2") internal simd f32[3] twice(simd f32[3] x) @expression { x*2.0; }
extern i32 puts(str message);
i64 main() { str text = "include \\"fake.hult\\"; {"; if (true) { print(1); } return 0; }
`;

test('hierarchical outline uses exact declaration names and ranges', () => {
  const {symbols, includes} = index_document(source);
  assert.deepEqual(symbols.map(s => [s.name,s.kind]), [
    ['Vec','TypeParameter'], ['operation','TypeParameter'], ['Body','Struct'], ['Word','Struct'],
    ['Mode','Enum'], ['SCALE','Constant'], ['bodies','Variable'], ['local_count','Variable'],
    ['twice','Function'], ['puts','Function'], ['main','Function']]);
  assert.deepEqual(symbols[2].children.map(s => [s.name,s.kind]), [['x','Field'],['y','Field'],['ZERO','Constant'],['total','Method']]);
  assert.equal(symbols[2].children[1].detail, 'i32');
  assert.deepEqual(symbols[4].children.map(s => s.name), ['Idle','Run','End']);
  assert.match(symbols[2].detail, /PublicBody/);
  assert.match(symbols[9].detail, /declaration/);
  assert.deepEqual(includes.map(i => i.name), ['nested/math.hult']);
  function check(s, parent) {
    assert.equal(source.slice(s.selectionStart,s.selectionEnd),s.name);
    assert.ok(s.start <= s.selectionStart && s.selectionEnd <= s.end);
    if (parent) assert.ok(parent.start <= s.start && s.end <= parent.end);
    for (const child of s.children) check(child,s);
  }
  for (const symbol of symbols) check(symbol);
});

test('conditional declarations and includes are indexed without evaluating them', () => {
  const r = index_document('@comptime if (FLAG) { include "a.hult"; const A = 1; } else { @comptime if (true) { include "b.hult"; i32 f() {} } } i64 main() {}');
  assert.deepEqual(r.symbols.map(s => s.name), ['A','f','main']);
  assert.match(r.symbols[0].detail,/conditional/);
  assert.match(r.symbols[1].detail,/conditional/);
  assert.doesNotMatch(r.symbols[2].detail,/conditional/);
  assert.deepEqual(r.includes.map(i => [i.name,i.conditional]), [['a.hult',true],['b.hult',true]]);
});

test('only real complete include directives are linked; paths decode like compiler', () => {
  const s = String.raw`// include "comment.hult";
const s = "include \"string.hult\";";
include "../a b/日本.hult";
include "sub\\file.hult";
include "invalid\q.hult";
include "nul\0.hult";
include "missing-semicolon.hult"`;
  const r = index_document(s);
  assert.deepEqual(r.includes.map(i => i.name), ['../a b/日本.hult','sub\\file.hult']);
  assert.equal(s.slice(r.includes[0].start,r.includes[0].end),'../a b/日本.hult');
  assert.equal(resolve_include('/repo/src/nested/main.ult','../math.hult',path.posix),'/repo/src/math.hult');
  assert.equal(resolve_include('/repo/src/main.ult','/external/math.hult',path.posix),'/external/math.hult');
  assert.equal(resolve_include('C:\\repo\\src\\main.ult','..\\math.hult',path.win32),'C:\\repo\\math.hult');
  assert.equal(resolve_include('C:\\repo\\src\\main.ult','D:\\math.hult',path.win32),'D:\\math.hult');
  assert.equal(resolve_include('C:\\repo\\src\\main.ult','D:math.hult',path.win32),null);
});

test('handles UTF-16 offsets, CRLF, incomplete bodies and cancellation', () => {
  const s = '// emoji 😀\r\ni32 ok() {}\r\nstruct S { i32 x; i32 method() { return 1;';
  const r = index_document(s);
  assert.equal(r.symbols[0].selectionStart,s.indexOf('ok'));
  assert.deepEqual(r.symbols[1].children.map(x=>x.name),['x','method']);
  assert.equal(r.symbols[1].end,s.length);
  assert.deepEqual(index_document(s,()=>true),{symbols:[],includes:[]});
  assert.doesNotThrow(()=>index_document('('.repeat(10000)));
});

test('VS Code provider integration, shared version cache and unsaved updates', () => {
  const providers = {};
  const context = {subscriptions:[]};
  const vscode = {
    languages: {
      registerDocumentSymbolProvider(selector,p) {assert.equal(selector,'ultima'); providers.symbol=p; return {dispose(){}};},
      registerDocumentLinkProvider(selector,p) {assert.deepEqual(selector,{language:'ultima',scheme:'file'});providers.link=p;return {dispose(){}};}
    },
    Range: class {constructor(start,end){Object.assign(this,{start,end});}},
    DocumentSymbol: class {constructor(name,detail,kind,range,selectionRange){Object.assign(this,{name,detail,kind,range,selectionRange});}},
    DocumentLink: class {constructor(range,target){Object.assign(this,{range,target});}},
    SymbolKind: {Function: 11}, Uri: {file: f=>({scheme:'file',fsPath:f})}
  };
  register_navigation(vscode,context);
  assert.equal(context.subscriptions.length,2);
  let text = 'include "../x.hult"; i32 one() {}', reads = 0;
  const document = {version:1,uri:{scheme:'file',fsPath:path.resolve('src','main.ult')},positionAt:x=>x,getText(){reads++;return text;}};
  assert.equal(providers.symbol.provideDocumentSymbols(document)[0].name,'one');
  assert.equal(providers.link.provideDocumentLinks(document)[0].target.fsPath,path.resolve('x.hult'));
  assert.equal(reads,1);
  text='i32 two() {}';document.version++;
  assert.equal(providers.symbol.provideDocumentSymbols(document)[0].name,'two');
  assert.deepEqual(providers.link.provideDocumentLinks(document),[]);
  assert.equal(reads,2);
  document.uri.scheme='untitled';
  assert.deepEqual(providers.link.provideDocumentLinks(document),[]);
  assert.deepEqual(providers.symbol.provideDocumentSymbols(document,{isCancellationRequested:true}),[]);
});
