'use strict';
const {withToolProgress}=require('./lifetime');
const {registerHandlers}=require('./command-groups');
const fs = require('node:fs');
const fsp = require('node:fs/promises');
const os = require('node:os');
const path = require('node:path');
const { spawn } = require('node:child_process');
const { find_compiler } = require('./diagnostics');
const { resolve_path } = require('./debugger');
const { managedCompiler } = require('./toolchain');
const { source_ok } = require('./benchmarks');
const { run_process, output_text, status_message } = require('./testing');
const { parse_metrics, render_metrics } = require('./object-metrics');
const LEVELS = ['Odev','O0','O1','O2','O3','Os','Oz'];
const SCHEME = 'ultima-generated';
const OUTPUT_LIMIT = 2 * 1024 * 1024;
const ARTIFACT_LIMIT = 64 * 1024 * 1024;
const DOCUMENT_LIMIT = 16;
function levels(mode) {
  if (mode === 'assembly' || mode === 'metrics') return LEVELS.slice();
  if (mode === 'ir') return ['O2','O3'];
  throw new Error('Unknown inspection mode.');
}
function executable(file, platform) {
  try {
    if (!path.isAbsolute(file) || !fs.statSync(file).isFile()) return false;
    if (platform !== 'win32') fs.accessSync(file,fs.constants.X_OK);
    return true;
  } catch { return false; }
}
function find_tool(mode, configured, info, env = process.env) {
  levels(mode);
  const name = (mode === 'ir' ? 'llvm-dis' : 'llvm-objdump') + (info.platform === 'win32' ? '.exe' : '');
  if (configured) {
    const candidate = resolve_path(configured,info.root,info.active);
    return executable(candidate,info.platform) ? candidate : null;
  }
  const systemPath = Object.entries(env).find(([key])=>key.toLowerCase()==='path')?.[1] ?? '';
  const dirs = [path.dirname(info.compiler), ...systemPath.split(path.delimiter).map(s=>s.replace(/^"(.*)"$/,'$1'))];
  for (const dir of dirs) {
    if (!path.isAbsolute(dir)) continue;
    const candidate = path.join(dir,name);
    if (executable(candidate,info.platform)) return candidate;
  }
  return null;
}
function plan(info, mode, level, dir) {
  if (!levels(mode).includes(level)) throw new Error('Unsupported optimization level for '+mode+'.');
  if (!source_ok(info.root,info.active,false) || !info.compiler || !executable(info.compiler,info.platform)) throw new Error('Select a saved workspace .ult file and configure Ultima.');
  if (!info.tool || !executable(info.tool,info.platform)) throw new Error('Configure the required LLVM inspection tool.');
  const name = mode === 'ir' ? 'unit.bc' : (info.platform === 'win32' ? 'unit.obj' : 'unit.o');
  const artifact = path.join(dir,name);
  return {artifact, compilerArgs:['-c','-'+level,'--no-token-dump',...(mode==='ir'?['--lto']:[]),'-o',artifact,info.active], toolArgs:mode==='ir'?['-o','-',name]:mode==='metrics'?['-h','-t','-d','--no-show-raw-insn','--disassemble-zeroes',name]:['-d',name]};
}
function live(token, current) {
  if (token?.isCancellationRequested || !current()) throw new Error('Canceled, source changed, or workspace trust unavailable.');
}
function checked(result, phase) {
  if (result.kind!=='exit'||result.code!==0) throw new Error(status_message(result,phase));
  if (result.truncated) throw new Error(phase+' output exceeded the 2 MiB limit.');
}
async function inspect(info, mode, requested, dir, token, options={}) {
  const current = options.current ?? (()=>true), log = options.log ?? (()=>{});
  const execute = options.execute ?? ((exe,args,cwd,timeout,token)=>run_process(exe,args,cwd,timeout,token,spawn,{outputLimit:OUTPUT_LIMIT}));
  const timeout = options.timeout ?? 120000;
  if (!Number.isInteger(timeout)||timeout<1000||timeout>600000) throw new Error('Inspection timeout must be 1–600 seconds.');
  if (!Array.isArray(requested)||requested.length<1||requested.length>2||new Set(requested).size!==requested.length||requested.some(x=>!levels(mode).includes(x))) throw new Error('Select one or two distinct supported optimization levels.');
  const results=[];
  for (const level of requested) {
    live(token,current);
    const stage = path.join(dir,level); await fsp.mkdir(stage);
    const p = plan(info,mode,level,stage);
    live(token,current);
    const compilation = await execute(info.compiler,p.compilerArgs,stage,timeout,token);
    live(token,current); log(compilation.output ?? ''); checked(compilation,'Compilation');
    const stat = await fsp.lstat(p.artifact).catch(()=>null);
    if (!stat?.isFile()||!stat.size||stat.size>ARTIFACT_LIMIT) throw new Error('Missing, unsafe, empty or oversized generated artifact (64 MiB limit).');
    if (mode==='ir') {
      const handle=await fsp.open(p.artifact,'r');
      try {
        const magic=Buffer.alloc(4); const {bytesRead}=await handle.read(magic,0,4,0);
        if(bytesRead!==4||!['4243c0de','dec0170b'].includes(magic.toString('hex'))) throw new Error('Compiler did not emit LLVM bitcode.');
      } finally {await handle.close();}
    }
    live(token,current);
    const rendered = await execute(info.tool,p.toolArgs,stage,timeout,token);
    live(token,current); log(rendered.stderr ?? ''); checked(rendered,mode==='ir'?'LLVM IR decoding':'Disassembly');
    if (typeof rendered.stdout!=='string'||!rendered.stdout.trim()||Buffer.byteLength(rendered.stdout)>OUTPUT_LIMIT||/[\x00-\x08\x0b\x0c\x0e-\x1f\x7f]/.test(rendered.stdout)) throw new Error('Inspection tool returned invalid or empty text.');
    if(mode==='metrics')results.push({level,metrics:parse_metrics(rendered.stdout,stat.size)});
    else results.push({level,text:rendered.stdout.replace(/\r\n/g,'\n')});
  }
  live(token,current); return results;
}
// Immutable virtual documents. Never evict entries currently open in VS Code.
function create_store(vscode) {
  const entries = new Map(); let serial=0;
  return {
    provideTextDocumentContent(uri) { return entries.get(uri.toString()) ?? 'Generated output is no longer cached. Run inspection again.'; },
    add(source,mode,results) {
      const open=new Set((vscode.workspace.textDocuments??[]).filter(d=>d.uri.scheme===SCHEME).map(d=>d.uri.toString()));
      const victims=[...entries.keys()].filter(key=>!open.has(key));
      const count=Math.max(0,entries.size+results.length-DOCUMENT_LIMIT);
      if(count>victims.length) throw new Error('Close generated code documents before opening more (16 document limit).');
      for(const key of victims.slice(0,count))entries.delete(key);
      const id=++serial;
      return results.map(({level,text})=>{
        const ext=mode==='ir'?'ll':mode==='metrics'?'txt':'asm';
        const uri=vscode.Uri.from({scheme:SCHEME,path:`/${id}/${path.basename(source)}-${level}.${ext}`});
        entries.set(uri.toString(),text);return uri;
      });
    },
    clear(){entries.clear();}
  };
}
function create_inspection_commands(vscode,context,deps={}) {
  const output=vscode.window.createOutputChannel('Ultima Generated Code');
  context.subscriptions.push(output);
  const store=create_store(vscode); let busy=false, disposed=false;
  const trusted=()=>!disposed&&vscode.workspace.isTrusted===true;
  const log=s=>output.appendLine(output_text(s));
  async function command(mode, compare=false) {
    if(busy){vscode.window.showWarningMessage('An Ultima inspection is already running.');return;}
    busy=true;let dir;
    try {
      live(null,trusted);
      const doc=vscode.window.activeTextEditor?.document;
      const folder=doc?.uri.scheme==='file'&&vscode.workspace.getWorkspaceFolder(doc.uri);
      if(folder?.uri.scheme!=='file'||!source_ok(folder.uri.fsPath,doc.uri.fsPath,false))throw new Error('Open a saved .ult file in a local workspace.');
      if(compare){mode=await vscode.window.showQuickPick(['assembly','ir','metrics'],{placeHolder:'Compare disassembly, pre-link IR or object metrics'});if(!mode)return;}
      const available=levels(mode);
      const first=await vscode.window.showQuickPick(available,{placeHolder:mode==='ir'?'Select full-LTO pre-link optimization':'Select native object optimization'});if(!first)return;
      const second=compare?await vscode.window.showQuickPick(available.filter(x=>x!==first),{placeHolder:'Select comparison optimization'}):null;
      if(compare&&!second)return;
      live(null,trusted);
      if(!await vscode.workspace.saveAll(false))throw new Error('Save all source files before inspection.');
      live(null,trusted);
      const snapshots=(vscode.workspace.textDocuments??[doc]).filter(d=>d.uri.scheme==='file'&&/\.h?ult$/.test(d.uri.fsPath)).map(d=>[d,d.version]);
      const current=()=>trusted()&&snapshots.every(([d,v])=>!d.isClosed&&!d.isDirty&&d.version===v)&&!doc.isDirty&&!doc.isClosed;
      const root=folder.uri.fsPath, active=doc.uri.fsPath;
      const config=vscode.workspace.getConfiguration('ultima.inspection',folder.uri);
      const configured=vscode.workspace.getConfiguration('ultima.diagnostics',folder.uri).get('compilerPath','');
      const compiler=(deps.find_compiler??find_compiler)([folder],context.extensionPath,configured?resolve_path(configured,root,active):'',active,process.env,managedCompiler(context));
      if(!compiler)throw new Error('Ultima compiler not found.');
      const info={root,active,compiler,platform:deps.platform??process.platform};
      info.tool=find_tool(mode,config.get(mode==='ir'?'llvmDisPath':'llvmObjdumpPath',''),info,deps.env??process.env);
      if(!info.tool)throw new Error(`LLVM tool not found. Install a compatible LLVM toolchain or set ultima.inspection.${mode==='ir'?'llvmDisPath':'llvmObjdumpPath'}.`);
      dir=await fsp.mkdtemp(path.join(os.tmpdir(),'ultima-inspection-'));
      await withToolProgress(vscode,context,{location:vscode.ProgressLocation.Notification,title:'Ultima generated code',cancellable:true},async(progress,token)=>{
        live(token,current); progress.report({message:mode==='ir'?'Generating full-LTO pre-link IR':mode==='metrics'?'Measuring native object':'Disassembling native object'});
        log(`\n${active} — ${mode} (standalone, no project build flags or linking)\nCompiler: ${compiler}\nTool: ${info.tool}`);
        const results=await inspect(info,mode,second?[first,second]:[first],dir,token,{current,log,execute:deps.execute,timeout:config.get('timeout',120)*1000});
        live(token,current);
        const display=mode==='metrics'?[{level:results.map(r=>r.level).join('-vs-'),text:render_metrics(results)}]:results;
        if(display.some(r=>Buffer.byteLength(r.text)>OUTPUT_LIMIT))throw new Error('Generated report exceeded the 2 MiB limit.');
        const uris=store.add(active,mode,display);
        if(compare&&mode!=='metrics')await vscode.commands.executeCommand('vscode.diff',uris[0],uris[1],`${path.basename(active)}: -${first} vs -${second} (${mode==='ir'?'pre-link IR':'disassembly'})`);
        else await vscode.window.showTextDocument(await vscode.workspace.openTextDocument(uris[0]),{preview:false,viewColumn:vscode.ViewColumn.Beside});
      });
    } catch(error){log(error.message);vscode.window.showWarningMessage('Ultima inspection: '+error.message);}
    finally{if(dir)await fsp.rm(dir,{recursive:true,force:true}).catch(e=>log('Cleanup: '+e.message));busy=false;}
  }
  context.subscriptions.push({dispose(){disposed=true;store.clear();}});
  context.subscriptions.push(vscode.workspace.registerTextDocumentContentProvider(SCHEME,store));
  return {
    'ultima.inspectAssembly': ()=>command('assembly'),
    'ultima.inspectIR': ()=>command('ir'),
    'ultima.inspectObjectMetrics': ()=>command('metrics'),
    'ultima.compareGeneratedCode': ()=>command(null,true)
  };
}
function register_inspection(vscode, context, ...args) {
  registerHandlers(vscode, context, create_inspection_commands(vscode, context, ...args));
}
module.exports={create_inspection_commands,levels,find_tool,plan,inspect,create_store,register_inspection};
