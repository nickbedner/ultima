'use strict';
const test=require('node:test'),assert=require('node:assert/strict'),fs=require('node:fs'),os=require('node:os'),path=require('node:path');
const {plans,parse_stats,identity,measure,history,add_history,change,report_history,register_build_performance}=require('../build-performance');
function fixture(t){
  const root=fs.mkdtempSync(path.join(os.tmpdir(),'ultima-build-performance-test-'));t.after(()=>fs.rmSync(root,{recursive:true,force:true}));
  const active=path.join(root,'main.ult'),compiler=path.join(root,'Ultima'),builder=path.join(root,'UltimaBuild'),dir=path.join(root,'private');
  for(const f of [active,compiler,builder])fs.writeFileSync(f,'fixture');fs.mkdirSync(dir);
  return {root,active,compiler,builder,dir,platform:process.platform};
}
const config={configuration:'Release',jobs:2};
const stats=(kind='miss, stored')=>`Object cache: ${kind}\nHeader token cache: ${kind==='hit'?'0 hits, 0 misses, 0 writes (object cache hit)':'1 hits, 2 misses, 2 writes'}\n`;
test('build performance isolates cache paths and outputs, preserves native flags',t=>{
  const f=fixture(t),p=plans({...config,buildArgs:['--object-cache','normal','--header-cache','header','--object-cache-stats','--link-cache','link','--link-cache-stamp','stamp','--link-cache-dependencies','--lto=thin','--thinlto-cache','thin','--persistent-workers','--library','m']},f,f.dir);
  const a=p.first.driverArgs;assert(a.includes('-O3'));assert(a.includes('--persistent-workers'));assert(a.includes('--library'));assert(!a.includes('--link-cache'));assert(!a.includes('--link-cache-stamp'));assert(!a.includes('--link-cache-dependencies'));
  for(const [flag,name] of [['--object-cache','objects'],['--header-cache','headers'],['--thinlto-cache','thin']])assert.equal(a[a.indexOf(flag)+1],path.join(f.dir,name));
  assert.notEqual(p.first.program,p.repeat.program);assert.equal(path.dirname(p.first.program),f.dir);assert.deepEqual(p.first.sources,[f.active]);assert.throws(()=>plans({...config,backend:'cmake'},f,f.dir),/native/);assert.throws(()=>plans({...config,buildArgs:['-o','oops']},f,f.dir),/Unsupported/);
});
test('cache counters require complete known per-unit lines and reject truncation or overflow',()=>{
  const r={stderr:stats()+stats('hit')};assert.deepEqual(parse_stats(r,2),{objects:{hit:1,miss:1,bypass:0,stored:1},headers:{hits:1,misses:2,writes:2}});
  assert.deepEqual(parse_stats({stderr:stats('bypass')},1).objects,{hit:0,miss:0,bypass:1,stored:0});
  assert.deepEqual(parse_stats(r,3),{objects:null,headers:null});assert.deepEqual(parse_stats({...r,truncated:true},2),{objects:null,headers:null});
  assert.equal(parse_stats({stderr:stats('hit, stored')},1).objects,null);assert.equal(parse_stats({stderr:'Header token cache: 9007199254740992 hits, 0 misses, 0 writes'},1).headers,null);
  assert.equal(parse_stats({stderr:'Object cache: miss\nHeader token cache: 1 hits, 0 misses, 0 writes (object cache hit)'},1).headers,null);
});
test('paired builds measure wall time and capture only two successfully published artifacts',async t=>{
  const f=fixture(t),p=plans(config,f,f.dir);let calls=0,now=0;
  const r=await measure(p,{clock:()=>now,execute:async(exe,args,cwd)=>{assert.equal(exe,f.builder);assert.equal(cwd,f.root);fs.writeFileSync(args[args.indexOf('-o')+1],'output');now+=++calls===1?100:25;return {kind:'exit',code:0,stderr:stats(calls===1?'miss, stored':'hit')};}});
  assert.equal(calls,2);assert.equal(r.first.wallMs,100);assert.equal(r.repeat.wallMs,25);assert.equal(r.repeat.objects.hit,1);
});
test('failed, canceled, missing output and edited sources do not complete a pair',async t=>{
  const f=fixture(t),p=plans(config,f,f.dir);let calls=0;
  await assert.rejects(measure(p,{execute:async()=>{calls++;return {kind:'exit',code:1};}}),/exited/);assert.equal(calls,1);
  await assert.rejects(measure(p,{execute:async()=>({kind:'exit',code:0})}),/expected executable/);
  const token={isCancellationRequested:false};await assert.rejects(measure(p,{token,execute:async()=>{token.isCancellationRequested=true;return {kind:'exit',code:0};}}),/Canceled/);
  await assert.rejects(measure(p,{execute:async()=>{fs.writeFileSync(f.active,'different content');return {kind:'exit',code:0};}}),/changed/);
});
test('history isolates configuration and tool changes, bounds storage, compares matching pairs',t=>{
  const f=fixture(t),p=plans(config,f,f.dir),key=identity(f,p,config);fs.writeFileSync(f.active,'source edited');assert.equal(identity(f,p,config),key);
  assert.notEqual(identity(f,p,{...config,jobs:4}),key);fs.writeFileSync(f.compiler,'tool changed');assert.notEqual(identity(f,p,config),key);
  const r={key,label:'project',date:'2026-12-24',first:{wallMs:100,objects:null,headers:null},repeat:{wallMs:50,objects:null,headers:null}};
  let rows=[];for(let i=0;i<70;i++)rows=add_history(rows,r);assert.equal(rows.length,64);assert.equal(history([r,{...r,first:{wallMs:-1}}]).length,1);
  const text=report_history([r,{...r,key:'a'.repeat(64),label:'other'}, {...r,first:{...r.first,wallMs:120}}],key);assert.match(text,/Repeat vs first: -50.0%/);assert.match(text,/first \+20.0%/);assert.doesNotMatch(text,/other/);assert.equal(change(1,0),null);
});
test('commands require trust, save before build, store completed runs, and show history without rebuilding',async t=>{
  const f=fixture(t),folder={name:'fixture',uri:{scheme:'file',fsPath:f.root}},commands={},warnings=[],logs=[],state=new Map();let trusted=false,builds=0,saves=0;
  const v={workspace:{get isTrusted(){return trusted;},getWorkspaceFolder:()=>folder,saveAll:async()=>{saves++;return true;},getConfiguration:section=>({get:(k,d)=>section==='ultima.debug'&&k==='builderPath'?f.builder:config[k]??d})},window:{activeTextEditor:{document:{uri:{scheme:'file',fsPath:f.active}}},createOutputChannel:()=>({appendLine:s=>logs.push(s),show(){},dispose(){}}),showWarningMessage:s=>warnings.push(s),showQuickPick:async choices=>choices[0],withProgress:async(_,fn)=>fn({report(){}},{isCancellationRequested:false})},ProgressLocation:{Notification:15},commands:{registerCommand:(id,fn)=>{commands[id]=fn;return {dispose(){}};}}};
  register_build_performance(v,{subscriptions:[],extensionPath:f.dir,workspaceState:{get:(k,d)=>state.get(k)??d,update:async(k,val)=>state.set(k,val)}},{find_compiler:()=>f.compiler,execute:async(exe,args)=>{assert.equal(exe,f.builder);builds++;fs.writeFileSync(args[args.indexOf('-o')+1],'fixture');return {kind:'exit',code:0,stderr:stats(builds===1?'miss, stored':'hit')};}});
  await commands['ultima.measureBuildPerformance']();assert.equal(builds,0);assert.equal(saves,0);assert.match(warnings[0],/trust/);trusted=true;
  await commands['ultima.measureBuildPerformance']();assert.equal(builds,2);assert.equal(saves,1);assert.equal([...state.values()][0].length,1);assert.equal(warnings.length,1);assert(logs.some(l=>l.includes('1 hit, 0 miss')));
  await commands['ultima.showBuildPerformanceHistory']();assert.equal(builds,2);assert(logs.at(-1).includes('Repeat vs first'));
});

