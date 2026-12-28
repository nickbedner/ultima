'use strict';
const {registerHandlers,trackPanel}=require('./command-groups');
const {randomBytes}=require('node:crypto');
const {validate,compare,read_json}=require('./profile-history');
const MAX_PROFILES=32;
function dashboard_data(input){
  if(!Array.isArray(input)||input.length<1||input.length>MAX_PROFILES)throw Error('Select 1–32 profile snapshots.');
  const profiles=input.map(validate).sort((a,b)=>Date.parse(a.date)-Date.parse(b.date));
  const first=profiles[0];for(const s of profiles.slice(1))compare(first,s);
  const sum=xs=>xs.reduce((a,b)=>a+b,0);
  const series=(name,group,fn)=>({name,group,values:profiles.map(fn)});
  const metrics=[series('Compiler total','Overall',s=>sum(s.units.map(u=>u.totalMs))),series('Process wall','Overall',s=>sum(s.units.map(u=>u.wallMs)))];
  for(const name of Object.keys(first.units[0].stages))metrics.push(series(name,'Compiler stages',s=>sum(s.units.map(u=>u.stages[name].ms))));
  for(let i=0;i<first.units.length;i++)metrics.push(series(first.units[i].file,'Translation units',s=>s.units[i].totalMs));
  return {configuration:first.configuration,flags:first.flags,dates:profiles.map(s=>s.date),compilerChanged:profiles.map((s,i)=>i>0&&s.compiler!==profiles[i-1].compiler),metrics};
}
function browser(data){
  const by=id=>document.getElementById(id),ns='http://www.w3.org/2000/svg';
  const svg=(tag,attrs={},text)=>{const e=document.createElementNS(ns,tag);for(const [k,v] of Object.entries(attrs))e.setAttribute(k,String(v));if(text!==undefined)e.textContent=text;return e;};
  const fmt=n=>n.toFixed(2)+' ms';
  by('config').textContent=data.configuration+' | '+data.flags.join(' ');
  for(const group of ['Overall','Compiler stages','Translation units']){const g=document.createElement('optgroup');g.label=group;data.metrics.forEach((m,i)=>{if(m.group!==group)return;const o=document.createElement('option');o.value=String(i);o.textContent=m.name;g.append(o);});by('metric').append(g);}
  function render(){const m=data.metrics[Number(by('metric').value)||0],values=m.values,max=Math.max(1,...values),graph=by('chart'),rows=by('rows');graph.replaceChildren();rows.replaceChildren();
    const x=i=>values.length===1?430:74+i*712/(values.length-1),y=v=>248-218*v/max;
    for(let i=0;i<=4;i++){const v=max*i/4,p=y(v);graph.append(svg('line',{x1:74,y1:p,x2:786,y2:p,stroke:'currentColor',opacity:0.18}),svg('text',{x:67,y:p+4,'text-anchor':'end',fill:'currentColor','font-size':11},v.toFixed(1)));}
    if(values.length>1)graph.append(svg('polyline',{points:values.map((v,i)=>x(i)+','+y(v)).join(' '),fill:'none',stroke:'var(--vscode-charts-blue, #3794ff)','stroke-width':2}));
    values.forEach((v,i)=>{const label=data.dates[i]+' — '+fmt(v)+(data.compilerChanged[i]?' — compiler changed':'');const dot=svg('circle',{cx:x(i),cy:y(v),r:5,fill:data.compilerChanged[i]?'var(--vscode-charts-orange, #d18616)':'var(--vscode-charts-blue, #3794ff)',tabindex:0,'aria-label':label});dot.append(svg('title',{},label));dot.addEventListener('focus',()=>by('detail').textContent=label);dot.addEventListener('click',()=>by('detail').textContent=label);graph.append(dot);
      const tr=document.createElement('tr'),delta=v-values[0],pct=values[0]===0?'n/a':(delta/values[0]*100).toFixed(1)+'%';for(const t of [data.dates[i],fmt(v),(delta>=0?'+':'')+fmt(delta),pct,data.compilerChanged[i]?'Changed':'—']){const td=document.createElement('td');td.textContent=t;tr.append(td);}rows.append(tr);
    });
    by('detail').textContent=m.name+' — '+fmt(values[values.length-1])+' latest sample';
  }
  by('metric').addEventListener('change',render);render();
}
function html(data,nonce=randomBytes(18).toString('hex')){
  if(!/^[a-zA-Z0-9]+$/.test(nonce))throw Error('Invalid nonce.');
  const json=JSON.stringify(data).replace(/[<>&\u2028\u2029]/g,c=>'\\u'+c.charCodeAt(0).toString(16).padStart(4,'0'));
  return `<!doctype html><html><head><meta charset="UTF-8"><meta http-equiv="Content-Security-Policy" content="default-src 'none'; script-src 'nonce-${nonce}'; style-src 'nonce-${nonce}';"><meta name="viewport" content="width=device-width,initial-scale=1"><style nonce="${nonce}">body{font-family:var(--vscode-font-family);color:var(--vscode-foreground);padding:12px}select{font:inherit;background:var(--vscode-input-background);color:var(--vscode-input-foreground);max-width:95%;padding:5px}svg{width:100%;height:auto}circle:focus{stroke:currentColor;stroke-width:2}table{width:100%;border-collapse:collapse}th,td{text-align:left;padding:5px;border-bottom:1px solid var(--vscode-panel-border);overflow-wrap:anywhere}p{overflow-wrap:anywhere}</style></head><body><h2>Ultima compiler performance history</h2><p id="config"></p><p>Samples ordered by capture date, equally spaced (not elapsed time). Milliseconds; single serial measurements, no link. Orange markers indicate changed compiler identity. Source/header content and OS cache state are not controlled. Stage times are not stacked.</p><label>Metric <select id="metric"></select></label><svg id="chart" viewBox="0 0 810 270" role="img" aria-label="Timing history in milliseconds"></svg><p id="detail" aria-live="polite"></p><table><thead><tr><th>Capture date</th><th>Time</th><th>vs. first</th><th>Change %</th><th>Compiler</th></tr></thead><tbody id="rows"></tbody></table><script nonce="${nonce}">(${browser.toString()})(${json});</script></body></html>`;
}
function create_dashboard_commands(vscode,context){return {'ultima.openProfileDashboard':async()=>{try{
  const trusted=()=>{if(context.toolingDisposed||vscode.workspace.isTrusted!==true)throw Error('Trusted workspace required.');};trusted();
  const files=await vscode.window.showOpenDialog({canSelectFiles:true,canSelectFolders:false,canSelectMany:true,openLabel:'Open profile history',filters:{JSON:['json']}});if(!files?.length)return;trusted();
  if(files.length>MAX_PROFILES||files.some(u=>u.scheme!=='file'))throw Error('Select at most 32 local JSON profiles.');
  const data=dashboard_data(files.map(u=>read_json(u.fsPath)));trusted();const panel=vscode.window.createWebviewPanel('ultima.profileDashboard','Ultima: Compiler Performance',vscode.ViewColumn.Beside,{enableScripts:true,localResourceRoots:[]});trackPanel(context,panel);panel.webview.html=html(data);
}catch(e){vscode.window.showWarningMessage('Ultima profile dashboard: '+e.message);}}};}
function register_dashboard(vscode,context){registerHandlers(vscode,context,create_dashboard_commands(vscode,context));}
module.exports={create_dashboard_commands,dashboard_data,html,register_dashboard};
