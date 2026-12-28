'use strict';
const {withToolProgress}=require('./lifetime');
const {registerHandlers}=require('./command-groups');
const fs=require('node:fs');
const fsp=require('node:fs/promises');
const os=require('node:os');
const path=require('node:path');
const {createHash}=require('node:crypto');
const {performance}=require('node:perf_hooks');
const {find_compiler}=require('./diagnostics');
const {managedCompiler}=require('./toolchain');
const {resolve_path,build_options,string_array}=require('./debugger');
const {make_plan,validate_files}=require('./build-run');
const {run_process,output_text,status_message}=require('./testing');
const {parse_profile,source_ok}=require('./benchmarks');
const STATE='ultima.buildPerformance.history.v1', MAX_HISTORY=64, MAX_UNITS=256;
const valid_ms=x=>Number.isFinite(x)&&x>=0;
function live(token,trusted){if(token?.isCancellationRequested||!trusted())throw new Error('Canceled or workspace trust unavailable.');}
// Only use private cache paths. Preserve non-cache flags, including worker and
// optimization choices. Do not benchmark linking through a fabricated stamp.
function isolated_options(values,info,dir){
  const parsed=build_options(values??[],info.root,info.active,['--persistent-workers','--link-cache-dependencies']);
  const cachePaths=new Set(['--object-cache','--header-cache','--link-cache','--link-cache-stamp','--thinlto-cache']);
  const otherPaths=new Set(['--link','--cpu','--features','--library']);
  const omit=new Set(['--object-cache-stats','--header-cache-stats','--link-cache-dependencies']);
  const out=[];
  for(let i=0;i<parsed.length;i++){
    const a=parsed[i];
    if(cachePaths.has(a)){i++;continue;}
    if(omit.has(a))continue;
    out.push(a);if(otherPaths.has(a))out.push(parsed[++i]);
  }
  const actual=[...out,'--object-cache',path.join(dir,'objects'),'--object-cache-stats','--header-cache',path.join(dir,'headers'),'--header-cache-stats'];
  if(out.includes('--lto=thin'))actual.push('--thinlto-cache',path.join(dir,'thin'));
  return {actual,identity:out};
}
function plans(config,info,dir){
  if(config.backend&&config.backend!=='native')throw new Error('Build performance measurement currently supports native UltimaBuild only.');
  const {actual,identity}=isolated_options(config.buildArgs,info,dir);
  const make=name=>make_plan({...config,program:path.join(dir,name+(info.platform==='win32'?'.exe':'')),args:[],cwd:info.root,buildArgs:actual},info);
  const first=make('first'),repeat=make('repeat');
  if(first.sources.length>MAX_UNITS)throw new Error('Build performance measurement supports at most 256 translation units.');
  validate_files(first);validate_files(repeat);
  return {first,repeat,identity};
}
function parse_stats(result,units){
  const unknown={objects:null,headers:null};
  if(result.truncated||typeof result.stderr!=='string')return unknown;
  const objects={hit:0,miss:0,bypass:0,stored:0},headers={hits:0,misses:0,writes:0};
  let objectLines=0,headerLines=0,objectBad=false,headerBad=false;
  for(const line of result.stderr.split(/\r?\n/)){
    if(line.startsWith('Object cache:')){
      const m=/^Object cache: (hit|miss|bypass)(, stored)?$/.exec(line);
      if(!m||(m[2]&&m[1]!=='miss')){objectBad=true;continue;}
      objectLines++;objects[m[1]]++;if(m[2])objects.stored++;
    }
    if(line.startsWith('Header token cache:')){
      const m=/^Header token cache: (\d+) hits, (\d+) misses, (\d+) writes( \(object cache hit\))?$/.exec(line);
      if(!m){headerBad=true;continue;}
      const nums=m.slice(1,4).map(Number);
      if(nums.some(n=>!Number.isSafeInteger(n))||(m[4]&&nums.some(n=>n!==0))){headerBad=true;continue;}
      headerLines++;for(const [i,k] of ['hits','misses','writes'].entries()){headers[k]+=nums[i];if(!Number.isSafeInteger(headers[k]))headerBad=true;}
    }
  }
  return {objects:!objectBad&&objectLines===units?objects:null,headers:!headerBad&&headerLines===units?headers:null};
}
function tool_identity(file){const s=fs.statSync(file);if(!s.isFile())throw new Error('Missing tool: '+file);return [fs.realpathSync(file),s.size,s.mtimeMs,s.ctimeMs];}
function source_identity(file){const s=fs.statSync(file);return [fs.realpathSync(file),s.size,s.mtimeMs,s.ctimeMs];}
function identity(info,plan,config){
  const metadata=[os.hostname(),os.platform(),os.arch(),os.release(),os.cpus()[0]?.model,fs.realpathSync(info.root),
    tool_identity(info.compiler),tool_identity(info.builder),plan.first.sources.map(x=>fs.realpathSync(x)),plan.first.profile,config.jobs??8,plan.identity];
  return createHash('sha256').update(JSON.stringify(metadata)).digest('hex');
}
async function measure(pair,{token, trusted=()=>true,execute=run_process,clock=()=>performance.now(),timeout=120000,report=()=>{},log=()=>{}}={}){
  const startSources=JSON.stringify(pair.first.sources.map(source_identity));
  const source_check=()=>{if(JSON.stringify(pair.first.sources.map(source_identity))!==startSources)throw new Error('Translation unit changed during measurement.');};
  const results=[];
  for(const [index,p] of [pair.first,pair.repeat].entries()){
    live(token,trusted);source_check();report(index?'Repeated build (same private caches)':'First build (empty private caches)');
    const start=clock();
    // No shell, no executing the built program, no normal output replacement.
    const result=await execute(p.builder,p.driverArgs,p.root,timeout,token,undefined,{outputLimit:4*1024*1024});
    const wallMs=clock()-start;
    live(token,trusted);source_check();
    if(result.kind!=='exit'||result.code!==0){log(result.output??'');throw new Error(status_message(result,'Measured build'));}
    if(!valid_ms(wallMs)||!fs.statSync(p.program,{throwIfNoEntry:false})?.isFile())throw new Error('Measured build did not produce its expected executable or timing.');
    results.push({wallMs,...parse_stats(result,p.sources.length)});
  }
  return {first:results[0],repeat:results[1]};
}
function valid_counts(v,keys){return v===null||!!v&&typeof v==='object'&&keys.every(k=>Number.isSafeInteger(v[k])&&v[k]>=0);}
function valid_run(r){return !!r&&valid_ms(r.wallMs)&&valid_counts(r.objects,['hit','miss','bypass','stored'])&&valid_counts(r.headers,['hits','misses','writes']);}
function history(value){return Array.isArray(value)?value.slice(-MAX_HISTORY).filter(r=>r&&/^[a-f0-9]{64}$/.test(r.key)&&typeof r.label==='string'&&r.label.length<=512&&typeof r.date==='string'&&r.date.length<=32&&valid_run(r.first)&&valid_run(r.repeat)):[];}
function add_history(previous,record){return history([...history(previous),record]);}
function change(now,before){return valid_ms(now)&&valid_ms(before)&&before>0?(now/before-1)*100:null;}
const fmt=n=>n.toFixed(2)+' ms';
const pct=n=>n===null?'n/a':(n>0?'+':'')+n.toFixed(1)+'%';
function describe(r){
  const o=r.objects,h=r.headers;
  const rate=o&&o.hit+o.miss>0?((o.hit/(o.hit+o.miss))*100).toFixed(1)+'%':'n/a';
  return `${fmt(r.wallMs)} | object cache: ${o?`${o.hit} hit, ${o.miss} miss, ${o.bypass} bypass, ${o.stored} stored; hit rate ${rate} (excludes bypass)`:'unavailable'} | header tokens: ${h?`${h.hits} hit, ${h.misses} miss, ${h.writes} written`:'unavailable'}`;
}
function report_history(records,key){
  const rows=history(records).filter(r=>r.key===key);
  const lines=['Ultima build performance — '+(rows.at(-1)?.label??'no matching runs'), 'First = empty private compiler caches; repeat = same caches. Wall times include worker startup and linking. OS caches are not flushed.'];
  for(const [i,r] of rows.entries()){
    lines.push('',r.date, '  First:  '+describe(r.first),'  Repeat: '+describe(r.repeat),'  Repeat vs first: '+pct(change(r.repeat.wallMs,r.first.wallMs)));
    if(i)lines.push('  vs previous matching run: first '+pct(change(r.first.wallMs,rows[i-1].first.wallMs))+'; repeat '+pct(change(r.repeat.wallMs,rows[i-1].repeat.wallMs)));
  }
  return lines.join('\n');
}
// Compare worker counts using independent cache pairs. Reversing the second
// pass reduces ordering bias but is not a substitute for controlled experiments.
function worker_counts(jobs,units,available=os.availableParallelism?.()??os.cpus().length){
  if(!Number.isInteger(jobs)||jobs<1||jobs>64||!Number.isInteger(units)||units<1||units>MAX_UNITS||!Number.isInteger(available)||available<1)throw new Error('Invalid scalability settings.');
  const ceiling=Math.min(jobs,units,available,16),counts=[1];
  for(let j=2;j<ceiling;j*=2)counts.push(j);
  if(ceiling>1)counts.push(ceiling);
  return counts;
}
function summarize_scaling(counts,runs){
  if(!counts.length||counts[0]!==1)throw new Error('A one-worker baseline is required.');
  const avg=values=>values.reduce((a,b)=>a+b/values.length,0);
  const rows=counts.map(jobs=>{
    const samples=runs.filter(r=>r.jobs===jobs);
    if(samples.length!==2||samples.some(s=>!valid_run(s.first)||!valid_run(s.repeat)))throw new Error('Incomplete scalability measurement.');
    const stat=key=>{const values=samples.map(s=>s[key].wallMs);return {mean:avg(values),min:Math.min(...values),max:Math.max(...values)};};
    return {jobs,first:stat('first'),repeat:stat('repeat'),samples};
  });
  for(const row of rows)for(const key of ['first','repeat']){
    const baseline=rows[0][key].mean,elapsed=row[key].mean;
    const speedup=baseline>0&&elapsed>0?baseline/elapsed:null;
    row[key].speedup=Number.isFinite(speedup)?speedup:null;
    row[key].efficiency=row[key].speedup===null?null:row[key].speedup/row.jobs*100;
  }
  return rows;
}
async function measure_scaling(config,info,dir,{token,trusted=()=>true,execute=run_process,clock=()=>performance.now(),timeout=120000,report=()=>{},log=()=>{},available}={}){
  const initial=plans(config,info,dir),counts=worker_counts(config.jobs??8,initial.first.sources.length,available);
  if(counts.length<2)throw new Error('Scalability comparison needs at least two translation units, configured workers and available logical CPUs.');
  // Track source files and explicitly linked objects across the whole sweep,
  // not merely within each pair. Headers and implicit libraries are not tracked.
  const tracked=[...initial.first.sources];
  for(let i=0;i<initial.identity.length;i++)if(initial.identity[i]==='--link')tracked.push(initial.identity[++i]);
  const stamp=()=>JSON.stringify([tool_identity(info.compiler),tool_identity(info.builder),tracked.map(source_identity)]);
  const before=stamp(),check=()=>{live(token,trusted);if(stamp()!==before)throw new Error('Source, explicit link input or tool changed during scalability measurement.');};
  const runs=[];
  for(let trial=0;trial<2;trial++){
    const order=trial===0?counts:[...counts].reverse();
    for(const jobs of order){
      check();const privateDir=await fsp.mkdtemp(path.join(dir,`trial-${trial+1}-j${jobs}-`));
      try{
        for(const name of ['objects','headers','thin'])await fsp.mkdir(path.join(privateDir,name));
        const pair=plans({...config,jobs},info,privateDir);
        const result=await measure(pair,{token,trusted,execute,clock,timeout,log,report:msg=>report(`Trial ${trial+1}/2, ${jobs} worker(s): ${msg}`)});
        check();runs.push({jobs,...result});
      }finally{await fsp.rm(privateDir,{recursive:true,force:true});}
    }
  }
  check();return {units:initial.first.sources.length,profile:initial.first.profile,rows:summarize_scaling(counts,runs)};
}
function report_scaling(result){
  const lines=['Ultima compilation scalability — '+result.profile,`${result.units} translation units. Two trials per worker count, ascending then descending. Each trial uses fresh private caches for its first build and the same caches for its repeat.`, 'Wall times include worker startup, compilation and linking. OS caches are not flushed. Headers and implicit libraries are not tracked for changes. Speedup and efficiency are relative to the one-worker mean, not measured CPU utilization.', ''];
  for(const row of result.rows){
    lines.push(`${row.jobs} worker(s):`);
    for(const key of ['first','repeat']){
      const x=row[key];lines.push(`  ${key}: mean ${fmt(x.mean)}, range ${fmt(x.min)}–${fmt(x.max)}; speedup ${x.speedup===null?'n/a':x.speedup.toFixed(2)+'x'}; efficiency ${x.efficiency===null?'n/a':x.efficiency.toFixed(1)+'%'}`);
      for(const [i,sample] of row.samples.entries())lines.push(`    trial ${i+1}: ${describe(sample[key])}`);
    }
  }
  for(const key of ['first','repeat']){
    const best=result.rows.reduce((a,b)=>b[key].mean<a[key].mean?b:a);
    lines.push(`Fastest observed ${key}: ${best.jobs} worker(s), ${fmt(best[key].mean)} (not a statistically established optimum).`);
  }
  lines.push('Small or negative speedups can reflect serial linking, cache hits, uneven translation-unit work, memory pressure or system noise. This report does not attribute time to individual units or prove a bottleneck.');
  return lines.join('\n');
}
// A serial, cache-free sample of each translation unit. No link or worker scheduling.
function unit_profile_plan(config,info,dir){
  if(config.backend&&config.backend!=='native')throw new Error('Translation-unit profiling supports native builds only.');
  const profile=config.configuration??'Development', levels={Development:'-Odev',Debug:'-O0',Release:'-O3'};
  if(!Object.hasOwn(levels,profile))throw new Error('Invalid build configuration.');
  if(!info.compiler||!fs.statSync(info.compiler,{throwIfNoEntry:false})?.isFile())throw new Error('Configure a native Ultima compiler.');
  const selected=string_array(config.sources??[],'sources');
  const sources=(selected.length?selected:info.active?[info.active]:[]).map(s=>resolve_path(s,info.root,info.active));
  if(!sources.length||sources.length>MAX_UNITS||sources.some(s=>!source_ok(info.root,s,false)))throw new Error('Select 1–256 saved local workspace .ult translation units.');
  const canonical=sources.map(s=>fs.realpathSync(s)).map(s=>info.platform==='win32'?s.toLowerCase():s);
  if(new Set(canonical).size!==sources.length)throw new Error('Duplicate translation unit.');
  const opts=build_options(config.buildArgs??[],info.root,info.active,['--persistent-workers','--link-cache-dependencies']);
  const valueFlags=new Set(['--cpu','--features','--link','--library','--object-cache','--header-cache','--link-cache','--link-cache-stamp','--thinlto-cache']);
  const flags=[levels[profile],...(profile==='Debug'?['-g']:[])], seen=new Set();
  for(let i=0;i<opts.length;i++){
    const a=opts[i], value=valueFlags.has(a)?opts[++i]:undefined;
    if(a==='--cpu'||a==='--features'||a==='--lto'||a==='--lto=thin'){
      const k=a.startsWith('--lto')?'--lto':a;
      if(seen.has(k))throw new Error('Duplicate compiler option '+k);
      seen.add(k);flags.push(a);if(value!==undefined)flags.push(value);
    }
  }
  if(seen.has('--lto')&&profile!=='Release')throw new Error('LTO requires Release configuration.');
  const entries=sources.map((source,i)=>{
    const output=path.join(dir,'unit-'+i+(info.platform==='win32'?'.obj':'.o'));
    return {source,output,args:['--profile-compile=json','-c','--no-token-dump',...flags,'-o',output,source]};
  });
  return {profile,flags,entries,compiler:info.compiler,root:info.root};
}
function summarize_units(rows){
  if(!rows.length)throw new Error('No unit profiles.');
  const sum=values=>{const total=values.reduce((a,b)=>a+b,0);if(!valid_ms(total))throw new Error('Invalid aggregate profile timing.');return total;};
  const ranked=[...rows].sort((a,b)=>b.profile.total_ms-a.profile.total_ms||a.source.localeCompare(b.source));
  const total=sum(rows.map(r=>r.profile.total_ms)),wall=sum(rows.map(r=>r.wallMs));
  const table=kind=>{
    const keys=Object.keys(rows[0].profile[kind]).sort();
    if(rows.some(r=>JSON.stringify(Object.keys(r.profile[kind]).sort())!==JSON.stringify(keys)))throw new Error('Compiler profile stage schema changed between units.');
    return keys.map(name=>{
      const samples=rows.map(r=>({source:r.source,...r.profile[kind][name]}));
      return {name,ms:sum(samples.map(x=>x.ms)),active:samples.filter(x=>x.calls>0).length,
        top:samples.filter(x=>x.calls>0).sort((a,b)=>b.ms-a.ms||a.source.localeCompare(b.source)).slice(0,3)};
    }).sort((a,b)=>b.ms-a.ms||a.name.localeCompare(b.name));
  };
  const mean=total/rows.length;
  return {ranked,total,wall,mean,maxToMean:mean>0?ranked[0].profile.total_ms/mean:null,stages:table('stages'),detail:table('detail')};
}
async function measure_units(plan,{token,trusted=()=>true,execute=run_process,clock=()=>performance.now(),timeout=120000,report=()=>{},log=()=>{}}={}){
  const stamp=()=>JSON.stringify([tool_identity(plan.compiler),plan.entries.map(e=>source_identity(e.source))]);
  const before=stamp(),check=()=>{live(token,trusted);if(stamp()!==before)throw new Error('Source or compiler changed during translation-unit profiling.');};
  const rows=[];
  for(const [i,e] of plan.entries.entries()){
    check();report(`Unit ${i+1}/${plan.entries.length}: ${path.basename(e.source)}`);
    if(fs.existsSync(e.output))throw new Error('Profile output already exists.');
    const start=clock();
    const raw=await execute(plan.compiler,e.args,plan.root,timeout,token,undefined,{outputLimit:2*1024*1024});
    const wallMs=clock()-start;check();
    if(raw.kind!=='exit'||raw.code!==0){log(raw.output??'');throw new Error(`${e.source}: ${status_message(raw,'Compiler profiling')}`);}
    const profile=parse_profile(raw,'object');
    if(!valid_ms(wallMs)||!fs.statSync(e.output,{throwIfNoEntry:false})?.isFile())throw new Error('Compiler did not produce the expected profile object or timing.');
    // Keep only the required validated fields; release artifacts promptly.
    rows.push({source:e.source,wallMs,profile:{total_ms:profile.total_ms,stages:profile.stages,detail:profile.detail}});
    await fsp.unlink(e.output);
  }
  check();return summarize_units(rows);
}
function report_units(plan,result){
  const rel=s=>path.relative(plan.root,s),share=n=>result.total>0?(n/result.total*100).toFixed(1)+'%':'n/a';
  const lines=['Ultima translation-unit profile — '+plan.profile,`Compiler flags: ${plan.flags.join(' ')}`,`${result.ranked.length} isolated serial object compilations; caches disabled; no link or persistent workers. LTO, if enabled, measures pre-link bitcode emission only.`,
    `Sum of compiler-reported totals: ${fmt(result.total)}; sum of process wall times: ${fmt(result.wall)}; mean compiler total: ${fmt(result.mean)}.`,
    `Largest unit / mean: ${result.maxToMean===null?'n/a':result.maxToMean.toFixed(2)+'x'} (workload imbalance indicator, not measured parallel efficiency).`, '', 'Translation units ranked by compiler total:'];
  for(const r of result.ranked){
    const stages=Object.entries(r.profile.stages).filter(([,x])=>x.calls>0).sort((a,b)=>b[1].ms-a[1].ms);
    lines.push(`  ${rel(r.source)}: ${fmt(r.profile.total_ms)} (${share(r.profile.total_ms)} of summed compiler totals); wall ${fmt(r.wallMs)}; largest stage ${stages.length?stages[0][0]+' '+fmt(stages[0][1].ms):'n/a'}`);
  }
  for(const [title,table] of [['Top-level stage totals',result.stages],['Detail timings (overlap top-level stages; do not add)',result.detail]]){
    lines.push('',title+':');
    for(const stage of table){
      lines.push(`  ${stage.name}: ${fmt(stage.ms)}; active in ${stage.active}/${result.ranked.length} units`);
      for(const item of stage.top)lines.push(`    ${rel(item.source)}: ${fmt(item.ms)} (${item.calls} calls)`);
    }
  }
  lines.push('', 'These are single serial samples, not a parallel critical path or measured build speedup. OS caches are not flushed. Header changes are not tracked. Detail timings may overlap stage timings; compiler totals include uninstrumented work.');
  return lines.join('\n');
}

