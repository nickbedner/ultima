'use strict';
const test=require('node:test');
const assert=require('node:assert/strict');
const fs=require('node:fs');
const os=require('node:os');
const path=require('node:path');
const {spawnSync}=require('node:child_process');
const {levels,find_tool,plan,inspect,create_store,register_inspection}=require('../code-inspection');
const {run_process}=require('../testing');
function fixture(t){
  const root=fs.mkdtempSync(path.join(os.tmpdir(),'ultima-inspect-test-'));
  t.after(()=>fs.rmSync(root,{recursive:true,force:true}));
  const active=path.join(root,'code.ult'),dir=path.join(root,'private');fs.writeFileSync(active,'');fs.mkdirSync(dir);
  return {root,active,dir,compiler:process.execPath,tool:process.execPath,platform:process.platform};
}
const ok=(stdout='')=>({kind:'exit',code:0,stdout,stderr:'',output:''});
function emit(args,mode='assembly'){fs.writeFileSync(args[args.indexOf('-o')+1],mode==='ir'?Buffer.from('4243c0de','hex'):'object fixture');}
test('inspection plan supports only documented compiler modes and isolates outputs',t=>{
  const f=fixture(t);assert.equal(levels('assembly').length,7);assert.deepEqual(levels('ir'),['O2','O3']);
  const a=plan(f,'assembly','O0',f.dir);assert.deepEqual(a.compilerArgs,['-c','-O0','--no-token-dump','-o',a.artifact,f.active]);assert.deepEqual(a.toolArgs,['-d',path.basename(a.artifact)]);
  const b=plan(f,'ir','O3',f.dir);assert(b.compilerArgs.includes('--lto'));assert.deepEqual(b.toolArgs,['-o','-','unit.bc']);assert.throws(()=>plan(f,'ir','O0',f.dir),/Unsupported/);
  assert.equal(find_tool('assembly',process.execPath,f,{}),process.execPath);assert.equal(find_tool('ir','missing-tool',f,{}),null);
  assert.throws(()=>plan({...f,active:path.join(f.root,'missing.ult')},'assembly','O0',f.dir),/saved/);
});
test('two levels use independent native artifacts and render exact output',async t=>{
  const f=fixture(t),calls=[];
  const r=await inspect(f,'assembly',['O0','O3'],f.dir,null,{execute:async(exe,args,cwd)=>{
    calls.push([args,cwd]);if(args.includes('-c')){emit(args);return ok();}assert(fs.existsSync(path.join(cwd,args[1])));return ok('assembly '+path.basename(cwd)+'\r\n');
  }});assert.deepEqual(r,[{level:'O0',text:'assembly O0\n'},{level:'O3',text:'assembly O3\n'}]);assert.equal(calls.length,4);assert.notEqual(calls[0][1],calls[2][1]);
});
test('IR requires bitcode magic and rejects invalid artifacts before decoding',async t=>{
  const f=fixture(t);let calls=0;
  const r=await inspect(f,'ir',['O2'],f.dir,null,{execute:async(_,args)=>{calls++;if(args.includes('-c')){emit(args,'ir');return ok();}return ok('define i32 @f() { ret i32 0 }\n');}});
  assert.equal(calls,2);assert(r[0].text.startsWith('define'));
  await assert.rejects(inspect(f,'ir',['O3'],f.dir,null,{execute:async(_,args)=>{assert(args.includes('-c'));emit(args);return ok();}}),/bitcode/);
});
test('failed, truncated, canceled or stale outputs never reach publication',async t=>{
  const f=fixture(t);let calls=0;
  await assert.rejects(inspect(f,'assembly',['O0'],f.dir,null,{execute:async()=>{calls++;return {kind:'exit',code:1};}}),/Compilation exited/);assert.equal(calls,1);
  await assert.rejects(inspect(f,'assembly',['O1'],f.dir,null,{execute:async(_,args)=>{emit(args);return {...ok(),truncated:true};}}),/limit/);
  await assert.rejects(inspect(f,'assembly',['O2'],f.dir,null,{execute:async(_,args)=>{if(args.includes('-c')){emit(args);return ok();}return ok('bad\0');}}),/invalid/);
  let current=true;await assert.rejects(inspect(f,'assembly',['O3'],f.dir,null,{current:()=>current,execute:async()=>{current=false;return ok();}}),/source changed/);
  await assert.rejects(inspect(f,'assembly',['Os'],f.dir,{isCancellationRequested:true},{execute:async()=>{throw Error('must not execute');}}),/Canceled/);
  await assert.rejects(inspect(f,'assembly',['Oz'],f.dir,null,{execute:async()=>ok()}),/Missing/);
});
function mockUri({scheme,path}){return {scheme,path,toString:()=>scheme+':'+path};}
test('generated documents are immutable snapshots and open entries cannot be evicted',()=>{
  const vscode={Uri:{from:mockUri},workspace:{textDocuments:[]}};const store=create_store(vscode);
  const add=()=>store.add('a.ult','assembly',[{level:'O0',text:'sample'}])[0];
  for(let i=0;i<16;i++)vscode.workspace.textDocuments.push({uri:add()});
  const first=vscode.workspace.textDocuments[0].uri;assert.equal(store.provideTextDocumentContent(first),'sample');assert.throws(add,/Close/);
  vscode.workspace.textDocuments.shift();const next=add();assert.notEqual(first.toString(),next.toString());assert.match(store.provideTextDocumentContent(first),/no longer cached/);assert.equal(store.provideTextDocumentContent(next),'sample');
});
test('inspection commands require trust, save source and display virtual diff only on success',async t=>{
  const f=fixture(t),commands={},warnings=[],diffs=[],shown=[],picks=['assembly','O0','O3','O2','metrics','O0','O3','O1'];let provider,executions=0,saves=0;
  const folder={uri:{scheme:'file',fsPath:f.root}},doc={uri:{scheme:'file',fsPath:f.active},version:1};
  const dispose=()=>({dispose(){}});
  const vscode={Uri:{from:mockUri},ViewColumn:{Beside:2},ProgressLocation:{Notification:15},workspace:{isTrusted:false,textDocuments:[doc],getWorkspaceFolder:()=>folder,saveAll:async()=>{saves++;return true;},getConfiguration:section=>({get:(k,d)=>section==='ultima.inspection'&&k==='llvmObjdumpPath'?process.execPath:d}),registerTextDocumentContentProvider:(scheme,p)=>{provider=p;return dispose();},openTextDocument:async uri=>({uri})},window:{activeTextEditor:{document:doc},createOutputChannel:()=>({appendLine(){},dispose(){}}),showWarningMessage:m=>warnings.push(m),showQuickPick:async()=>picks.shift(),withProgress:async(_,fn)=>fn({report(){}},{isCancellationRequested:false}),showTextDocument:async d=>shown.push(d)},commands:{registerCommand:(id,fn)=>{commands[id]=fn;return dispose();},executeCommand:async(...a)=>diffs.push(a)}};
  const context={extensionPath:f.dir,subscriptions:[],globalStorageUri:{fsPath:f.dir},globalState:{get:()=>undefined}};
  register_inspection(vscode,context,{find_compiler:()=>f.compiler,execute:async(_,args)=>{executions++;if(args.includes('-c')){emit(args);return ok();}return ok(args.includes('-h')?'unit.o: file format elf64-x86-64\nSections:\nIdx Name Size VMA Type\n0 .text 01 00 TEXT\nSYMBOL TABLE:\nDisassembly of section .text:\n0 <f>:\n0: retq\n':'native assembly');}});
  await commands['ultima.inspectAssembly']();assert.equal(executions,0);assert.match(warnings.pop(),/trust/);vscode.workspace.isTrusted=true;
  await commands['ultima.compareGeneratedCode']();assert.equal(executions,4);assert.equal(saves,1);assert.equal(diffs[0][0],'vscode.diff');assert.equal(provider.provideTextDocumentContent(diffs[0][1]),'native assembly');
  await commands['ultima.inspectAssembly']();assert.equal(executions,6);assert.equal(shown.length,1);
  await commands['ultima.compareGeneratedCode']();assert.equal(executions,10);assert.equal(diffs.length,1);assert.equal(shown.length,2);assert.match(provider.provideTextDocumentContent(shown[1].uri),/Comparison: -O0 -> -O3/);
  await commands['ultima.inspectObjectMetrics']();assert.equal(executions,12);assert.match(provider.provideTextDocumentContent(shown[2].uri),/Decoded instruction rows: 1/);assert.deepEqual(warnings,[]);
});
test('real native object disassembly through LLVM tools when installed',async t=>{
  const f=fixture(t),tool=find_tool('assembly','',f);const clang=spawnSync('clang',['--version'],{encoding:'utf8'});
  if(!tool||clang.status!==0){t.skip('clang and llvm-objdump required');return;}
  const input=path.join(f.root,'native.c');fs.writeFileSync(input,'int twice(int x) { return x + x; }\n');
  const r=await inspect({...f,tool},'assembly',['O0','O3'],f.dir,null,{execute:async(exe,args,cwd,timeout,token)=>args.includes('-c')?run_process('clang',['-c',args[1],input,'-o',args[args.indexOf('-o')+1]],cwd,timeout,token):run_process(exe,args,cwd,timeout,token)});
  assert(r.every(x=>/twice/.test(x.text)));assert.notEqual(r[0].text,r[1].text);
});
