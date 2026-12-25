'use strict';
const test=require('node:test');
const assert=require('node:assert/strict');
const fs=require('node:fs');
const os=require('node:os');
const path=require('node:path');
const {source_ok,settings,plan_benchmark,summarize,compare,baseline_key,updated_baselines,benchmark,parse_profile,profile_plan,register_benchmarks}=require('../benchmarks');
const cfg=(values={})=>settings({get:(k,d)=>values[k]??d});
function fixture(t){
  const root=fs.mkdtempSync(path.join(os.tmpdir(),'ultima-bench-test-'));
  t.after(()=>fs.rmSync(root,{recursive:true,force:true}));
  const active=path.join(root,'math.bench.ult'),compiler=path.join(root,'Ultima'),builder=path.join(root,'UltimaBuild'),dir=path.join(root,'isolated');
  for(const f of [active,compiler,builder])fs.writeFileSync(f,'');fs.mkdirSync(dir);
  return {root,active,compiler,builder,dir,platform:process.platform};
}
test('benchmark discovery and plan isolate executable, release flags and settings',t=>{
  const f=fixture(t), c=cfg({args:[';literal'],samples:4});const p=plan_benchmark(c,f,f.dir);
  assert(source_ok(f.root,f.active));assert(!source_ok(f.root,f.compiler));assert(!source_ok(f.dir,f.active));
  assert(p.driverArgs.includes('-O3'));assert.equal(p.cwd,f.root);assert.equal(path.dirname(p.program),f.dir);assert.deepEqual(p.args,[';literal']);assert.deepEqual(p.sources,[f.active]);
  assert.throws(()=>cfg({samples:0}),/samples/);assert.throws(()=>cfg({warmups:11}),/warmups/);assert.throws(()=>cfg({regressionPercent:NaN}),/regressionPercent/);
  assert.throws(()=>plan_benchmark(cfg({buildArgs:['-o','other']}),f,f.dir),/Unsupported/);
});
test('summary and heuristic comparison do not mutate samples or invent baseline',()=>{
  const a=[4,1,8,3];assert.deepEqual(summarize(a),{median:3.5,min:1,max:8,samples:a});assert.equal(summarize([2,4,6]).median,4);
  assert.equal(compare({median:11.1},{median:10},10).status,'regression');assert.equal(compare({median:8},{median:10},10).status,'improvement');assert.equal(compare({median:9},{median:10},10).status,'improvement');assert.equal(compare({median:10.2},{median:10},10).status,'within threshold');assert.equal(compare({median:10},null,10),null);assert.throws(()=>summarize([0]),/Invalid/);
});
test('baseline identity survives source edits but separates tool/config changes; storage bounded',t=>{
  const f=fixture(t),c=cfg(),p=plan_benchmark(c,f,f.dir),key=baseline_key(f,c,p);
  fs.writeFileSync(f.active,'new source');assert.equal(baseline_key(f,c,p),key);
  const c2=cfg({warmups:3});assert.notEqual(baseline_key(f,c2,p),key);
  fs.writeFileSync(f.compiler,'new binary');assert.notEqual(baseline_key(f,c,p),key);
  const old=Object.fromEntries(Array.from({length:128},(_,i)=>['k'+i,{median:1}]));
  const next=updated_baselines(old,key,summarize([1,2,3]));assert.equal(Object.keys(next).length,128);assert(!next.k0);assert.equal(next[key].median,2);assert.equal(Object.keys(old).length,128);
});
test('benchmark compiles once, excludes warmups and runs real fresh processes',async t=>{
  const f=fixture(t),c=cfg({samples:3,warmups:2}),p=plan_benchmark(c,f,f.dir);let builds=0,runs=0;
  const {run_process}=require('../testing');
  const result=await benchmark(p,c,f.dir,null,{execute:async(exe,args,cwd,timeout,token)=>{
    if(exe===p.builder){builds++;fs.writeFileSync(p.program,'test double');return {kind:'exit',code:0};}
    runs++;return run_process(process.execPath,['-e','process.exit(0)'],cwd,timeout,token);
  }});assert.equal(builds,1);assert.equal(runs,5);assert.equal(result.samples.length,3);assert(result.median>0);assert(result.buildMs>=0);
});
test('build failure, run failure, cancellation and trust loss prevent completed results',async t=>{
  const f=fixture(t),c=cfg({samples:3,warmups:0}),p=plan_benchmark(c,f,f.dir);let count=0;
  await assert.rejects(benchmark(p,c,f.dir,null,{execute:async()=>{count++;return {kind:'exit',code:1};}}),/Build exited/);assert.equal(count,1);
  const execute=async(exe)=>{if(exe===p.builder){fs.writeFileSync(p.program,'');return {kind:'exit',code:0};}return {kind:'timeout'};};
  await assert.rejects(benchmark(p,c,f.dir,null,{execute}),/timed out/);
  const token={isCancellationRequested:false};await assert.rejects(benchmark(p,c,f.dir,token,{execute:async()=>{token.isCancellationRequested=true;return {kind:'exit',code:0};}}),/Canceled/);
  await assert.rejects(benchmark(p,c,f.dir,null,{trusted:()=>false,execute:async()=>{throw Error('must not start');}}),/trust/);
});
test('compiler profiling checks version, mode, bounds, failure and duplicate records',t=>{
  const f=fixture(t);const c=cfg({configuration:'Development'});
  const a=profile_plan(f,c,f.dir,'object');assert(a.includes('-c'));assert(a.includes('-Odev'));assert(a.includes('--no-token-dump'));assert.equal(path.dirname(a[a.indexOf('-o')+1]),f.dir);
  assert(profile_plan(f,c,f.dir,'check').includes('--check'));
  const valid={kind:'compile_profile',version:1,mode:'object',total_ms:2,stages:{parse:{ms:1,calls:1}},detail:{comptime:{ms:0,calls:0}},comptime_steps:0};
  const response=r=>({kind:'exit',code:0,stderr:'warning\n'+JSON.stringify(r)+'\n'});
  assert.deepEqual(parse_profile(response(valid),'object'),valid);
  for(const r of [{...valid,version:2},{...valid,total_ms:-1},{...valid,stages:{parse:{ms:1,calls:0.5}}},{...valid,mode:'check'}])assert.throws(()=>parse_profile(response(r),'object'),/valid/);
  assert.throws(()=>parse_profile({...response(valid),truncated:true},'object'),/truncated/);
  assert.throws(()=>parse_profile({...response(valid),stderr:JSON.stringify(valid)+'\n'+JSON.stringify(valid)},'object'),/valid/);
  assert.throws(()=>parse_profile({...response(valid),code:1},'object'),/exited/);
});
test('commands never discover or execute in restricted workspaces',async()=>{
  const commands={}, warnings=[], subscriptions=[]; const dispose=()=>{};
  const vscode={workspace:{isTrusted:false,getWorkspaceFolder(){throw Error('must not discover');}},window:{createOutputChannel:()=>({appendLine(){},dispose}),showWarningMessage:m=>warnings.push(m)},commands:{registerCommand:(id,fn)=>{commands[id]=fn;return {dispose};}}};
  register_benchmarks(vscode,{subscriptions},{execute:()=>{throw Error('must not execute');}});
  await commands['ultima.runBenchmark']();await commands['ultima.profileCompiler']();assert.equal(warnings.length,2);assert(warnings.every(m=>m.includes('trust')));
});
test('command runs only on demand, saves explicit baseline and profiles compiler',async t=>{
  const f=fixture(t), folder={name:'fixture',uri:{scheme:'file',fsPath:f.root}};
  const commands={}, messages=[], logs=[], state=new Map();let executions=0,save=false;
  const vscode={workspace:{isTrusted:true,getWorkspaceFolder:()=>folder,saveAll:async()=>true,getConfiguration:(section)=>({get:(k,d)=>section==='ultima.debug'&&k==='builderPath'?f.builder:k==='samples'?3:k==='warmups'?0:d})},
    window:{activeTextEditor:{document:{uri:{scheme:'file',fsPath:f.active}}},createOutputChannel:()=>({appendLine:m=>logs.push(m),show(){},dispose(){}}),showQuickPick:async()=> 'check',
      showWarningMessage:m=>messages.push(m),showInformationMessage:async()=>save?'Save as Baseline':undefined,withProgress:async(_,fn)=>fn({report(){}},{isCancellationRequested:false})},
    ProgressLocation:{Notification:15},commands:{registerCommand:(id,fn)=>{commands[id]=fn;return {dispose(){}};}}};
  const context={extensionPath:f.dir,subscriptions:[],workspaceState:{get:(k,d)=>state.get(k)??d,update:async(k,v)=>state.set(k,v)}};
  register_benchmarks(vscode,context,{find_compiler:()=>f.compiler,execute:async(exe,args)=>{
    executions++;
    if(exe===f.builder){fs.writeFileSync(args[args.indexOf('-o')+1],'fixture');return {kind:'exit',code:0};}
    if(exe===f.compiler)return {kind:'exit',code:0,stderr:JSON.stringify({kind:'compile_profile',version:1,mode:'check',total_ms:2,stages:{parse:{ms:1,calls:1}},detail:{comptime:{ms:0,calls:0}},comptime_steps:0})};
    await new Promise(r=>setTimeout(r,2));return {kind:'exit',code:0};
  }});
  assert.equal(executions,0);await commands['ultima.runBenchmark']();assert.equal(executions,4);assert.equal(state.size,0);
  save=true;await commands['ultima.runBenchmark']();assert.equal(state.size,1);save=false;
  await commands['ultima.runBenchmark']();assert(logs.some(l=>l.includes('heuristic threshold')));
  await commands['ultima.profileCompiler']();assert(logs.some(l=>l.includes('compiler total 2.000 ms')));assert.deepEqual(messages,[]);
});
