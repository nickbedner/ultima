'use strict';
const {withToolProgress}=require('./lifetime');
const {registerHandlers}=require('./command-groups');
const fs=require('node:fs');
const fsp=require('node:fs/promises');
const os=require('node:os');
const path=require('node:path');
const {classify,inspect,object_symbols,render}=require('./binary-inspection');
const {find_tool}=require('./code-inspection');
const {output_text}=require('./testing');
const LIMIT=128*1024*1024, MEMBERS=512, INPUTS=16, OBJECTS=128, SYMBOLS=100000;
const AR='!<arch>\n', THIN='!<thin>\n';
function live(options={}){
  if(options.token?.isCancellationRequested||options.current?.()===false)throw Error('Canceled or workspace trust unavailable.');
  if(options.deadline!==undefined&&Date.now()>=options.deadline)throw Error('Archive inspection deadline exceeded.');
}
function number(text){if(!/^\d+$/.test(text.trim()))throw Error('Invalid archive size or name offset.');const n=Number(text);if(!Number.isSafeInteger(n))throw Error('Archive integer exceeds safe range.');return n;}
function label(b){const s=b.toString('utf8');if(!s||s.includes('\ufffd')||/[\x00-\x1f\x7f-\x9f]/.test(s)||s.length>4096)throw Error('Invalid archive member name.');return s;}
function parse_archive(b){
  if(!Buffer.isBuffer(b)||b.length>LIMIT)throw Error('Archive exceeds 128 MiB limit.');
  const magic=b.subarray(0,8).toString('ascii');
  if(magic===THIN)throw Error('Thin archives reference external files and are not supported.');
  if(magic!==AR)throw Error('Not a regular ar archive.');
  let pos=8, table=null, headers=0;const members=[];
  while(pos<b.length){
    if(++headers>MEMBERS+8)throw Error('Archive header limit exceeded.');
    if(pos+60>b.length||b.toString('ascii',pos+58,pos+60)!=='`\n')throw Error('Malformed archive member header.');
    const raw=b.toString('ascii',pos,pos+16).trimEnd(), size=number(b.toString('ascii',pos+48,pos+58));
    const start=pos+60,end=start+size,next=end+(size%2);if(next>b.length||(size%2&&b[end]!==10))throw Error('Truncated archive member or invalid padding.');
    let data=b.subarray(start,end),name;
    pos=next;
    if(raw==='/'||raw==='/SYM64/')continue; // GNU/COFF linker index
    if(raw==='//'){if(table)throw Error('Duplicate archive name table.');table=data;continue;}
    if(raw.startsWith('#1/')){
      const n=number(raw.slice(3));if(n===0||n>data.length||n>4096)throw Error('Invalid BSD extended name.');
      let nameEnd=n;while(nameEnd&&data[nameEnd-1]===0)nameEnd--;
      name=label(data.subarray(0,nameEnd));data=data.subarray(n);
    }else if(/^\/\d+$/.test(raw)){
      const n=number(raw.slice(1));if(!table||n>=table.length||(n&&table[n-1]!==10&&table[n-1]!==0))throw Error('Invalid archive name table offset.');
      let endName=n;while(endName<table.length&&table[endName]!==10&&table[endName]!==0)endName++;
      if(endName===table.length)throw Error('Unterminated archive name.');
      if(table[endName]===10&&table[endName-1]===47)endName--;
      name=label(table.subarray(n,endName));
    }else{
      if(raw.startsWith('/'))throw Error('Unsupported archive metadata entry.');
      name=label(b.subarray(start-60,start-60+16).subarray(0,raw.length-(raw.endsWith('/')?1:0)));
    }
    if(['__.SYMDEF','__.SYMDEF SORTED','__.SYMDEF_64','__.SYMDEF_64 SORTED'].includes(name))continue;
    if(members.length>=MEMBERS)throw Error('Archive member limit exceeded.');
    let header=null;try{const h=classify(data);if(h.kind==='object')header=h;}catch{}
    members.push({index:members.length+1,name,data,header});
  }
  return members;
}
async function read_archive(file,options={}){
  live(options);const handle=await fsp.open(file,fs.constants.O_RDONLY|(fs.constants.O_NONBLOCK??0));
  try{
    const before=await handle.stat({bigint:true});if(!before.isFile()||before.size<8n||before.size>BigInt(LIMIT))throw Error('Select a regular archive up to 128 MiB.');
    const buf=Buffer.alloc(Number(before.size));let offset=0;
    while(offset<buf.length){live(options);const {bytesRead}=await handle.read(buf,offset,Math.min(1024*1024,buf.length-offset),offset);if(!bytesRead)throw Error('Archive changed during read.');offset+=bytesRead;}
    const after=await handle.stat({bigint:true});if(['size','mtimeNs','ctimeNs'].some(k=>before[k]!==after[k]))throw Error('Archive changed during read.');
    live(options);return parse_archive(buf);
  }finally{await handle.close();}
}
function member_label(m){return `#${m.index} ${m.name}`;}
function listing(file,members){return ['Ultima static archive snapshot',file,`${members.length} members (linker indexes excluded)`,...members.map(m=>`${member_label(m)} | ${m.data.length} bytes | ${m.header?`${m.header.family}, ${m.header.bits}-bit, machine ${m.header.machine}`:'unsupported or non-native member'}`)].join('\n');}
async function member_report(member,tool,options){
  live(options);if(!member.header)throw Error('Selected member is not a supported native relocatable object.');
  const dir=await fsp.mkdtemp(path.join(os.tmpdir(),'ultima-ar-'));
  try{
    // Member names are data, never paths. No archive is extracted to the workspace.
    const temp=path.join(dir,'member.o');await fsp.writeFile(temp,member.data,{flag:'wx'});
    return await inspect_object(temp,tool,options);
  }finally{await fsp.rm(dir,{recursive:true,force:true});}
}
async function inspect_object(file,tool,options){
  live(options);const timeout=options.deadline===undefined?options.timeout:Math.min(options.timeout,options.deadline-Date.now());
  if(timeout<1000)throw Error('Archive inspection deadline exceeded.');
  const r=await inspect(file,tool,timeout,options.token,{current:()=>{live(options);return true;},execute:options.execute});
  live(options);if(r.header.kind!=='object')throw Error('Select relocatable objects or regular static archives.');return r;
}
const architecture=h=>JSON.stringify([h.family,h.machine,h.subtype??null,h.bits,h.endian]);
function analyze(units){
  if(!units.length||units.length>OBJECTS)throw Error('Select 1–128 native objects or archive members.');
  const groups=new Map();let total=0;
  for(const u of units){const key=architecture(u.header);let g=groups.get(key);if(!g)groups.set(key,g={header:u.header,units:[],defs:new Map(),refs:new Map()});g.units.push(u.label);
    for(const [names,map] of [[u.defined,g.defs],[u.required,g.refs]])for(const name of new Set(names)){
      if(++total>SYMBOLS)throw Error('Aggregate symbol occurrence limit exceeded.');let list=map.get(name);if(!list)map.set(name,list=[]);list.push(u.label);
    }
  }
  return [...groups.values()].map(g=>({header:g.header,units:g.units,duplicates:[...g.defs].filter(([,p])=>p.length>1).sort(),unmatched:[...g.refs].filter(([n])=>!g.defs.has(n)).sort(),matched:[...g.refs].filter(([n])=>g.defs.has(n)).map(([n,refs])=>[n,refs,g.defs.get(n)]).sort()}));
}
function analysis_report(groups){
  const out=[];let bytes=0;function line(s=''){bytes+=Buffer.byteLength(s)+1;if(bytes>4*1024*1024)throw Error('Analysis report exceeds 4 MiB.');out.push(s);}
  line('Ultima multi-object symbol inventory');line('Potential name matches only; not a linker simulation or ABI check.');line('All inspected archive members are included, even if a real linker would not extract them.');line('Duplicate candidates may be legal COMDAT/coalesced definitions or unused archive members. Weak/common/absolute/local definitions are excluded where identifiable.');
  if(groups.length>1)line('Different architectures or formats detected; analyzed separately.');
  for(const g of groups){line();line(`Architecture: ${architecture(g.header)} | ${g.units.length} objects`);for(const u of g.units)line('  '+u);
    line(`Potential duplicate definitions: ${g.duplicates.length}`);for(const [n,p] of g.duplicates){line('  '+n);for(const u of p)line('    '+u);}
    line(`Unmatched strong undefined names in selection: ${g.unmatched.length}`);for(const [n,r] of g.unmatched){line('  '+n);for(const u of r)line('    required by '+u);}
    line(`Potentially matched names: ${g.matched.length}`);for(const [n,r,p] of g.matched){line('  '+n);for(const u of r)line('    required by '+u);for(const u of p)line('    provided by '+u);}
  }return out.join('\n');
}
async function collect(files,tool,options){
  if(!files.length||files.length>INPUTS)throw Error('Select 1–16 files.');const units=[],seen=new Set();let occurrences=0;
  function add(r,label){if(units.length>=OBJECTS)throw Error('128-object analysis limit exceeded.');const symbols=object_symbols(r.raw,r.header);occurrences+=symbols.required.length+symbols.defined.length;if(occurrences>SYMBOLS)throw Error('Aggregate symbol occurrence limit exceeded.');units.push({label,header:r.header,...symbols});}
  for(const input of files){live(options);const file=await fsp.realpath(input);const key=process.platform==='win32'?file.toLowerCase():file;if(seen.has(key))continue;seen.add(key);
    const h=await fsp.open(file,fs.constants.O_RDONLY|(fs.constants.O_NONBLOCK??0));let magic;try{if(!(await h.stat()).isFile())throw Error('Select regular files.');const b=Buffer.alloc(8);await h.read(b,0,8,0);magic=b.toString('ascii');}finally{await h.close();}
    if(magic===AR||magic===THIN){const members=await read_archive(file,options);if(members.some(m=>!m.header))throw Error('Archive has unsupported members; complete analysis refused: '+file);if(units.length+members.length>OBJECTS)throw Error('128-object analysis limit exceeded.');
      for(const m of members)add(await member_report(m,tool,options),`${file} (${member_label(m)})`);
    }else add(await inspect_object(file,tool,options),file);
  }return analyze(units);
}
function create_archive_inspection_commands(vscode,context,deps={}){
  const output=vscode.window.createOutputChannel('Ultima Archive Inspection');
  context.subscriptions.push(output);let busy=false,disposed=false;
  const current=()=>!disposed&&vscode.workspace.isTrusted===true;
  async function command(multi){if(busy)return;busy=true;try{
    live({current});const folders=(vscode.workspace.workspaceFolders??[]).filter(f=>f.uri.scheme==='file');if(!folders.length)throw Error('Open a trusted local workspace.');
    const folder=folders.length===1?folders[0]:(await vscode.window.showQuickPick(folders.map(folder=>({label:folder.name,description:folder.uri.fsPath,folder}))))?.folder;if(!folder)return;
    const selection=await vscode.window.showOpenDialog({defaultUri:folder.uri,canSelectFiles:true,canSelectFolders:false,canSelectMany:multi,openLabel:multi?'Analyze objects and archives':'Open archive'});if(!selection?.length)return;
    if(selection.some(u=>u.scheme!=='file'))throw Error('Select local files.');live({current});const files=selection.map(u=>u.fsPath),config=vscode.workspace.getConfiguration('ultima.inspection',folder.uri),timeout=config.get('timeout',120)*1000;
    if(!Number.isInteger(timeout)||timeout<1000||timeout>600000)throw Error('Invalid inspection timeout.');
    const root=folder.uri.fsPath;
    const tool=()=>{const p=(deps.find_tool??find_tool)('assembly',config.get('llvmObjdumpPath',''),{root,active:files[0],compiler:path.join(root,'.no-compiler'),platform:process.platform});if(!p)throw Error('Install llvm-objdump or configure ultima.inspection.llvmObjdumpPath.');return p;};
    const progress=(title,fn)=>withToolProgress(vscode,context,{location:vscode.ProgressLocation.Notification,title,cancellable:true},(_,token)=>fn({current,token,timeout,deadline:Date.now()+timeout,execute:deps.execute}));
    function show(text){live({current});output.clear();output.appendLine(output_text(text));output.show(true);}
    if(multi){const report=await progress('Ultima multi-object analysis',async options=>analysis_report(await collect(files,tool(),options)));show(report);}
    else{const members=await progress('Reading static archive',options=>read_archive(files[0],options));show(listing(files[0],members));
      const m=(await vscode.window.showQuickPick(members.filter(m=>m.header).map(m=>({label:member_label(m),description:`${m.data.length} bytes`,m})),{placeHolder:'Inspect a member (Esc to keep inventory)'}))?.m;if(!m)return;
      const report=await progress('Inspecting archive member',options=>member_report(m,tool(),options));show(render({...report,file:`${files[0]} (${member_label(m)})`}));}
  }catch(e){if(!disposed)vscode.window.showWarningMessage('Ultima archive inspection: '+e.message);}finally{busy=false;}}
  context.subscriptions.push({dispose(){disposed=true;}});
  return {
    'ultima.inspectArchive': ()=>command(false),
    'ultima.analyzeObjects': ()=>command(true)
  };
}
function register_archive_inspection(vscode, context, ...args) {
  registerHandlers(vscode, context, create_archive_inspection_commands(vscode, context, ...args));
}
module.exports={create_archive_inspection_commands,parse_archive,read_archive,listing,member_report,analyze,analysis_report,collect,register_archive_inspection};
