'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const path = require('node:path');
const fs = require('node:fs/promises');
const os = require('node:os');
const { analyze, completion_candidates, call_context, included_indexes, register_assistance } = require('../assistance');
const { index_document } = require('../navigation');
const fixture = marked => { const offset = marked.indexOf('|'); return { a: analyze(marked.replace('|', '')), offset }; };
const names = (marked, headers = []) => { const {a,offset} = fixture(marked); return completion_candidates(a,offset,headers).map(s=>s.name); };
const hint = (marked, headers = []) => { const {a,offset} = fixture(marked); return call_context(a,offset,headers); };

test('core and attribute completions do not advertise transitional aliases as core', () => {
  assert.deepEqual(names('i64 main(){ @no| }'), ['nodiscard','noinline','nounroll','novectorize']);
  assert.ok(names('si|').includes('simd'));
  assert.ok(!names('vec|').includes('vec3'));
  assert.ok(names('alias simd f32[3] vec3; i64 main(){ vec| }').includes('vec3'));
  for (const source of ['// sim|','"sim|"', '"abc\\"sim|', "'s|", 'thing.si|', 'p->si|']) assert.deepEqual(names(source),[],source);
  assert.ok(names('"text"; si|').includes('simd'));
});

test('simple locals respect enclosing scopes, declarations before cursor and shadowing', () => {
  const code = 'alias u32 ID; i32 helper(i32 arg) { ID local = 0; { i32 hidden = 1; } { i32 inner=1; const C=2; | i32 future=0; } }';
  const list = names(code);
  for (const n of ['ID','helper','arg','local','inner','C']) assert.ok(list.includes(n),n);
  for (const n of ['hidden','future']) assert.ok(!list.includes(n),n);
  const {a,offset} = fixture('i32 f(i32 arg) { i64 arg=3; ar| }');
  assert.equal(completion_candidates(a,offset).find(s=>s.name==='arg').detail,'i64 (local)');
  assert.ok(names('struct S alias T { i32 x; i32 f(i32 a){ x| } }').includes('x'));
  assert.ok(names('struct S alias T { i32 x; } i64 main(){ T t={1}; t| }').includes('t'));
});

test('function hints use exact parameter groups and ignore nested and quoted commas', () => {
  const decl='i32 sum(i32 a, i32[3] b, i32 c); i32 inner(i32 x, i32 y) { return x+y; } ';
  let result=hint(decl+'i64 main(){ sum(inner(1,2), {1,2,3}, |');
  assert.equal(result.argument,2);
  assert.deepEqual(result.signatures[0].parameters.map(p=>p.label),['i32 a','i32[3] b','i32 c']);
  result=hint(decl+'i64 main(){ sum(1, inner(2, |');
  assert.equal(result.argument,1); assert.equal(result.signatures[0].name,'inner');
  result=hint('void f(str a, i32 b) {} i64 main(){ f("a,b", |');
  assert.equal(result.argument,1);
  assert.equal(hint('i32 f(i32 x) {} i64 main(){ f(|').argument,0);
  assert.equal(hint('i32 f(i32 |x) {}'),null);
  assert.equal(hint('i32 f(i32 x) {} i64 main(){ x.f(|'),null);
  assert.equal(hint('i32 f(i32 x) {} i64 main(){ i32 f=1; f(|'),null);
  assert.equal(hint('i32 f(i32 x) {} i64 main(){ f(1, // |'),null);
});

test('prototype and definition are not duplicated, conditional candidates are marked', () => {
  const result=hint('alias i32 I; I f(I a); i32 f(i32 x) { return x; } i64 main(){f(|');
  assert.equal(result.signatures.length,1); assert.equal(result.signatures[0].signature,'i32 f(i32 x)');
  const conditional=hint('@comptime if(true){ i32 f(i32 a){} } else { i32 f(i64 a){} } i64 main(){ f(|');
  assert.equal(conditional.signatures.length,2);
  assert.ok(conditional.signatures.every(s=>s.detail.includes('[conditional]')));
});

