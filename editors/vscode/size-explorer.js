'use strict';
const {withToolProgress}=require('./lifetime');
const {registerHandlers, trackPanel}=require('./command-groups');
const {randomBytes}=require('node:crypto');
const fs=require('node:fs');
const fsp=require('node:fs/promises');
const {TextDecoder}=require('node:util');
const {read_map,summarize}=require('./linker-map');
const {output_text}=require('./testing');
const MAX_NODES=20000, MAX_JSON=4*1024*1024;
function live(opts={}){if(opts.token?.isCancellationRequested||opts.current?.()===false)throw Error('Canceled or workspace trust unavailable.');}
function sum(a,b){const n=a+b;if(!Number.isSafeInteger(n)||n<0)throw Error('Size total exceeds safe integer range.');return n;}
function build_views(map,opts={}){
  let count=0;
  function node(name,kind){if(++count>MAX_NODES)throw Error('Size explorer exceeds 20,000 nodes; use the text linker map report.');return {name,kind,bytes:0,children:new Map()};}
  function insert(root,parts,bytes){live(opts);if(!Number.isSafeInteger(bytes)||bytes<0)throw Error('Invalid reported size.');if(!bytes)return;root.bytes=sum(root.bytes,bytes);let n=root;
    for(const [kind,name] of parts){const key=JSON.stringify([kind,name]);if(!n.children.has(key))n.children.set(key,node(name,kind));n=n.children.get(key);n.bytes=sum(n.bytes,bytes);}}
  function finish(n){return {...n,children:[...n.children.values()].sort((a,b)=>b.bytes-a.bytes||a.name.localeCompare(b.name)||a.kind.localeCompare(b.kind)).map(finish)};}
  const sections=node('All output sections','root');for(const s of map.sections)insert(sections,[['section',s.name]],s.bytes);
  const views=[{title:'Output section extents',note:'Reported section extents, including possible BSS, padding and overlapping ranges. Not on-disk executable size.',root:finish(sections)}];
  if(map.contributions){const inputs=node('All input contributions','root'),symbols=node('All explicit symbol sizes','root');
    function parts(r){const section=map.sections[r.section];if(!section)throw Error('Invalid section identity.');const path=[['section',section.name]];const a=/^(.*\.(?:a|lib))\([^()]+\)$/i.exec(r.object);if(a)path.push(['archive',a[1]]);path.push(['object',r.object]);return path;}
    for(const r of map.contributions)insert(inputs,parts(r),r.bytes);
    for(const r of map.symbols)if(r.bytes!==null)insert(symbols,[...parts(r),['symbol',r.name]],r.bytes);
    views.push({title:'Input contribution sums',note:'Section → archive (if any) → object/member. Contributions can overlap; excludes unassigned padding.',root:finish(inputs)},
      {title:'Explicit symbol size sums',note:'Separate symbol weights, not subdivisions of object contribution bytes. Aliases and overlapping symbols can double-count.',root:finish(symbols)});
  }
  const data={format:map.format,views};if(Buffer.byteLength(JSON.stringify(data))>MAX_JSON)throw Error('Size explorer data exceeds 4 MiB; use the text linker map report.');return data;
}
function validate_budget(raw){
  if(!raw||typeof raw!=='object'||Array.isArray(raw))throw Error('Budget must be a JSON object.');
  const allowed=['maxSectionExtentBytes','maxSectionGrowthBytes','sections','archives','objects'];
  const result={};let count=0;
  function bytes(n){if(!Number.isSafeInteger(n)||n<0)throw Error('Budget limits must be nonnegative safe integer bytes.');return n;}
  for(const [k,v] of Object.entries(raw)){if(!allowed.includes(k))throw Error('Unknown budget key: '+k);
    if(k.startsWith('max')){result[k]=bytes(v);count++;continue;}
    if(!v||typeof v!=='object'||Array.isArray(v))throw Error('Named budgets must be JSON objects.');
    const m=new Map();for(const [name,n] of Object.entries(v)){if(!name.trim()||name.length>4096||/[\x00-\x1f\x7f]/.test(name))throw Error('Invalid budget name.');m.set(name,bytes(n));count++;}result[k]=m;
  }
  if(!count||count>256)throw Error('Configure between 1 and 256 budget limits.');return result;
}
function check_budgets(map,raw,baseline=null){const budget=validate_budget(raw),now=summarize(map),rows=[];
  if(baseline&&baseline.format!==map.format)throw Error('Baseline and current map formats must match.');
  function add(metric,actual,limit){rows.push({metric,actual,limit,pass:actual<=limit});}
  if(budget.maxSectionExtentBytes!==undefined)add('Section extent sum',now.sectionTotal,budget.maxSectionExtentBytes);
  if(budget.maxSectionGrowthBytes!==undefined){if(!baseline)throw Error('Growth budget requires a baseline map.');add('Section extent growth (current minus baseline)',now.sectionTotal-summarize(baseline).sectionTotal,budget.maxSectionGrowthBytes);}
  for(const [kind,values] of [['sections',now.sectionSizes],['archives',now.archives],['objects',now.objects]]){
    if(!budget[kind]?.size)continue;if(!values)throw Error('Map does not provide '+kind+' byte totals.');
    for(const [name,limit] of budget[kind]){if(!values.has(name))throw Error('Budget name not present in current map: '+kind+' / '+name);add(kind+' / '+name,values.get(name),limit);}}
  return {pass:rows.every(r=>r.pass),rows};
}
function budget_report(result){return ['Ultima linker map size budgets: '+(result.pass?'PASS':'FAIL'),'Bytes are reported map extents or contribution sums, not executable file size.','',...result.rows.map(r=>`${r.pass?'PASS':'FAIL'} | ${r.actual} / ${r.limit} bytes | ${r.metric}`)].join('\n');}
async function read_budget(file,opts={}){live(opts);const h=await fsp.open(file,fs.constants.O_RDONLY|(fs.constants.O_NONBLOCK??0));try{const before=await h.stat({bigint:true});if(!before.isFile()||before.size<1n||before.size>65536n)throw Error('Select a regular JSON budget file up to 64 KiB.');const b=Buffer.alloc(Number(before.size));let i=0;while(i<b.length){live(opts);const {bytesRead}=await h.read(b,i,b.length-i,i);if(!bytesRead)throw Error('Budget changed during read.');i+=bytesRead;}const after=await h.stat({bigint:true});if(['size','mtimeNs','ctimeNs'].some(k=>before[k]!==after[k]))throw Error('Budget changed during read.');live(opts);const raw=JSON.parse(new TextDecoder('utf-8',{fatal:true}).decode(b).replace(/^\ufeff/,''));validate_budget(raw);return raw;}finally{await h.close();}}
// Balanced binary partition. Each split preserves the exact weight fraction.
function layout(items,x,y,w,h){const out=[];function split(start,end,x,y,w,h,total){if(end-start===1){out.push({node:items[start],x,y,w,h});return;}let mid=start,left=0;while(mid<end-1&&(mid===start||left+items[mid].bytes<=total/2)){left+=items[mid++].bytes;}const f=left/total;if(w>=h){split(start,mid,x,y,w*f,h,left);split(mid,end,x+w*f,y,w*(1-f),h,total-left);}else{split(start,mid,x,y,w,h*f,left);split(mid,end,x,y+h*f,w,h*(1-f),total-left);}}if(items.length)split(0,items.length,x,y,w,h,items.reduce((s,n)=>s+n.bytes,0));return out;}
function browser(data,layout){const by=id=>document.getElementById(id),ns='http://www.w3.org/2000/svg';let view=0,focus=data.views[0].root,parents=[];
  const number=n=>n.toLocaleString('en-US')+' bytes';
  function description(n){return `${n.kind}: ${n.name} | ${number(n.bytes)} (${focus.bytes?(100*n.bytes/focus.bytes).toFixed(2):'0.00'}% of current view)`;}
  function zoom(n){if(!n.children.length)return;parents.push(focus);focus=n;render();}
  function render(){const v=data.views[view];by('note').textContent=data.format+' — '+v.note;by('path').textContent=[...parents,focus].map(n=>n.name).join(' → ')+' | '+number(focus.bytes);by('back').disabled=!parents.length;by('graph').replaceChildren();by('rows').replaceChildren();by('detail').textContent='';
    const q=by('search').value.toLowerCase();let items=focus.children;if(!items.length){by('detail').textContent=focus.bytes?'Leaf: '+number(focus.bytes):'No positive reported sizes in this view.';return;}
    // Keep tiny entries accessible via a drillable remainder rather than silently dropping them.
    if(items.length>200){const rest=items.slice(199);items=[...items.slice(0,199),{name:`Other ${rest.length} entries`,kind:'group',bytes:rest.reduce((s,n)=>s+n.bytes,0),children:rest}];}
    for(const r of layout(items,0,0,1000,550)){const n=r.node,g=document.createElementNS(ns,'g'),rect=document.createElementNS(ns,'rect'),title=document.createElementNS(ns,'title');const text=description(n),match=!q||n.name.toLowerCase().includes(q);g.setAttribute('role',n.children.length?'button':'img');g.setAttribute('tabindex','0');g.setAttribute('aria-label',text);title.textContent=text;g.append(title);
      for(const [k,val] of Object.entries({x:r.x,y:r.y,width:r.w,height:r.h,fill:match?'#247a9a':'#64748b',opacity:match?'1':'0.35',stroke:'#162b36','stroke-width':1}))rect.setAttribute(k,String(val));g.append(rect);
      if(r.w>65&&r.h>24){const label=document.createElementNS(ns,'text');label.setAttribute('x',r.x+5);label.setAttribute('y',r.y+16);label.setAttribute('fill','white');label.textContent=n.name.slice(0,Math.max(1,Math.floor((r.w-10)/9)));g.append(label);}
      function select(){if(n.children.length)zoom(n);else by('detail').textContent=text;}g.addEventListener('click',select);g.addEventListener('keydown',e=>{if(e.key==='Enter'||e.key===' '){e.preventDefault();select();}});by('graph').append(g);
      const tr=document.createElement('tr'),name=document.createElement('td'),value=document.createElement('td'),button=document.createElement('button');button.textContent=n.name+' ('+n.kind+')';button.addEventListener('click',select);name.append(button);value.textContent=number(n.bytes);tr.append(name,value);by('rows').append(tr);
    }
  }
  for(let i=0;i<data.views.length;i++){const option=document.createElement('option');option.value=String(i);option.textContent=data.views[i].title;by('view').append(option);}
  by('view').addEventListener('change',()=>{view=Number(by('view').value);focus=data.views[view].root;parents=[];render();});by('back').addEventListener('click',()=>{if(parents.length){focus=parents.pop();render();}});by('reset').addEventListener('click',()=>{focus=data.views[view].root;parents=[];render();});by('search').addEventListener('input',render);render();
}
function html(data,nonce=randomBytes(18).toString('hex')){if(!/^[a-zA-Z0-9]+$/.test(nonce))throw Error('Invalid nonce.');const json=JSON.stringify(data).replace(/[<>&\u2028\u2029]/g,c=>'\\u'+c.charCodeAt(0).toString(16).padStart(4,'0'));
  return `<!doctype html><html><head><meta charset="UTF-8"><meta http-equiv="Content-Security-Policy" content="default-src 'none'; script-src 'nonce-${nonce}'; style-src 'nonce-${nonce}';"><meta name="viewport" content="width=device-width,initial-scale=1"><style nonce="${nonce}">body{font-family:var(--vscode-font-family);color:var(--vscode-foreground);padding:12px}button,input,select{font:inherit;color:var(--vscode-input-foreground);background:var(--vscode-input-background);padding:5px;margin:3px;border:1px solid var(--vscode-input-border,gray)}svg{width:100%;height:auto}g{cursor:pointer}g:focus rect{stroke:white;stroke-width:3}text{font-size:12px;pointer-events:none}p,td{overflow-wrap:anywhere}table{width:100%;border-collapse:collapse}td,th{text-align:left;border-bottom:1px solid var(--vscode-panel-border);padding:4px}td:nth-child(2){white-space:nowrap}</style></head><body><h2>Ultima linker map treemap</h2><label>Measure <select id="view"></select></label><button id="back">Parent</button><button id="reset">Reset</button><label>Highlight visible names <input id="search" type="search"></label><p id="note"></p><p id="path"></p><svg id="graph" viewBox="0 0 1000 550" aria-label="Size treemap"></svg><p id="detail" aria-live="polite"></p><table><thead><tr><th>Current children</th><th>Reported weight</th></tr></thead><tbody id="rows"></tbody></table><script nonce="${nonce}">(${browser.toString()})(${json},${layout.toString()});</script></body></html>`;
}
function create_size_explorer_commands(vscode,context){const output=vscode.window.createOutputChannel('Ultima Size Budgets');
  context.subscriptions.push(output);let disposed=false,busy=false;const current=()=>!disposed&&vscode.workspace.isTrusted===true;
  async function pick(label,ext){live({current});const files=await vscode.window.showOpenDialog({canSelectFiles:true,canSelectFolders:false,canSelectMany:false,openLabel:label,filters:{Files:ext,'All files':['*']}});if(!files?.length)return null;if(files[0].scheme!=='file')throw Error('Select a local file.');return files[0].fsPath;}
  async function command(budget){if(busy)return;busy=true;try{const a=await pick('Select current linker map',['map','txt']);if(!a)return;let raw=null,b=null;
    if(budget){const file=await pick('Select JSON size budget',['json']);if(!file)return;raw=await read_budget(file,{current});if(raw.maxSectionGrowthBytes!==undefined){b=await pick('Select baseline linker map',['map','txt']);if(!b)return;}}
    await withToolProgress(vscode,context,{location:vscode.ProgressLocation.Notification,title:'Ultima size analysis',cancellable:true},async(_,token)=>{const opts={token,current},m=await read_map(a,opts);if(budget){const baseline=b?await read_map(b,opts):null;const result=check_budgets(m,raw,baseline);live(opts);output.clear();output.appendLine(output_text(`Current: ${a}\n${b?'Baseline: '+b+'\n':''}${budget_report(result)}`));output.show(true);if(!result.pass)vscode.window.showWarningMessage('Ultima linker map size budget exceeded.');}else{const data=build_views(m,opts);live(opts);const panel=vscode.window.createWebviewPanel('ultima.sizeExplorer','Ultima: Size Treemap',vscode.ViewColumn.Beside,{enableScripts:true,localResourceRoots:[]});trackPanel(context,panel);panel.webview.html=html(data);}});
  }catch(e){if(!disposed)vscode.window.showWarningMessage('Ultima size analysis: '+e.message);}finally{busy=false;}}
  context.subscriptions.push({dispose(){disposed=true;}});
  return {
    'ultima.openSizeTreemap': ()=>command(false),
    'ultima.checkSizeBudgets': ()=>command(true)
  };
}
async function cli(args){if(args.length<2||args.length>3)throw Error('Usage: node size-explorer.js budget.json current.map [baseline.map]');const raw=await read_budget(args[0]),map=await read_map(args[1]),baseline=args[2]?await read_map(args[2]):null;const result=check_budgets(map,raw,baseline);console.log(budget_report(result));return result.pass?0:1;}
if(require.main===module)cli(process.argv.slice(2)).then(code=>{process.exitCode=code;},e=>{console.error(output_text(e.message));process.exitCode=2;});
function register_size_explorer(vscode, context, ...args) {
  registerHandlers(vscode, context, create_size_explorer_commands(vscode, context, ...args));
}
module.exports={create_size_explorer_commands,build_views,validate_budget,check_budgets,budget_report,read_budget,layout,html,register_size_explorer};
