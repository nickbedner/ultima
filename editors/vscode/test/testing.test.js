'use strict';
const test=require('node:test');
const assert=require('node:assert/strict');
const fs=require('node:fs');
const os=require('node:os');
const path=require('node:path');
const {test_source,plan_test,run_process,output_text,register_testing}=require('../testing');
function fixture(t){
  const root=fs.mkdtempSync(path.join(os.tmpdir(),'ultima-testing-fixture-'));
  t.after(()=>fs.rmSync(root,{recursive:true,force:true}));
  const active=path.join(root,'math.test.ult'),compiler=path.join(root,'Ultima'),builder=path.join(root,process.platform==='win32'?'UltimaBuild.exe':'UltimaBuild'),dir=path.join(root,'isolated');
  for(const f of [active,compiler,builder])fs.writeFileSync(f,'');fs.mkdirSync(dir);
  return {root,active,compiler,builder,dir,platform:process.platform};
}
function token(){let canceled=false;const listeners=new Set();return {get isCancellationRequested(){return canceled;},onCancellationRequested(fn){listeners.add(fn);return {dispose(){listeners.delete(fn);}};},cancel(){canceled=true;for(const fn of listeners)fn();},listeners};}
test('test plans use isolated output and independent source/build settings',t=>{
  const f=fixture(t),p=plan_test({args:[';not shell'],jobs:2},f,f.dir,false);
  assert.deepEqual(p.sources,[f.active]);assert.equal(path.dirname(p.program),f.dir);assert.equal(p.cwd,f.root);assert.deepEqual(p.args,[';not shell']);assert(p.driverArgs.includes('-Odev'));assert.equal(p.buildTimeout,60000);assert.equal(p.runTimeout,15000);
  assert.throws(()=>plan_test({runTimeout:0},f,f.dir,false),/timeout/);
  assert.throws(()=>plan_test({buildArgs:['-o','oops']},f,f.dir,false),/Unsupported/);
  const dbg=plan_test({}, {...f,platform:'linux'},f.dir,true);assert(dbg.driverArgs.includes('-g'));assert(dbg.driverArgs.includes('-O0'));
  assert.throws(()=>plan_test({}, {...f,platform:'darwin'},f.dir,true),/macOS/);
});
test('test source detection requires suffix, workspace membership and a real file',t=>{
  const f=fixture(t);assert(test_source(f.root,f.active));assert(!test_source(f.root,f.compiler));assert(!test_source(f.root,path.join(f.root,'missing.test.ult')));assert(!test_source(f.dir,f.active));
  const outside=fs.mkdtempSync(path.join(os.tmpdir(),'ultima-outside-'));t.after(()=>fs.rmSync(outside,{recursive:true,force:true}));
  const target=path.join(outside,'outside.test.ult');fs.writeFileSync(target,'');const link=path.join(f.root,'link.test.ult');
  try{fs.symlinkSync(target,link,'file');}catch(error){if(process.platform==='win32'&&['EPERM','EACCES'].includes(error.code))return;throw error;}
  assert(!test_source(f.root,link));
});
test('real child process exit codes, literal arguments, output and bounded capture',async t=>{
  const f=fixture(t);let r=await run_process(process.execPath,['-e','console.log(process.argv[1]);console.error("bad");process.exitCode=7','; not a shell'],f.root,5000,token());
  assert.equal(r.kind,'exit');assert.equal(r.code,7);assert.match(r.output,/; not a shell/);assert.match(r.output,/bad/);
  r=await run_process(process.execPath,['-e','process.stdout.write("x".repeat(200000))'],f.root,5000,token());assert.equal(r.code,0);assert.match(r.output,/output truncated/);assert(r.output.length<132000);
  assert.equal(output_text('a\x1b[2J\r\nb\r'), 'a[2J\r\nb\r\n');
  r=await run_process(path.join(f.root,'nonexistent'),[],f.root,1000,token());assert.equal(r.kind,'error');
});
test('real child process timeout and cancellation settle and release listeners',async t=>{
  const f=fixture(t),k=token();let r=await run_process(process.execPath,['-e','setInterval(()=>{},1000)'],f.root,100,k);assert.equal(r.kind,'timeout');assert.equal(k.listeners.size,0);
  const p=run_process(process.execPath,['-e','setInterval(()=>{},1000)'],f.root,5000,k);k.cancel();assert.equal((await p).kind,'canceled');assert.equal(k.listeners.size,0);assert.equal((await run_process('never',[],f.root,10,k)).kind,'canceled');
});
function mock(f){
  const noop=()=>({dispose(){}}),events=[],calls=[],profiles=[],configs={},uris=[];let trusted=true,save=true,debugOK=true;const uri=fsPath=>({scheme:'file',fsPath,toString:()=>fsPath});const folder={name:'fixture',uri:uri(f.root)};uris.push(uri(f.active));
  const controller={items:{values:[],replace(v){this.values=v;}},createTestItem:(id,label,uri)=>({id,label,uri}),createRunProfile:(name,kind,handler)=>{profiles.push({name,kind,handler});return noop();},createTestRun:()=>Object.fromEntries(['enqueued','started','skipped','passed','failed','errored','appendOutput','end'].map(k=>[k,(...args)=>events.push([k,...args])])),dispose(){}};
  let terminate;
  const v={tests:{createTestController:()=>controller},window:{createOutputChannel:()=>({appendLine:m=>events.push(['log',m]),dispose(){}})},RelativePattern:class{constructor(folder,pattern){Object.assign(this,{folder,pattern});}},TestRunProfileKind:{Run:1,Debug:2},TestMessage:class{constructor(message){this.message=message;}},
    workspace:{get isTrusted(){return trusted;},workspaceFolders:[folder],findFiles:async()=>uris.slice(),getWorkspaceFolder:()=>folder,getConfiguration:(s)=>({get:(k,d)=>s==='ultima.debug'?f.builder:configs[k]??d}),saveAll:async()=>save,createFileSystemWatcher:()=>({onDidCreate:noop,onDidDelete:noop,dispose(){}}),onDidChangeWorkspaceFolders:noop,onDidGrantWorkspaceTrust:noop,onDidChangeConfiguration:noop},
    extensions:{getExtension:()=>({})},debug:{onDidTerminateDebugSession:fn=>{terminate=fn;return noop();},startDebugging:async(folder,configuration)=>{calls.push(['debug',configuration]);return debugOK;}}};
  return {v,controller,events,calls,profiles,configs,uris,set trusted(x){trusted=x;},set save(x){save=x;},set debugOK(x){debugOK=x;},terminate:config=>terminate({configuration:config})};
}
function registered(t){
  const f=fixture(t),m=mock(f),outcomes=[];const context={extensionPath:f.root,subscriptions:[]};
  const api=register_testing(m.v,context,{platform:'linux',find_compiler:()=>f.compiler,run_process:async(exe,args,cwd,timeout)=>{
    m.calls.push([exe,args,cwd,timeout]);const r=outcomes.shift()??{kind:'exit',code:0,output:'ok'};
    if(exe===f.builder&&r.kind==='exit'&&r.code===0&&!r.noOutput)fs.writeFileSync(args[args.indexOf('-o')+1],'test executable');return r;}});
  t.after(()=>context.subscriptions.reverse().forEach(s=>s.dispose()));return {f,m,api,outcomes};
}
test('controller discovers files, refreshes removals, respects trust and opt-out',async t=>{
  const {m,api,f}=registered(t);await api.refresh();assert.equal(m.controller.items.values.length,1);assert.equal(m.controller.items.values[0].label,'math.test.ult');assert.equal(m.profiles.length,2);assert.equal(m.calls.length,0);
  m.configs.enabled=false;await api.refresh();assert.equal(m.controller.items.values.length,0);m.configs.enabled=true;await api.refresh();assert.equal(m.controller.items.values.length,1);
  m.trusted=false;await api.refresh();assert.equal(m.controller.items.values.length,0);m.trusted=true;fs.unlinkSync(f.active);await api.refresh();assert.equal(m.controller.items.values.length,0);
});
test('controller classifies success, runtime failure, compile failure and cancellation; never runs stale output',async t=>{
  const {m,api,outcomes,f}=registered(t);await api.refresh();const item=m.controller.items.values[0];
  const run=async()=>{m.events.length=0;m.calls.length=0;await api.run_tests({include:[item]},token());};
  await run();assert(m.events.some(x=>x[0]==='passed'));assert.equal(m.calls.length,2);assert.equal(m.calls[1][2],f.root);assert(!fs.existsSync(m.calls[0][2]));
  outcomes.push({kind:'exit',code:0},{kind:'exit',code:1});await run();assert(m.events.some(x=>x[0]==='failed'));
  outcomes.push({kind:'exit',code:2});await run();assert(m.events.some(x=>x[0]==='errored'));assert.equal(m.calls.length,1);
  outcomes.push({kind:'exit',code:0,noOutput:true});await run();assert(m.events.some(x=>x[0]==='errored'));assert.equal(m.calls.length,1);
  outcomes.push({kind:'canceled'});await run();assert(m.events.some(x=>x[0]==='skipped'));assert.equal(m.calls.length,1);
  m.save=false;await run();assert.equal(m.calls.length,0);assert(m.events.some(x=>x[0]==='errored'));m.save=true;m.trusted=false;await run();assert.equal(m.calls.length,0);assert(m.events.some(x=>x[0]==='skipped'));
});
test('debug launch keeps isolated executable until termination and never records a pass',async t=>{
  const {m,api}=registered(t);await api.refresh();const item=m.controller.items.values[0];await api.run_tests({include:[item]},token(),true);
  assert.equal(m.calls.length,2);assert(m.calls[0][1].includes('-g'));const cfg=m.calls[1][1];assert.equal(cfg.type,'lldb');assert(fs.existsSync(cfg.program));assert(!m.events.some(x=>x[0]==='passed'));assert(m.events.some(x=>x[0]==='skipped'));
  m.terminate(cfg);for(let i=0;i<50&&fs.existsSync(cfg.program);i++)await new Promise(r=>setTimeout(r,10));assert(!fs.existsSync(cfg.program));
  m.debugOK=false;m.calls.length=0;await api.run_tests({include:[item]},token(),true);assert(!fs.existsSync(m.calls[0][2]));
});
