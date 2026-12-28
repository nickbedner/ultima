'use strict';
const {withToolProgress}=require('./lifetime');
const {registerHandlers}=require('./command-groups');
const fs=require('node:fs');
const fsp=require('node:fs/promises');
const {TextDecoder}=require('node:util');
const {output_text}=require('./testing');
const LIMIT=16*1024*1024, ROWS=150000, TOP=100;
function live(options={}){if(options.token?.isCancellationRequested||options.current?.()===false)throw Error('Canceled or workspace trust unavailable.');}
function hex(s){if(!/^(?:0x)?[\da-f]+$/i.test(s)||s.replace(/^0x/i,'').length>16)throw Error('Invalid map hexadecimal integer.');return BigInt(/^0x/i.test(s)?s:'0x'+s);}
function size(s){const n=hex(s);if(n>BigInt(Number.MAX_SAFE_INTEGER))throw Error('Map size exceeds safe integer range.');return Number(n);}
function add(a,b){const n=a+b;if(!Number.isSafeInteger(n))throw Error('Map total exceeds safe integer range.');return n;}
function row(name,address,bytes,extra={}){return {name,address,bytes,...extra};}
function within(child,parent){return child.address>=parent.address&&child.address+BigInt(child.bytes)<=parent.address+BigInt(parent.bytes);}
function parse_elf(lines,options){const sections=[],contributions=[],symbols=[];let section=null,input=null;
  for(const line of lines.slice(1)){live(options);if(!line.trim())continue;
    const m=/^\s*([\da-f]+)\s+([\da-f]+)\s+([\da-f]+)\s+(\d+)( +)(\S.*)$/i.exec(line);
    if(!m)throw Error('Unsupported ELF LLD map row.');const address=hex(m[1]),bytes=size(m[3]),indent=m[5].length,name=m[6].trimEnd();
    if(indent===1){section=row(name,address,bytes,{id:sections.length});sections.push(section);input=null;}
    else if(indent===9){const n=/^(.*):\((.*)\)$/.exec(name);if(!section||!n||!n[1])throw Error('Invalid ELF input section row.');input=row(n[2],address,bytes,{object:n[1],section:section.id});if(bytes&&!within(input,section))throw Error('Input contribution outside output section.');contributions.push(input);}
    else if(indent===17){if(!section||!input)throw Error('ELF symbol without input contribution.');const s=row(name,address,bytes,{object:input.object,section:section.id});if(bytes&&!within(s,input))throw Error('Symbol outside input contribution.');symbols.push(s);}
    else throw Error('Unsupported ELF LLD map indentation.');
  }
  if(!sections.length)throw Error('Map has no output sections.');return {format:'ELF LLD',sections,contributions,symbols};
}
function parse_pe(lines,options){const sections=[],symbols=[];let mode='',header=false,publics=false;
  for(const line of lines){live(options);const s=line.trim();if(!s)continue;
    if(/^Start\s+Length\s+Name\s+Class$/i.test(s)){mode='sections';header=true;continue;}
    if(/^Address\s+Publics by Value\s+Rva\+Base\s+Lib:Object$/i.test(s)){mode='publics';publics=true;continue;}
    if(/^Static symbols$/i.test(s)){mode='statics';continue;}
    if(/^entry point at\s/i.test(s)){mode='';continue;}
    if(mode==='sections'){const m=/^([\da-f]+):([\da-f]+)\s+([\da-f]+)H\s+(\S+)\s+(\S+)$/i.exec(s);if(!m)throw Error('Unsupported PE map section row.');sections.push(row(m[4],hex(m[2]),size(m[3]),{segment:hex(m[1]),class:m[5]}));}
    else if(mode==='publics'||mode==='statics'){const m=/^([\da-f]+):([\da-f]+)\s+(\S+)\s+([\da-f]+)\s+(.+)$/i.exec(s);if(!m)throw Error('Unsupported PE map symbol row.');const object=m[5].replace(/^(?:(?:f|i)\s+)+/,'');symbols.push(row(m[3],hex(m[4]),null,{segment:hex(m[1]),offset:hex(m[2]),object,visibility:mode}));}
  }
  if(!header||!publics||!sections.length)throw Error('Incomplete PE MAP section/public header.');return {format:'PE MAP',sections,contributions:null,symbols};
}
function parse_map(text,options={}){
  live(options);if(typeof text!=='string'||Buffer.byteLength(text)>LIMIT||/[\x00-\x08\x0b\x0c\x0e-\x1f\x7f-\x9f\ufffd]/.test(text))throw Error('Invalid or oversized linker map text.');
  const lines=text.replace(/^\ufeff/,'').split(/\r?\n/);if(lines.length>ROWS||lines.some(l=>l.length>16384))throw Error('Map row limit exceeded.');
  const first=lines.findIndex(l=>l.trim());if(first<0)throw Error('Empty map.');
  if(/^\s*VMA\s+LMA\s+Size\s+Align\s+Out\s+In\s+Symbol\s*$/.test(lines[first]))return parse_elf(lines.slice(first),options);
  if(lines.some(l=>/^\s*Preferred load address is [\da-f]+\s*$/i.test(l)))return parse_pe(lines,options);
  throw Error('Unsupported linker map. Use ELF ld.lld -Map or PE LINK/lld-link /MAP.');
}
async function read_map(file,options={}){live(options);const h=await fsp.open(file,fs.constants.O_RDONLY|(fs.constants.O_NONBLOCK??0));try{
  const before=await h.stat({bigint:true});if(!before.isFile()||before.size<1n||before.size>BigInt(LIMIT))throw Error('Select a regular map file up to 16 MiB.');
  const b=Buffer.alloc(Number(before.size));let i=0;while(i<b.length){live(options);const {bytesRead}=await h.read(b,i,Math.min(1024*1024,b.length-i),i);if(!bytesRead)throw Error('Map changed during read.');i+=bytesRead;}
  const after=await h.stat({bigint:true});if(['size','mtimeNs','ctimeNs'].some(k=>before[k]!==after[k]))throw Error('Map changed during read.');live(options);return parse_map(new TextDecoder('utf-8',{fatal:true}).decode(b),options);
}finally{await h.close();}}
function aggregate(rows,key){const out=new Map();for(const r of rows){const k=key(r);if(k!==null)out.set(k,add(out.get(k)??0,r.bytes));}return out;}
function archive_name(object){const m=/^(.*\.(?:a|lib))\([^()]+\)$/i.exec(object);return m?m[1]:null;}
function summarize(map){const sectionSizes=aggregate(map.sections,r=>r.name),objects=map.contributions&&aggregate(map.contributions,r=>r.object),archives=map.contributions&&aggregate(map.contributions,r=>archive_name(r.object));
  const bySection=map.contributions&&aggregate(map.contributions,r=>String(r.section));
  const coverage=bySection&&map.sections.map(s=>({name:s.name,bytes:s.bytes,inputs:bySection.get(String(s.id))??0}));
  const sectionTotal=[...sectionSizes.values()].reduce(add,0);return {sectionSizes,objects,archives,coverage,sectionTotal};}
