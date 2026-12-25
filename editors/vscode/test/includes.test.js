'use strict';
const test=require('node:test');
const assert=require('node:assert/strict');
const fs=require('node:fs/promises');
const os=require('node:os');
const path=require('node:path');
const {pathToFileURL}=require('node:url');
const {analyze,register_assistance}=require('../assistance');
const {include_context,path_candidates,missing_name,header_decl,header_candidates,include_edit}=require('../includes');
const {register_include_fixes}=require('../client/include-fixes');
const {Service}=require('../server/service');
const {Lines}=require('../server/documents');
const at=(s,n=s.length)=>include_context(analyze(s),n);
async function fixture(t) {
  const root=await fs.realpath(await fs.mkdtemp(path.join(os.tmpdir(),'ultima-include-')));
  t.after(()=>fs.rm(root,{recursive:true,force:true}));
  await fs.mkdir(path.join(root,'src')); await fs.mkdir(path.join(root,'lib'));
  const filename=path.join(root,'src','main.ult'), header=path.join(root,'lib','math.hult');
  await fs.writeFile(filename,''); await fs.writeFile(header,'i32 add(i32 x);');
  await fs.writeFile(path.join(root,'lib','map.hult'),''); await fs.writeFile(path.join(root,'lib','main.ult'),'');
  await fs.writeFile(path.join(root,'lib','secret.txt'),''); await fs.mkdir(path.join(root,'lib','more'));
  return {root,filename,header};
}
test('include context handles partial, complete and conditional paths but not comments or function strings',()=>{
  assert.deepEqual(at('include "../lib/ma'),{start:9,end:18,prefix:'../lib/ma',raw:'../lib/ma'});
  assert.equal(at('include "math.hult";',11).raw,'math.hult');
  assert.equal(at('@comptime if (true) { include "x').prefix,'x');
  assert.equal(at('@comptime if (true) {} else { include "y').prefix,'y');
  for(const s of ['// include "x','void f(){ include "x','str s = "include x','include \'x','foo include "x','include "x";']) assert.equal(at(s),null,s);
});
test('trusted path candidates are relative, bounded to workspace, and only headers or directories',async t=>{
  const {root,filename}=await fixture(t);
  const list=async(s,trust=true,roots=[root],cancel=()=>false)=>path_candidates(at(s),filename,roots,trust,cancel);
  const result=await list('include "../lib/ma');
  assert.deepEqual(result.map(s=>s.text),['../lib/map.hult','../lib/math.hult']);
  assert.deepEqual((await list('include "../lib/mo')).map(s=>s.text),['../lib/more/']);
  assert.deepEqual(await list('include "../../'),[]);
  assert.deepEqual(await list('include "../lib/',false),[]);
  assert.deepEqual(await list('include "../lib/',true,[]),[]);
  assert.deepEqual(await list('include "../lib/',true,[root],()=>true),[]);
  assert.deepEqual(await list('include "C:/'),[]);
  assert.deepEqual(await list('include "../lib/\\\\'),[]);
  try {await fs.symlink(path.join(root,'lib'),path.join(root,'src','link'),'junction');} catch(e){if(!['EPERM','EACCES','ENOSYS'].includes(e.code))throw e;}
  assert.deepEqual(await list('include "link/'),[]);
});
test('missing-name suggestions validate exact diagnostic text and declaration eligibility',()=>{
  const d={source:'Ultima',message:'unknown function: add'};
  assert.deepEqual(missing_name(d,'add(1)',0,3),{name:'add',functionOnly:true});
  assert.equal(missing_name(d,'x.add(1)',2,5),null);
  assert.equal(missing_name(d,'x->add(1)',3,6),null);
  assert.equal(missing_name(d,'add(1)',0,6),null);
  assert.equal(missing_name({...d,source:'Other'},'add',0,3),null);
  assert.equal(header_decl(analyze('i32 add(i32 x);'),'add',true),true);
  assert.equal(header_decl(analyze('internal i32 add(i32 x){}'),'add',true),false);
  assert.equal(header_decl(analyze('@comptime if (true) { i32 add(i32 x); }'),'add',true),false);
  assert.equal(header_decl(analyze('struct S alias Alias {}'),'Alias',false),true);
  assert.equal(header_decl(analyze('struct S { i32 add; }'),'add',false),false);
});
test('header suggestions recheck declarations, reject duplicates and preserve original source',async t=>{
  const {root,filename,header}=await fixture(t);
  const e={name:'add',kind:12,location:{uri:pathToFileURL(header).href}};
  const query=async(source='i32 main(){return add(1);}',entries=[e],headers=[])=>header_candidates({a:analyze(source),filename,roots:[root],entries,headers,name:'add',functionOnly:true,cancelled:()=>false,read:async f=>analyze(await fs.readFile(f,'utf8'))});
  assert.deepEqual(await query(),[{file:header,relative:'../lib/math.hult'}]);
  assert.deepEqual(await query('include "../lib/math.hult"; i32 main(){return add(1);}'),[]);
  assert.deepEqual(await query(undefined,[{...e,containerName:'S'}]),[]);
  assert.deepEqual(await query(undefined,[e],[{filename:header,symbols:[{name:'add'}]}]),[]);
  await fs.writeFile(header,'i32 other();');assert.deepEqual(await query(),[]);
  await fs.writeFile(header,'include "../src/main.ult"; i32 add(i32 x);');assert.deepEqual(await query(),[]);
  assert.deepEqual(include_edit('\ufeff/// Doc\r\ni32 f();','../lib/math.hult'),{offset:1,text:'include "../lib/math.hult";\r\n'});
});
test('standalone LSP returns exact include replacement range, including existing suffix',async t=>{
  const {root,filename}=await fixture(t);
  const messages=[]; const service=new Service(m=>messages.push(m),()=>{});let id=0;
  const req=async(method,params)=>{const n=++id;await service.receive({jsonrpc:'2.0',id:n,method,params});const m=messages.find(m=>m.id===n);assert.ok(!m.error,JSON.stringify(m.error));return m.result;};
  const uri=pathToFileURL(filename).href;
  await req('initialize',{capabilities:{},workspaceFolders:[{uri:pathToFileURL(root).href}],initializationOptions:{trustedIncludes:true}});
  const source='include "../lib/maOLD";';
  await service.receive({jsonrpc:'2.0',method:'textDocument/didOpen',params:{textDocument:{uri,text:source,version:1,languageId:'ultima'}}});
  const r=await req('textDocument/completion',{textDocument:{uri},position:new Lines(source).position(source.indexOf('OLD'))});
  assert.deepEqual(r.map(s=>s.label),['../lib/map.hult','../lib/math.hult']);
  assert.equal(r[0].kind,17); assert.deepEqual(r[0].textEdit.range,{start:{line:0,character:9},end:{line:0,character:21}});
});
test('editor include Quick Fix revalidates tickets, checks diagnostic and writes only one include',async t=>{
  const {root,filename,header}=await fixture(t); let provider,run,edits=0,warnings=0,trust=true;
  let text='i32 main(){return add(1);}',version=1;
  const uri=f=>({scheme:'file',fsPath:f,toString:()=>pathToFileURL(f).href});
  const range={start:text.indexOf('add'),end:text.indexOf('add')+3,intersection:()=>true,isEqual:r=>r===range};
  const d={source:'Ultima',message:'unknown function: add',range}; let reported=[d];
  const doc={uri:uri(filename),languageId:'ultima',get version(){return version;},getText:()=>text,offsetAt:x=>x,positionAt:x=>x};
  const vscode={workspace:{get isTrusted(){return trust;},textDocuments:[doc],getWorkspaceFolder:()=>({uri:uri(root)}),applyEdit:async e=>{edits++;text=e.value+text;version++;return true;}},
    Uri:{file:uri},CodeActionKind:{QuickFix:'quickfix'},CodeAction:class{constructor(title){this.title=title;}},WorkspaceEdit:class{insert(u,p,v){assert.equal(p,0);this.value=v;}},
    languages:{registerCodeActionsProvider:(_,p)=>{provider=p;return{};},getDiagnostics:()=>reported},commands:{registerCommand:(_,f)=>{run=f;return{};}},window:{showWarningMessage:()=>warnings++}};
  const session={workspaceSymbols:async()=>({result:[{name:'add',kind:12,location:{uri:uri(header).toString()}}]})};
  register_include_fixes(vscode,{subscriptions:[]},session);
  const actions=()=>provider.provideCodeActions(doc,range,{diagnostics:[d]},{});
  let a=await actions();assert.equal(a.length,1);assert.match(a[0].title,/math.hult/);
  reported=[];await run(a[0].command.arguments[0]);assert.equal(edits,0);assert.equal(warnings,1);
  reported=[d];a=await actions();await fs.writeFile(header,'i32 other();');await run(a[0].command.arguments[0]);assert.equal(edits,0);
  await fs.writeFile(header,'i32 add(i32 x);');a=await actions();await run(a[0].command.arguments[0]);assert.equal(edits,1);assert.match(text,/^include "\.\.\/lib\/math.hult";\n/);
  trust=false;assert.deepEqual(await actions(),[]);
});
