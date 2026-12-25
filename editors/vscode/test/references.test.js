'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const path = require('node:path');
const fs = require('node:fs/promises');
const os = require('node:os');
const { analyze, included_indexes, register_assistance } = require('../assistance');
const { symbol_reference, hover_text, target_range } = require('../references');
const ref = (marked, headers = []) => symbol_reference(analyze(marked.replace('|', '')), marked.indexOf('|'), headers);
const first = (marked, headers) => ref(marked, headers).targets[0].symbol;

test('global references retain all prototypes, definitions and conditional candidates', () => {
  const code = 'i32 sum(i32 a); @comptime if(true){ i32 sum(i32 a){} } else { i32 sum(i64 a){} } i64 main(){ su|m(1); }';
  const found = ref(code);
  assert.equal(found.targets.length, 3);
  assert.equal(found.targets[0].symbol.declaration, true);
  assert.ok(found.targets.slice(1).every(t => t.symbol.detail.includes('[conditional]')));
  assert.match(hover_text(found).at(-1).text, /Multiple syntax candidates/);
  assert.match(hover_text(found)[0].code, /i32 sum\(i32 a\)/);
  assert.equal(first('i32 su|m(i32 a); i32 sum(i32 a){}').declaration,true);
  assert.match(hover_text(ref('const i32 CAP = 32; i64 main(){ CA|P; }'))[0].code, /CAP = 32/);
});

test('simple locals, parameters and fields resolve to exact lexical binding', () => {
  const code = 'global i32 x=0; i32 f(i32 x){ { i64 x=1; x|; } }';
  assert.equal(first(code).selectionStart,code.indexOf('x=1'));
  assert.equal(first('i32 f(i32 x){ { i64 x=1; } x|; }').selectionStart,10);
  const declaration='global i32 x=0; i32 f(){ i64 x|=1; }';
  assert.equal(first(declaration).selectionStart,declaration.indexOf('x|'));
  const parameter='i32 f(i32 ar|g){ return arg; }';
  assert.equal(first(parameter).selectionStart,parameter.indexOf('ar|g'));
  const field='struct S { i32 x; i32 f(){ return x|; } }';
  assert.equal(first(field).selectionStart,field.indexOf('x;'));
  assert.equal(ref('i32 f(){ { i32 x=1; } x|; }'),null);
});

test('aggregate aliases and explicit type-qualified constants resolve without receiver guessing', () => {
  const prefix='struct Body alias B { i32 x; const ZERO={0}; } enum Mode : u8 { Idle, Run=1 } ';
  assert.equal(first(prefix+'i64 main(){ B| b; }').selectionStart,prefix.indexOf('B {'));
  assert.equal(first(prefix+'i64 main(){ B.ZE|RO; }').selectionStart,prefix.indexOf('ZERO'));
  assert.equal(first(prefix+'i64 main(){ Mode.Ru|n; }').kind,'EnumMember');
  for (const expression of ['B.x|','b.ZE|RO','b->ZE|RO','a.B.ZE|RO']) assert.equal(ref(prefix+'i64 main(){ '+expression+'; }'),null);
  assert.equal(ref(prefix+'i64 main(){ i32 B=1; B.ZE|RO; }'),null);
});

test('non-symbols and trivia do not resolve; builtins have hover but no definition', () => {
  for (const code of ['// |print','"|print"','i32 f(){ str t="f|oo"; }','i32 f(){ no|such; }','i32 f(){ 12|34; }']) assert.equal(ref(code),null,code);
  for (const [code,category] of [['i3|2 x','core type'],['@nodis|card i32 f(){}','attribute'],['i32 f(){ pri|nt(1); }','builtin']]) {
    const found=ref(code); assert.equal(found.targets.length,0);assert.match(found.builtin,new RegExp(category));
  }
});

