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
const FORMAT='ULTIMA_RSS_V1\npeak_rss_kib=%M\nexit=%x';
const LIMIT=8*1024*1024;
function uint(s){if(!/^\d+$/.test(s)||!Number.isSafeInteger(Number(s)))throw Error('Invalid memory counter.');return Number(s);}
function rss(text){const m=/^ULTIMA_RSS_V1\r?\npeak_rss_kib=(\d+)\r?\nexit=0\r?\n?$/.exec(text);if(!m)throw Error('Expected successful GNU time memory report.');const bytes=uint(m[1])*1024;if(!Number.isSafeInteger(bytes))throw Error('Invalid RSS counter.');return bytes;}
function executable(file){try{return path.isAbsolute(file)&&fs.statSync(file).isFile()&&(fs.accessSync(file,fs.constants.X_OK),true);}catch{return false;}}
function checked_report(x){
  if(!x||x.version!==1||x.kind!=='gnu-time-rss'||x.platform!=='linux'||!Number.isSafeInteger(x.peakRSSBytes)||x.peakRSSBytes<0||x.peakRSSBytes%1024||typeof x.program!=='string'||!path.posix.isAbsolute(x.program)||typeof x.cwd!=='string'||!path.posix.isAbsolute(x.cwd)||!Array.isArray(x.args)||x.args.length>128||x.args.some(a=>typeof a!=='string'||a.length>4096||a.includes('\0')))throw Error('Invalid Ultima RSS report.');
  return {kind:x.kind,peakRSSBytes:x.peakRSSBytes,program:x.program,cwd:x.cwd,args:x.args};
}
async function capture(info,cfg,dir,token,{current=()=>true,isExecutable=executable,execute=(exe,args,cwd,timeout,t)=>run_process(exe,args,cwd,timeout,t,spawn,{outputLimit:1024*1024})}={}){
  const live=()=>{if(token?.isCancellationRequested||!current())throw Error('Canceled or workspace trust unavailable.');};
  live();if(info.platform!=='linux'||!isExecutable(info.program)||!isExecutable(info.tool))throw Error('Linux executable and GNU time required.');
  const raw=path.join(dir,'time.txt');
  const result=await execute(info.tool,['-f',FORMAT,'-o',raw,'--',info.program,...cfg.args],info.cwd,cfg.seconds*1000,token);
  live();if(result.kind!=='exit'||result.code!==0)throw Error(status_message(result,'Memory profiling'));
  const st=await fsp.lstat(raw);if(!st.isFile()||st.size>1024)throw Error('Invalid GNU time output.');
  const report={version:1,kind:'gnu-time-rss',platform:'linux',program:info.program,cwd:info.cwd,args:cfg.args,peakRSSBytes:rss(await fsp.readFile(raw,'utf8'))};
  checked_report(report);live();await fsp.writeFile(path.join(dir,'memory.json'),JSON.stringify(report,null,2)+'\n',{flag:'wx'});live();return report;
}
// Massif records snapshots, not a continuous trace. The detailed allocation tree
// is inclusive. Only leaf paths are ranked, so parents are never double counted.
function massif(text){
  if(typeof text!=='string'||Buffer.byteLength(text)>LIMIT||/[\x00-\x08\x0b\x0c\x0e-\x1f\x7f\ufffd]/.test(text))throw Error('Invalid or oversized Massif report.');
  let unit=null,active=null,peak=null,detailed=null,last=-1,count=0;
  function finish(){if(!active)return;const {heap,extra,stack,time,tree,rows}=active;
    if([heap,extra,stack,time].some(x=>x===undefined)||!tree)throw Error('Incomplete Massif snapshot.');
    const total=heap+extra+stack;if(!Number.isSafeInteger(total))throw Error('Invalid Massif total.');
    const entry={snapshot:active.snapshot,time,heap,extra,stack,total};
    if(!peak||total>peak.total)peak=entry;
    if(tree==='empty'){if(rows.length)throw Error('Unexpected Massif tree.');}
    else {
      const ancestors=[],leaves=[];let root;
      for(const line of rows){const m=/^( *)n(\d+): (\d+) (.+)$/.exec(line);if(!m||m[1].length>128||m[4].length>4096)throw Error('Invalid Massif tree row.');
        const depth=m[1].length,children=uint(m[2]),bytes=uint(m[3]);
        while(ancestors.length>depth){if(ancestors.pop().left!==0)throw Error('Incomplete Massif tree.');}
        if(ancestors.length!==depth||(!depth&&root!==undefined))throw Error('Invalid Massif tree depth.');
        if(depth){const parent=ancestors.at(-1);if(--parent.left<0)throw Error('Invalid Massif child count.');parent.sum+=bytes;if(parent.sum>parent.bytes)throw Error('Invalid Massif child weights.');}
        else root=bytes;
        if(children===0&&(leaves.length<20||bytes>leaves.at(-1).bytes)){
          const labels=[...ancestors.map(a=>a.label),m[4]];
          const joined=labels.join(' > ');
          leaves.push({bytes,path:joined.length>4096?[joined.slice(0,2048)+' ... '+joined.slice(-2048)]:labels});
          leaves.sort((a,b)=>b.bytes-a.bytes);if(leaves.length>20)leaves.pop();
        }
        ancestors.push({left:children,bytes,sum:0,label:m[4]});
      }
      if(root!==heap||ancestors.some(a=>a.left!==0))throw Error('Incomplete or inconsistent Massif tree.');
      if(!detailed||heap>detailed.heap){leaves.sort((a,b)=>b.bytes-a.bytes);detailed={...entry,tree,leaves:leaves.slice(0,20)};}
    }
    count++;active=null;
  }
  for(const line of text.replace(/^\ufeff/,'').replace(/\r\n/g,'\n').split('\n')){
    if(!line||/^#-+$/.test(line))continue;
    const m=/^(\w+)=(.*)$/.exec(line);
    if(!active&&/^time_unit: (i|ms|B)$/.test(line)){if(unit)throw Error('Duplicate Massif unit.');unit=line.slice(11);continue;}
    if(!active&&/^(desc|cmd): /.test(line))continue;
    if(m&&m[1]==='snapshot'){finish();const snapshot=uint(m[2]);if(snapshot<=last||count>=10000)throw Error('Invalid Massif snapshot order or limit.');last=snapshot;active={snapshot,rows:[]};continue;}
    if(!active)throw Error('Expected Massif snapshot.');
    const keys={time:'time',mem_heap_B:'heap',mem_heap_extra_B:'extra',mem_stacks_B:'stack',heap_tree:'tree'};
    if(m&&Object.hasOwn(keys,m[1])){const key=keys[m[1]];if(active[key]!==undefined||active.tree)throw Error('Duplicate or out-of-order Massif counter.');active[key]=key==='tree'?m[2]:uint(m[2]);if(key==='tree'&&!['empty','detailed','peak'].includes(active.tree))throw Error('Unsupported Massif tree.');continue;}
    if(!active.tree||active.rows.length>=50000)throw Error('Invalid or oversized Massif tree.');active.rows.push(line);
  }
  finish();if(!unit||!peak)throw Error('Missing Massif time unit or snapshots.');return {kind:'massif',unit,count,peak,detailed};
}
function parse(text){if(text.trimStart().startsWith('{'))return checked_report(JSON.parse(text));return massif(text);}
function describe(p){if(p.kind==='gnu-time-rss')return `GNU time peak RSS: ${p.peakRSSBytes} bytes (${(p.peakRSSBytes/1048576).toFixed(2)} MiB)\nExecutable: ${p.program}\nWorking directory: ${p.cwd}\nArguments: ${JSON.stringify(p.args)}\nPeak RSS is not heap usage or an allocation count.`;
  const x=p.peak,d=p.detailed;return `Massif: ${p.count} snapshots (time unit ${p.unit})\nLargest recorded total: ${x.total} bytes at snapshot ${x.snapshot}\nUseful heap: ${x.heap} bytes; heap overhead: ${x.extra} bytes; measured stacks: ${x.stack} bytes\n`+(d?`\nLargest detailed useful-heap snapshot ${d.snapshot} (${d.heap} bytes); leaf allocation paths (may include grouped below-threshold allocations):\n`+d.leaves.map(l=>`${l.bytes} bytes  ${l.path.join(' > ')}`).join('\n'):'No detailed allocation tree available.')+'\nSampled heap totals are not RSS or a guaranteed true peak.';
}
function compare(a,b){if(a.kind!==b.kind)throw Error('Compare the same memory measurement backend.');
  if(a.kind==='gnu-time-rss'&&(a.cwd!==b.cwd||JSON.stringify(a.args)!==JSON.stringify(b.args)))throw Error('RSS comparison requires matching working directory and arguments.');
  if(a.kind==='massif'&&a.unit!==b.unit)throw Error('Massif time units differ.');
  const pairs=a.kind==='gnu-time-rss'?[['Peak RSS',a.peakRSSBytes,b.peakRSSBytes]]:[['Largest recorded total',a.peak.total,b.peak.total],['Useful heap at largest total',a.peak.heap,b.peak.heap],['Heap overhead at largest total',a.peak.extra,b.peak.extra],['Measured stacks at largest total',a.peak.stack,b.peak.stack]];
  return 'Memory comparison (baseline -> current; same workload and measurement options required)\n'+pairs.map(([label,x,y])=>`${label}: ${x} -> ${y} bytes; ${y-x>=0?'+':''}${y-x} bytes (${x?((y-x)/x*100).toFixed(2)+'%':'percentage unavailable'})`).join('\n');
}
function create_memory_profile_commands(vscode,context,deps={}){
  const output=vscode.window.createOutputChannel('Ultima Memory Profile');
  context.subscriptions.push(output);let disposed=false,busy=false;const trusted=()=>!disposed&&vscode.workspace.isTrusted===true;
  const live=()=>{if(!trusted())throw Error('Trusted local workspace required.');};
  async function choose(label,folder,dirs=false){const pick=await vscode.window.showOpenDialog({defaultUri:folder.uri,canSelectFiles:!dirs,canSelectFolders:dirs,canSelectMany:false,openLabel:label});if(!pick?.length)return null;if(pick[0].scheme!=='file')throw Error('Select a local path.');return pick[0].fsPath;}
  async function command(mode){if(busy)return;busy=true;let dir,keep=false;try{live();const folders=(vscode.workspace.workspaceFolders??[]).filter(f=>f.uri.scheme==='file');if(!folders.length)throw Error('Open a trusted local workspace.');const folder=folders.length===1?folders[0]:(await vscode.window.showQuickPick(folders.map(f=>({label:f.name,description:f.uri.fsPath,folder:f})),{placeHolder:'Select workspace'}))?.folder;if(!folder)return;
    let first,second,program,cfg;
    if(mode==='capture'){
      if((deps.platform??process.platform)!=='linux')throw Error('Automatic peak RSS recording requires Linux GNU time. Import Massif reports on any platform.');
      cfg=settings(vscode.workspace.getConfiguration('ultima.profiling',folder.uri));program=await choose('Select executable to measure',folder);if(!program)return;const parent=await choose('Select parent directory for memory report',folder,true);if(!parent)return;live();program=await fsp.realpath(program);dir=await fsp.mkdtemp(path.join(parent,'ultima-memory-'));
    }else{first=await choose(mode==='compare'?'Select baseline memory report':'Select memory.json or Massif output',folder);if(!first)return;if(mode==='compare'){second=await choose('Select current memory report',folder);if(!second)return;}}
    await withToolProgress(vscode,context,{location:vscode.ProgressLocation.Notification,title:'Ultima memory profile',cancellable:true},async(_,token)=>{const check=()=>{live();if(token.isCancellationRequested)throw Error('Canceled.');};check();let report;
      if(mode==='capture'){const data=await capture({platform:'linux',tool:deps.tool??'/usr/bin/time',program,cwd:folder.uri.fsPath},cfg,dir,token,{current:trusted,execute:deps.execute});check();keep=true;report=describe(data)+'\nSaved: '+path.join(dir,'memory.json');}
      else{const a=parse(await read_profile(first));check();if(second){const b=parse(await read_profile(second));check();report=compare(a,b)+'\n\nBaseline\n'+describe(a)+'\n\nCurrent\n'+describe(b);}else report=describe(a);}
      check();output.appendLine(output_text(report));output.show(true);
    });
  }catch(e){if(!disposed)vscode.window.showWarningMessage('Ultima memory profile: '+e.message);}finally{if(dir&&!keep)await fsp.rm(dir,{recursive:true,force:true}).catch(()=>{});busy=false;}}
  context.subscriptions.push({dispose(){disposed=true;}});
  return {
    'ultima.profileMemory': ()=>command('capture'),
    'ultima.openMemoryProfile': ()=>command('open'),
    'ultima.compareMemoryProfiles': ()=>command('compare')
  };
}
function register_memory_profile(vscode, context, ...args) {
  registerHandlers(vscode, context, create_memory_profile_commands(vscode, context, ...args));
}
module.exports={create_memory_profile_commands,rss,checked_report,capture,massif,parse,describe,compare,register_memory_profile};
