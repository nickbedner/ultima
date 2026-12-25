'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const { analyze, completion_candidates, call_context } = require('../assistance');
const { symbol_reference, hover_text } = require('../references');
const { semantic_tokens, legend } = require('../semantic');
const { Service } = require('../server/service');
const { Lines } = require('../server/documents');
const { pathToFileURL } = require('node:url');
const path = require('node:path');
const base = `struct Cell alias Cell { i32 value, flags; void set(i32 n, i32 mode) {} const ZERO = {0,0}; }
struct Node alias Node { Cell cell; Node* next; Cell[2][3] cells; }
alias Node Record; alias Record* Link; global Node root = {0}; `;
const query = marked => [analyze(marked.replace('|', '')), marked.indexOf('|')];
const complete = (marked, headers = []) => completion_candidates(...query(marked), headers).map(s => s.name);
const ref = (marked, headers = []) => symbol_reference(...query(marked), headers);
const hints = (marked, headers = []) => call_context(...query(marked), headers);

test('nominal locals, parameters, aliases, globals and chained member suggestions', () => {
  for (const body of [
    'void f(){ Node n; n.cell.| }',
    'void f(Node n){ n.cell.| }',
    'void f(Link p){ p->cell.| }',
    'void f(){ root.next->next->cell.| }',
    'void f(){ root.cells[0][1].| }',
    'void f(){ Node[2] rows; rows[0].cell.| }',
    'void f(){ Node[2] rows; rows->cell.| }',
    'void f(){ Node* p; (*p).cell.| }',
    'void f(){ Node* p; p[1].cell.| }',
    'void f(){ struct Node n; n.cell.| }',
    'void f(){ Node n; n.cell.se|t(1,2); }',
  ]) {
    assert.deepEqual(complete(base + body), body.includes('se|') ? ['set'] : ['value','flags','set'], body);
  }
  assert.deepEqual(complete(base+'void f(){ Cell.| }'), ['ZERO']);
  assert.deepEqual(complete('enum Mode { Idle, Run } alias Mode Status; void f(){ Status.| }'), ['Idle','Run']);
  assert.deepEqual(complete('union Word { i32 a; f32 b; } alias union Word W; void f(W w){ w.| }'), ['a','b']);
});

test('unknown, conditional, ambiguous, cyclic and incompatible receivers are not guessed', () => {
  for (const body of [
    'void f(){ Node n; n->| }', 'void f(Node* p){ p.| }',
    'void f(Node** p){ p->| }', 'void f(Node n){ n.cells.| }',
    'void f(Node n){ n.cells[0].| }', 'void f(){ unknown.| }',
    'void f(){ i32 root; root.| }', 'void f(){ i32 Cell; Cell.| }',
    'void f(){ root.next->missing.| }', 'void f(){ root.cell.set(1,2).| }',
    'void f(){ root.cell.value.| }', 'void f(){ // root.|',
    'void f(){ str x="root.|"; }',
  ]) assert.deepEqual(complete(base + body), [], body);
  assert.deepEqual(complete('alias B A; alias A B; void f(A a){ a.| }'), []);
  assert.deepEqual(complete('@comptime if(true){struct A { i32 x; }} void f(A a){ a.| }'), []);
  assert.deepEqual(complete('struct A { i32 x; } struct A { i32 y; } void f(A a){ a.| }'), []);
  assert.deepEqual(complete('struct A { i32 x; } struct B { i32 y; } void f(A a){ { B a; a.| } }'), ['y']);
});

test('member navigation resolves exact field and method targets and header origin', () => {
  const header = { filename: '/project/types.hult', source: base, symbols: analyze(base).index.symbols };
  const marked = 'void f(Link p){ p->cell.fl|ags; }';
  const found = ref(marked, [header]);
  assert.equal(found.targets[0].header, header);
  assert.equal(found.targets[0].symbol.selectionStart, base.indexOf('flags'));
  assert.match(hover_text(found)[0].code, /flags.*i32/);
  const m = ref(base + 'void f(Node n){ n.cell.se|t(1,2); }');
  assert.equal(m.targets[0].symbol.kind, 'Method');
  assert.match(hover_text(m)[0].code, /void set\(i32 n, i32 mode\)/);
  assert.equal(ref(base+'void f(Node n){ n.ce|ll; }').targets[0].symbol.selectionStart, base.indexOf('cell;'));
  assert.equal(ref(base+'void f(Node n){ n.ZE|RO; }'), null);
  const conditional = ref('@comptime if(true){ struct A { const X=1; } } void f(){ A.X|; }');
  assert.match(conditional.targets[0].symbol.detail,/conditional/);
  assert.equal(ref(base+'i32 f(Node* p){ return (*p).cell.va|lue; }').targets[0].symbol.kind,'Field');
});