test('trusted include traversal handles cycles, unsaved headers, conditional imports and missing files', async () => {
  const root=await fs.mkdtemp(path.join(os.tmpdir(),'ultima-assist-'));
  try {
    const main=path.join(root,'main.ult'), one=path.join(root,'one.hult'), two=path.join(root,'two.hult');
    await fs.writeFile(one,'include "two.hult"; i32 stale(){}');
    await fs.writeFile(two,'include "one.hult"; i32 nested(i32 n){}');
    const a=analyze('@comptime if(true){ include "one.hult"; } include "missing.hult"; i64 main(){ nested(');
    const doc={uri:{scheme:'file',fsPath:main}};
    const vscode={workspace:{isTrusted:true,textDocuments:[{uri:{scheme:'file',fsPath:one},getText:()=> 'include "two.hult"; alias i32 Fresh;'}]}};
    const headers=await included_indexes(vscode,doc,a,()=>false);
    assert.deepEqual(headers.flatMap(h=>h.symbols.map(s=>s.name)),['Fresh','nested']);
    assert.ok(headers.every(h=>h.symbols.every(s=>s.detail.includes('[conditional]'))));
    assert.equal(call_context(a,a.source.length,headers).signatures[0].name,'nested');
    assert.ok(names('Fre|',headers).includes('Fresh'));
    vscode.workspace.isTrusted=false;
    assert.deepEqual(await included_indexes(vscode,doc,a,()=>false,()=>{throw Error('read denied');}),[]);
    vscode.workspace.isTrusted=true;
    assert.deepEqual(await included_indexes(vscode,doc,a,()=>true,()=>{throw Error('cancelled');}),[]);
  } finally {await fs.rm(root,{recursive:true,force:true});}
});

test('include count and bytes are bounded; unsupported extensions are not read',async()=>{
  const a=analyze('include "secret.txt"; '+Array.from({length:70},(_,i)=>`include "${i}.hult";`).join(' '));
  const doc={uri:{scheme:'file',fsPath:path.resolve('main.ult')}};
  const vs={workspace:{isTrusted:true,textDocuments:[]}};
  let reads=0;
  const indexes=await included_indexes(vs,doc,a,()=>false,async f=>{assert.match(f,/\.hult$/); reads++; return {source:'i32 f(){}',bytes:10};});
  assert.equal(reads,32); assert.equal(indexes.length,32);
  reads=0; await included_indexes(vs,doc,a,()=>false,async()=>{reads++;return {source:'i32 f(){}',bytes:1024*1024};});
  assert.equal(reads,2);
});

test('providers register and return replacement ranges, hints, cached edits and cancellation', async()=>{
  const p={}, context={subscriptions:[]}, disposable=()=>({dispose(){}});
  class ObjectArgs {constructor(label,kind){Object.assign(this,{label,kind});}}
  const vscode={languages:{registerHoverProvider:disposable,registerDefinitionProvider:disposable,registerCompletionItemProvider(l,provider,...triggers){assert.equal(l,'ultima');assert.deepEqual(triggers,['@','.','>','"','/']);p.completion=provider;return disposable();}, registerSignatureHelpProvider(l,provider,...triggers){assert.equal(l,'ultima');assert.deepEqual(triggers,['(',',']);p.signature=provider;return disposable();}},
    CompletionItem:ObjectArgs, CompletionItemKind:{Function:1,TypeParameter:2,Text:3,Keyword:4}, Range:class{constructor(start,end){Object.assign(this,{start,end});}},SignatureHelp:class{},SignatureInformation:ObjectArgs,ParameterInformation:ObjectArgs,workspace:{isTrusted:false,textDocuments:[]}};
  register_assistance(vscode,context); assert.equal(context.subscriptions.length,4);
  let text='i32 add(i32 x, i32 y) {} i64 main(){ adxx', reads=0;
  const doc={uri:{scheme:'untitled'},version:1,getText(){reads++;return text;},offsetAt:p=>p,positionAt:p=>p};
  const items=await p.completion.provideCompletionItems(doc,text.length-2);
  const item=items.find(x=>x.label==='add'); assert.ok(item); assert.equal(item.range.start,text.length-4);assert.equal(item.range.end,text.length);
  await p.completion.provideCompletionItems(doc,text.length-2);assert.equal(reads,1);
  doc.version++;text='i32 add(i32 x, i32 y) {} i64 main(){ add(1, ';
  const help=await p.signature.provideSignatureHelp(doc,text.length);
  assert.equal(help.activeParameter,1);assert.equal(help.signatures[0].parameters[1].label,'i32 y');assert.equal(reads,2);
  assert.deepEqual(await p.completion.provideCompletionItems(doc,text.length,{isCancellationRequested:true}),[]);
});
