'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const path = require('node:path');
const { pathToFileURL } = require('node:url');
const { CompilerQueries, response } = require('../client/compiler-queries');
const { registerFixes, toDiagnostic } = require('../client/compiler-diagnostics');
const uri = pathToFileURL(path.resolve('main.ult')).href, header = pathToFileURL(path.resolve('header.hult')).href;
const range = (a,b) => ({start:{line:0,character:a},end:{line:0,character:b}});
const request = {id:1,uri,documents:[{uri,version:1,text:'i32 x; // 😀'},{uri:header,version:1,text:'i32 x;'}]};
const item = {range:range(4,5),severity:'warning',message:'Example',code:'U1',relatedInformation:[{uri:header,range:range(4,5),message:'Declared here'}],fixes:[{title:'Replace x',edits:[{range:range(4,5),newText:'value'}]}]};
const packet = (r,result) => ({protocol:'ultima.ide',version:1,id:r.id,status:'ok',result});
const validate = result => response('diagnostics',packet(request,result),request);

test('native diagnostics validate codes, related overlay locations, fixes and clean results', () => {
  assert.deepEqual(validate([item]),[item]);
  assert.deepEqual(validate([]),[]); assert.equal(validate(null),undefined);
  for (const severity of ['error','warning','information','hint']) assert.equal(validate([{...item,severity}])[0].severity,severity);
});
test('native diagnostics reject malformed ranges, unsafe edits and unknown related files', () => {
  const edit = item.fixes[0].edits[0];
  for (const bad of [{...item,range:range(0,100)}, {...item,range:range(10,11)}, {...item,severity:'fatal'},
    {...item,relatedInformation:[{...item.relatedInformation[0],uri:'file:///closed.hult'}]},
    {...item,fixes:[{title:'bad',command:'evil',edits:[edit]}]},
    {...item,fixes:[{title:'bad',edits:[{...edit,uri:header}]}]},
    {...item,fixes:[{title:'bad',edits:[edit,edit]}]},
    {...item,fixes:[{title:'bad',edits:[{range:range(4,5),newText:'x'}]}]}]) assert.equal(validate([bad]),undefined);
});
test('compiler diagnostics negotiate without a cursor and preserve old compiler fallback', async () => {
  const doc = {languageId:'ultima',uri:{scheme:'file',fsPath:path.resolve('main.ult')},version:1,getText:()=>request.documents[0].text};
  const vscode = {workspace:{isTrusted:true,textDocuments:[doc],getConfiguration:()=>({get:()=>true})}};
  let calls=0, methods=['diagnostics'];
  const bridge = new CompilerQueries(vscode,{}, {resolveCompiler:()=>path.resolve('Ultima'),identity:()=> 'id',invoke:async (_,flag,input)=>{
    calls++; if(flag==='--ide-capabilities=json') return {protocol:'ultima.ide',version:1,positionEncoding:'utf-16',overlays:true,methods};
    const r=JSON.parse(input); assert.equal(r.method,'diagnostics'); assert.equal(r.position,undefined); return packet(r,[{...item,relatedInformation:[]}]);
  }});
  assert.equal((await bridge.query('diagnostics',doc))[0].code,'U1'); assert.equal(calls,2);
  bridge.reset(); methods=[]; assert.equal(await bridge.query('diagnostics',doc),undefined); assert.equal(calls,3);
});
function fixture() {
  const doc={uri:{toString:()=>uri},version:1}, state={}, states=new Map([[uri,state]]), context={subscriptions:[]};
  let provider, command, warnings=0, applied=[], result=[item], valid=true;
  class Range {constructor(a,b,c,d){this.start={line:a,character:b};this.end={line:c,character:d};} intersection(){return this;}}
  const editor={document:doc,edit:async fn=>{fn({replace:(r,t)=>applied.push(t)});return true;}};
  const vscode={Range,Diagnostic:class{constructor(range,message,severity){Object.assign(this,{range,message,severity});}},DiagnosticSeverity:{Warning:1},
    DiagnosticRelatedInformation:class{constructor(location,message){Object.assign(this,{location,message});}},Location:class{constructor(uri,range){Object.assign(this,{uri,range});}},Uri:{parse:u=>u},
    CodeAction:class{constructor(title,kind){Object.assign(this,{title,kind});}},CodeActionKind:{QuickFix:'quickfix'},
    window:{activeTextEditor:editor,showWarningMessage:()=>warnings++},languages:{registerCodeActionsProvider:(_,p)=>{provider=p;return {dispose(){}};}},
    commands:{registerCommand:(_,c)=>{command=c;return {dispose(){}};}}};
  const record={items:[item],diagnostics:[toDiagnostic(vscode,item)]};state.native=record;
  const bridge={query:async()=>result};
  registerFixes(vscode,context,bridge,states,()=>valid);
  return {doc,record,actions:()=>provider.provideCodeActions(doc,range(4,5),{}),command:id=>command(id),applied,warnings:()=>warnings,setResult:r=>result=r,invalidate:()=>valid=false};
}
test('Quick Fix uses opaque one-use tickets and freshly confirmed compiler edits',async()=>{
  const f=fixture(); assert.equal(f.record.diagnostics[0].code,'U1'); assert.equal(f.record.diagnostics[0].relatedInformation.length,1);
  const action=f.actions()[0]; assert.equal(action.edit,undefined); assert.equal(action.title,'Replace x');
  await f.command(action.command.arguments[0]); assert.deepEqual(f.applied,['value']);
  await f.command(action.command.arguments[0]); assert.equal(f.warnings(),1);
});
test('Quick Fix refuses stale editor or changed compiler response',async()=>{
  const f=fixture(); const a=f.actions()[0]; f.setResult([{...item,message:'Changed'}]);
  await f.command(a.command.arguments[0]); assert.deepEqual(f.applied,[]);
  const b=f.actions()[0]; f.invalidate(); await f.command(b.command.arguments[0]); assert.deepEqual(f.applied,[]); assert.equal(f.warnings(),2); assert.deepEqual(f.actions(),[]);
});