function ranked(map){return [...map].sort((a,b)=>b[1]-a[1]||a[0].localeCompare(b[0]));}
function render(map,file){const a=summarize(map),out=['Ultima linker map inspection',file,`Format: ${map.format}`,`Reported section extent sum: ${a.sectionTotal} bytes`, 'Map extents are not executable file sizes: they may include BSS, padding, metadata, or overlapping virtual ranges.'];
  function list(title,entries){out.push('',`${title} (${entries.length}; first ${Math.min(TOP,entries.length)})`);for(const [name,n] of entries.slice(0,TOP))out.push(`  ${n} bytes | ${name}`);}
  list('Sections',ranked(a.sectionSizes));
  if(a.objects){list('Input contribution sums by object / member',ranked(a.objects));list('Archive contribution sums (subset of object totals)',ranked(a.archives));out.push('Input contributions can overlap; sums are not unique byte ownership. Symbols are not added to object totals.','',`Output section coverage (first ${Math.min(TOP,a.coverage.length)}; input sums vs reported extent)`);for(const s of a.coverage.slice(0,TOP))out.push(`  ${s.inputs} / ${s.bytes} bytes | ${s.name}`);
    const symbols=map.symbols.filter(s=>s.bytes>0).sort((a,b)=>b.bytes-a.bytes||a.name.localeCompare(b.name));list('Explicit nonzero symbol sizes (including possible aliases; not additive)',symbols.map(s=>[`${s.name} | ${s.object}`,s.bytes]));
  }else{out.push('PE MAP does not provide per-object contributions or symbol sizes; no estimates are made.','',`Symbol addresses (${map.symbols.length}; first ${Math.min(TOP,map.symbols.length)})`);for(const s of map.symbols.slice(0,TOP))out.push(`  0x${s.address.toString(16)} | ${s.name} | ${s.object}`);}
  return out.join('\n');}
