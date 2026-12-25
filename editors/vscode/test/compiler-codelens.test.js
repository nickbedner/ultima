'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const path = require('node:path');
const { pathToFileURL } = require('node:url');
const { CompilerQueries, response } = require('../client/compiler-queries');
const { COMMAND, provider, register_codelens } = require('../client/compiler-codelens');
const file = path.resolve('main.ult'), headerFile = path.resolve('work.hult');
const uri = pathToFileURL(file).href, header = pathToFileURL(headerFile).href;
const pos = (line, character) => ({line, character});
const span = (line, a, b) => ({start:pos(line,a),end:pos(line,b)});
const text = 'i32 tick() { tick(); }\r\ni32 main() { tick(); }\r\n';
const headerText = 'i32 work() { tick(); }\n';
const documents = [{uri,version:1,text},{uri:header,version:1,text:headerText}];
const request = {id:1,uri,documents};
const anchor = span(0,4,8);
const references = {range:anchor,kind:'references',locations:[{uri,range:span(0,13,17)},{uri,range:span(1,13,17)},{uri:header,range:span(0,13,17)}]};
const callers = {range:anchor,kind:'callers',locations:[{uri,range:anchor},{uri,range:span(1,4,8)},{uri:header,range:span(0,4,8)}]};
const packet = (r,result) => ({protocol:'ultima.ide',version:1,id:r.id,status:'ok',result});
const validate = result => response('codeLens',packet(request,result),request);
test('CodeLens validates references and distinct callers, including recursive callers and zero counts',()=>{
  assert.deepEqual(validate([references,callers]),[references,callers]);
  assert.deepEqual(validate([{...references,locations:[]}]),[{...references,locations:[]}]);
  assert.deepEqual(validate([]),[]);assert.equal(validate(null),undefined);
  assert.equal(response('codeLens',packet(request,[]),{...request,uri:'file:///missing.ult'}),undefined);
});
test('CodeLens rejects malformed, duplicate, unsafe or out-of-snapshot navigation targets',()=>{
  for(const bad of [{...references,kind:'unknown'},{...references,count:7},{...references,title:'click'},
    {...references,command:'evil'},{...references,range:span(0,5,8)},{...references,range:span(0,4,40)},
    {...references,locations:[{uri,range:anchor}]},{...references,locations:[{uri,range:span(1,4,8)}]},
    {...references,locations:[{uri:'file:///missing.ult',range:anchor}]},
    {...references,locations:[{uri:'https://example.org/main.ult',range:anchor}]},
    {...references,locations:[{...references.locations[0],command:'evil'}]},
    {...references,locations:[references.locations[0],references.locations[0]]},
    {...references,locations:Array(513).fill(references.locations[0])}]) assert.equal(validate([bad]),undefined);
  assert.equal(validate([references,references]),undefined);assert.equal(validate(Array(513).fill(references)),undefined);
  assert.equal(validate([null]),undefined);assert.equal(validate({lenses:[]}),undefined);
});
test('CodeLens independently negotiates a cursor-free native method and honors trust',async()=>{
  const docs=documents.map(d=>({languageId:'ultima',uri:{scheme:'file',fsPath:require('node:url').fileURLToPath(d.uri)},version:d.version,getText:()=>d.text}));
  let trusted=true, enabled=true, methods=['codeLens'], calls=0;
  const vscode={workspace:{get isTrusted(){return trusted;},textDocuments:docs,getConfiguration:()=>({get:()=>enabled})}};
  const bridge=new CompilerQueries(vscode,{}, {resolveCompiler:()=>path.resolve('Ultima'),identity:()=> 'id',invoke:async(_,flag,input)=>{
    calls++;if(flag==='--ide-capabilities=json') return {protocol:'ultima.ide',version:1,positionEncoding:'utf-16',overlays:true,methods};
    const r=JSON.parse(input);assert.equal(r.method,'codeLens');assert.equal(r.position,undefined);assert.equal(r.range,undefined);assert.deepEqual(r.documents,documents);return packet(r,[references,callers]);
  }});
  const run=()=>bridge.query('codeLens',docs[0]);
  assert.deepEqual(await run(),[references,callers]);assert.equal(calls,2);
  bridge.reset();methods=['hover'];assert.equal(await run(),undefined);assert.equal(calls,3);
  trusted=false;assert.equal(await run(),undefined);trusted=true;enabled=false;assert.equal(await run(),undefined);assert.equal(calls,3);
});
function fixture(){
  const doc={languageId:'ultima',uri:{scheme:'file'},version:1};let enabled=true,result=[references,callers],queries=0;
  const settings={references:true,callers:true}, commands=[], messages=[];
  const bridge={generation:0,enabled:()=>enabled,query:async(m,d,p,t,stale)=>{queries++;assert.equal(m,'codeLens');assert.equal(d,doc);assert.equal(p,undefined);return typeof result==='function'?result(stale):result;}};
  const session={epoch:0,disposed:false,compilerQueries:bridge};
  const vscode={workspace:{textDocuments:[doc],getConfiguration:()=>({get:(k,f)=>settings[k.split('.').pop()]??f})},
    Range:class{constructor(...args){this.args=args;}},Position:class{constructor(line,character){Object.assign(this,{line,character});}},
    Location:class{constructor(uri,range){Object.assign(this,{uri,range});}},CodeLens:class{constructor(range,command){Object.assign(this,{range,command});}},
    Uri:{parse:s=>s},commands:{executeCommand:async(...args)=>commands.push(args)},window:{showInformationMessage:async s=>messages.push(s)}};
  return {doc,settings,bridge,session,vscode,commands,messages,setEnabled:v=>enabled=v,setResult:v=>result=v,queries:()=>queries,p:provider(vscode,session,undefined)};
}
test('CodeLens derives scoped titles, supports visibility settings and opens fresh Peek locations only',async()=>{
  const f=fixture(), lenses=await f.p.provideCodeLenses(f.doc);
  assert.deepEqual(lenses.map(l=>l.command.title),['3 references (open files)','3 callers (open files)']);
  assert.equal(lenses[0].command.command,COMMAND);assert.deepEqual(lenses[0].range.args,[0,4,0,8]);
  f.setResult([{...references,locations:[references.locations[2]]},callers]);
  await f.p.open(...lenses[0].command.arguments);assert.equal(f.queries(),2);assert.equal(f.commands.length,1);
  assert.equal(f.commands[0][0],'editor.action.peekLocations');assert.equal(f.commands[0][3].length,1);assert.equal(f.commands[0][3][0].uri,header);
  f.settings.references=false;await f.p.open(...lenses[0].command.arguments);assert.equal(f.queries(),2);
  assert.deepEqual((await f.p.provideCodeLenses(f.doc)).map(l=>l.command.title),['3 callers (open files)']);
  f.settings.callers=false;assert.deepEqual(await f.p.provideCodeLenses(f.doc),[]);assert.equal(f.queries(),3);
});
test('CodeLens rejects stale clicks and in-flight results, handles zero results and expires batches',async()=>{
  const f=fixture();let [lens]=await f.p.provideCodeLenses(f.doc);f.session.epoch++;
  await f.p.open(...lens.command.arguments);assert.equal(f.queries(),1);
  [lens]=await f.p.provideCodeLenses(f.doc);f.setResult(stale=>{f.p.clear();assert.equal(stale(),true);return [references];});
  await f.p.open(...lens.command.arguments);assert.equal(f.commands.length,0);
  assert.deepEqual(await f.p.provideCodeLenses(f.doc),[]);
  f.setResult([{...references,locations:[]}]);[lens]=await f.p.provideCodeLenses(f.doc);assert.equal(lens.command.title,'0 references (open files)');
  await f.p.open(...lens.command.arguments);assert.equal(f.messages.length,1);assert.equal(f.commands.length,0);
  for(let i=0;i<16;i++)await f.p.provideCodeLenses(f.doc);
  const before=f.queries();await f.p.open(...lens.command.arguments);await f.p.open('unknown',0);assert.equal(f.queries(),before);
  f.setEnabled(false);assert.deepEqual(await f.p.provideCodeLenses(f.doc),[]);
  f.setEnabled(true);assert.deepEqual(await f.p.provideCodeLenses(f.doc,{isCancellationRequested:true}),[]);
  f.setResult(undefined);assert.deepEqual(await f.p.provideCodeLenses(f.doc),[]);
});
test('CodeLens registration scopes documents, owns the click command and debounces refreshes',async()=>{
  const f=fixture(), context={subscriptions:[]};let fired=0,change,registered,selector,command;
  const disposable=()=>({dispose(){}});
  f.vscode.EventEmitter=class{constructor(){this.event=()=>{};}fire(){fired++;}dispose(){}};
  Object.assign(f.vscode.workspace,{onDidOpenTextDocument:disposable,onDidCloseTextDocument:disposable,onDidSaveTextDocument:disposable,onDidGrantWorkspaceTrust:disposable,onDidChangeWorkspaceFolders:disposable,onDidChangeTextDocument:fn=>{change=fn;return disposable();},onDidChangeConfiguration:disposable});
  f.vscode.commands.registerCommand=(name,fn)=>{assert.equal(name,COMMAND);command=fn;return disposable();};
  f.vscode.languages={registerCodeLensProvider:(s,p)=>{selector=s;registered=p;return disposable();}};
  register_codelens(f.vscode,context,f.session);
  try{assert.deepEqual(selector,{language:'ultima',scheme:'file'});assert.equal(typeof registered.onDidChangeCodeLenses,'function');
    const [lens]=await registered.provideCodeLenses(f.doc);change({document:f.doc});change({document:f.doc});await command(...lens.command.arguments);assert.equal(f.queries(),1);
    await new Promise(r=>setTimeout(r,300));assert.equal(fired,1);
    change({document:{languageId:'javascript'}});await new Promise(r=>setTimeout(r,280));assert.equal(fired,1);
  }finally{for(const d of context.subscriptions)d.dispose();}
});
