'use strict';
const {withToolProgress}=require('./lifetime');
const {registerHandlers}=require('./command-groups');
const fs=require('node:fs/promises');
const {constants}=require('node:fs');
const path=require('node:path');
const {performance}=require('node:perf_hooks');
const {index_document,resolve_include}=require('./navigation');
const {resolve_path}=require('./debugger');
const LIMITS=Object.freeze({roots:128,files:1024,edges:8192,source:1024*1024,bytes:16*1024*1024,ms:5000});
const key=p=>process.platform==='win32'?p.toLowerCase():p;
const within=(root,file)=>{const rel=path.relative(root,file);return !path.isAbsolute(rel)&&rel!=='..'&&!rel.startsWith('..'+path.sep);};
const stamp=s=>[s.dev,s.ino,s.size,s.mtimeMs,s.ctimeMs].join(':');
function select_roots(config,root,active){
  if(config.backend==='cmake')throw new Error('Dependency analysis currently uses native UltimaBuild source selection, not CMake targets.');
  const values=config.sources??[];
  if(!Array.isArray(values)||values.some(v=>typeof v!=='string'||!v||v.includes('\0')))throw new Error('Invalid ultima.build.sources.');
  const sources=(values.length?values:active?[active]:[]).map(v=>resolve_path(v,root,active));
  if(!sources.length||sources.length>LIMITS.roots||sources.some(v=>path.extname(v)!=='.ult'||!within(root,v)))throw new Error('Select a local .ult translation unit or configure up to 128 workspace translation units.');
  if(new Set(sources.map(key)).size!==sources.length)throw new Error('Duplicate translation unit.');
  return sources;
}
// Refuse external files, symlinks and special files. Read a bounded snapshot,
// not an unbounded readFile after a possibly stale stat.
async function read_source(root,file,max){
  if(!within(root,file))return {reason:'outside workspace'};
  let h;
  try{
    const real=await fs.realpath(file);
    if(!within(root,real)||key(real)!==key(file))return {reason:'symlink or aliased path'};
    const s=await fs.stat(real);
    if(!s.isFile())return {reason:'not a regular file'};
    if(s.size>max)return {reason:'source or byte budget exceeded'};
    h=await fs.open(real,constants.O_RDONLY|(constants.O_NONBLOCK||0)|(constants.O_NOFOLLOW||0));
    const before=await h.stat();
    if(!before.isFile()||stamp(s)!==stamp(before))return {reason:'file changed during scan'};
    const buf=Buffer.alloc(before.size+1);let pos=0;
    while(pos<buf.length){const {bytesRead}=await h.read(buf,pos,buf.length-pos,pos);if(!bytesRead)break;pos+=bytesRead;}
    if(pos!==before.size||stamp(await h.stat())!==stamp(before))return {reason:'file changed during scan'};
    const text=buf.subarray(0,pos).toString('utf8');
    if(text.includes('\u0000')||text.includes('\ufffd'))return {reason:'unsupported source encoding'};
    return {text,bytes:pos};
  }catch(e){return {reason:e.code==='ENOENT'?'missing file':'unreadable file'};}
  finally{if(h)await h.close().catch(()=>{});}
}
async function analyze(root,sources,{cancelled=()=>false,limits=LIMITS,clock=()=>performance.now()}={}){
  root=path.resolve(root);const real=await fs.realpath(root);
  if(!sources.length||sources.length>limits.roots)throw new Error('Invalid translation unit count.');
  const roots=sources.map(f=>{f=path.resolve(f);if(!within(root,f))throw new Error('Translation unit outside workspace.');return key(path.resolve(real,path.relative(root,f)));});
  const nodes=new Map(),edges=[],queue=[],seen=new Set();let bytes=0,partial=false;
  const deadline=clock()+limits.ms;
  const stop=()=>{if(cancelled())throw new Error('Dependency scan canceled.');return clock()>=deadline;};
  const add=f=>{const id=key(f);if(!seen.has(id)){if(seen.size>=limits.files){partial=true;return null;}seen.add(id);queue.push({id,file:f});}return id;};
  for(const f of sources)add(path.resolve(real,path.relative(root,path.resolve(f))));
  for(let i=0;i<queue.length;i++){
    if(stop()){partial=true;break;}
    const {id,file}=queue[i],r=await read_source(real,file,Math.min(limits.source,limits.bytes-bytes));
    if(stop()){partial=true;break;}
    if(r.reason){nodes.set(id,{id,file,reason:r.reason});partial=true;continue;}
    bytes+=r.bytes;nodes.set(id,{id,file,bytes:r.bytes});
    let interrupted=false;
    const idx=index_document(r.text,()=>{if(stop()){interrupted=true;return true;}return false;});
    if(interrupted){partial=true;break;}
    for(const inc of idx.includes){
      if(stop()||edges.length>=limits.edges){partial=true;break;}
      const dest=resolve_include(file,inc.name);
      const target=dest&&within(real,dest)?add(dest):null;
      if(!target)partial=true;
      edges.push({from:id,to:target,name:inc.name,conditional:!!inc.conditional,reason:target?undefined:dest&&within(real,dest)?'file budget exceeded':'outside workspace or ambiguous path'});
    }
    if(edges.length>=limits.edges){partial=true;break;}
  }
  if(cancelled())throw new Error('Dependency scan canceled.');
  return {root:real,roots,nodes,edges,bytes,partial};
}
// Traverse separately per translation unit. An unconditional syntactic path
// overrides a conditional path; cycles terminate without recursive DFS.
function impact(graph){
  const adjacency=new Map();for(const e of graph.edges){if(!e.to)continue;let es=adjacency.get(e.from);if(!es)adjacency.set(e.from,es=[]);es.push(e);}
  const rows=new Map();
  for(const root of graph.roots){
    const states=new Map([[root,2]]),q=[root];
    for(let i=0;i<q.length;i++){const from=q[i],state=states.get(from);for(const e of adjacency.get(from)??[]){const next=e.conditional?1:state;if((states.get(e.to)??0)<next){states.set(e.to,next);q.push(e.to);}}}
    for(const [id,state] of states){if(id===root||!graph.nodes.has(id)||graph.nodes.get(id).reason)continue;
      if(!rows.has(id))rows.set(id,{node:graph.nodes.get(id),unconditional:[],conditional:[]});
      rows.get(id)[state===2?'unconditional':'conditional'].push(root);
    }
  }
  return [...rows.values()].map(r=>({...r,units:r.unconditional.length+r.conditional.length,weight:r.node.bytes*(r.unconditional.length+r.conditional.length)})).sort((a,b)=>b.units-a.units||b.weight-a.weight||a.node.file.localeCompare(b.node.file));
}
const printable=s=>JSON.stringify(s); // also escape control characters in output
const relative=(g,id)=>path.relative(g.root,g.nodes.get(id)?.file??id)||'.';
function report(graph){
  const lines=['Ultima compilation dependencies (saved source, syntax estimate)',`Translation units: ${graph.roots.length} | Read files: ${[...graph.nodes.values()].filter(n=>!n.reason).length} | Include directives: ${graph.edges.length} | Source bytes: ${graph.bytes}`,graph.partial?'PARTIAL: missing, excluded or budget-limited dependencies; counts are lower bounds for discovered paths.':'Scan completed within limits. Syntax analysis is not compiler dependency output.', 'Both @comptime branches are considered. Header size × affected units is a source-volume indicator, NOT compiler time. No rebuild is executed.','','Header rebuild impact (up to 100 dependencies):'];
  for(const r of impact(graph).slice(0,100)){
    lines.push(`  ${printable(relative(graph,r.node.id))}: ${r.units} unit(s), ${r.conditional.length} conditional-only; ${r.node.bytes} bytes; volume ${r.weight} bytes`);
    for(const root of r.unconditional)lines.push('    '+printable(relative(graph,root)));
    for(const root of r.conditional)lines.push('    [conditional] '+printable(relative(graph,root)));
  }
  lines.push('','Direct include edges:');
  for(const e of graph.edges)lines.push(`  ${printable(relative(graph,e.from))} -> ${e.to?printable(relative(graph,e.to)):printable(e.name)}${e.conditional?' [conditional]':''}${e.reason?' ['+e.reason+']':e.to&&!graph.nodes.has(e.to)?' [not scanned]':''}`);
  for(const n of graph.nodes.values())if(n.reason)lines.push(`  Unavailable: ${printable(relative(graph,n.id))} (${n.reason})`);
  return lines.join('\n');
}
function dot(graph){
  const ids=new Map(),lines=['digraph UltimaIncludes {','  rankdir=LR;',`  label=${printable(graph.partial?'Partial syntax dependency graph':'Syntax dependency graph (both compile-time branches)')};`];
  function node(id,label,kind){if(ids.has(id))return ids.get(id);const n='n'+ids.size;ids.set(id,n);lines.push(`  ${n} [label=${printable(label)}, shape=${kind}];`);return n;}
  for(const root of graph.roots)node(root,relative(graph,root),'box');
  for(const n of graph.nodes.values())node(n.id,relative(graph,n.id)+(n.reason?' ['+n.reason+']':''),n.reason?'note':'ellipse');
  for(const [i,e] of graph.edges.entries()){
    const from=node(e.from,relative(graph,e.from),'ellipse');
    const to=e.to?node(e.to,relative(graph,e.to)+(graph.nodes.has(e.to)?'':' [not scanned]'),'ellipse'):node('excluded:'+i,e.name+' ['+e.reason+']','note');
    lines.push(`  ${from} -> ${to}${e.conditional?' [style=dashed]':''};`);
  }
  lines.push('}');return lines.join('\n');
}
// Deduplicate directives for graph metrics; a single unconditional directive
// is enough to classify a direct edge as syntactically unconditional.
function coupling_adjacency(graph,unconditionalOnly=false){
  const outgoing=new Map(),incoming=new Map();
  for(const [id,n] of graph.nodes)if(!n.reason){outgoing.set(id,new Set());incoming.set(id,new Set());}
  for(const e of graph.edges){
    if((unconditionalOnly&&e.conditional)||!outgoing.has(e.from)||!incoming.has(e.to))continue;
    outgoing.get(e.from).add(e.to);incoming.get(e.to).add(e.from);
  }
  return {outgoing,incoming};
}
// Iterative Kosaraju: no recursive JS calls even at the graph file limit.
// Return SCC membership, not an invented ordered cycle path.
function cyclic_components({outgoing,incoming}){
  const seen=new Set(),order=[];
  for(const start of outgoing.keys()){
    if(seen.has(start))continue;
    seen.add(start);const stack=[[start,outgoing.get(start).values()]];
    while(stack.length){
      const [id,iterator]=stack[stack.length-1],next=iterator.next();
      if(next.done){order.push(id);stack.pop();continue;}
      if(!seen.has(next.value)){seen.add(next.value);stack.push([next.value,outgoing.get(next.value).values()]);}
    }
  }
  seen.clear();const components=[];
  for(let i=order.length-1;i>=0;i--){
    const start=order[i];if(seen.has(start))continue;
    const members=[],stack=[start];seen.add(start);
    while(stack.length){const id=stack.pop();members.push(id);for(const next of incoming.get(id))if(!seen.has(next)){seen.add(next);stack.push(next);}}
    if(members.length>1||outgoing.get(start).has(start))components.push(members.sort());
  }
  return components.sort((a,b)=>b.length-a.length||a[0].localeCompare(b[0]));
}
function closure(adjacency,start){
  const visited=new Set([start]),queue=[start];
  for(let i=0;i<queue.length;i++)for(const next of adjacency.get(queue[i])??[])if(!visited.has(next)){visited.add(next);queue.push(next);}
  visited.delete(start);return visited;
}
function optimization(graph){
  const all=coupling_adjacency(graph),direct=coupling_adjacency(graph,true);
  const unconditionalCycles=cyclic_components(direct),possibleCycles=cyclic_components(all);
  const confirmed=new Set(unconditionalCycles.map(c=>JSON.stringify(c)));
  const conditionalGroups=possibleCycles.filter(c=>!confirmed.has(JSON.stringify(c)));
  const byImpact=new Map(impact(graph).map(r=>[r.node.id,r]));
  const rows=[];
  for(const [id,neighbors] of all.outgoing){
    const node=graph.nodes.get(id);if(path.extname(node.file).toLowerCase()!=='.hult')continue;
    const affected=byImpact.get(id),downstream=closure(all.outgoing,id);
    let downstreamBytes=0;for(const dep of downstream)downstreamBytes+=graph.nodes.get(dep).bytes;
    // Affected units and transitive dependency size measure different things.
    // Do not multiply them and claim savings, or imply a header is removable.
    rows.push({id,bytes:node.bytes,dependents:all.incoming.get(id).size,includes:neighbors.size,
      unconditionalIncludes:direct.outgoing.get(id).size,downstream:downstream.size,downstreamBytes,
      units:affected?.units??0,conditionalUnits:affected?.conditional.length??0});
  }
  const byImpactRank=[...rows].sort((a,b)=>b.units-a.units||b.bytes-a.bytes||a.id.localeCompare(b.id));
  const byCoupling=[...rows].sort((a,b)=>b.dependents-a.dependents||b.includes-a.includes||a.id.localeCompare(b.id));
  const byClosure=[...rows].sort((a,b)=>b.downstreamBytes-a.downstreamBytes||b.downstream-a.downstream||a.id.localeCompare(b.id));
  return {unconditionalCycles,conditionalGroups,byImpact:byImpactRank,byCoupling,byClosure};
}
function optimization_report(graph){
  const a=optimization(graph),lines=['Ultima header coupling and rebuild review (saved source, syntax estimate)',
    graph.partial?'PARTIAL: observed paths only; missing paths can merge cycle groups or increase counts.':'Scan completed within limits; not compiler-verified.',
    'Both @comptime branches are considered. Cyclic include groups are review candidates, not compiler errors (include-once semantics).',
    'No automatic include removal, reordering, or source edits. Source bytes are NOT measured compiler time or predicted savings.'];
  function groups(label,items){
    lines.push('',`${label}: ${items.length} group(s)`);
    for(const c of items.slice(0,100))lines.push(`  ${c.length===1?'Self-include':'Mutually reachable files'}: ${c.map(id=>printable(relative(graph,id))).join(', ')}`);
    if(items.length>100)lines.push('  Additional groups omitted.');
  }
  groups('Cycles using syntactically unconditional directives',a.unconditionalCycles);
  groups('Additional or expanded cycle groups involving conditional directives (may not coexist in one build)',a.conditionalGroups);
  function rank(title,rows,describe){
    lines.push('',title);
    const shown=rows.slice(0,100);for(const r of shown)lines.push(`  ${printable(relative(graph,r.id))}: ${describe(r)}`);
    if(rows.length>shown.length)lines.push(`  ${rows.length-shown.length} additional headers omitted.`);
  }
  rank('Rebuild exposure: review frequently edited declarations in widely reached headers',a.byImpact.filter(r=>r.units),r=>`${r.units} affected unit(s), ${r.conditionalUnits} conditional-only; ${r.bytes} source bytes`);
  rank('Direct coupling: review shared interfaces and implementation dependencies',a.byCoupling.filter(r=>r.dependents||r.includes),r=>`${r.dependents} distinct includer(s), ${r.includes} distinct include(s), ${r.unconditionalIncludes} unconditional`);
  rank('Transitive source volume: review umbrella headers and heavy dependency chains',a.byClosure.filter(r=>r.downstream),r=>`${r.downstream} distinct downstream file(s), ${r.downstreamBytes} source bytes (excluding the header itself)`);
  lines.push('','Review opportunities: inspect cyclic interfaces for separable shared declarations; isolate frequently changed implementation details from stable shared headers where language rules permit; inspect large transitive closures before splitting headers. Confirm changes with real compiler depfiles, timings, and tests.');
  return lines.join('\n');
}

