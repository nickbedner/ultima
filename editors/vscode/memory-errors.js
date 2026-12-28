'use strict';
const {withToolProgress}=require('./lifetime');
const {registerHandlers}=require('./command-groups');
const fs=require('node:fs');
const fsp=require('node:fs/promises');
const path=require('node:path');
const {spawn}=require('node:child_process');
const {run_process,output_text,status_message}=require('./testing');
const {read_profile}=require('./flamegraph');
const {settings}=require('./native-profile');
const LIMIT=8*1024*1024, MAX_ERRORS=1000, MAX_FRAMES=20000;
function text_lines(text){
  if(typeof text!=='string'||Buffer.byteLength(text)>LIMIT)throw Error('Memory report exceeds 8 MiB.');
  text=text.replace(/^\ufeff/,'').replace(/\x1b\[[0-9;]*m/g,'').replace(/\r\n/g,'\n');
  if(/[\x00-\x08\x0b-\x1f\x7f-\x9f\ufffd]/.test(text))throw Error('Invalid memory report text.');
  return text.split('\n');
}
function counter(s){const n=Number(s.replace(/,/g,''));if(!/^\d[\d,]*$/.test(s)||!Number.isSafeInteger(n)||n<0)throw Error('Invalid Memcheck counter.');return n;}
function location(file,line,column){
  const l=Number(line),c=Number(column??1);
  if(!file||file.length>4096||!Number.isSafeInteger(l)||l<1||!Number.isSafeInteger(c)||c<1||/[\x00-\x1f]/.test(file))return null;
  return {file,line:l,column:c};
}
function mem_frame(s){
  const m=/^\s*(?:at|by) 0x[\da-f]+: (.*)$/i.exec(s);if(!m)return null;
  const tail=/\(([^()]+):(\d+)\)\s*$/.exec(m[1]);
  return {text:s.trim(),location:tail?location(tail[1],tail[2]):null};
}
function sanitizer_frame(s){
  if(!/^\s*#\d+\s+0x[\da-f]+\b/i.test(s))return null;
  // Prefer an explicit absolute path (including spaces). Relative paths must
  // be a single token; ambiguous symbol-only frames are kept without links.
  const t=s.trim();
  const m=/(?:\s)((?:[A-Za-z]:[\\/]|\/)[^\r\n]*?\.(?:h?ult|c|h|cc|cpp|cxx|hpp|swift)):(\d+)(?::(\d+))?(?:\s+\(.*\))?$/i.exec(t)
    ?? /\s([^\s]+\.(?:h?ult|c|h|cc|cpp|cxx|hpp|swift)):(\d+)(?::(\d+))?(?:\s+\(.*\))?$/i.exec(t);
  return {text:t,location:m?location(m[1],m[2],m[3]):null};
}
function parse(text){
  const lines=text_lines(text),errors=[];let active=null,frames=0;
  function begin(message){if(errors.length>=MAX_ERRORS)throw Error('Too many memory findings.');active={message:message.slice(0,4096),frames:[]};errors.push(active);}
  function add(frame){if(frame&&active){if(++frames>MAX_FRAMES)throw Error('Too many stack frames.');active.frames.push({...frame,text:frame.text.slice(0,4096)});}}
  const mem=lines.some(s=>/^==\d+== Memcheck, a memory error detector/.test(s));
  if(mem){let summary=null,pid=null;
    for(const line of lines){const m=/^==(\d+)==(?: (.*))?$/.exec(line);if(!m)continue;
      if(pid===null)pid=m[1];if(pid!==m[1])throw Error('Mixed-process Memcheck reports are unsupported.');const s=m[2]??'';
      const total=/^ERROR SUMMARY: ([\d,]+) errors? from ([\d,]+) contexts?\b/.exec(s);
      if(total){if(summary)throw Error('Multiple Memcheck summaries.');summary={errors:counter(total[1]),contexts:counter(total[2])};active=null;continue;}
      if(/^(?:Invalid (?:read|write|free|jump)|Mismatched free|Use of uninitialised|Conditional jump or move|Syscall param|Jump to the invalid address|Source and destination overlap|Argument .* has a fishy|.* bytes in .* blocks? are (?:definitely|indirectly|possibly) lost|.* bytes in .* blocks? are still reachable|.* bytes in .* blocks? (?:are|is) lost)/i.test(s))begin(s);
      else if(!s.trim())active=null;
      else add(mem_frame(s));
    }
    return {kind:'memcheck',complete:summary!==null,summary,errors};
  }
  let summaries=0,headers=0;
  for(const line of lines){
    const m=/^(?:==\d+==)?ERROR: (AddressSanitizer|LeakSanitizer): (.+)$/.exec(line);
    if(m){headers++;begin(m[1]+': '+m[2]);continue;}
    if(/^SUMMARY: (?:AddressSanitizer|LeakSanitizer): /.test(line)&&active){summaries++;active=null;continue;}
    if(active&&/^\s*(?:Direct|Indirect) leak of \d+ byte/.test(line)){begin(line.trim());continue;}
    add(sanitizer_frame(line));
  }
  if(!errors.length)throw Error('Expected a Memcheck or AddressSanitizer/LeakSanitizer report.');
  return {kind:'sanitizer',complete:summaries===headers&&active===null,summary:null,errors};
}
function describe(report){
  const title=report.kind==='memcheck'?'Valgrind Memcheck':'AddressSanitizer / LeakSanitizer';
  return [title+' (recognized findings: '+report.errors.length+')',report.summary?`Reported errors: ${report.summary.errors}; contexts: ${report.summary.contexts} (Valgrind policy; leak categories may not count as errors).`:'No numeric Memcheck summary.',report.complete?'Summary present; this is not proof of memory safety.':'Report may be incomplete; do not interpret missing findings as a clean run.',...report.errors.flatMap((e,i)=>['',`${i+1}. ${e.message}`,...e.frames.map(f=>'  '+f.text)])].join('\n');
}
function executable(file){try{return path.isAbsolute(file)&&fs.statSync(file).isFile()&&(fs.accessSync(file,fs.constants.X_OK),true);}catch{return false;}}
function find_valgrind(configured,root,env=process.env){
  if(configured){const candidate=path.resolve(root,configured);return executable(candidate)?candidate:null;}
  for(const dir of (env.PATH??'').split(path.delimiter)){if(!path.isAbsolute(dir))continue;const candidate=path.join(dir,'valgrind');if(executable(candidate))return candidate;}return null;
}
async function capture(info,cfg,dir,token,{current=()=>true,execute=(exe,args,cwd,timeout,t)=>run_process(exe,args,cwd,timeout,t,spawn,{outputLimit:1024*1024})}={}){
  const live=()=>{if(token?.isCancellationRequested||!current())throw Error('Canceled or workspace trust unavailable.');};live();
  if(info.platform!=='linux'||!executable(info.program)||!executable(info.tool))throw Error('Linux executable and Valgrind required.');
  if(!Number.isInteger(cfg.seconds)||cfg.seconds<1||cfg.seconds>120||!Array.isArray(cfg.args)||cfg.args.length>128||cfg.args.some(a=>typeof a!=='string'||a.length>4096||a.includes('\0')))throw Error('Invalid memory check settings.');
  const raw=path.join(dir,'memcheck.txt');if(raw.includes('%'))throw Error('Choose an output directory without percent signs (Valgrind expands log names).');
  const r=await execute(info.tool,['--tool=memcheck','--leak-check=full','--show-leak-kinds=all','--errors-for-leak-kinds=definite,possible','--track-origins=yes','--trace-children=no','--error-exitcode=97','--log-file='+raw,'--',info.program,...cfg.args],info.cwd,cfg.seconds*1000,token);
  live();if(r.kind!=='exit')throw Error(status_message(r,'Memcheck'));
  const report=parse(await read_profile(raw));live();if(report.kind!=='memcheck'||!report.complete)throw Error('Memcheck did not produce a complete report.');
  return {report,raw,exitCode:r.code};
}
function inside(root,file){const rel=path.relative(root,file);return rel!==''&&rel!=='..'&&!rel.startsWith('..'+path.sep)&&!path.isAbsolute(rel);}
async function source_target(root,loc){
  if(!loc||!(/\.(?:h?ult|c|h|cc|cpp|cxx|hpp|swift)$/i.test(loc.file)))return null;
  // Do not reinterpret Windows drive paths or UNC paths on another platform.
  if(process.platform!=='win32'&&/^(?:[A-Za-z]:|\\)/.test(loc.file))return null;
  try{const base=await fsp.realpath(root),file=await fsp.realpath(path.resolve(base,loc.file));if(!inside(base,file)||!(await fsp.stat(file)).isFile())return null;return {...loc,file};}catch{return null;}
}
function create_memory_errors_commands(vscode,context,deps={}){
  const output=vscode.window.createOutputChannel('Ultima Memory Errors');
  context.subscriptions.push(output);let disposed=false,busy=false;
  const trusted=()=>!disposed&&vscode.workspace.isTrusted===true;
  const live=()=>{if(!trusted())throw Error('Trusted local workspace required.');};
  async function pick_file(folder,label,dirs=false){const p=await vscode.window.showOpenDialog({defaultUri:folder.uri,canSelectFiles:!dirs,canSelectFolders:dirs,canSelectMany:false,openLabel:label});if(!p?.length)return null;if(p[0].scheme!=='file')throw Error('Select a local path.');return p[0].fsPath;}
  async function navigate(folder,report){
    const entries=[],seen=new Set();
    scan: for(const e of report.errors)for(const f of e.frames){const l=f.location;if(!l)continue;const key=JSON.stringify(l);if(seen.has(key))continue;seen.add(key);const target=await source_target(folder.uri.fsPath,l);live();if(target)entries.push({label:path.relative(folder.uri.fsPath,target.file)+':'+target.line+':'+target.column,description:e.message,detail:f.text,target});if(entries.length>=500||seen.size>=2000)break scan;} // bounded filesystem lookups and UI
    if(!entries.length)return;
    const choice=await vscode.window.showQuickPick(entries.slice(0,500),{placeHolder:'Open a source location from the memory report (Esc to close)'});if(!choice)return;
    live();const loc=await source_target(folder.uri.fsPath,choice.target);live();if(!loc)return;
    const doc=await vscode.workspace.openTextDocument(vscode.Uri.file(loc.file));live();if(loc.line>doc.lineCount||loc.column>doc.lineAt(loc.line-1).text.length+1)throw Error('Source location no longer matches the current file.');
    const p=new vscode.Position(loc.line-1,loc.column-1);await vscode.window.showTextDocument(doc,{selection:new vscode.Range(p,p)});
  }
  async function command(record){if(busy)return;busy=true;let dir,keep=false;try{
    live();const folders=(vscode.workspace.workspaceFolders??[]).filter(f=>f.uri.scheme==='file');if(!folders.length)throw Error('Open a trusted local workspace.');
    const folder=folders.length===1?folders[0]:(await vscode.window.showQuickPick(folders.map(folder=>({label:folder.name,description:folder.uri.fsPath,folder})),{placeHolder:'Select workspace (relative report paths resolve here)'}))?.folder;if(!folder)return;
    let info,cfg,file;
    if(record){if((deps.platform??process.platform)!=='linux')throw Error('Integrated Memcheck recording requires Linux. Import existing reports on other platforms.');
      const conf=vscode.workspace.getConfiguration('ultima.profiling',folder.uri);cfg=settings(conf);const tool=find_valgrind(conf.get('valgrindPath',''),folder.uri.fsPath,deps.env??process.env);if(!tool)throw Error('Install Valgrind or configure ultima.profiling.valgrindPath.');
      const program=await pick_file(folder,'Select executable to check under Memcheck');if(!program)return;const parent=await pick_file(folder,'Select parent directory for memory report',true);if(!parent)return;live();info={platform:'linux',tool,program:await fsp.realpath(program),cwd:folder.uri.fsPath};dir=await fsp.mkdtemp(path.join(parent,'ultima-memcheck-'));
    }else{file=await pick_file(folder,'Select Memcheck or sanitizer text report');if(!file)return;}
    let report;await withToolProgress(vscode,context,{location:vscode.ProgressLocation.Notification,title:'Ultima memory error check',cancellable:true},async(_,token)=>{
      live();if(record){const r=await capture(info,cfg,dir,token,{current:trusted,execute:deps.execute});live();keep=true;report=r.report;output.appendLine(output_text('Saved: '+r.raw+'\nProcess exit code: '+r.exitCode+' (97 is reserved for detected errors; the program can also return it).'));}
      else report=parse(await read_profile(file));live();if(token.isCancellationRequested)throw Error('Canceled.');output.appendLine(output_text(describe(report)));output.show(true);
    });if(report){live();await navigate(folder,report);}
  }catch(e){if(!disposed)vscode.window.showWarningMessage('Ultima memory errors: '+e.message);}finally{if(dir&&!keep)await fsp.rm(dir,{recursive:true,force:true}).catch(()=>{});busy=false;}}
  context.subscriptions.push({dispose(){disposed=true;}});
  return {
    'ultima.runMemcheck': ()=>command(true),
    'ultima.openMemoryErrors': ()=>command(false)
  };
}
function register_memory_errors(vscode, context, ...args) {
  registerHandlers(vscode, context, create_memory_errors_commands(vscode, context, ...args));
}
module.exports={create_memory_errors_commands,parse,describe,find_valgrind,capture,source_target,register_memory_errors};
