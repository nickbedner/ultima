'use strict';
const {withToolProgress}=require('./lifetime');
const {registerHandlers}=require('./command-groups');
const fs = require('node:fs');
const fsp = require('node:fs/promises');
const path = require('node:path');
const { spawn } = require('node:child_process');
const { source_ok } = require('./benchmarks');
const { find_compiler } = require('./diagnostics');
const { managedCompiler } = require('./toolchain');
const { resolve_path, string_array } = require('./debugger');
const { make_plan, validate_files } = require('./build-run');
const { run_process, output_text, status_message } = require('./testing');
const OUTPUT_LIMIT = 2 * 1024 * 1024;
const TRACE_LIMIT = 128 * 1024 * 1024;
const OPTS = ['Odev','O0','O1','O2','O3','Os','Oz'];
function executable(file, platform) {
  if (typeof file !== 'string' || !path.isAbsolute(file)) return false;
  try { if (!fs.statSync(file).isFile()) return false; if (platform !== 'win32') fs.accessSync(file,fs.constants.X_OK); return true; } catch { return false; }
}
function tool_for(platform, configured, root, env=process.env) {
  if (platform === 'darwin') return executable('/usr/bin/xcrun',platform) ? '/usr/bin/xcrun' : null;
  if (platform !== 'linux') return null;
  if (configured) { const candidate=resolve_path(configured,root); return executable(candidate,platform)?candidate:null; }
  for (const dir of (env.PATH??'').split(path.delimiter)) {
    if (!path.isAbsolute(dir)) continue;
    const candidate=path.join(dir,'perf'); if(executable(candidate,platform)) return candidate;
  }
  return null;
}
function integer(n,min,max,label) {
  if(!Number.isInteger(n)||n<min||n>max)throw new Error(`${label} must be an integer from ${min} to ${max}.`);
  return n;
}
function settings(config) {
  const args=string_array(config.get('args',[]),'profiling args');
  if(args.length>128||args.some(a=>a.length>4096))throw new Error('Too many or oversized profiling arguments.');
  return {args,seconds:integer(config.get('duration',30),1,120,'Profile duration'),frequency:integer(config.get('frequency',99),1,499,'Sampling frequency'),jobs:integer(config.get('jobs',4),1,64,'Build jobs'),buildTimeout:integer(config.get('buildTimeout',120),1,600,'Build timeout')*1000};
}
function prepare_plan(info,cfg,dir,level) {
  if(!OPTS.includes(level))throw new Error('Invalid optimization level.');
  if(!source_ok(info.root,info.active,false)||!executable(info.compiler,info.platform)||!executable(info.builder,info.platform))throw new Error('Open a saved Ultima source and configure Ultima and UltimaBuild.');
  const program=path.join(dir,info.platform==='win32'?'profile.exe':'profile');
  const p=make_plan({configuration:'Release',sources:[],program,cwd:info.root,jobs:cfg.jobs,args:[],buildArgs:[]},info);
  validate_files(p);
  p.driverArgs.splice(2,1,...(info.platform==='darwin'?[]:['-g']),'-'+level);
  return p;
}
function capture_plan(info,cfg,dir) {
  if(!['linux','darwin'].includes(info.platform))throw new Error('Automatic recording is available on Linux and macOS.');
  if(!executable(info.program,info.platform)||!executable(info.tool,info.platform))throw new Error('Select an executable and install the native profiling tool.');
  const args=string_array(cfg.args,'profiling args');
  const seconds=integer(cfg.seconds,1,120,'Profile duration');
  if(info.platform==='linux') {
    const frequency=integer(cfg.frequency,1,499,'Sampling frequency');
    const artifact=path.join(dir,'perf.data');
    return {artifact,record:['record','-e','cpu-clock:u','-F',String(frequency),'--call-graph','dwarf,8192','--max-size=96M','-o',artifact,'--',info.program,...args],
      report:['report','--stdio','--no-children','--sort','dso,symbol','--call-graph','graph,0.5,callee','-i',artifact],timeout:seconds*1000};
  }
  const artifact=path.join(dir,'profile.trace');
  return {artifact,record:['xctrace','record','--template','Time Profiler','--no-prompt','--time-limit',seconds+'s','--output',artifact,'--launch','--',info.program,...args],
    report:['xctrace','export','--input',artifact,'--toc'],timeout:(seconds+30)*1000};
}
function live(token,current) { if(token?.isCancellationRequested||!current())throw new Error('Canceled or workspace trust unavailable.'); }
function checked(result,phase) {
  if(result.kind==='canceled')throw new Error(phase+' canceled.');
  if(result.kind!=='exit'||result.code!==0)throw new Error(status_message(result,phase));
}
const execute_default=(exe,args,cwd,timeout,token)=>run_process(exe,args,cwd,timeout,token,spawn,{outputLimit:OUTPUT_LIMIT});
async function prepare(info,cfg,dir,level,token,{execute=execute_default,current=()=>true,log=()=>{}}={}) {
  live(token,current);const plan=prepare_plan(info,cfg,dir,level);
  const result=await execute(plan.builder,plan.driverArgs,dir,cfg.buildTimeout,token);
  live(token,current);log(result.output??'');checked(result,'Profiling build');
  if(!executable(plan.program,info.platform)||!(await fsp.lstat(plan.program)).isFile())throw new Error('Build did not produce a regular profiling executable.');
  return plan.program;
}
async function capture(info,cfg,dir,token,{execute=execute_default,current=()=>true,log=()=>{},progress=()=>{}}={}) {
  live(token,current);const plan=capture_plan(info,cfg,dir);
  progress('Recording CPU samples');
  const record=await execute(info.tool,plan.record,info.cwd,plan.timeout,token);
  live(token,current);log(record.output??'');checked(record,'CPU recording');
  const st=await fsp.lstat(plan.artifact).catch(()=>null);
  if(info.platform==='linux' ? !st?.isFile()||!st.size||st.size>TRACE_LIMIT : !st?.isDirectory())throw new Error('Recording did not produce a valid trace (Linux limit 128 MiB).');
  // A valid recording is useful even if the report decoder fails or exceeds the cap.
  progress('Reading CPU profile');
  const report=await execute(info.tool,plan.report,info.cwd,30000,token);
  live(token,current);log(report.stderr??'');
  const raw=report.stdout;
  const usable=report.kind==='exit'&&report.code===0&&!report.truncated&&typeof raw==='string'&&raw.trim()&&Buffer.byteLength(raw)<=OUTPUT_LIMIT&&!/[\x00-\x08\x0b\x0c\x0e-\x1f\x7f]/.test(raw);
  const notice=usable?null:report.truncated?'Report exceeded the 2 MiB capture limit; inspect the saved trace with the native tool.':'Report unavailable; inspect the saved trace with the native tool.';
  const title=info.platform==='linux'?'Linux perf CPU-clock user-mode samples (self overhead, sampled call graph; not exact execution counts)':'macOS Instruments Time Profiler (trace table of contents; open profile.trace for hotspots and call trees)';
  const text=title+'\nExecutable: '+info.program+'\nTrace: '+plan.artifact+'\n\n'+(usable?raw:notice)+'\n';
  await fsp.writeFile(path.join(dir,'report.txt'),text,{flag:'wx'});
  live(token,current);
  return {artifact:plan.artifact,text,notice};
}
function create_native_profile_commands(vscode,context,deps={}) {
  const output=vscode.window.createOutputChannel('Ultima Native CPU Profile');
  context.subscriptions.push(output);
  const platform=deps.platform??process.platform;
  let disposed=false,busy=false;
  const trusted=()=>!disposed&&vscode.workspace.isTrusted===true;
  const log=value=>{if(!disposed)output.appendLine(output_text(value));};
  async function folder_choice() {
    const folders=(vscode.workspace.workspaceFolders??[]).filter(f=>f.uri.scheme==='file');
    const doc=vscode.window.activeTextEditor?.document;
    const active=doc?.uri.scheme==='file'&&vscode.workspace.getWorkspaceFolder(doc.uri);
    if(active?.uri?.scheme==='file')return active;
    if(folders.length===1)return folders[0];
    if(!folders.length)throw new Error('Open a trusted local workspace.');
    return (await vscode.window.showQuickPick(folders.map(folder=>({label:folder.name,description:folder.uri.fsPath,folder})),{placeHolder:'Select a workspace for profiling settings'}))?.folder;
  }
  async function destination(folder) {
    const pick=await vscode.window.showOpenDialog({defaultUri:folder.uri,canSelectFiles:false,canSelectFolders:true,canSelectMany:false,openLabel:'Choose parent folder for new profile artifacts'});
    if(!pick?.length)return null;
    if(pick[0].scheme!=='file')throw new Error('Choose a local output folder.');
    live(null,trusted);
    return fsp.mkdtemp(path.join(pick[0].fsPath,'ultima-profile-'));
  }
  async function command(build) {
    if(busy){vscode.window.showWarningMessage('An Ultima native profiling operation is already running.');return;}
    busy=true;let dir,keep=false;
    try {
      live(null,trusted);const folder=await folder_choice();if(!folder)return;
      live(null,trusted);
      const root=folder.uri.fsPath;
      const config=vscode.workspace.getConfiguration('ultima.profiling',folder.uri),cfg=settings(config);
      if(!build&&platform==='win32') {
        const action=await vscode.window.showInformationMessage('Windows CPU recording is manual. Prepare an optimized executable with a PDB, then use Windows Performance Recorder / Analyzer or Visual Studio CPU Usage. Ultima does not start or stop a system-wide recording.','Prepare Executable');
        if(action==='Prepare Executable'&&trusted()){busy=false;return await command(true);}return;
      }
      let info,level,sourceCurrent=trusted;
      if(build) {
        const doc=vscode.window.activeTextEditor?.document;
        if(doc?.uri.scheme!=='file'||!source_ok(root,doc.uri.fsPath,false))throw new Error('Open a saved .ult translation unit in the selected workspace.');
        level=await vscode.window.showQuickPick(OPTS,{placeHolder:'Select profiling optimization (debug symbols on Windows/Linux)'});if(!level)return;
        live(null,trusted);if(!await vscode.workspace.saveAll(false))throw new Error('Save sources before building.');
        live(null,trusted);
        const snapshots=(vscode.workspace.textDocuments??[doc]).filter(d=>d.uri.scheme==='file'&&/\.h?ult$/.test(d.uri.fsPath)).map(d=>[d,d.version]);
        sourceCurrent=()=>trusted()&&snapshots.every(([d,v])=>!d.isClosed&&!d.isDirty&&d.version===v)&&!doc.isClosed&&!doc.isDirty;
        const active=doc.uri.fsPath;
        const configured=vscode.workspace.getConfiguration('ultima.diagnostics',folder.uri).get('compilerPath','');
        const compiler=(deps.find_compiler??find_compiler)([folder],context.extensionPath,configured?resolve_path(configured,root,active):'',active,process.env,managedCompiler(context));
        const b=vscode.workspace.getConfiguration('ultima.debug',folder.uri).get('builderPath','');
        info={root,active,compiler,builder:b?resolve_path(b,root,active):compiler&&path.join(path.dirname(compiler),platform==='win32'?'UltimaBuild.exe':'UltimaBuild'),platform};
      } else {
        if(!['linux','darwin'].includes(platform))throw new Error('Native CPU recording is not supported on this platform.');
        const picked=await vscode.window.showOpenDialog({defaultUri:folder.uri,canSelectFiles:true,canSelectFolders:false,canSelectMany:false,openLabel:'Select executable to run under the profiler'});
        if(!picked?.length)return;
        if(picked[0].scheme!=='file'||!executable(picked[0].fsPath,platform))throw new Error('Select a local native executable.');
        const program=await fsp.realpath(picked[0].fsPath);
        const tool=tool_for(platform,config.get('perfPath',''),root,deps.env??process.env);
        if(!tool)throw new Error(platform==='linux'?'Install Linux perf or configure ultima.profiling.perfPath.':'Install Xcode Instruments and select its developer directory.');
        info={program,tool,cwd:root,platform};
      }
      live(null,sourceCurrent);dir=await destination(folder);if(!dir)return;
      await withToolProgress(vscode,context,{location:vscode.ProgressLocation.Notification,title:build?'Ultima profiling build':'Ultima CPU recording',cancellable:true},async(progress,token)=>{
        live(token,sourceCurrent);
        if(build){
          const program=await prepare(info,cfg,dir,level,token,{execute:deps.execute,current:sourceCurrent,log});
          keep=true;log(`Profiling executable: ${program}\nOptimization: -${level}\nDebug symbols: ${platform==='darwin'?'not requested (snapshot limitation)':'requested'}\nStandalone source, no project build flags.`);
          vscode.window.showInformationMessage('Profiling executable saved: '+program);
        }else{
          const result=await capture(info,cfg,dir,token,{execute:deps.execute,current:trusted,log,progress:message=>progress.report({message})});
          keep=true;log(result.text);output.show(true);
          vscode.window.showInformationMessage('CPU trace saved: '+result.artifact+(result.notice?' (report unavailable)':''));
        }
      });
    } catch(error){log(error.message);if(!disposed)vscode.window.showWarningMessage('Ultima profiling: '+error.message);}
    finally{if(dir&&!keep)await fsp.rm(dir,{recursive:true,force:true}).catch(e=>log('Cleanup: '+e.message));busy=false;}
  }
  context.subscriptions.push({dispose(){disposed=true;}});
  return {
    'ultima.prepareProfilingExecutable': ()=>command(true),
    'ultima.profileNativeExecutable': ()=>command(false)
  };
}
function register_native_profile(vscode, context, ...args) {
  registerHandlers(vscode, context, create_native_profile_commands(vscode, context, ...args));
}
module.exports={create_native_profile_commands,tool_for,settings,prepare_plan,capture_plan,prepare,capture,register_native_profile};