function compare(a,b){if(a.format!==b.format)throw Error('Compare maps of the same supported format.');const x=summarize(a),y=summarize(b),out=['Ultima linker map comparison','Current minus baseline, in reported bytes. Not executable file size or unique byte ownership.'];
  function section(title,left,right){const keys=new Set([...left.keys(),...right.keys()]);const rows=[...keys].map(k=>[k,left.get(k)??0,right.get(k)??0]).sort((a,b)=>Math.abs(b[2]-b[1])-Math.abs(a[2]-a[1])||a[0].localeCompare(b[0]));out.push('',`${title} (${rows.length}; first ${Math.min(TOP,rows.length)})`);for(const [k,l,r] of rows.slice(0,TOP)){const d=r-l;out.push(`  ${l} -> ${r} (${d>=0?'+':''}${d}) | ${k}`);}}
  section('Section extents',x.sectionSizes,y.sectionSizes);if(x.objects){section('Input contributions (exact object names)',x.objects,y.objects);section('Archive contributions (exact archive names)',x.archives,y.archives);}else out.push('PE MAP: no explicit object or symbol sizes.');return out.join('\n');}
function create_linker_maps_commands(vscode,context){const output=vscode.window.createOutputChannel('Ultima Linker Maps');
  context.subscriptions.push(output);let busy=false,disposed=false;const current=()=>!disposed&&vscode.workspace.isTrusted===true;
  async function command(diff){if(busy)return;busy=true;try{live({current});const choose=async label=>{const files=await vscode.window.showOpenDialog({canSelectFiles:true,canSelectFolders:false,canSelectMany:false,openLabel:label,filters:{'Linker maps':['map','txt'],'All files':['*']}});if(!files?.length)return null;if(files[0].scheme!=='file')throw Error('Select a local map file.');return files[0].fsPath;};
    const a=await choose(diff?'Select baseline map':'Open linker map');if(!a)return;live({current});const b=diff?await choose('Select current map'):null;if(diff&&!b)return;
    const text=await withToolProgress(vscode,context,{location:vscode.ProgressLocation.Notification,title:'Reading linker map',cancellable:true},async(_,token)=>{const opts={token,current};const m=await read_map(a,opts);if(!diff)return render(m,a);const n=await read_map(b,opts);return `Baseline: ${a}\nCurrent: ${b}\n`+compare(m,n);});live({current});output.clear();output.appendLine(output_text(text));output.show(true);
  }catch(e){if(!disposed)vscode.window.showWarningMessage('Ultima linker maps: '+e.message);}finally{busy=false;}}
  context.subscriptions.push({dispose(){disposed=true;}});
  return {
    'ultima.inspectLinkerMap': ()=>command(false),
    'ultima.compareLinkerMaps': ()=>command(true)
  };}
function register_linker_maps(vscode, context, ...args) {
  registerHandlers(vscode, context, create_linker_maps_commands(vscode, context, ...args));
}
module.exports={create_linker_maps_commands,parse_map,read_map,summarize,render,compare,register_linker_maps};
