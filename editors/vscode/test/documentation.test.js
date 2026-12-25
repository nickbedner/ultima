'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const { analyze, completion_candidates, call_context } = require('../assistance');
const { symbol_reference, hover_text } = require('../references');
const { documentation_text, parameter_documentation, documentation_plan, register_documentation } = require('../documentation');
const { Service } = require('../server/service');
const { Lines } = require('../server/documents');
const doc = '/// Adds values.\r\n/// @param a First.\r\n/// @param b Second.\r\n/// @returns Sum.\r\ni32 add(i32 a, i32 b);';
const plan = (s, cursor = s.indexOf('f(')) => documentation_plan(s,cursor,analyze(s).index);

test('documentation attaches to standalone declarations and extracts parameter and return descriptions', () => {
  const s=analyze(doc).index.symbols[0];
  assert.equal(s.documentation.summary,'Adds values.');
  assert.equal(parameter_documentation(s,s.parameters[1]),'Second.');
  assert.equal(s.documentation.returns,'Sum.');
  assert.match(documentation_text(s),/a: First\./);
  const m=analyze('struct S {\n  /// Member.\n  i32 field;\n  /// Method.\n  void f() {}\n}').index.symbols[0];
  assert.equal(m.children[0].documentation.summary,'Member.');
  assert.equal(m.children[1].documentation.summary,'Method.');
  assert.equal(analyze('/// old\n\ni32 f();').index.symbols[0].documentation,undefined);
  assert.equal(analyze('i32 g(); /// trailing\ni32 f();').index.symbols[1].documentation,undefined);
  assert.equal(analyze('//// divider\ni32 f();').index.symbols[0].documentation,undefined);
  assert.equal(analyze('/// old\n// ordinary\ni32 f();').index.symbols[0].documentation,undefined);
});
test('local completion, hover and signatures carry documentation from included declarations', () => {
  const header={filename:'/tmp/doc.hult',source:doc,symbols:analyze(doc).index.symbols};
  const code='i32 main(){ add(1, 2); ad'; const a=analyze(code);
  const c=completion_candidates(a,code.length,[header]).find(s=>s.name==='add');
  assert.match(documentation_text(c),/Adds values/);
  const h=hover_text(symbol_reference(a,code.indexOf('add'),[header]));
  assert.ok(h.some(e=>e.text?.includes('Sum.')));
  const sig=call_context(a,code.lastIndexOf('2'),[header]);
  assert.equal(parameter_documentation(sig.signatures[0],sig.signatures[0].parameters[1]),'Second.');
});
test('generator inserts only comments and preserves CRLF and indentation; refuses unsafe contexts', () => {
  const source='struct S {\r\n\tvoid f(i32 x) {}\r\n}';
  const p=plan(source); assert.equal(p.offset,source.indexOf('\t'));
  assert.equal(p.text,'\t/// Describe f.\r\n\t/// @param x Describe this parameter.\r\n');
  const inserted=source.slice(0,p.offset)+p.text+source.slice(p.offset);
  assert.equal(plan(inserted),null);
  assert.match(plan('i32 f(i32 a);').text,/@return/);
  for(const s of ['i32 f(i32);','i32 f(i32 x, i32 x);','i32 f(i32 x','i32 g(); i32 f();','/// old\ni32 f();']) assert.equal(plan(s),null,s);
  assert.equal(plan('i32 f(){ return 0; }',12),null);
  const large='/// '+ 'x'.repeat(9000)+'\ni32 f();'; assert.equal(plan(large),null);
});
test('oversized documentation is omitted, special parameter keys are safe', () => {
  const s=analyze('/// @param __proto__ Safe.\n/// @param constructor Other.\ni32 f(i32 __proto__, i32 constructor);').index.symbols[0];
  assert.equal(parameter_documentation(s,s.parameters[0]),'Safe.');
  assert.equal(parameter_documentation(s,s.parameters[1]),'Other.');
  assert.equal(analyze('/// '+ 'x'.repeat(9000)+'\ni32 f();').index.symbols[0].documentation,undefined);
  assert.equal(analyze('/// x\n'.repeat(65)+'i32 f();').index.symbols[0].documentation,undefined);
});
test('LSP completion and signature use plaintext and hover escapes markdown', async () => {
  const messages=[]; const service=new Service(m=>messages.push(m),()=>{}); let id=0;
  const req=async(method,params)=>{const n=++id;await service.receive({jsonrpc:'2.0',id:n,method,params});const m=messages.find(m=>m.id===n);assert.ok(!m.error,JSON.stringify(m.error));return m.result;};
  await req('initialize',{capabilities:{}});
  const source='/// [click](command:unsafe) <img>\n/// @param a Input.\ni32 add(i32 a);\ni32 main(){ add(1); ad';
  const uri='untitled:docs.ult'; const lines=new Lines(source);
  await service.receive({jsonrpc:'2.0',method:'textDocument/didOpen',params:{textDocument:{uri,version:1,languageId:'ultima',text:source}}});
  const feature=(method,offset)=>req('textDocument/'+method,{textDocument:{uri},position:lines.position(offset)});
  const c=(await feature('completion',source.length)).find(s=>s.label==='add');
  assert.equal(c.documentation.kind,'plaintext');assert.match(c.documentation.value,/command:unsafe/);
  const sig=await feature('signatureHelp',source.lastIndexOf('1)'));
  assert.deepEqual(sig.signatures[0].parameters[0].documentation,{kind:'plaintext',value:'Input.'});
  const hover=await feature('hover',source.lastIndexOf('add('));
  assert.ok(hover.contents.value.includes('\\[click\\]\\(command:unsafe\\) \\<img\\>'));
});
test('command inserts at most one edit and refuses duplicate or non-Ultima documents',async()=>{
  let run, writes=0, text='i32 f();'; const document={languageId:'ultima',version:1,getText:()=>text,offsetAt:()=>4,positionAt:o=>o};
  const editor={document,selections:[{}],selection:{active:{}},edit:async fn=>{fn({insert:(at,block)=>{writes++;text=text.slice(0,at)+block+text.slice(at);document.version++;}});return true;}};
  register_documentation({commands:{registerCommand:(_,fn)=>{run=fn;return {}; }},window:{activeTextEditor:editor,showInformationMessage(){}}},{subscriptions:[]});
  await run();assert.equal(writes,1);assert.match(text,/^\/\/\/ Describe f/);
  document.offsetAt=()=>text.lastIndexOf('f(');await run();assert.equal(writes,1);
  document.languageId='c';await run();assert.equal(writes,1);
});
