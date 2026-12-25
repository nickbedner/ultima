'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const path = require('node:path');
const { pathToFileURL } = require('node:url');
const { CompilerQueries, response } = require('../client/compiler-queries');
const { provider, register_inlay } = require('../client/compiler-inlay');
const file = path.resolve('main.ult'), uri = pathToFileURL(file).href;
const pos = (line, character) => ({line, character});
const span = (start, end) => ({start, end});
const range = span(pos(0, 4), pos(1, 10));
const text = 'auto x = 1;\r\ncall(😀, 2);\r\n';
const request = {id:1, uri, range, documents:[{uri,version:1,text}]};
const type = {position:pos(0,6),kind:'type',label:': i32',paddingLeft:true,paddingRight:false};
const param = {position:pos(1,9),kind:'parameter',label:'count:',paddingLeft:false,paddingRight:true,tooltip:'Parameter count'};
const packet = (r,result) => ({protocol:'ultima.ide',version:1,id:r.id,status:'ok',result});
const validate = result => response('inlayHint',packet(request,result),request);

test('native inlay hints validate ordered UTF-16 insertion points and defaults', () => {
  assert.deepEqual(validate([type,param]),[type,param]);
  assert.deepEqual(validate([]),[]); assert.equal(validate(null),undefined);
  assert.deepEqual(validate([{position:range.end,kind:'type',label:'i32'}]),[{position:range.end,kind:'type',label:'i32',paddingLeft:false,paddingRight:false}]);
  assert.equal(response('inlayHint',packet(request,[type]),{...request,range:undefined}),undefined);
});
test('native inlay hints reject unsafe payloads, duplicates, surrogate splits and invalid positions', () => {
  for (const bad of [{...type,position:pos(0,3)}, {...param,position:pos(1,11)}, {...param,position:pos(1,6)},
    {...type,position:pos(0,100)}, {...type,position:pos(-1,0)}, {...type,kind:'variable'}, {...type,label:' '},
    {...type,label:'abc\nxyz'}, {...type,label:'abc\u202e'}, {...type,label:'x'.repeat(257)}, {...type,label:[{value:'i32'}]},
    {...type,paddingLeft:'true'}, {...type,tooltip:{kind:'markdown',value:'[run](command:evil)'}},
    {...type,command:'evil'}, {...type,textEdits:[]}, {...type,uri:'file:///other.ult'}]) assert.equal(validate([bad]),undefined);
  assert.equal(validate([type,type]),undefined); assert.equal(validate([param,type]),undefined);
  assert.equal(validate(Array(513).fill(type)),undefined);
  assert.equal(validate({hints:[type]}),undefined);
});
test('native inlay hints negotiate independently, send range without cursor, and honor opt-in', async () => {
  const doc={languageId:'ultima',uri:{scheme:'file',fsPath:file},version:1,getText:()=>text};
  let trusted=true, optIn=true, calls=0, methods=['inlayHint'];
  const vscode={workspace:{get isTrusted(){return trusted;},textDocuments:[doc],getConfiguration:()=>({get:()=>optIn})}};
  const bridge=new CompilerQueries(vscode,{}, {resolveCompiler:()=>path.resolve('Ultima'),identity:()=> 'id',invoke:async (_,flag,input)=>{
    calls++;if(flag==='--ide-capabilities=json') return {protocol:'ultima.ide',version:1,positionEncoding:'utf-16',overlays:true,methods};
    const r=JSON.parse(input);assert.equal(r.method,'inlayHint');assert.equal(r.position,undefined);assert.deepEqual(r.range,range);assert.equal(r.documents[0].text,text);return packet(r,[type,param]);
  }});
  const run=()=>bridge.query('inlayHint',doc,undefined,undefined,undefined,{range});
  assert.deepEqual(await run(),[type,param]);assert.equal(calls,2);
  assert.equal(await bridge.query('inlayHint',doc),undefined);assert.equal(calls,2);
  bridge.reset();methods=['hover'];assert.equal(await run(),undefined);assert.equal(calls,3);
  trusted=false;assert.equal(await run(),undefined);trusted=true;optIn=false;assert.equal(await run(),undefined);assert.equal(calls,3);
});
function fixture() {
  const doc={languageId:'ultima',uri:{scheme:'file'},version:1};
  const settings={types:true,parameters:true};let enabled=true,calls=0,result=[type,param];
  const bridge={generation:0,enabled:()=>enabled,query:async (method,d,p,t,stale,extra)=>{calls++;assert.equal(method,'inlayHint');assert.equal(d,doc);assert.equal(p,undefined);assert.deepEqual(extra.range,range);return typeof result==='function'?result(stale):result;}};
  const session={epoch:0,disposed:false,compilerQueries:bridge};
  const vscode={workspace:{getConfiguration:()=>({get:(k,f)=>settings[k.split('.').pop()]??f})},
    Position:class{constructor(line,character){Object.assign(this,{line,character});}}, InlayHint:class{constructor(position,label,kind){Object.assign(this,{position,label,kind});}},InlayHintKind:{Type:1,Parameter:2}};
  return {doc,settings,bridge,session,vscode,calls:()=>calls,setEnabled:x=>enabled=x,setResult:x=>result=x,run:token=>provider(vscode,session,undefined).provideInlayHints(doc,range,token)};
}
test('inlay provider maps read-only hints and honors independent settings',async()=>{
  const f=fixture();const hints=await f.run();assert.equal(hints.length,2);assert.equal(hints[0].kind,1);assert.equal(hints[1].kind,2);assert.equal(hints[1].tooltip,'Parameter count');assert.equal(hints[0].textEdits,undefined);
  f.settings.types=false;assert.deepEqual((await f.run()).map(h=>h.kind),[2]);
  f.settings.parameters=false;assert.deepEqual(await f.run(),[]);assert.equal(f.calls(),2);
  f.settings.types=true;f.setEnabled(false);assert.deepEqual(await f.run(),[]);assert.equal(f.calls(),2);
});
test('inlay provider rejects late results after edits, config reset, cancellation or missing capability',async()=>{
  const f=fixture();
  for(const change of [()=>f.doc.version++,()=>f.session.epoch++,()=>f.bridge.generation++,()=>f.setEnabled(false)]){
    f.setEnabled(true);f.setResult(stale=>{change();assert.equal(stale(),true);return [type];});assert.deepEqual(await f.run(),[]);
  }
  f.setEnabled(true);f.setResult(undefined);assert.deepEqual(await f.run(),[]);
  const token={isCancellationRequested:false};f.setResult(stale=>{token.isCancellationRequested=true;assert.equal(stale(),true);return [type];});assert.deepEqual(await f.run(token),[]);
});
test('inlay registration is local-only and coalesces changes into refresh events', async()=>{
  const f=fixture(), context={subscriptions:[]};let fired=0,change,config,selector,registered;
  const disposable=()=>({dispose(){}});
  f.vscode.EventEmitter=class{constructor(){this.event=()=>{};}fire(){fired++;}dispose(){}};
  Object.assign(f.vscode.workspace,{onDidOpenTextDocument:disposable,onDidCloseTextDocument:disposable,onDidSaveTextDocument:disposable,onDidGrantWorkspaceTrust:disposable,onDidChangeWorkspaceFolders:disposable,onDidChangeTextDocument:fn=>{change=fn;return disposable();},onDidChangeConfiguration:fn=>{config=fn;return disposable();}});
  f.vscode.languages={registerInlayHintsProvider:(s,p)=>{selector=s;registered=p;return disposable();}};
  register_inlay(f.vscode,context,f.session);
  try {assert.deepEqual(selector,{language:'ultima',scheme:'file'});assert.equal(typeof registered.onDidChangeInlayHints,'function');
    change({document:f.doc});change({document:f.doc});config({affectsConfiguration:k=>k==='ultima.intellisense'});
    await new Promise(r=>setTimeout(r,240));assert.equal(fired,1);
    change({document:{languageId:'javascript'}});await new Promise(r=>setTimeout(r,230));assert.equal(fired,1);
  } finally {for(const d of context.subscriptions)d.dispose();}
});