function create_dependency_graph_commands(vscode,context){
  const output=vscode.window.createOutputChannel('Ultima Dependencies');
  context.subscriptions.push(output);let busy=false,disposed=false;
  context.subscriptions.push({dispose(){disposed=true;}});
  const run=async(mode)=>{
    if(busy)return;busy=true;
    try{
      if(disposed||!vscode.workspace.isTrusted)throw new Error('Dependency inspection requires workspace trust.');
      const editor=vscode.window.activeTextEditor,uri=editor?.document?.uri;
      const folder=uri?.scheme==='file'?vscode.workspace.getWorkspaceFolder(uri):vscode.workspace.workspaceFolders?.length===1?vscode.workspace.workspaceFolders[0]:null;
      if(folder?.uri.scheme!=='file')throw new Error('Open a local Ultima workspace.');
      const root=folder.uri.fsPath,cfg=vscode.workspace.getConfiguration('ultima.build',folder.uri);
      const roots=select_roots({backend:cfg.get('backend'),sources:cfg.get('sources',[])},root,uri?.scheme==='file'?uri.fsPath:undefined);
      const g=await withToolProgress(vscode,context,{location:vscode.ProgressLocation.Notification,title:'Ultima: scanning saved dependencies',cancellable:true},async(_p,token)=>analyze(root,roots,{cancelled:()=>token.isCancellationRequested||disposed||!vscode.workspace.isTrusted}));
      if(disposed||!vscode.workspace.isTrusted)return;
      if(mode==='dot'){const doc=await vscode.workspace.openTextDocument({language:'plaintext',content:dot(g)});await vscode.window.showTextDocument(doc,{preview:true});}
      else{output.clear();output.appendLine(mode==='optimization'?optimization_report(g):report(g));output.show(true);}
    }catch(e){vscode.window.showWarningMessage('Ultima dependencies: '+e.message);}finally{busy=false;}
  };
  return {
    'ultima.inspectDependencies': ()=>run('report'),
    'ultima.exportDependencyGraph': ()=>run('dot'),
    'ultima.reviewHeaderCoupling': ()=>run('optimization')
  };
}
function register_dependency_graph(vscode, context, ...args) {
  registerHandlers(vscode, context, create_dependency_graph_commands(vscode, context, ...args));
}
module.exports={create_dependency_graph_commands,LIMITS,select_roots,analyze,impact,report,dot,optimization,optimization_report,register_dependency_graph};