test('method signature hints count nested and quoted arguments without unrelated matches', () => {
  let h = hints(base+'void f(Link p){ p->cell.set(inner(1,2), |');
  assert.equal(h.argument, 1); assert.deepEqual(h.signatures[0].parameters.map(p=>p.label), ['i32 n','i32 mode']);
  h = hints(base+'void f(Node n){ n.cell.set(|');
  assert.equal(h.argument,0); assert.equal(h.signatures[0].kind,'Method');
  assert.equal(hints(base+'void f(Node n){ n.cell.value(|'),null);
  assert.equal(hints(base+'void f(){ unknown.set(|'),null);
});

test('semantic walk resolves typed members without misclassifying unknown or shadowed receivers', () => {
  const code = base+'void f(Link p){ p->cell.value; p->cell.set(1,2); { i32 p; p->cell.value; } }';
  const tokens = semantic_tokens(analyze(code));
  const kind = offset => tokens.find(t=>t.start===offset);
  const at = code.indexOf('p->cell.value');
  assert.equal(legend.tokenTypes[kind(at+3).type],'property');
  assert.equal(legend.tokenTypes[kind(at+8).type],'property');
  const method = code.lastIndexOf('set(');
  assert.equal(legend.tokenTypes[kind(method).type],'method');
  assert.equal(kind(code.lastIndexOf('p->cell.value')+3),undefined);
});

test('LSP triggers, unsaved headers, member completion, definition and hints', async () => {
  const messages=[]; const service=new Service(m=>messages.push(m),()=>{}); let id=0;
  const req=async(method,params)=>{const n=++id; await service.receive({jsonrpc:'2.0',id:n,method,params});return messages.find(m=>m.id===n);};
  const notify=(method,params)=>service.receive({jsonrpc:'2.0',method,params});
  const main=pathToFileURL(path.resolve('main.ult')).href, header=pathToFileURL(path.resolve('types.hult')).href;
  const init=await req('initialize',{capabilities:{},initializationOptions:{trustedIncludes:true}});
  assert.deepEqual(init.result.capabilities.completionProvider.triggerCharacters,['@','.','>','"','/']);
  const open=(uri,text)=>notify('textDocument/didOpen',{textDocument:{uri,text,version:1,languageId:'ultima'}});
  await open(header,base); const code='include "types.hult"; void f(Link p){ p->cell.flags; p->cell.set(1, 2); p->cell.va; }'; await open(main,code);
  const feature=(name,offset)=>req('textDocument/'+name,{textDocument:{uri:main},position:new Lines(code).position(offset)});
  const completion=(await feature('completion',code.lastIndexOf('va;')+2)).result;
  assert.deepEqual(completion.map(c=>c.label),['value']); assert.equal(completion[0].kind,5);
  const definition=(await feature('definition',code.indexOf('flags'))).result;
  assert.equal(definition[0].uri,header); assert.deepEqual(definition[0].range.start,new Lines(base).position(base.indexOf('flags')));
  assert.match((await feature('hover',code.indexOf('flags'))).result.contents.value,/flags/);
  assert.equal((await feature('signatureHelp',code.indexOf('2);'))).result.activeParameter,1);
  await notify('textDocument/didChange',{textDocument:{uri:header,version:2},contentChanges:[{text:base.replace('value, flags','vanished, flags')}]});
  assert.deepEqual((await feature('completion',code.lastIndexOf('va;')+2)).result.map(c=>c.label),['vanished']);
});

