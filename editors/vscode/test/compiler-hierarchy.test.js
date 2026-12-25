'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const path = require('node:path');
const { pathToFileURL } = require('node:url');
const { CompilerQueries, response } = require('../client/compiler-queries');
const { providers, register_hierarchy, METHODS } = require('../client/compiler-hierarchy');
const uri = pathToFileURL(path.resolve('main.ult')).href, header = pathToFileURL(path.resolve('math.hult')).href;
const pos = (line, character) => ({line, character});
const range = (line, a, b) => ({start:pos(line,a),end:pos(line,b)});
const rootText = 'void tick(){ work(); work(); }\r\nstruct Base {}\r\nalias Base Thing;\r\n';
const headerText = 'void work(){ tick(); }\r\n';
const documents = [{uri,version:1,text:rootText},{uri:header,version:2,text:headerText}];
const tick = {uri,name:'tick',kind:12,detail:'void tick()',range:range(0,0,30),selectionRange:range(0,5,9)};
const work = {uri:header,name:'work',kind:12,detail:'void work()',range:range(0,0,22),selectionRange:range(0,5,9)};
const base = {uri,name:'Base',kind:23,detail:'',range:range(1,0,14),selectionRange:range(1,7,11)};
const alias = {uri,name:'Thing',kind:5,detail:'alias Base',range:range(2,0,17),selectionRange:range(2,11,16)};
const outgoing = [{to:work,fromRanges:[range(0,13,17),range(0,21,25)]}];
const incoming = [{from:work,fromRanges:[range(0,13,17)]}];
const packet = (r,result) => ({protocol:'ultima.ide',version:1,id:r.id,status:'ok',result});
function validate(method,result,item) { const r={id:1,uri,documents,position:pos(0,5),item};return response(method,packet(r,result),r); }
test('hierarchy prepare validates declaration snapshots, kinds and full identifier ranges',()=>{
  assert.deepEqual(validate(METHODS[0],[tick,work]),[tick,work]);
  assert.deepEqual(validate(METHODS[1],[base,alias]),[base,alias]);
  assert.deepEqual(validate(METHODS[0],[]),[]);
  assert.equal(validate(METHODS[0],null),null);
  for(const bad of [{...tick,uri:'https://example.com/a.ult'}, {...tick,uri:pathToFileURL(path.resolve('closed.ult')).href},
    {...tick,kind:23},{...tick,selectionRange:range(0,5,8)},{...tick,range:range(0,10,30)}, {...tick,range:range(0,0,100)},
    {...tick,name:'other'},{...tick,detail:'bad\u202e'},{...tick,data:{id:1}},{...tick,command:'evil'}]) assert.equal(validate(METHODS[0],[bad]),undefined);
  assert.equal(validate(METHODS[0],[tick,tick]),undefined);
  assert.equal(validate(METHODS[1],[tick]),undefined);
  assert.equal(validate(METHODS[0],Array(129).fill(tick)),undefined);
});
test('incoming and outgoing call sites must be inside the correct caller snapshot',()=>{
  assert.deepEqual(validate(METHODS[2],incoming,tick),incoming);
  assert.deepEqual(validate(METHODS[3],outgoing,tick),outgoing);
  assert.deepEqual(validate(METHODS[3],[{to:tick,fromRanges:[range(0,13,17)]}],tick),[{to:tick,fromRanges:[range(0,13,17)]}]);
  for(const bad of [{to:work,fromRanges:[range(1,0,4)]},{to:work,fromRanges:[range(0,29,31)]},{to:work,fromRanges:[]},
    {to:work,fromRanges:[range(0,21,25),range(0,13,17)]},{to:work,fromRanges:[range(0,13,17),range(0,16,18)]},
    {to:work,fromRanges:[range(0,13,13)]},{to:work,fromRanges:[range(0,13,17)],extra:true}]) assert.equal(validate(METHODS[3],[bad],tick),undefined);
  assert.equal(validate(METHODS[2],[{from:work,fromRanges:[range(0,21,25)]}],tick),undefined);
  assert.equal(validate(METHODS[3],outgoing,undefined),undefined);
  assert.equal(validate(METHODS[3],outgoing,{...tick,name:'wrong'}),undefined);
});
test('type hierarchy permits explicit named declaration relationships but no self edges',()=>{
  assert.deepEqual(validate(METHODS[4],[base],alias),[base]);
  assert.deepEqual(validate(METHODS[5],[alias],base),[alias]);
  assert.equal(validate(METHODS[4],[alias],alias),undefined);
  assert.equal(validate(METHODS[5],[work],base),undefined);
});
test('hierarchy negotiation requires matching prepare and sends original root plus validated node',async()=>{
  const docs=documents.map(d=>({languageId:'ultima',uri:{scheme:'file',fsPath:require('node:url').fileURLToPath(d.uri)},version:d.version,getText:()=>d.text}));
  let calls=[],methods=[METHODS[0],METHODS[2],METHODS[3],METHODS[5]],trusted=true;
  const vscode={workspace:{get isTrusted(){return trusted;},textDocuments:docs,getConfiguration:()=>({get:()=>true})}};
  const bridge=new CompilerQueries(vscode,{}, {resolveCompiler:()=>path.resolve('Ultima'),identity:()=> 'id',invoke:async (_,flag,input)=>{
    calls.push(flag);if(flag==='--ide-capabilities=json')return {protocol:'ultima.ide',version:1,positionEncoding:'utf-16',overlays:true,methods};
    const r=JSON.parse(input);assert.equal(r.uri,uri);assert.deepEqual(r.documents,documents);
    if(r.method===METHODS[0]) {assert.deepEqual(r.position,pos(0,5));assert.equal(r.item,undefined);return packet(r,[tick]);}
    assert.equal(r.position,undefined);assert.deepEqual(r.item,tick);return packet(r,outgoing);
  }});
  assert.deepEqual(await bridge.query(METHODS[0],docs[0],pos(0,5)),[tick]);
  assert.deepEqual(await bridge.query(METHODS[3],docs[0],undefined,undefined,undefined,{item:tick}),outgoing);
  assert.equal(await bridge.query(METHODS[3],docs[0],undefined,undefined,undefined,{item:{...tick,name:'wrong'}}),undefined);
  assert.equal(await bridge.query(METHODS[5],docs[0],undefined,undefined,undefined,{item:base}),undefined);
  assert.equal(calls.length,3);trusted=false;assert.equal(await bridge.query(METHODS[0],docs[0],pos(0,5)),undefined);assert.equal(calls.length,3);
});
function fixture(){
  const doc={languageId:'ultima',uri:{scheme:'file'},version:1};let enabled=true,calls=[],override;
  const bridge={generation:0,enabled:()=>enabled,query:async(m,d,p,t,stale,extra)=>{calls.push({m,d,p,extra});assert.equal(d,doc);if(override)return override(stale);return [[tick],[base],incoming,outgoing,[base],[alias]][METHODS.indexOf(m)];}};
  const session={epoch:0,disposed:false,compilerQueries:bridge};
  class Item{constructor(kind,name,detail,uri,range,selectionRange){Object.assign(this,{kind,name,detail,uri,range,selectionRange});}}
  const registrations=[];
  const vscode={workspace:{textDocuments:[doc]},Uri:{parse:s=>s},Range:class{constructor(...args){this.args=args;}},CallHierarchyItem:Item,TypeHierarchyItem:Item,
    CallHierarchyIncomingCall:class{constructor(from,fromRanges){Object.assign(this,{from,fromRanges});}},CallHierarchyOutgoingCall:class{constructor(to,fromRanges){Object.assign(this,{to,fromRanges});}},
    languages:{registerCallHierarchyProvider:(s,p)=>{registrations.push([s,p]);return {};},registerTypeHierarchyProvider:(s,p)=>{registrations.push([s,p]);return {};}}};
  return {doc,bridge,session,vscode,calls,registrations,...providers(vscode,session),disable:()=>enabled=false,override:f=>override=f};
}
test('provider maps VS Code kinds and edges and keeps root across multi-hop expansion',async()=>{
  const f=fixture(), [node]=await f.call.prepareCallHierarchy(f.doc,pos(0,5));assert.equal(node.kind,11);
  const [edge]=await f.call.provideCallHierarchyOutgoingCalls(node);assert.equal(edge.to.uri,header);assert.equal(edge.fromRanges.length,2);
  await f.call.provideCallHierarchyIncomingCalls(edge.to);assert.deepEqual(f.calls[2].extra.item,work);assert.equal(f.calls[2].d,f.doc);
  const [type]=await f.type.prepareTypeHierarchy(f.doc,pos(1,7));assert.equal(type.kind,22);
  const [sub]=await f.type.provideTypeHierarchySubtypes(type);assert.equal(sub.name,'Thing');
  assert.equal((await f.type.provideTypeHierarchySupertypes(sub))[0].name,'Base');
  assert.deepEqual(await f.type.provideTypeHierarchySubtypes(node),[]);
  const context={subscriptions:[]};register_hierarchy(f.vscode,context,f.session);assert.equal(context.subscriptions.length,2);assert.deepEqual(f.registrations[0][0],{language:'ultima',scheme:'file'});
});
test('provider refuses stale anchors, cancellation and unavailable compiler results',async()=>{
  const f=fixture(), [node]=await f.call.prepareCallHierarchy(f.doc,pos(0,5));
  assert.deepEqual(await f.call.provideCallHierarchyOutgoingCalls({...node}),[]);
  assert.deepEqual(await f.call.provideCallHierarchyOutgoingCalls(node,{isCancellationRequested:true}),[]);
  f.session.epoch++;assert.deepEqual(await f.call.provideCallHierarchyOutgoingCalls(node),[]);assert.equal(f.calls.length,1);
  const [fresh]=await f.call.prepareCallHierarchy(f.doc,pos(0,5));
  f.override(stale=>{f.doc.version++;assert.equal(stale(),true);return outgoing;});assert.deepEqual(await f.call.provideCallHierarchyOutgoingCalls(fresh),[]);
  f.override(()=>undefined);assert.deepEqual(await f.call.prepareCallHierarchy(f.doc,pos(0,5)),[]);
  f.disable();assert.deepEqual(await f.call.prepareCallHierarchy(f.doc,pos(0,5)),[]);assert.equal(f.calls.length,4);
});