const {worker_counts,summarize_scaling,measure_scaling,report_scaling}=require('../build-performance');
test('scalability counts respect job, unit, CPU and sweep bounds',()=>{
  assert.deepEqual(worker_counts(64,128,64),[1,2,4,8,16]);
  assert.deepEqual(worker_counts(8,7,12),[1,2,4,7]);
  assert.deepEqual(worker_counts(8,10,3),[1,2,3]);
  assert.deepEqual(worker_counts(8,1,8),[1]);
  assert.throws(()=>worker_counts(65,2,2),/Invalid/);
});
test('scalability speedup uses one-worker means, handles zero timings and incomplete runs',()=>{
  const sample=(jobs,first,repeat)=>({jobs,first:{wallMs:first,objects:null,headers:null},repeat:{wallMs:repeat,objects:null,headers:null}});
  const runs=[sample(1,100,30),sample(2,50,40),sample(2,60,20),sample(1,120,30)];
  const rows=summarize_scaling([1,2],runs);assert.equal(rows[1].first.speedup,2);assert.equal(rows[1].first.efficiency,100);assert.equal(rows[1].repeat.speedup,1);assert.equal(rows[1].repeat.efficiency,50);assert.equal(rows[1].first.min,50);assert.equal(rows[1].first.max,60);
  assert.throws(()=>summarize_scaling([1,2],runs.slice(1)),/Incomplete/);
  assert.equal(summarize_scaling([1],[sample(1,0,0),sample(1,0,0)])[0].first.speedup,null);
  assert.match(report_scaling({rows,profile:'Release',units:2}),/Fastest observed first: 2 worker/);
});
test('scalability reverses trial order, isolates every pair and leaves normal caches untouched',async t=>{
  const f=fixture(t),second=path.join(f.root,'second.ult'),normal=path.join(f.root,'normal');fs.writeFileSync(second,'fixture');fs.mkdirSync(normal);fs.writeFileSync(path.join(normal,'sentinel'),'keep');
  let now=0;const calls=[];
  const r=await measure_scaling({...config,sources:[f.active,second],buildArgs:['--object-cache',normal]},f,f.dir,{available:2,clock:()=>now,execute:async(exe,args)=>{
    const jobs=Number(args[args.indexOf('-j')+1]),cache=args[args.indexOf('--object-cache')+1],out=args[args.indexOf('-o')+1];
    assert.equal(exe,f.builder);assert.notEqual(cache,normal);assert(fs.existsSync(cache));const repeat=path.basename(out).startsWith('repeat');
    if(repeat)assert(fs.existsSync(path.join(cache,'marker')));else{assert.deepEqual(fs.readdirSync(cache),[]);fs.writeFileSync(path.join(cache,'marker'),'cached');}
    calls.push({jobs,cache,repeat});fs.writeFileSync(out,'output');now+=(repeat?40:100)/jobs;return {kind:'exit',code:0,stderr:stats(repeat?'hit':'miss, stored').repeat(2)};
  }});
  assert.deepEqual(calls.map(c=>c.jobs),[1,1,2,2,2,2,1,1]);assert.equal(new Set(calls.map(c=>c.cache)).size,4);
  assert.equal(r.rows[1].first.speedup,2);assert.equal(r.rows[1].repeat.samples,undefined);assert.equal(r.rows[1].samples[0].repeat.objects.hit,2);assert.deepEqual(fs.readdirSync(f.dir),[]);assert.equal(fs.readFileSync(path.join(normal,'sentinel'),'utf8'),'keep');
});
test('scalability stops on failure, cancellation and tool changes and cleans private trial files',async t=>{
  const f=fixture(t),second=path.join(f.root,'second.ult');fs.writeFileSync(second,'fixture');const cfg={...config,sources:[f.active,second]};let calls=0;
  await assert.rejects(measure_scaling(cfg,f,f.dir,{available:2,execute:async()=>{calls++;return {kind:'exit',code:1};}}),/exited/);assert.equal(calls,1);assert.deepEqual(fs.readdirSync(f.dir),[]);
  const token={isCancellationRequested:false};await assert.rejects(measure_scaling(cfg,f,f.dir,{available:2,token,execute:async()=>{token.isCancellationRequested=true;return {kind:'exit',code:0};}}),/Canceled/);assert.deepEqual(fs.readdirSync(f.dir),[]);
  await assert.rejects(measure_scaling(cfg,f,f.dir,{available:2,execute:async(exe,args)=>{fs.writeFileSync(args[args.indexOf('-o')+1],'output');fs.appendFileSync(f.compiler,'modified');return {kind:'exit',code:0};}}),/changed during scalability/);assert.deepEqual(fs.readdirSync(f.dir),[]);
  await assert.rejects(measure_scaling(config,f,f.dir,{available:2,execute:async()=>{throw Error('unexpected');}}),/at least two/);
});
test('scalability command requires confirmation and reports without storing history',async t=>{
  const f=fixture(t),second=path.join(f.root,'second.ult');fs.writeFileSync(second,'fixture');const folder={name:'fixture',uri:{scheme:'file',fsPath:f.root}},commands={},logs=[];let confirm=false,builds=0,updates=0;
  const v={workspace:{isTrusted:true,getWorkspaceFolder:()=>folder,saveAll:async()=>true,getConfiguration:section=>({get:(k,d)=>section==='ultima.debug'&&k==='builderPath'?f.builder:k==='sources'?[f.active,second]:config[k]??d})},window:{activeTextEditor:{document:{uri:{scheme:'file',fsPath:f.active}}},createOutputChannel:()=>({appendLine:s=>logs.push(s),show(){},dispose(){}}),showWarningMessage:async(s,options)=>{assert.match(s,/8 builds/);assert.equal(options.modal,true);return confirm?'Measure':undefined;},withProgress:async(_,fn)=>fn({report(){}},{isCancellationRequested:false})},ProgressLocation:{Notification:15},commands:{registerCommand:(id,fn)=>{commands[id]=fn;return {dispose(){}};}}};
  register_build_performance(v,{subscriptions:[],extensionPath:f.dir,workspaceState:{get:()=>[],update:async()=>{updates++;}}},{available:2,find_compiler:()=>f.compiler,execute:async(exe,args)=>{builds++;fs.writeFileSync(args[args.indexOf('-o')+1],'fixture');return {kind:'exit',code:0,stderr:stats().repeat(2)};}});
  await commands['ultima.measureCompilationScalability']();assert.equal(builds,0);confirm=true;await commands['ultima.measureCompilationScalability']();assert.equal(builds,8);assert.equal(updates,0);assert(logs.some(s=>s.includes('Fastest observed first')));
});
const {unit_profile_plan,summarize_units,measure_units,report_units}=require('../build-performance');
const unitRecord=(total,parse,semantic,detail=0)=>({version:1,kind:'compile_profile',mode:'object',total_ms:total,stages:{parse:{ms:parse,calls:1},semantic:{ms:semantic,calls:1},link:{ms:0,calls:0}},detail:{comptime:{ms:detail,calls:detail?1:0}},comptime_steps:0});
const unitRaw=r=>({kind:'exit',code:0,stderr:JSON.stringify(r)+'\n'});
test('unit profiling retains compile flags and excludes caches, linking and worker flags',t=>{
  const f=fixture(t),p=unit_profile_plan({...config,buildArgs:['--cpu','native','--features','+sse2','--lto=thin','--thinlto-cache','thin','--object-cache','objects','--header-cache','headers','--persistent-workers','--link','native.o','--library','m','--runtime-source']},f,f.dir);
  assert.deepEqual(p.flags,['-O3','--cpu','native','--features','+sse2','--lto=thin']);assert.equal(p.entries.length,1);assert.equal(path.dirname(p.entries[0].output),f.dir);assert.deepEqual(p.entries[0].args,['--profile-compile=json','-c','--no-token-dump',...p.flags,'-o',p.entries[0].output,f.active]);
  assert.deepEqual(unit_profile_plan({configuration:'Debug'},f,f.dir).flags,['-O0','-g']);assert.throws(()=>unit_profile_plan({backend:'cmake'},f,f.dir),/native/);assert.throws(()=>unit_profile_plan({sources:[f.active,f.active]},f,f.dir),/Duplicate/);assert.throws(()=>unit_profile_plan({buildArgs:['-o','bad']},f,f.dir),/Unsupported/);assert.throws(()=>unit_profile_plan({buildArgs:['--lto']},f,f.dir),/Release/);
});
test('unit rankings and stage aggregates preserve detail overlap and skipped stages',()=>{
  const rows=[{source:'/a.ult',wallMs:120,profile:unitRecord(100,60,20,10)},{source:'/b.ult',wallMs:40,profile:unitRecord(20,5,10)}];
  const r=summarize_units(rows);assert.equal(r.total,120);assert.equal(r.wall,160);assert.equal(r.mean,60);assert.equal(r.maxToMean,100/60);assert.equal(r.stages[0].name,'parse');assert.equal(r.stages[0].ms,65);assert.equal(r.stages[0].top[0].source,'/a.ult');assert.equal(r.stages.find(x=>x.name==='link').active,0);assert.equal(r.detail[0].ms,10);
  const text=report_units({profile:'Release',flags:['-O3'],root:'/'},r);assert.match(text,/a\.ult: 100\.00 ms \(83\.3%/);assert.match(text,/overlap top-level/);assert.match(text,/not measured parallel efficiency/);
  assert.equal(summarize_units([{source:'a',wallMs:0,profile:unitRecord(0,0,0)}]).maxToMean,null);
  assert.throws(()=>summarize_units([rows[0],{...rows[1],profile:{...rows[1].profile,stages:{parse:{ms:0,calls:0}}}}]),/schema changed/);
});
test('unit measurement profiles serially, validates artifacts and releases them',async t=>{
  const f=fixture(t),b=path.join(f.root,'other.ult');fs.writeFileSync(b,'source');const p=unit_profile_plan({...config,sources:[f.active,b]},f,f.dir);let calls=0,now=0;
  const r=await measure_units(p,{clock:()=>now,execute:async(exe,args,cwd,timeout,token,spawn,opts)=>{assert.equal(exe,f.compiler);assert.equal(cwd,f.root);assert.equal(opts.outputLimit,2*1024*1024);assert.equal(args.at(-1),p.entries[calls].source);if(calls)assert(!fs.existsSync(p.entries[0].output));fs.writeFileSync(args[args.indexOf('-o')+1],'object');now+=++calls*20;return unitRaw(unitRecord(calls*10,2,3));}});
  assert.equal(calls,2);assert.equal(r.total,30);assert.equal(r.wall,60);assert.equal(r.ranked[0].source,b);assert(p.entries.every(e=>!fs.existsSync(e.output)));
});
test('unit profiling refuses missing output, stale source, canceled or malformed results',async t=>{
  const f=fixture(t),p=unit_profile_plan(config,f,f.dir);const raw=unitRaw(unitRecord(10,2,3));
  await assert.rejects(measure_units(p,{execute:async()=>raw}),/expected profile object/);
  await assert.rejects(measure_units(p,{execute:async()=>({...raw,truncated:true})}),/truncated/);
  await assert.rejects(measure_units(p,{execute:async()=>({kind:'exit',code:1})}),/exited with code 1/);
  const token={isCancellationRequested:false};await assert.rejects(measure_units(p,{token,execute:async()=>{token.isCancellationRequested=true;return raw;}}),/Canceled/);
  await assert.rejects(measure_units(p,{execute:async()=>{fs.writeFileSync(f.active,'changed content');return raw;}}),/changed/);
});
test('profile translation units command requires trust and confirmation, uses compiler not builder',async t=>{
  const f=fixture(t),folder={name:'fixture',uri:{scheme:'file',fsPath:f.root}},commands={},logs=[],warnings=[];let trusted=false,confirm=false,calls=0;
  const v={workspace:{get isTrusted(){return trusted;},getWorkspaceFolder:()=>folder,saveAll:async()=>true,getConfiguration:section=>({get:(k,d)=>config[k]??d})},window:{activeTextEditor:{document:{uri:{scheme:'file',fsPath:f.active}}},createOutputChannel:()=>({appendLine:s=>logs.push(s),show(){},dispose(){}}),showWarningMessage:async(s,o)=>{warnings.push(s);return o&&confirm?'Profile':undefined;},withProgress:async(_,fn)=>fn({report(){}},{isCancellationRequested:false})},ProgressLocation:{Notification:15},commands:{registerCommand:(id,fn)=>{commands[id]=fn;return {dispose(){}};}}};
  fs.unlinkSync(f.builder);register_build_performance(v,{subscriptions:[],extensionPath:f.dir},{find_compiler:()=>f.compiler,execute:async(exe,args)=>{assert.equal(exe,f.compiler);calls++;fs.writeFileSync(args[args.indexOf('-o')+1],'obj');return unitRaw(unitRecord(20,5,8));}});
  await commands['ultima.profileTranslationUnits']();assert.equal(calls,0);assert.match(warnings[0],/trust/);trusted=true;await commands['ultima.profileTranslationUnits']();assert.equal(calls,0);confirm=true;await commands['ultima.profileTranslationUnits']();assert.equal(calls,1);assert(logs.some(l=>l.includes('Top-level stage totals')));
});