const callBase = `struct Item alias Item { i32 value; }
struct Factory alias Factory { Item get(i32 n) { Item v; return v; } Item* ptr() { return null; } }
Item make(i32 n) { Item v; return v; }
Factory factory() { Factory v; return v; }
callback Item Create(i32);
alias Create Maker;
struct Holder alias Holder { Maker create; }
Create select() { return make; }
`;
test('return types from direct functions, chained methods and pointer returns', () => {
  for (const expr of ['make(1).|', 'factory().get(1).|', 'factory().ptr()->|'])
    assert.deepEqual(complete(callBase + 'void f(){ '+expr+' }'), ['value'], expr);
  assert.deepEqual(complete(callBase+'void f(){ make().| }'), []);
  assert.deepEqual(complete(callBase+'void f(){ i32 make; make(1).| }'), []);
  assert.deepEqual(complete(callBase+'Item make(i32 n); void f(){ make(1).| }'), []);
  assert.deepEqual(complete(callBase+'@comptime if(true){ Item other() { Item v; return v; }} void f(){ other().| }'), []);
  assert.equal(ref(callBase+'void f(){ factory().get(1).va|lue; }').targets[0].symbol.name,'value');
  assert.equal(hints(callBase+'void f(){ factory().get(|').signatures[0].name,'get');
});
test('callback parameters, aliases, fields and returned callables', () => {
  for (const body of ['void f(Maker c){ c(1).| }','void f(Holder h){ h.create(1).| }', 'void f(){ select()(1).| }', 'void f(Maker[2] a){ a[0](1).| }'])
    assert.deepEqual(complete(callBase+body), ['value'], body);
  for (const body of ['void f(Maker c){ c(|','void f(Holder h){ h.create(|','void f(){ select()(|','void f(Maker[2] a){ a[0](|']) {
    const h=hints(callBase+body); assert.equal(h.signatures[0].name,'Create',body); assert.equal(h.signatures[0].parameters[0].label,'i32');
  }
  assert.equal(hints(callBase+'void f(Maker* c){ c(|'),null);
  assert.deepEqual(complete(callBase+'void f(Maker c){ i32 c; c(1).| }'),[]);
});
test('parenthesized explicit pointer casts resolve only known shapes', () => {
  assert.deepEqual(complete(callBase+'void f(void* p){ ((Item*)p)->| }'),['value']);
  assert.deepEqual(complete(callBase+'void f(void* p){ ((Item)p).| }'),[]);
  assert.deepEqual(complete(callBase+'void f(void* p){ ((Item*)unknown)->| }'),[]);
  assert.deepEqual(complete(callBase+'void f(void* p){ i32 Item; ((Item*)p)->| }'),[]);
});
test('core SIMD lanes and swizzle chains use width and alphabet, without invented definitions', () => {
  const simd='alias simd f32[3] Position; struct S alias S { Position v; } Position get(){ Position v; return v; } ';
  for (const body of ['void f(Position v){ v.| }','void f(S s){ s.v.| }','void f(){ get().| }','void f(Position* p){ p->| }','void f(Position[2] p){ p[0].| }'])
    assert.deepEqual(complete(simd+body),['x','y','z','r','g','b'],body);
  assert.deepEqual(complete(simd+'void f(Position v){ v.zy.| }'),['x','y','r','g']);
  assert.ok(complete(simd+'void f(Position v){ v.x| }').includes('xxzz'));
  for (const body of ['void f(Position v){ v.w| }','void f(Position v){ v.xr| }','void f(Position v){ v.x.| }','void f(simd f32[8] v){ v.| }','void f(mask[3] v){ v.| }','void f(Position* p){ p.| }']) assert.deepEqual(complete(simd+body),[],body);
  const found=ref(simd+'void f(Position v){ v.z|y; }'); assert.equal(found.targets.length,0); assert.match(hover_text(found)[0].text,/simd f32\[2\] swizzle/);
  const code=simd+'void f(Position v){ v.xy; }'; const offset=code.lastIndexOf('xy');
  assert.equal(legend.tokenTypes[semantic_tokens(analyze(code)).find(t=>t.start===offset).type],'property');
});

test('LSP resolves returned values and SIMD hover without synthetic locations', async () => {
  const messages=[]; const service=new Service(m=>messages.push(m),()=>{}); let id=0;
  const req=async(method,params)=>{const n=++id; await service.receive({jsonrpc:'2.0',id:n,method,params});return messages.find(m=>m.id===n).result;};
  const uri=pathToFileURL(path.resolve('calls.ult')).href;
  await req('initialize',{capabilities:{}});
  const code=callBase+'void f(Maker c, simd f32[3] v){ c(1).value; v.xy; }';
  await service.receive({jsonrpc:'2.0',method:'textDocument/didOpen',params:{textDocument:{uri,text:code,version:1,languageId:'ultima'}}});
  const request=(name,offset)=>req('textDocument/'+name,{textDocument:{uri},position:new Lines(code).position(offset)});
  assert.equal((await request('definition',code.lastIndexOf('value')))[0].range.start.character,code.indexOf('value'));
  assert.deepEqual(await request('definition',code.lastIndexOf('xy')),[]);
  assert.match((await request('hover',code.lastIndexOf('xy'))).contents.value,/swizzle/);
  assert.equal((await request('signatureHelp',code.lastIndexOf('1).'))).signatures[0].parameters[0].label,'i32');
});