function create_build_performance_commands(vscode,context,deps={}){
  const output=vscode.window.createOutputChannel('Ultima Build Performance');
  context.subscriptions.push(output);let busy=false,latest=null,disposed=false;
  const profiles=require('./profile-history');
  const historyCommands=profiles.create_profile_history_commands(vscode,context,()=>latest,output);
  const dashboardCommands=require('./profile-dashboard').create_dashboard_commands(vscode,context);
  context.subscriptions.push({dispose(){disposed=true;}});
  const trusted=()=>!disposed&&vscode.workspace.isTrusted===true;
  const log=text=>output.appendLine(output_text(text));
  const capture=async(scaling=false,units=false)=>{
    if(busy){vscode.window.showWarningMessage('Build performance measurement is already running.');return;}
    busy=true;let dir;
    try{
      live(null,trusted);
      const uri=vscode.window.activeTextEditor?.document?.uri;
      const folder=uri?.scheme==='file'?vscode.workspace.getWorkspaceFolder(uri):vscode.workspace.workspaceFolders?.length===1?vscode.workspace.workspaceFolders[0]:null;
      if(folder?.uri.scheme!=='file')throw new Error('Open a local Ultima workspace.');
      const root=folder.uri.fsPath,active=uri?.scheme==='file'?uri.fsPath:undefined,platform=deps.platform??process.platform;
      const cfg=vscode.workspace.getConfiguration('ultima.build',folder.uri);
      const config=Object.fromEntries(['backend','configuration','sources','jobs','buildArgs'].map(k=>[k,cfg.get(k)]));
      if(config.backend==='cmake')throw new Error('Build performance measurement currently supports native UltimaBuild only.');
      if(!await vscode.workspace.saveAll(false))throw new Error('Save failed.');
      live(null,trusted);
      const configured=vscode.workspace.getConfiguration('ultima.diagnostics',folder.uri).get('compilerPath','');
      const compiler=(deps.find_compiler??find_compiler)([folder],context.extensionPath,configured?resolve_path(configured,root,active):'',active??'',process.env,managedCompiler(context));
      if(units){
        dir=await fsp.mkdtemp(path.join(os.tmpdir(),'ultima-unit-profile-'));
        const plan=unit_profile_plan(config,{root,active,platform,compiler},dir);
        const compilerId=profiles.compiler_identity(compiler);
        const timeout=vscode.workspace.getConfiguration('ultima.benchmarks',folder.uri).get('buildTimeout',120);
        if(!Number.isInteger(timeout)||timeout<1||timeout>600)throw new Error('Invalid benchmark buildTimeout.');
        const confirmed=await vscode.window.showWarningMessage(`Profile ${plan.entries.length} translation unit(s) serially without compiler caches?`,{modal:true},'Profile');
        if(confirmed!=='Profile')return;
        live(null,trusted);
        await withToolProgress(vscode,context,{location:vscode.ProgressLocation.Notification,title:'Ultima translation-unit profiling',cancellable:true},async(progress,token)=>{
          const result=await measure_units(plan,{token,trusted,execute:deps.execute??run_process,timeout:timeout*1000,report:message=>progress.report({message}),log});
          live(token,trusted);if(profiles.compiler_identity(compiler)!==compilerId)throw new Error('Compiler changed during profiling.');
          latest=profiles.snapshot(plan,result,compilerId);output.show(true);log(report_units(plan,result));
        });
        return;
      }
      const builderSetting=vscode.workspace.getConfiguration('ultima.debug',folder.uri).get('builderPath','');
      const builder=builderSetting?resolve_path(builderSetting,root,active):compiler&&path.join(path.dirname(compiler),platform==='win32'?'UltimaBuild.exe':'UltimaBuild');
      const info={root,active,platform,compiler,builder};
      dir=await fsp.mkdtemp(path.join(os.tmpdir(),'ultima-build-performance-'));
      for(const name of ['objects','headers','thin'])await fsp.mkdir(path.join(dir,name));
      const pair=plans(config,info,dir),key=identity(info,pair,config);
      const label=(folder.name+' / '+pair.first.profile+' / '+(pair.first.sources.length===1?path.relative(root,pair.first.sources[0]):`${pair.first.sources.length} translation units`)).slice(0,512);
      const timeout=vscode.workspace.getConfiguration('ultima.benchmarks',folder.uri).get('buildTimeout',120);
      if(!Number.isInteger(timeout)||timeout<1||timeout>600)throw new Error('Invalid benchmark buildTimeout.');
      if(scaling){
        const counts=worker_counts(config.jobs??8,pair.first.sources.length,deps.available);
        if(counts.length<2)throw new Error('Scalability comparison needs at least two translation units, configured workers and available logical CPUs.');
        const confirmed=await vscode.window.showWarningMessage(`Measure ${counts.join(', ')} worker counts? This runs ${counts.length*4} builds using isolated caches.`,{modal:true},'Measure');
        if(confirmed!=='Measure')return;
        live(null,trusted);
        await withToolProgress(vscode,context,{location:vscode.ProgressLocation.Notification,title:'Ultima compilation scalability',cancellable:true},async(progress,token)=>{
          const result=await measure_scaling(config,info,dir,{token,trusted,execute:deps.execute??run_process,timeout:timeout*1000,available:deps.available,report:message=>progress.report({message}),log});
          live(token,trusted);output.show(true);log(report_scaling(result));
        });
        return;
      }
      await withToolProgress(vscode,context,{location:vscode.ProgressLocation.Notification,title:'Ultima build performance',cancellable:true},async(progress,token)=>{
        const result=await measure(pair,{token,trusted,execute:deps.execute??run_process,timeout:timeout*1000,report:message=>progress.report({message}),log});
        live(token,trusted);
        if(identity(info,pair,config)!==key)throw new Error('Compiler or builder changed during measurement.');
        const rows=add_history(context.workspaceState.get(STATE,[]),{key,label,date:new Date().toISOString(),...result});
        await context.workspaceState.update(STATE,rows);
        output.show(true);log(report_history(rows,key));
      });
    }catch(e){log(e.message);vscode.window.showWarningMessage('Ultima build performance: '+e.message);}
    finally{if(dir)await fsp.rm(dir,{recursive:true,force:true}).catch(e=>log('Cleanup: '+e.message));busy=false;}
  };
  const show=async()=>{
    try{live(null,trusted);const rows=history(context.workspaceState.get(STATE,[]));
      const groups=new Map();for(const r of rows)groups.set(r.key,r);
      if(!groups.size){vscode.window.showInformationMessage('No build performance history. Run Ultima: Measure Build Performance first.');return;}
      const choice=await vscode.window.showQuickPick([...groups.values()].reverse().map(r=>({label:r.label,description:r.date,detail:'Configuration '+r.key.slice(0,12),key:r.key})),{placeHolder:'Select build history'});
      if(choice&&trusted()){output.show(true);log(report_history(rows,choice.key));}
    }catch(e){vscode.window.showWarningMessage(e.message);}
  };
  return {
    'ultima.measureBuildPerformance': ()=>capture(),
    'ultima.measureCompilationScalability': ()=>capture(true),
    'ultima.profileTranslationUnits': ()=>capture(false,true),
    'ultima.showBuildPerformanceHistory': show,
    ...historyCommands,
    ...dashboardCommands
  };
}
function register_build_performance(vscode, context, ...args) {
  registerHandlers(vscode, context, create_build_performance_commands(vscode, context, ...args));
}
module.exports={create_build_performance_commands,register_build_performance,isolated_options,plans,parse_stats,identity,measure,history,add_history,change,report_history,worker_counts,summarize_scaling,measure_scaling,report_scaling,unit_profile_plan,summarize_units,measure_units,report_units};
