'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const path = require('node:path');
const os = require('node:os');
const fs = require('node:fs/promises');
const { pathToFileURL } = require('node:url');
const { Document } = require('../server/documents');
const { select, scan, rename_plan } = require('../occurrences');
const { Service } = require('../server/service');
const { provider } = require('../client/occurrences');
const never = () => false;
const doc = text => new Document('untitled:main.ult', 3, text);
const plan = (text, name, replacement) => { const d = doc(text); return rename_plan(d, d.analysis(never), text.indexOf(name), replacement); };
test('occurrences follow declaration identity, not shadowed names, strings or comments', async () => {
  const d = doc('i32 f(i32 x){ x; { i32 x=2; x; } x; print("x"); // x\n }');
  const a = d.analysis(never), selected = select(d, a, d.text.indexOf('x'), []);
  const hits = await scan(d, a, [], selected, never);
  assert.equal(hits.length, 3); assert.equal(hits.filter(h => h.declaration).length, 1);
  assert.deepEqual(hits.map(h => d.lines.offset(h.range.start)), [d.text.indexOf('x'), d.text.indexOf('x;'), d.text.indexOf('x; print')]);
  assert.equal(await scan(d, a, [], selected, () => true), null);
});
test('rename emits only declaration and local references; preserves comments and other functions', () => {
  const text = '// x 😀\r\ni32 f(i32 a){ i32 x=1; x=x+a; return x; } i32 g(){ i32 x=0; return x; }';
  const d = doc(text), a = d.analysis(never), p = rename_plan(d, a, text.indexOf('x=1'), 'value');
  assert.equal(p.placeholder, 'x'); assert.equal(p.edits.length, 4);
  let output = text;
  for (const e of [...p.edits].reverse()) output = output.slice(0,d.lines.offset(e.range.start))+e.newText+output.slice(d.lines.offset(e.range.end));
  assert.equal(output, '// x 😀\r\ni32 f(i32 a){ i32 value=1; value=value+a; return value; } i32 g(){ i32 x=0; return x; }');
});
test('rename refuses unsafe syntax, parameters, globals, conflicts and reserved names', () => {
  for (const [text, name] of [
    ['i32 f(i32 x){ return x; }','x'], ['global i32 x=1;','x'],
    ['i32 f(){ i32 x=1; { i32 x=2; } return x; }','x'],
    ['i32 f(){ i32 x=1; print(x); return x; }','x'],
    ['i32 f(){ i32 x=1; i32 y,z; return x; }','x'],
    ['i32 f(){ i32 x=1; return obj.x; }','x'],
    ['@comptime if(true){ i32 f(){ i32 x=1; return x; } }','x'],
    ['i32 f(){ x; i32 x=1; return x; }','x=1'],
    ['i32 f(){ i32 x=1; return x;','x']]) assert.equal(plan(text,name,'renamed'),null,text);
  const text='i32 f(i32 a){ i32 x=1; return x+a+other; }';
  for (const name of ['a','other','f','return','i32','vec3','print','a-b','1x','']) assert.equal(plan(text,'x',name),null,name);
  assert.equal(plan(text,'x','good').edits.length,2);
});
test('LSP references traverse open unsaved dependents and include declarations, highlights and versioned rename', async () => {
  const root = await fs.mkdtemp(path.join(os.tmpdir(),'ultima-occ-'));
  try {
    const replies = []; const service = new Service(m=>replies.push(m),()=>{}); let id=0;
    const request=async(method,params)=>{ const n=++id; await service.receive({jsonrpc:'2.0',id:n,method,params});return replies.find(m=>m.id===n).result; };
    const header = pathToFileURL(path.join(root,'h.hult')).href, main = pathToFileURL(path.join(root,'main.ult')).href, other = pathToFileURL(path.join(root,'other.ult')).href;
    await fs.writeFile(path.join(root,'h.hult'),'i32 old();');
    const init=await request('initialize',{capabilities:{},initializationOptions:{trustedIncludes:true}});
    assert.equal(init.capabilities.renameProvider.prepareProvider,true);
    const open=(uri,text)=>service.receive({jsonrpc:'2.0',method:'textDocument/didOpen',params:{textDocument:{uri,text,version:4,languageId:'ultima'}}});
    const text='include "h.hult"; i32 f(){ i32 x=1; return x+fresh; }';
    await open(header,'const fresh=1;'); await open(main,text); await open(other,'include "h.hult"; i32 g(){ return fresh; }');
    const at=(name,extra={})=>({textDocument:{uri:main},position:{line:0,character:text.indexOf(name)},...extra});
    const refs=await request('textDocument/references',at('fresh',{context:{includeDeclaration:true}}));
    assert.deepEqual(new Set(refs.map(r=>r.uri)),new Set([main,other,header]));
    const usages=await request('textDocument/references',at('fresh',{context:{includeDeclaration:false}})); assert.equal(usages.length,2);
    assert.equal((await request('textDocument/documentHighlight',at('x=1'))).length,2);
    // Calls are not permitted, but plain scalar expressions are.
    const edit=await request('textDocument/rename',at('x=1',{newName:'value'}));
    assert.equal(edit.documentChanges[0].textDocument.version,4); assert.equal(edit.documentChanges[0].edits.length,2);
    assert.equal(await request('textDocument/rename',at('fresh',{newName:'newFresh'})),null);
  } finally { await fs.rm(root,{recursive:true,force:true}); }
});
test('VS Code rename validates version, URI, spelling, overlap and cancellation', async () => {
  const d=doc('i32 f(){ i32 x=1; return x; }'); d.languageId='ultima'; d.uri={scheme:'untitled',toString:()=> 'untitled:main.ult'};
  const range=(s,e)=>d.lines.range(s,e); const first=d.text.indexOf('x'), last=d.text.lastIndexOf('x');
  const make=()=>({documentChanges:[{textDocument:{uri:d.uri.toString(),version:d.version},edits:[{range:range(first,first+1),newText:'value'},{range:range(last,last+1),newText:'value'}]}]});
  let result=make(); const session={feature:async()=>({result})};
  class WorkspaceEdit { constructor(){this.edits=[];} replace(...a){this.edits.push(a);} }
  const p=provider({WorkspaceEdit,Range:class{constructor(...a){this.args=a;}}},session);
  assert.equal((await p.provideRenameEdits(d,{},'value')).edits.length,2);
  result=make();result.documentChanges[0].textDocument.version--; assert.equal(await p.provideRenameEdits(d,{},'value'),undefined);
  result=make();result.documentChanges[0].textDocument.uri='untitled:other'; assert.equal(await p.provideRenameEdits(d,{},'value'),undefined);
  result=make();result.documentChanges[0].edits[1].range=range(first,first+1); assert.equal(await p.provideRenameEdits(d,{},'value'),undefined);
  result=make();result.documentChanges[0].edits[1].range=range(0,3); assert.equal(await p.provideRenameEdits(d,{},'value'),undefined);
});
