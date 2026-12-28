'use strict';
const {withToolProgress}=require('./lifetime');
const {registerHandlers, trackPanel}=require('./command-groups');
const fs = require('node:fs/promises');
const path = require('node:path');
const { randomBytes } = require('node:crypto');
const { spawn } = require('node:child_process');
const { tool_for } = require('./native-profile');
const { run_process, status_message } = require('./testing');
const LIMIT = 8 * 1024 * 1024, MAX_NODES = 20000, MAX_DEPTH = 128, MAX_TOTAL = 1e12;
function clean(text) {
  if(typeof text !== 'string' || Buffer.byteLength(text)>LIMIT || /[\x00-\x08\x0b\x0c\x0e-\x1f\x7f\ufffd]/.test(text)) throw new Error('Invalid or oversized profile text (8 MiB limit).');
  return text.replace(/^\uFEFF/,'').replace(/\r\n/g,'\n');
}
function collector() {
  const stacks = new Map(); let total=0;
  return {
    add(frames,count) {
      if(!frames.length || frames.length>MAX_DEPTH || frames.some(f=>!f.trim()||f.length>1024)||!Number.isSafeInteger(count)||count<=0||total+count>MAX_TOTAL) throw new Error('Invalid stack, depth or sample weight.');
      const key=JSON.stringify(frames); const prev=stacks.get(key);
      if(!prev&&stacks.size>=10000)throw new Error('Too many distinct stacks (10,000 limit).');
      if(prev)prev.count+=count;else stacks.set(key,{frames,count});total+=count;
    },
    finish() { if(!total)throw new Error('Profile has no samples.');return {total,stacks:[...stacks.values()]}; }
  };
}
function parse_folded(text) {
  const c=collector();
  for(const line of clean(text).split('\n')) {
    if(!line.trim())continue;
    const m=/^(.+)[ \t]+([0-9]+)$/.exec(line.trimEnd());
    if(!m)throw new Error('Expected root;caller;leaf positive-integer weight.');
    c.add(m[1].trimEnd().split(';'),Number(m[2]));
  }
  return c.finish();
}
// Explicit perf script -F tid,time,event,ip,sym,dso output. A sample is one
// event, not its period. Frame lines are leaf-first, unlike folded stacks.
function parse_perf(text) {
  const c=collector();let frames=null;
  function flush(){if(frames!==null){if(!frames.length)throw new Error('CPU sample has no frames.');c.add(frames.reverse(),1);frames=null;}}
  function frame(line){
    const m=/^\s*(?:0x)?[0-9a-fA-F]+\s+(.+?)\s+\((.+)\)\s*$/.exec(line);
    if(!m)throw new Error('Unsupported perf frame format; export folded stacks instead.');
    // Normalize relocated builds by module basename, not instruction address.
    const module=m[2].split('/').at(-1);
    const symbol=m[1].replace(/\+0x[0-9a-fA-F]+$/,'');
    frames.push(symbol+' ['+module+']');
    if(frames.length>MAX_DEPTH)throw new Error('Stack depth exceeds 128.');
  }
  for(const line of clean(text).split('\n')) {
    if(!line.trim()){flush();continue;}
    const header=/^\s*\d+\s+\d+\.\d+:\s+cpu-clock(?::[A-Za-z]+)?:\s*(.*)$/.exec(line);
    if(header){flush();frames=[];if(header[1])frame(header[1]);continue;}
    if(frames===null)throw new Error('Expected cpu-clock samples from perf script with explicit fields.');
    frame(line);
  }
  flush();return c.finish();
}
function build_tree(a,b=null) {
  const node=name=>({name,a:0,b:0,selfA:0,selfB:0,children:new Map()});
  const root=node('All samples');let n=1;
  for(const [profile,side,self] of [[a,'a','selfA'],[b,'b','selfB']]) {
    if(!profile)continue;
    for(const {frames,count} of profile.stacks){
      let at=root;at[side]+=count;
      for(const name of frames){
        if(!at.children.has(name)){if(++n>MAX_NODES)throw new Error('Profile tree exceeds 20,000 nodes.');at.children.set(name,node(name));}
        at=at.children.get(name);at[side]+=count;
      }
      at[self]+=count;
    }
  }
  const weight=x=>x.a/a.total+(b?x.b/b.total:0);
  function finish(x){return {...x,children:[...x.children.values()].sort((l,r)=>weight(r)-weight(l)||l.name.localeCompare(r.name)).map(finish)};}
  return {root:finish(root),totalA:a.total,totalB:b?.total??null,nodes:n};
}
async function read_profile(file) {
  const initial=await fs.lstat(file);
  if(!initial.isFile()||initial.size>LIMIT)throw new Error('Select a regular profile text file up to 8 MiB.');
  const fd=await fs.open(file,fs.constants.O_RDONLY|(fs.constants.O_NONBLOCK||0)|(fs.constants.O_NOFOLLOW||0));
  try {
    const st=await fd.stat();if(!st.isFile()||st.size>LIMIT)throw new Error('Select a regular profile text file up to 8 MiB.');
    const buffer=Buffer.alloc(st.size+1);let n=0;
    while(n<buffer.length){const r=await fd.read(buffer,n,buffer.length-n,n);if(!r.bytesRead)break;n+=r.bytesRead;}
    if(n!==st.size)throw new Error('Profile changed during reading.');
    return new TextDecoder('utf-8',{fatal:true}).decode(buffer.subarray(0,n));
  } finally {await fd.close();}
}
async function import_profile(file,info,token,execute=(exe,args,cwd,t)=>run_process(exe,args,cwd,30000,t,spawn,{outputLimit:LIMIT})) {
  if(token?.isCancellationRequested)throw new Error('Canceled.');
  if(info.format==='folded')return parse_folded(await read_profile(file));
  if(info.format==='perf-text')return parse_perf(await read_profile(file));
  if(info.format!=='perf-data'||info.platform!=='linux'||!info.tool)throw new Error('Linux perf is required for binary traces.');
  const st=await fs.lstat(file);if(!st.isFile()||!st.size||st.size>128*1024*1024)throw new Error('Select a regular perf.data file up to 128 MiB.');
  const result=await execute(info.tool,['script','-i',file,'-F','tid,time,event,ip,sym,dso'],info.cwd,token);
  if(token?.isCancellationRequested)throw new Error('Canceled.');
  if(result.kind!=='exit'||result.code!==0)throw new Error(status_message(result,'perf script'));
  if(result.truncated)throw new Error('perf script output exceeded 8 MiB; export folded stacks externally.');
  // Lost-event notices invalidate comparisons rather than being silently omitted.
  if(/\b(?:lost|dropped)\b[^\n]*(?:event|sample)|(?:event|sample)[^\n]*\b(?:lost|dropped)\b/i.test(result.stderr??''))throw new Error('perf reported lost samples; inspect the trace before comparing.');
  return parse_perf(result.stdout);
}
// Runs only in the webview. All imported labels are inserted with textContent.
function browser(data) {
  const by=id=>document.getElementById(id),svg=by('graph'),NS='http://www.w3.org/2000/svg';
  const comparing=data.totalB!==null; let focus=data.root,ancestors=[];
  const share=(n,side)=>side==='a'?n.a/data.totalA:n.b/(data.totalB||1);
  const weight=n=>share(n,'a')+(comparing?share(n,'b'):0);
  const pct=n=>(n*100).toFixed(2)+'%';
  const pp=n=>(n>=0?'+':'')+(n*100).toFixed(2)+' pp';
  const description=n=>n.name+' | '+(comparing?`Baseline ${n.a} (${pct(share(n,'a'))}), current ${n.b} (${pct(share(n,'b'))}), change ${pp(share(n,'b')-share(n,'a'))}`:`${n.a} weight (${pct(share(n,'a'))}), self ${n.selfA}`);
  function elem(tag,attrs={}){const e=document.createElementNS(NS,tag);for(const [k,v] of Object.entries(attrs))e.setAttribute(k,String(v));return e;}
  function color(n){if(comparing){const d=share(n,'b')-share(n,'a');return d>1e-10?'#b84b35':d< -1e-10?'#2869a5':'#777777';}let h=0;for(const c of n.name)h=(h*31+c.charCodeAt(0))|0;return `hsl(${24+(h>>>0)%38},65%,43%)`;}
  function render(){
    svg.replaceChildren();const groups=[];let count=0,omitted=false,maxDepth=0;const query=by('search').value.toLowerCase();
    by('focus').textContent=description(focus);by('back').disabled=!ancestors.length;by('reset').disabled=!ancestors.length;
    function draw(n,x,w,depth,parents){
      if(w<1.5||count>=1500||depth>=48){omitted=true;return;}
      count++;maxDepth=Math.max(depth,maxDepth);const y=depth*25+2;
      const g=elem('g',{role:'button',tabindex:0,'aria-label':description(n)});
      const rect=elem('rect',{x:x+.4,y,width:Math.max(.5,w-.8),height:23,rx:2,fill:color(n),opacity:query&&!n.name.toLowerCase().includes(query)?.35:1});g.append(rect);
      const title=elem('title');title.textContent=description(n);g.append(title);
      if(w>18){const label=elem('text',{x:x+4,y:y+15,fill:'white','font-size':11,'pointer-events':'none'});const limit=Math.floor((w-8)/6.8);label.textContent=n.name.length>limit?n.name.slice(0,Math.max(0,limit-1))+'…':n.name;g.append(label);}
      const choose=()=>{focus=n;ancestors=parents;render();};g.addEventListener('click',choose);g.addEventListener('keydown',e=>{if(e.key==='Enter'||e.key===' '){e.preventDefault();choose();}});g.addEventListener('focus',()=>{by('detail').textContent=description(n);});g.addEventListener('mouseenter',()=>{by('detail').textContent=description(n);});svg.append(g);groups.push([g,depth]);
      let offset=x;for(const child of n.children){const cw=w*weight(child)/weight(n);draw(child,offset,cw,depth+1,[...parents,n]);offset+=cw;}
    }
    draw(focus,0,1000,0,ancestors);
    for(const [g,depth] of groups)g.setAttribute('transform',`translate(0 ${(maxDepth-2*depth)*25})`);
    svg.setAttribute('viewBox',`0 0 1000 ${(maxDepth+1)*25+4}`);svg.setAttribute('height',String((maxDepth+1)*25+4));
    by('notice').textContent=omitted?'Some narrow/deep frames are hidden. Zoom into a parent to inspect them.':'';
    by('detail').textContent=description(focus);
  }
  by('summary').textContent=comparing?`Baseline weight: ${data.totalA}; current weight: ${data.totalB}. Width = average normalized share. Red = increased share; blue = decreased share; gray = unchanged. Not elapsed time or speedup.`:`Total weight: ${data.totalA}. Width = inclusive sample weight, not elapsed time. Root at bottom; children above.`;
  by('search').addEventListener('input',render);by('back').addEventListener('click',()=>{if(ancestors.length){focus=ancestors.at(-1);ancestors=ancestors.slice(0,-1);render();}});by('reset').addEventListener('click',()=>{focus=data.root;ancestors=[];render();});
  const rows=[];function walk(n,parents){const names=[...parents,n.name];if(n.selfA||n.selfB){const a=n.selfA/data.totalA,b=n.selfB/(data.totalB||1);rows.push({name:names.slice(1).join(' → '),a,b,countA:n.selfA,countB:n.selfB});}for(const child of n.children)walk(child,names);}
  walk(data.root,[]);rows.sort((l,r)=>comparing?Math.abs(r.b-r.a)-Math.abs(l.b-l.a):r.a-l.a);
  for(const row of rows.slice(0,30)){const tr=document.createElement('tr');for(const value of [row.name,`${row.countA} (${pct(row.a)})`,...(comparing?[`${row.countB} (${pct(row.b)})`,pp(row.b-row.a)]:[])]){const td=document.createElement('td');td.textContent=value;tr.append(td);}by('rows').append(tr);}
  by('comparison-columns').hidden=!comparing;by('delta-column').hidden=!comparing;render();
}
function html(data,nonce=randomBytes(18).toString('hex')) {
  if(!/^[a-zA-Z0-9]+$/.test(nonce))throw new Error('Invalid nonce.');
  const json=JSON.stringify(data).replace(/[<>&\u2028\u2029]/g,c=>'\\u'+c.charCodeAt(0).toString(16).padStart(4,'0'));
  return `<!doctype html><html><head><meta charset="UTF-8"><meta http-equiv="Content-Security-Policy" content="default-src 'none'; script-src 'nonce-${nonce}'; style-src 'nonce-${nonce}';"><meta name="viewport" content="width=device-width,initial-scale=1"><style nonce="${nonce}">body{font-family:var(--vscode-font-family);padding:16px;color:var(--vscode-foreground)}button,input{font:inherit;color:var(--vscode-input-foreground);background:var(--vscode-input-background);border:1px solid var(--vscode-input-border,gray);padding:5px 9px;margin-right:5px}button:disabled{opacity:.5}svg{width:100%;height:auto;display:block}g{cursor:pointer}g:focus rect{stroke:white;stroke-width:2}p{overflow-wrap:anywhere}table{width:100%;border-collapse:collapse;font-size:12px}th,td{text-align:left;padding:6px;border-bottom:1px solid var(--vscode-panel-border);overflow-wrap:anywhere}td:not(:first-child){white-space:nowrap}</style></head><body><h2>Ultima CPU flame graph</h2><p id="summary"></p><button id="back">Parent</button><button id="reset">Reset zoom</button><label>Highlight <input id="search" type="search" placeholder="Function or module"></label><p id="focus"></p><p id="notice"></p><svg id="graph" aria-label="Interactive call stacks"></svg><p id="detail" aria-live="polite"></p><h3>Top 30 complete stack weights / changes</h3><table><thead><tr><th>Call path</th><th>Baseline / weight</th><th id="comparison-columns">Current</th><th id="delta-column">Change</th></tr></thead><tbody id="rows"></tbody></table><script nonce="${nonce}">(${browser.toString()})(${json});</script></body></html>`;
}
function create_flamegraph_commands(vscode,context,deps={}) {
  let disposed=false,busy=false;const platform=deps.platform??process.platform;
  const live=token=>{if(disposed||!vscode.workspace.isTrusted||token?.isCancellationRequested)throw new Error('Canceled or workspace trust unavailable.');};
  async function pick(label){
    const options=[{label:'Folded call stacks',format:'folded'},{label:'perf script text (cpu-clock)',format:'perf-text'},...(platform==='linux'?[{label:'Linux perf.data',format:'perf-data'}]:[])];
    const chosen=await vscode.window.showQuickPick(options,{placeHolder:label+' format'});if(!chosen)return null;
    const files=await vscode.window.showOpenDialog({canSelectMany:false,canSelectFiles:true,canSelectFolders:false,openLabel:label});if(!files?.length)return null;
    if(files[0].scheme!=='file')throw new Error('Select a local profile file.');return {file:files[0].fsPath,format:chosen.format};
  }
  async function command(compare){
    if(busy)return;busy=true;
    try{
      live();const a=await pick(compare?'Select baseline profile':'Select profile');if(!a)return;live();
      const b=compare?await pick('Select current profile'):null;if(compare&&!b)return;live();
      if(b&&a.format!==b.format&&!(a.format.startsWith('perf-')&&b.format.startsWith('perf-')))throw new Error('Compare profiles with matching formats and sample units.');
      if(compare&&await vscode.window.showWarningMessage('Compare only equivalent workloads, sample units and recording settings. Normalized shares are not speedups.','Compare')!=='Compare')return;
      await withToolProgress(vscode,context,{location:vscode.ProgressLocation.Notification,title:'Ultima flame graph',cancellable:true},async(_,token)=>{
        async function load(p){live(token);const folder=vscode.workspace.getWorkspaceFolder(vscode.Uri.file(p.file));const cwd=folder?.uri.fsPath??path.dirname(p.file);const configured=vscode.workspace.getConfiguration('ultima.profiling',folder?.uri).get('perfPath','');const tool=p.format==='perf-data'?tool_for(platform,configured,cwd,deps.env??process.env):null;const profile=await import_profile(p.file,{format:p.format,platform,tool,cwd},token,deps.execute);live(token);return profile;}
        const first=await load(a),second=b?await load(b):null;const data=build_tree(first,second);live(token);
        const panel=vscode.window.createWebviewPanel('ultima.flamegraph',compare?'Ultima: Profile Comparison':'Ultima: Flame Graph',vscode.ViewColumn.Beside,{enableScripts:true,localResourceRoots:[]});trackPanel(context,panel);panel.webview.html=html(data);
      });
    }catch(e){if(!disposed)vscode.window.showWarningMessage('Ultima flame graph: '+e.message);}finally{busy=false;}
  }
  context.subscriptions.push({dispose(){disposed=true;}});
  return {
    'ultima.openFlameGraph': ()=>command(false),
    'ultima.compareProfiles': ()=>command(true)
  };
}
function register_flamegraph(vscode, context, ...args) {
  registerHandlers(vscode, context, create_flamegraph_commands(vscode, context, ...args));
}
module.exports={create_flamegraph_commands,parse_folded,parse_perf,build_tree,read_profile,import_profile,html,register_flamegraph};
