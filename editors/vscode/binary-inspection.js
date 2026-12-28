'use strict';
const {withToolProgress}=require('./lifetime');
const {registerHandlers}=require('./command-groups');
const fs=require('node:fs');
const fsp=require('node:fs/promises');
const path=require('node:path');
const {spawn}=require('node:child_process');
const {resolve_path}=require('./debugger');
const {find_compiler}=require('./diagnostics');
const {managedCompiler}=require('./toolchain');
const {find_tool}=require('./code-inspection');
const {run_process,output_text,status_message}=require('./testing');
const LIMIT=4*1024*1024, FILE_LIMIT=512*1024*1024;
// Reject archives, fat Mach-O and bitcode. Inspect a single native image or
// relocatable object; the tool never runs the selected binary or its loader.
function classify(b){
  if(b.length<20)throw Error('Truncated native binary header.');
  const magic=b.subarray(0,4).toString('hex');
  if(magic==='7f454c46'){
    if(![1,2].includes(b[4])||![1,2].includes(b[5])||b.length<(b[4]===1?52:64))throw Error('Invalid ELF header.');
    const le=b[5]===1,read=off=>le?b.readUInt16LE(off):b.readUInt16BE(off);
    const type=read(16);if(![1,2,3].includes(type))throw Error('Unsupported ELF file type.');
    return {family:'ELF',kind:type===1?'object':'image',machine:read(18),bits:b[4]===1?32:64,endian:le?'little':'big'};
  }
  if(['cefaedfe','cffaedfe','feedface','feedfacf'].includes(magic)){
    const le=magic.endsWith('edfe'),bits=['cffaedfe','feedfacf'].includes(magic)?64:32;
    if(b.length<(bits===64?32:28))throw Error('Truncated Mach-O header.');
    const read=off=>le?b.readUInt32LE(off):b.readUInt32BE(off),type=read(12);
    if(![1,2,6,8].includes(type))throw Error('Unsupported Mach-O file type.');
    return {family:'Mach-O',kind:type===1?'object':'image',machine:read(4),subtype:read(8),bits,endian:le?'little':'big'};
  }
  const machines=new Map([[0x14c,32],[0x8664,64],[0x1c0,32],[0x1c4,32],[0xaa64,64],[0xa641,64],[0xa64e,64],[0x5032,32],[0x5064,64]]);
  const machine=b.readUInt16LE(0);
  if(b.subarray(0,2).toString()==='MZ')return {family:'PE',kind:'image'}; // LLVM validates PE headers and reports architecture.
  if(machines.has(machine)&&b.readUInt16LE(16)===0&&b.readUInt16LE(2)>0)return {family:'COFF',kind:'object',machine,bits:machines.get(machine),endian:'little'};
  throw Error('Unsupported binary (single ELF, PE/COFF or thin Mach-O required).');
}
function plan(header){
  if(header.family==='Mach-O')return ['--macho','-p','-t',...(header.kind==='image'?['--dylibs-used','--exports-trie','--dyld-info','--rpaths']:[])];
  return ['-f','-p','-t'];
}
function object_symbols(text,header){
  if(header.kind!=='object')throw Error('Object comparison requires relocatable objects.');
  const section=text.split(/^SYMBOL TABLE:\s*$/m);if(section.length!==2)throw Error('Missing or ambiguous symbol table.');
  const required=new Set(),defined=new Set();let recognized=0;
  for(const line of section[1].split(/\r?\n/)){
    if(!line.trim())continue;
    if(header.family==='COFF'){
      if(/^AUX\b/.test(line))continue;
      const m=/^\s*\[\s*\d+\]\(sec\s+(-?\d+)\)\(fl\s+0x[0-9a-f]+\)\(ty\s+\d+\)\(scl\s+(\d+)\)\s*\(nx\s+\d+\)\s+0x([0-9a-f]+)\s+(.+)$/i.exec(line);
      if(!m)throw Error('Unrecognized COFF symbol row; comparison unavailable.');
      recognized++;const sec=Number(m[1]),cls=Number(m[2]),name=m[4].trim();
      if(cls===2&&sec===0&&/^0+$/.test(m[3]))required.add(name);
      if(cls===2&&sec>0)defined.add(name);
    }else{
      // LLVM's seven fixed flag columns preserve the distinction between
      // a strong undefined symbol, a weak reference and a local definition.
      if(header.family==='Mach-O'&&line==='Mach header')break;
      const m=/^\s*[0-9a-f]+ (.{7})\s+(\S+)\s+(.*)$/i.exec(line);
      if(!m)throw Error('Unrecognized symbol row; comparison unavailable.');
      recognized++;const flags=m[1],seg=m[2];let name=m[3].trim();
      if(header.family==='ELF'){
        const n=/^[0-9a-f]+(?:\s+(.*))?$/i.exec(name);if(!n)throw Error('Unrecognized ELF symbol size.');name=(n[1]??'').trim();
      }
      if(!name)continue;
      if(seg==='*UND*'&&!flags.includes('w')&&!flags.includes('l'))required.add(name);
      if(!seg.startsWith('*')&&flags[0]==='g'&&!flags.includes('w'))defined.add(name);
    }
  }
  return {required:[...required].sort(),defined:[...defined].sort(),recognized};
}
function compare(a,b){
  if(a.header.kind!=='object'||b.header.kind!=='object')throw Error('Select two relocatable objects, not linked executables or libraries.');
  const fields=['family','machine','subtype','bits','endian'];
  const mismatch=fields.filter(k=>a.header[k]!==b.header[k]);
  const out=['Ultima object interoperability check','Consumer: '+a.file,'Provider: '+b.file,'Exact linker names only; not a link or ABI verification.'];
  if(mismatch.length)return out.concat('','Incompatible or different header fields: '+mismatch.join(', '),'Symbol comparison skipped.').join('\n');
  const lhs=object_symbols(a.raw,a.header),rhs=object_symbols(b.raw,b.header),defs=new Set(rhs.defined);
  const matched=lhs.required.filter(x=>defs.has(x)),missing=lhs.required.filter(x=>!defs.has(x));
  out.push('',`Matched strong undefined names: ${matched.length}`, ...matched.map(x=>'  '+x),'',`Not matched by this provider: ${missing.length}`,...missing.map(x=>'  '+x),'','Other libraries may supply unmatched names. Weak, common, absolute and local definitions are not counted as providers.','Matching names and headers do not establish calling convention, parameter types, struct layout, linkage visibility or runtime compatibility.');
  return out.join('\n');
}
function render(r){
  const h=r.header;
  return ['Ultima native binary inspection','Selected binary: '+r.file,`Format: ${h.family}; ${h.kind}${h.bits?`; ${h.bits}-bit ${h.endian}-endian; machine ${h.machine}`:''}`,'Static file metadata only. No dependency was loaded or resolved.','Ordinary symbol tables are not export tables; stripped symbols may be unavailable.','ELF: NEEDED and search paths are direct declarations; dynamic table *UND* rows are imports.','PE: inspect import and export tables (including ordinals where printed).','Mach-O: inspect load commands, dylib list, dyld info and export trie.','No transitive dependency resolution or ABI signature/layout verification.','',r.raw,...(r.dynamic?['',r.dynamic]:[])].join('\n');
}
async function snapshot(file){
  if(!(await fsp.stat(file)).isFile())throw Error('Select a regular native file.');
  const handle=await fsp.open(file,fs.constants.O_RDONLY|(fs.constants.O_NONBLOCK??0));try{
    const stat=await handle.stat({bigint:true});if(!stat.isFile()||stat.size<20n||stat.size>BigInt(FILE_LIMIT))throw Error('Select a regular native file up to 512 MiB.');
    const buf=Buffer.alloc(64);const {bytesRead}=await handle.read(buf,0,64,0);
    return {header:classify(buf.subarray(0,bytesRead)),stamp:[stat.dev,stat.ino,stat.size,stat.mtimeNs,stat.ctimeNs].join(':')};
  }finally{await handle.close();}
}
async function inspect(file,tool,timeout,token,options={}){
  const current=options.current??(()=>true),execute=options.execute??((exe,args,cwd,ms,t)=>run_process(exe,args,cwd,ms,t,spawn,{outputLimit:LIMIT}));
  const live=()=>{if(!current()||token?.isCancellationRequested)throw Error('Canceled or workspace trust unavailable.');};
  if(!Number.isInteger(timeout)||timeout<1000||timeout>600000)throw Error('Invalid inspection timeout.');
  live();file=await fsp.realpath(file);const first=await snapshot(file);live();
  async function dump(args){live();const r=await execute(tool,[...args,file],path.dirname(file),timeout,token);live();
    if(r.kind!=='exit'||r.code!==0)throw Error(status_message(r,'Binary inspection'));
    if(r.truncated||typeof r.stdout!=='string'||!r.stdout.trim()||Buffer.byteLength(r.stdout)>LIMIT||/[\x00-\x08\x0b\x0c\x0e-\x1f\x7f-\x9f]/.test(r.stdout))throw Error('Invalid, empty or oversized LLVM report.');
    if(r.stderr?.trim())throw Error('LLVM reported warnings; inspection may be incomplete: '+output_text(r.stderr).slice(0,500));
    return r.stdout.replace(/\r\n/g,'\n');}
  const raw=await dump(plan(first.header));let dynamic='';
  if(first.header.family==='ELF'&&first.header.kind==='image'&&/^\s*DYNAMIC\s+off\s/m.test(raw))dynamic=await dump(['-T']);
  if((await snapshot(file)).stamp!==first.stamp)throw Error('Binary changed during inspection.');live();
  return {file,header:first.header,raw,dynamic};
}
function create_binary_inspection_commands(vscode,context,deps={}){
  const output=vscode.window.createOutputChannel('Ultima Binary Inspection');
  context.subscriptions.push(output);let busy=false,disposed=false;
  const trusted=()=>!disposed&&vscode.workspace.isTrusted===true;
  const live=()=>{if(!trusted())throw Error('Trusted local workspace required.');};
  async function pick(folder,label){const r=await vscode.window.showOpenDialog({defaultUri:folder.uri,canSelectFiles:true,canSelectFolders:false,canSelectMany:false,openLabel:label});if(!r?.length)return null;if(r[0].scheme!=='file')throw Error('Select a local binary.');return r[0].fsPath;}
  async function command(pair){if(busy)return;busy=true;try{
    live();const folders=(vscode.workspace.workspaceFolders??[]).filter(f=>f.uri.scheme==='file');if(!folders.length)throw Error('Open a trusted local workspace.');
    const folder=folders.length===1?folders[0]:(await vscode.window.showQuickPick(folders.map(folder=>({label:folder.name,description:folder.uri.fsPath,folder})),{placeHolder:'Select inspection settings workspace'}))?.folder;if(!folder)return;
    const a=await pick(folder,pair?'Select consumer object':'Select native binary');if(!a)return;
    const b=pair?await pick(folder,'Select provider object'):null;if(pair&&!b)return;live();
    const root=folder.uri.fsPath,config=vscode.workspace.getConfiguration('ultima.inspection',folder.uri),configured=vscode.workspace.getConfiguration('ultima.diagnostics',folder.uri).get('compilerPath','');
    const compiler=(deps.find_compiler??find_compiler)([folder],context.extensionPath,configured?resolve_path(configured,root,a):'',a,process.env,managedCompiler(context));
    const tool=find_tool('assembly',config.get('llvmObjdumpPath',''),{root,active:a,compiler:compiler??path.join(root,'.no-compiler'),platform:process.platform});if(!tool)throw Error('Install llvm-objdump or configure ultima.inspection.llvmObjdumpPath.');
    await withToolProgress(vscode,context,{location:vscode.ProgressLocation.Notification,title:'Ultima binary inspection',cancellable:true},async(_,token)=>{
      const opts={current:trusted,execute:deps.execute},timeout=config.get('timeout',120)*1000;
      const left=await inspect(a,tool,timeout,token,opts),right=b?await inspect(b,tool,timeout,token,opts):null;live();if(token.isCancellationRequested)throw Error('Canceled.');
      output.clear();output.appendLine(output_text(right?compare(left,right):render(left)));output.show(true);
    });
  }catch(e){if(!disposed)vscode.window.showWarningMessage('Ultima binary inspection: '+e.message);}finally{busy=false;}}
  context.subscriptions.push({dispose(){disposed=true;}});
  return {
    'ultima.inspectBinary': ()=>command(false),
    'ultima.checkObjectInterop': ()=>command(true)
  };
}
function register_binary_inspection(vscode, context, ...args) {
  registerHandlers(vscode, context, create_binary_inspection_commands(vscode, context, ...args));
}
module.exports={create_binary_inspection_commands,classify,plan,object_symbols,compare,render,inspect,register_binary_inspection};