test('checker publishes native diagnostics, clears them and discards canceled native checks', async () => {
  const {create_checker}=require('../checker');
  const doc={languageId:'ultima',uri:{scheme:'file',fsPath:path.resolve('main.ult'),toString:()=>uri},version:1,getText:()=>request.documents[0].text};
  const context={extensionPath:__dirname,subscriptions:[]};
  let change, latest, calls=0, result=[{...item,relatedInformation:[]}], release, pendingToken;
  const disposable=()=>({dispose(){}});
  const vscode={workspace:{isTrusted:true,workspaceFolders:[],textDocuments:[doc],getConfiguration:()=>({get:(k,f)=>k==='compilerPath'?process.execPath:k==='debounceMs'?0:f}),
    onDidOpenTextDocument:disposable,onDidChangeTextDocument:fn=>{change=fn;return disposable();},onDidSaveTextDocument:disposable,onDidCloseTextDocument:disposable,onDidChangeConfiguration:disposable},
    languages:{createDiagnosticCollection:()=>({set:(_,d)=>{latest=d;},delete(){latest=null;},dispose(){}})},
    window:{createOutputChannel:()=>({appendLine(){},dispose(){}})},commands:{registerCommand:disposable},
    Range:class{},Diagnostic:class{constructor(range,message,severity){Object.assign(this,{range,message,severity});}},DiagnosticSeverity:{Warning:1}};
  const bridge={enabled:()=>true,generation:0,query:async (_,d,p,token)=>{calls++;if(calls===2){pendingToken=token;return new Promise(r=>{release=r;});}return result;}};
  const until=async predicate=>{for(let i=0;i<100;i++){if(predicate())return;await new Promise(r=>setTimeout(r,10));}throw Error('checker timeout');};
  create_checker(vscode,context,bridge);
  try {
    await until(()=>latest?.length===1); assert.equal(latest[0].code,'U1');
    doc.version++;change({document:doc});await until(()=>release);
    result=[];doc.version++;change({document:doc});assert.equal(pendingToken.isCancellationRequested,true);
    await until(()=>latest?.length===0);release([item]);await new Promise(r=>setTimeout(r,20));assert.deepEqual(latest,[]);
  } finally {for(const d of context.subscriptions)d.dispose();}
});

test('native dead-code and deprecated tags are bounded, optional and mapped to VS Code',()=>{
  const tags=['unnecessary','deprecated'];
  assert.deepEqual(validate([{...item,tags}])[0].tags,tags);
  for(const invalid of [['unnecessary','unnecessary'],['unknown'],null,'unnecessary',[1]]) assert.equal(validate([{...item,tags:invalid}]),undefined);
  const vscode={Range:class{},Diagnostic:class{},DiagnosticSeverity:{Warning:1},DiagnosticTag:{Unnecessary:1,Deprecated:2}};
  assert.deepEqual(toDiagnostic(vscode,{...item,tags,relatedInformation:[]}).tags,[1,2]);
  assert.equal(toDiagnostic(vscode,{...item,relatedInformation:[]}).tags,undefined);
});
