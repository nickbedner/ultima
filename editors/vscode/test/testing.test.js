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

const {cases_for,check_result,ctest_plan,ctest_names,exact_regex,ctest_status}=require('../testing-cases');
const {spawn,spawnSync}=require('node:child_process');
const config_of=values=>({get:(key,fallback)=>values[key]??fallback});
test('case configuration is per relative source and validates names, limits and argument literals',t=>{
  const f=fixture(t),key='math.test.ult';
  assert.deepEqual(cases_for(config_of({}),f.root,f.active),[{name:null}]);
  const c={name:'sum',args:['x'],stdin:'2 3\n',stdout:'5\n',exitCode:0};
  assert.deepEqual(cases_for(config_of({cases:{[key]:[c]}}),f.root,f.active),[c]);
  for(const invalid of [[],[c,c],[{name:'x',exitCode:256}],[{name:'x',args:['${command:bad}']}],[{name:'x',stdin:'x'.repeat(131073)}],[{name:'x',unexpected:true}]])assert.throws(()=>cases_for(config_of({cases:{[key]:invalid}}),f.root,f.active));
});
test('real child process supports closed literal stdin and independently checked stdout and stderr',async t=>{
  const f=fixture(t),c={stdin:'hello\n',stdout:'hello\n',stderr:'error\n',exitCode:3};
  const r=await run_process(process.execPath,['-e','process.stdin.pipe(process.stdout);console.error("error");process.exitCode=3'],f.root,5000,token(),spawn,{stdin:c.stdin});
  assert.equal(check_result(r,c),'');assert.equal(check_result({...r,stdout:'hello\r\n'},c),'');assert.match(check_result(r,{...c,stdout:'hello'}),/stdout/);assert.match(check_result({...r,truncated:true},c),/truncated/);assert.match(check_result(r,{...c,exitCode:0}),/exit code/);assert.equal(check_result({kind:'timeout'},c),null);
});
test('controller discovers named cases, rechecks configuration, and checks result streams',async t=>{
  const {m,api,outcomes}=registered(t);
  m.configs.cases={'math.test.ult':[{name:'one',args:['first'],stdout:'ok'},{name:'two',exitCode:7}]};await api.refresh();
  assert.deepEqual(m.controller.items.values.map(i=>i.label),['math.test.ult [one]','math.test.ult [two]']);
  const [one,two]=m.controller.items.values;
  outcomes.push({kind:'exit',code:0},{kind:'exit',code:0,stdout:'wrong'});await api.run_tests({include:[one]},token());assert(m.events.some(e=>e[0]==='failed'));assert.deepEqual(m.calls.at(-1)[1],['first']);
  m.events.length=0;outcomes.push({kind:'exit',code:0},{kind:'exit',code:7});await api.run_tests({include:[two]},token());assert(m.events.some(e=>e[0]==='passed'));
  m.configs.cases={};m.events.length=0;m.calls.length=0;await api.run_tests({include:[one]},token());assert(m.events.some(e=>e[0]==='errored'));assert.equal(m.calls.length,0);
});
test('CTest discovery validates version, duplicates, build paths and exact-name regex',t=>{
  const f=fixture(t);assert.equal(ctest_plan(f.root,config_of({})),null);
  assert.throws(()=>ctest_plan(f.root,config_of({ctestBuildDirectory:'..'})));
  fs.writeFileSync(path.join(f.dir,'CTestTestfile.cmake'),'');const plan=ctest_plan(f.root,config_of({ctestBuildDirectory:'isolated',ctestConfiguration:'Debug'}));assert.deepEqual(plan.args,['--test-dir',fs.realpathSync(f.dir),'-C','Debug']);
  const r=names=>({kind:'exit',code:0,stdout:JSON.stringify({kind:'ctestInfo',version:{major:1},tests:names.map(name=>({name}))})});
  assert.deepEqual(ctest_names(r(['a+b','a.b'])),['a+b','a.b']);assert.throws(()=>ctest_names(r(['a','a'])));assert.throws(()=>ctest_names({...r(['a']),truncated:true}));
  const re=new RegExp(exact_regex('a+[x].(y)'));assert(re.test('a+[x].(y)'));assert(!re.test('a+x.y'));
  assert.equal(ctest_status('<?xml version="1.0"?><testsuite><testcase name="a&amp;b" status="notrun"><skipped/></testcase></testsuite>','a&b'),'skipped');
  assert.throws(()=>ctest_status('<?xml version="1.0"?><testsuite></testsuite>','missing'));
});
test('CTest controller discovers opted-in entries and reports fresh exact-name results',async t=>{
  const {m,api,outcomes,f}=registered(t);await api.refresh();fs.writeFileSync(path.join(f.dir,'CTestTestfile.cmake'),'');m.configs.ctestBuildDirectory='isolated';
  const discovered={kind:'exit',code:0,stdout:JSON.stringify({kind:'ctestInfo',version:{major:1},tests:[{name:'a+b'}]})};outcomes.push(discovered);await api.refresh();const item=m.controller.items.values.find(i=>i.label==='CTest: a+b');assert(item);
  // The existing mock cannot emit JUnit; no report must never become a pass.
  outcomes.push(discovered,{kind:'exit',code:0});await api.run_tests({include:[item]},token());assert(m.events.some(e=>e[0]==='errored'));assert(m.calls.at(-1)[1].includes('^a\\+b$'));
  m.events.length=0;m.calls.length=0;await api.run_tests({include:[item]},token(),true);assert(m.events.some(e=>e[0]==='skipped'));assert.equal(m.calls.length,0);
});
test('real CTest discovery and JUnit results distinguish regex names, skipped and failed tests',async t=>{
  const available=spawnSync('ctest',['--version'],{encoding:'utf8'});if(available.status!==0){t.skip('CTest unavailable');return;}
  const version=/ctest version (\d+)\.(\d+)/.exec(available.stdout);if(!version||+version[1]<3||(+version[1]===3&&+version[2]<21)){t.skip('CTest 3.21+ required');return;}
  const f=fixture(t);fs.writeFileSync(path.join(f.root,'CMakeLists.txt'),`cmake_minimum_required(VERSION 3.21)\nproject(Testing NONE)\nenable_testing()\nadd_test(NAME "a+b" COMMAND \${CMAKE_COMMAND} -E true)\nadd_test(NAME "aaab" COMMAND \${CMAKE_COMMAND} -E false)\nadd_test(NAME skip COMMAND \${CMAKE_COMMAND} -E false)\nset_tests_properties(skip PROPERTIES SKIP_RETURN_CODE 1)\nadd_test(NAME "a&b" COMMAND \${CMAKE_COMMAND} -E true)\n`);
  const built=spawnSync('cmake',['-S',f.root,'-B',f.dir],{encoding:'utf8'});assert.equal(built.status,0,built.stderr);
  const plan=ctest_plan(f.root,config_of({ctestBuildDirectory:'isolated',ctestConfiguration:'Debug'}));const r=await run_process(plan.exe,[...plan.args,'--show-only=json-v1'],plan.dir,30000,token());assert.deepEqual(ctest_names(r),['a+b','aaab','skip','a&b'],r.stdout+'\n'+r.stderr);
  for(const [name,expected] of [['a+b','passed'],['aaab','failed'],['skip','skipped'],['a&b','passed']]){
    const report=path.join(f.root,'report.xml');const r=await run_process(plan.exe,[...plan.args,'-R',exact_regex(name),'--no-tests=error','--output-junit',report],plan.dir,10000,token());assert.equal(r.kind,'exit');assert.equal(r.code===0,expected!=='failed');assert.equal(ctest_status(fs.readFileSync(report,'utf8'),name),expected);fs.unlinkSync(report);
  }
});
