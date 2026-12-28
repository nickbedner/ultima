'use strict';
const {withToolProgress}=require('./lifetime');
const {registerHandlers}=require('./command-groups');
const fs = require('node:fs');
const fsp = require('node:fs/promises');
const os = require('node:os');
const path = require('node:path');
const { createHash } = require('node:crypto');
const { performance } = require('node:perf_hooks');
const { spawn } = require('node:child_process');
const { find_compiler } = require('./diagnostics');
const { managedCompiler } = require('./toolchain');
const { resolve_path } = require('./debugger');
const { make_plan, validate_files } = require('./build-run');
const { run_process, output_text, status_message } = require('./testing');
const GLOB = '**/*.bench.ult';
const EXCLUDE = '**/{.git,.cache,node_modules,build,build-*,cmake-build-*,out,dist,.ultima-debug,.ultima-build}/**';
const STATE = 'ultima.benchmarks.baselines.v1';
const LEVELS = {Development:'Odev',Debug:'O0',Release:'O3'};
function inside(root, file) {
  const r = path.relative(root,file);
  return !!r && r !== '..' && !r.startsWith('..'+path.sep) && !path.isAbsolute(r);
}
function source_ok(root,file,benchmark=true) {
  if (!file.endsWith(benchmark?'.bench.ult':'.ult') || !inside(root,file)) return false;
  try {return fs.statSync(file).isFile() && inside(fs.realpathSync(root),fs.realpathSync(file));} catch {return false;}
}
function integer(v, min, max, name) {
  if (!Number.isInteger(v)||v<min||v>max) throw new Error(`${name} must be an integer from ${min} to ${max}.`);
  return v;
}
function settings(config) {
  const get=(k,d)=>config.get(k,d);
  const threshold=get('regressionPercent',10), configuration=get('configuration','Release');
  if (!Number.isFinite(threshold)||threshold<1||threshold>1000) throw new Error('regressionPercent must be 1–1000.');
  if (!Object.hasOwn(LEVELS,configuration)) throw new Error('Invalid benchmark configuration.');
  return {configuration, threshold, samples:integer(get('samples',7),3,30,'samples'), warmups:integer(get('warmups',2),0,10,'warmups'),
    buildTimeout:integer(get('buildTimeout',120),1,600,'buildTimeout')*1000, runTimeout:integer(get('runTimeout',15),1,600,'runTimeout')*1000,
    jobs:integer(get('jobs',4),1,64,'jobs'), args:get('args',[]), buildArgs:get('buildArgs',[])};
}
function plan_benchmark(cfg,info,dir) {
  if(!source_ok(info.root,info.active)) throw new Error('Select a saved workspace *.bench.ult file.');
  const plan=make_plan({configuration:cfg.configuration,sources:[],program:path.join(dir,info.platform==='win32'?'bench.exe':'bench'),
    cwd:info.root,jobs:cfg.jobs,args:cfg.args,buildArgs:cfg.buildArgs},info);
  validate_files(plan); return plan;
}
function ensure_live(token, trusted=()=>true) {
  if(token?.isCancellationRequested || !trusted()) throw new Error('Canceled or workspace trust unavailable.');
}
function success(result,phase) {
  if(result.kind!=='exit'||result.code!==0) throw new Error(status_message(result,phase));
}
function summarize(samples) {
  if(!Array.isArray(samples)||!samples.length||samples.some(x=>!Number.isFinite(x)||x<=0)) throw new Error('Invalid timing samples.');
  const s=[...samples].sort((a,b)=>a-b), n=s.length;
  return {median:n%2?s[(n-1)/2]:(s[n/2-1]+s[n/2])/2,min:s[0],max:s[n-1],samples:[...samples]};
}
function compare(current,baseline,threshold) {
  if(!baseline || !Number.isFinite(baseline.median)||baseline.median<=0)return null;
  const percent=(current.median/baseline.median-1)*100;
  return {percent,status:current.median>=baseline.median*(1+threshold/100)?'regression':current.median<=baseline.median*(1-threshold/100)?'improvement':'within threshold'};
}
// The caller must choose to save a baseline. Host and build identity isolate
// comparisons; source edits intentionally do not invalidate the baseline.
function baseline_key(info,cfg,plan) {
  const tool=f=>{const st=fs.statSync(f);return [fs.realpathSync(f),st.size,st.mtimeMs];};
  const identity=[os.hostname(),os.platform(),os.arch(),os.release(),os.cpus()[0]?.model,fs.realpathSync(info.root),
    fs.realpathSync(info.active),tool(info.compiler),tool(info.builder),cfg.configuration,cfg.samples,cfg.warmups,
    plan.args,plan.driverArgs.slice(0,-3)];
  return createHash('sha256').update(JSON.stringify(identity)).digest('hex');
}
function updated_baselines(previous,key,summary) {
  const entries=Object.entries(previous && typeof previous==='object' && !Array.isArray(previous)?previous:{}).filter(([k])=>k!==key);
  return Object.fromEntries([...entries.slice(-127),[key,{median:summary.median,samples:summary.samples,date:new Date().toISOString()}]]);
}
const execute_default=(exe,args,cwd,timeout,token,opts)=>run_process(exe,args,cwd,timeout,token,spawn,opts);
async function benchmark(plan,cfg,dir,token,{execute=execute_default,clock=()=>performance.now(),trusted=()=>true,report=()=>{},log=()=>{}}={}) {
  ensure_live(token,trusted);
  const start=clock();
  const built=await execute(plan.builder,plan.driverArgs,dir,cfg.buildTimeout,token);
  ensure_live(token,trusted); if(built.kind!=='exit'||built.code!==0)log(built.output??''); success(built,'Build');
  const buildMs=clock()-start;
  if(!fs.existsSync(plan.program)||!fs.statSync(plan.program).isFile()) throw new Error('Build did not produce the benchmark executable.');
  const samples=[];
  for(let i=0;i<cfg.warmups+cfg.samples;i++) {
    ensure_live(token,trusted);
    report(i<cfg.warmups?`Warmup ${i+1}/${cfg.warmups}`:`Sample ${i-cfg.warmups+1}/${cfg.samples}`);
    const t=clock();
    const run=await execute(plan.program,plan.args,plan.cwd,cfg.runTimeout,token);
    const elapsed=clock()-t;
    ensure_live(token,trusted); if(run.kind!=='exit'||run.code!==0)log(run.output??''); success(run,'Benchmark');
    if(i>=cfg.warmups)samples.push(elapsed);
  }
  return {...summarize(samples),buildMs};
}
function parse_profile(result,mode) {
  success(result,'Compiler profiling');
  if(result.truncated||typeof result.stderr!=='string')throw new Error('Compiler profile output missing or truncated.');
  const records=[];
  for(const line of result.stderr.split(/\r?\n/)) {
    if(!line.trimStart().startsWith('{'))continue;
    let r;try{r=JSON.parse(line);}catch{continue;}
    if(r?.kind==='compile_profile')records.push(r);
  }
  const r=records[0];
  const ms=v=>Number.isFinite(v)&&v>=0;
  const table=v=>v&&typeof v==='object'&&!Array.isArray(v)&&Object.keys(v).length>0&&Object.keys(v).length<=64&&Object.entries(v).every(([k,x])=>/^[a-z][a-z_0-9]{0,63}$/.test(k)&&ms(x?.ms)&&Number.isSafeInteger(x.calls)&&x.calls>=0);
  if(records.length!==1||r.version!==1||r.mode!==mode||!ms(r.total_ms)||!table(r.stages)||!table(r.detail)||!Number.isSafeInteger(r.comptime_steps)||r.comptime_steps<0)
    throw new Error('Expected one valid version-1 compile profile. Check compiler support for --profile-compile=json.');
  return r;
}
function profile_plan(info,cfg,dir,mode) {
  if(!source_ok(info.root,info.active,false)||!info.compiler||!fs.statSync(info.compiler).isFile())throw new Error('Select a saved .ult source and configure Ultima.');
  if(!['check','object'].includes(mode)||!Object.hasOwn(LEVELS,cfg.configuration))throw new Error('Invalid profile mode.');
  return ['--profile-compile=json','-'+LEVELS[cfg.configuration],...(mode==='check'?['--check','--diagnostic-format=json']:['-c','--no-token-dump','-o',path.join(dir,info.platform==='win32'?'profile.obj':'profile.o')]),info.active];
}
function create_benchmarks_commands(vscode,context,deps={}) {
  const output=vscode.window.createOutputChannel('Ultima Performance');
  context.subscriptions.push(output);
  let busy=false,disposed=false;
  context.subscriptions.push({dispose(){disposed=true;}});
  const trusted=()=>!disposed&&vscode.workspace.isTrusted===true;
  const execute=deps.execute??execute_default;
  const platform=deps.platform??process.platform;
  function info_for(folder,active) {
    const root=folder.uri.fsPath;
    const configured=vscode.workspace.getConfiguration('ultima.diagnostics',folder.uri).get('compilerPath','');
    const compiler=(deps.find_compiler??find_compiler)([folder],context.extensionPath,configured?resolve_path(configured,root,active):'',active,process.env,managedCompiler(context));
    const b=vscode.workspace.getConfiguration('ultima.debug',folder.uri).get('builderPath','');
    return {root,active,compiler,builder:b?resolve_path(b,root,active):compiler&&path.join(path.dirname(compiler),platform==='win32'?'UltimaBuild.exe':'UltimaBuild'),platform};
  }
  async function select(bench) {
    const active=vscode.window.activeTextEditor?.document?.uri;
    const owner=active?.scheme==='file'&&vscode.workspace.getWorkspaceFolder(active);
    if(owner?.uri.scheme==='file'&&source_ok(owner.uri.fsPath,active.fsPath,bench))return {folder:owner,active:active.fsPath};
    if(!bench)throw new Error('Open a saved Ultima translation unit to profile.');
    const choices=[];
    for(const folder of vscode.workspace.workspaceFolders??[]) {
      if(!trusted()||choices.length>=256)break;
      if(folder.uri.scheme!=='file')continue;
      const files=await vscode.workspace.findFiles(new vscode.RelativePattern(folder,GLOB),EXCLUDE,257-choices.length);
      for(const uri of files) {
        if(choices.length>=256)break;
        if(uri.scheme==='file'&&vscode.workspace.getWorkspaceFolder(uri)?.uri.fsPath===folder.uri.fsPath&&source_ok(folder.uri.fsPath,uri.fsPath))choices.push({label:path.relative(folder.uri.fsPath,uri.fsPath),description:folder.name,folder,active:uri.fsPath});
      }
    }
    if(!choices.length)throw new Error('No *.bench.ult files found in the local workspace.');
    return vscode.window.showQuickPick(choices,{placeHolder:'Select an Ultima benchmark (up to 256 files)'});
  }
  const fmt=x=>x.toFixed(3)+' ms';
  const log=x=>output.appendLine(output_text(x));
  async function command(bench) {
    if(busy){vscode.window.showWarningMessage('An Ultima performance operation is already running.');return;}
    busy=true;let dir;
    try {
      ensure_live(null,trusted);
      const selected=await select(bench);if(!selected)return;
      const mode=bench?null:await vscode.window.showQuickPick(['check','object'],{placeHolder:'Profile semantic checking or native object compilation'});
      if(!bench&&!mode)return;
      ensure_live(null,trusted);
      if(!await vscode.workspace.saveAll(false))throw new Error('Save all source files before measuring.');
      ensure_live(null,trusted);
      const {folder,active}=selected,info=info_for(folder,active),cfg=settings(vscode.workspace.getConfiguration('ultima.benchmarks',folder.uri));
      dir=await fsp.mkdtemp(path.join(os.tmpdir(),'ultima-performance-'));
      await withToolProgress(vscode,context,{location:vscode.ProgressLocation.Notification,title:bench?'Ultima benchmark':'Ultima compiler profiling',cancellable:true},async(progress,token)=>{
        ensure_live(token,trusted);output.show(true);log('\n'+active);
        if(bench) {
          const plan=plan_benchmark(cfg,info,dir),key=baseline_key(info,cfg,plan);
          const result=await benchmark(plan,cfg,dir,token,{execute,trusted,log,report:message=>progress.report({message})});
          log(`Build (one-time): ${fmt(result.buildMs)}\nRuntime (${cfg.configuration}, ${cfg.warmups} warmups, ${cfg.samples} samples; includes process startup/exit and captured output):\nMedian ${fmt(result.median)}; min ${fmt(result.min)}; max ${fmt(result.max)}\nSamples: ${result.samples.map(fmt).join(', ')}`);
          const previous=context.workspaceState.get(STATE,{}), comparison=compare(result,previous[key],cfg.threshold);
          if(comparison)log(`Baseline ${fmt(previous[key].median)} (${previous[key].date}); ${comparison.percent.toFixed(2)}%: ${comparison.status} (heuristic threshold ±${cfg.threshold}%).`);
          else log('No matching baseline.');
          const action=await vscode.window.showInformationMessage(`Ultima benchmark: ${fmt(result.median)} median${comparison?' — '+comparison.status:''}`, 'Save as Baseline');
          if(action==='Save as Baseline'&&!token.isCancellationRequested&&trusted())await context.workspaceState.update(STATE,updated_baselines(previous,key,result));
        }else{
          const args=profile_plan(info,cfg,dir,mode),start=performance.now();
          const raw=await execute(info.compiler,args,dir,cfg.buildTimeout,token,{outputLimit:2*1024*1024});
          ensure_live(token,trusted);
          if(raw.kind!=='exit'||raw.code!==0)log(raw.output??'');
          const r=parse_profile(raw,mode);
          log(`Compiler profile (${mode}, ${cfg.configuration}; standalone, no configured build/cache flags):\nProcess wall time ${fmt(performance.now()-start)}; compiler total ${fmt(r.total_ms)}\nStages:`);
          for(const [k,v] of Object.entries(r.stages))log(`  ${k}: ${fmt(v.ms)} (${v.calls} calls)`);
          log('Inclusive detail (overlapping, not additive):');
          for(const [k,v] of Object.entries(r.detail))log(`  ${k}: ${fmt(v.ms)} (${v.calls} calls)`);
          log(`Comptime budget units: ${r.comptime_steps}\nRaw profile:\n${JSON.stringify(r,null,2)}`);
        }
      });
    }catch(error){log(error.message);vscode.window.showWarningMessage('Ultima performance: '+error.message);}
    finally{if(dir)await fsp.rm(dir,{recursive:true,force:true}).catch(e=>log('Cleanup: '+e.message));busy=false;}
  }
  return {
    'ultima.runBenchmark': ()=>command(true),
    'ultima.profileCompiler': ()=>command(false)
  };
}
function register_benchmarks(vscode, context, ...args) {
  registerHandlers(vscode, context, create_benchmarks_commands(vscode, context, ...args));
}
module.exports={create_benchmarks_commands,register_benchmarks,source_ok,settings,plan_benchmark,summarize,compare,baseline_key,updated_baselines,benchmark,parse_profile,profile_plan};