test('cross-file origin, transitive includes and unsaved header ranges are retained', async () => {
  const root=await fs.mkdtemp(path.join(os.tmpdir(),'ultima-ref-'));
  try {
    const one=path.join(root,'one.hult'),two=path.join(root,'two.hult');
    await fs.writeFile(one,'i32 old(){}'); await fs.writeFile(two,'i32 nested(){}');
    const source='// 😀\r\ninclude "two.hult"; i32 fresh(i32 x);';
    const doc={uri:{scheme:'file',fsPath:one},version:7,getText:()=>source};
    const a=analyze('include "one.hult"; i64 main(){ fresh(1); nested(); }');
    const headers=await included_indexes({workspace:{isTrusted:true,textDocuments:[doc]}},{uri:{scheme:'file',fsPath:path.join(root,'main.ult')}},a,()=>false);
    const found=symbol_reference(a,a.source.indexOf('fresh'),headers);
    assert.equal(found.targets[0].header.filename,one);
    assert.equal(found.targets[0].header.version,7);
    const s=found.targets[0].symbol;
    const vs={Position:class{constructor(line,character){Object.assign(this,{line,character});}},Range:class{constructor(start,end){Object.assign(this,{start,end});}}};
    const range=target_range(source,s.selectionStart,s.selectionEnd,vs);
    assert.equal(range.start.line,1);assert.equal(range.start.character,source.split('\r\n')[1].indexOf('fresh'));
    assert.equal(range.end.character-range.start.character,5);
    assert.equal(symbol_reference(a,a.source.indexOf('nested'),headers).targets[0].header.filename,two);
    assert.match(hover_text(found)[0].text,/one\.hult/);
    const unicode='a😀b\r\nx\ry\nz';
    assert.equal(target_range(unicode,3,4,vs).start.character,3);
    assert.equal(target_range(unicode,unicode.indexOf('z'),unicode.length,vs).start.line,3);
  } finally {await fs.rm(root,{recursive:true,force:true});}
});

test('hover and definition providers share cache, handle restriction and cancellation', async () => {
  const providers={}, context={subscriptions:[]};
  const register=name=>(selector,p)=>{assert.equal(selector,'ultima');providers[name]=p;return {dispose(){}};};
  const vs={languages:{registerHoverProvider:register('hover'),registerDefinitionProvider:register('definition'),registerCompletionItemProvider:register('completion'),registerSignatureHelpProvider:register('signature')},
    workspace:{isTrusted:false,textDocuments:[]},Range:class{constructor(start,end){Object.assign(this,{start,end});}},
    Location:class{constructor(uri,range){Object.assign(this,{uri,range});}},Hover:class{constructor(contents,range){Object.assign(this,{contents,range});}},
    MarkdownString:class{constructor(){this.parts=[];}appendCodeblock(code,language){this.parts.push({code,language});}appendText(text){this.parts.push({text});}},Uri:{file:f=>({scheme:'file',fsPath:f})}};
  register_assistance(vs,context);assert.equal(context.subscriptions.length,4);
  let source='i32 f(i32 x){} i64 main(){ f(1); }', reads=0;
  const doc={uri:{scheme:'untitled'},version:1,getText(){reads++;return source;},offsetAt:x=>x,positionAt:x=>x};
  const offset=source.lastIndexOf('f(');
  const hover=await providers.hover.provideHover(doc,offset);
  assert.equal(hover.contents.parts[0].code,'i32 f(i32 x)');assert.equal(hover.range.start,offset);
  const defs=await providers.definition.provideDefinition(doc,offset);assert.equal(defs[0].uri,doc.uri);assert.equal(defs[0].range.start,4);assert.equal(reads,1);
  assert.equal(await providers.hover.provideHover(doc,offset,{isCancellationRequested:true}),undefined);
  assert.equal(await providers.definition.provideDefinition(doc,offset,{isCancellationRequested:true}),undefined);
  doc.version++;source='i32 g(){} i64 main(){ g(); }';
  assert.equal((await providers.definition.provideDefinition(doc,source.lastIndexOf('g(')))[0].range.start,4);assert.equal(reads,2);
});
