'use strict';
const test=require('node:test'),assert=require('node:assert/strict'),fs=require('node:fs'),os=require('node:os'),path=require('node:path');
const {LIMITS,select_roots,analyze,impact,report,dot,register_dependency_graph}=require('../dependency-graph');
function fixture(t){const root=fs.realpathSync(fs.mkdtempSync(path.join(os.tmpdir(),'ultima-deps-')));t.after(()=>fs.rmSync(root,{recursive:true,force:true}));const write=(name,text)=>{const f=path.join(root,name);fs.mkdirSync(path.dirname(f),{recursive:true});fs.writeFileSync(f,text);return f;};return {root,write};}
const names=rows=>Object.fromEntries(rows.map(r=>[path.basename(r.node.file),r]));
test('transitive shared includes, relative resolution, cycles and duplicate directives',async t=>{
  const {root,write}=fixture(t),a=write('src/a.ult','include "../inc/a.hult";\ninclude "../inc/a.hult";'),b=write('b.ult','include "inc/shared.hult";');
  write('inc/a.hult','include "shared.hult";');write('inc/shared.hult','include "a.hult";');
  const g=await analyze(root,[a,b]);assert.equal(g.partial,false);assert.equal(g.nodes.size,4);assert.equal(g.edges.length,5);const r=names(impact(g));assert.equal(r['shared.hult'].units,2);assert.equal(r['a.hult'].units,2);assert.equal(r['shared.hult'].weight,r['shared.hult'].node.bytes*2);assert.match(report(g),/NOT compiler time/);
});
test('conditional paths propagate and unconditional paths override them per root',async t=>{
  const {root,write}=fixture(t),a=write('a.ult','@comptime if (true) { include "a.hult"; } else { include "b.hult"; }\ninclude "b.hult";'),b=write('b.ult','@comptime if (true) { include "b.hult"; }');
  write('a.hult','include "shared.hult";');write('b.hult','include "shared.hult";');write('shared.hult','// include "fake.hult";\n');
  const g=await analyze(root,[a,b]);const r=names(impact(g));assert.equal(g.partial,false);assert.deepEqual(r['shared.hult'].unconditional,[g.roots[0]]);assert.deepEqual(r['shared.hult'].conditional,[g.roots[1]]);assert.equal(r['a.hult'].conditional.length,1);assert.match(dot(g),/style=dashed/);assert.doesNotMatch(dot(g),/fake/);
});
test('missing, outside, symlink and oversized inputs are reported without reading them',async t=>{
  const {root,write}=fixture(t),a=write('a.ult','include "missing.hult";\ninclude "../outside.hult";\ninclude "big.hult";');write('big.hult',' '.repeat(512));
  const g=await analyze(root,[a],{limits:{...LIMITS,source:256}});assert(g.partial);assert.match(report(g),/missing file/);assert.match(report(g),/outside workspace/);assert.match(report(g),/source or byte budget exceeded/);assert.equal(impact(g).length,0);
  try{fs.symlinkSync(path.join(root,'big.hult'),path.join(root,'link.hult'));}catch(e){if(['EPERM','EACCES','ENOSYS'].includes(e.code))return;throw e;}
  const b=write('b.ult','include "link.hult";');const h=await analyze(root,[b]);assert(h.partial);assert.match(report(h),/symlink or aliased path/);
});
test('scan budgets and cancellation do not present partial results as complete',async t=>{
  const {root,write}=fixture(t),a=write('a.ult','include "b.hult"; include "c.hult";');write('b.hult','');write('c.hult','');
  const g=await analyze(root,[a],{limits:{...LIMITS,files:2}});assert(g.partial);assert.match(report(g),/file budget exceeded/);const h=await analyze(root,[a],{limits:{...LIMITS,edges:1}});assert(h.partial);assert.equal(h.edges.length,1);
  let now=0;const timed=await analyze(root,[a],{limits:{...LIMITS,ms:1},clock:()=>now++});assert(timed.partial);await assert.rejects(analyze(root,[a],{cancelled:()=>true}),/canceled/);
});
test('root selection follows native build sources and rejects ambiguous roots',t=>{
  const {root,write}=fixture(t),a=write('a.ult',''),b=write('b.ult','');assert.deepEqual(select_roots({},root,a),[a]);assert.deepEqual(select_roots({sources:['a.ult','${workspaceFolder}/b.ult']},root,a),[a,b]);assert.throws(()=>select_roots({backend:'cmake'},root,a),/CMake/);assert.throws(()=>select_roots({sources:['a.ult','a.ult']},root,a),/Duplicate/);assert.throws(()=>select_roots({sources:['../a.ult']},root,a),/workspace/);assert.throws(()=>select_roots({},root,path.join(root,'a.hult')),/translation unit/);
});
test('DOT output uses opaque node identifiers and escapes untrusted include names',async t=>{
  const {root,write}=fixture(t),a=write('a.ult','include "bad\\\"name.hult";\ninclude "next\\nline.hult";');const g=await analyze(root,[a]);const d=dot(g);assert.match(d,/digraph UltimaIncludes/);assert.match(d,/bad\\"name/);assert.match(d,/next\\nline/);assert.match(d,/n0 -> n1/);
});
test('commands require trust, report and export saved source without executing tools',async t=>{
  const {root,write}=fixture(t),a=write('a.ult','include "a.hult";');write('a.hult','');const uri={scheme:'file',fsPath:a},folder={uri:{scheme:'file',fsPath:root}},commands={},warnings=[],logs=[],docs=[];
  const vscode={ProgressLocation:{Notification:1},workspace:{isTrusted:false,getWorkspaceFolder:()=>folder,getConfiguration:()=>({get:(_k,d)=>d}),openTextDocument:async d=>{docs.push(d);return d;}},window:{activeTextEditor:{document:{uri}},createOutputChannel:()=>({clear(){},appendLine:s=>logs.push(s),show(){}}),showWarningMessage:s=>warnings.push(s),withProgress:async(_o,f)=>f({}, {isCancellationRequested:false}),showTextDocument:async()=>{}},commands:{registerCommand:(id,f)=>{commands[id]=f;return {};}}};
  register_dependency_graph(vscode,{subscriptions:[]});await commands['ultima.inspectDependencies']();assert.match(warnings[0],/trust/);assert.equal(logs.length,0);vscode.workspace.isTrusted=true;await commands['ultima.inspectDependencies']();assert.match(logs[0],/a.hult/);await commands['ultima.exportDependencyGraph']();assert.match(docs[0].content,/digraph/);await commands['ultima.reviewHeaderCoupling']();assert.match(logs.at(-1),/header coupling/);vscode.workspace.isTrusted=false;await commands['ultima.reviewHeaderCoupling']();assert.match(warnings.at(-1),/trust/);
});

const {optimization,optimization_report}=require('../dependency-graph');
const componentNames=groups=>groups.map(g=>g.map(f=>path.basename(f)).sort().join(',')).sort();
test('coupling deduplicates directives and transitive diamonds, ranks shared rebuild impact',async t=>{
  const {root,write}=fixture(t),a=write('a.ult','include "a.hult"; include "a.hult";'),b=write('b.ult','include "shared.hult";');
  write('a.hult','include "left.hult"; include "right.hult";');write('left.hult','include "shared.hult";');write('right.hult','include "shared.hult";');write('shared.hult','// leaf\n');
  const g=await analyze(root,[a,b]),o=optimization(g),rows=new Map(o.byCoupling.map(r=>[path.basename(r.id),r]));
  assert.equal(rows.get('a.hult').dependents,1);assert.equal(rows.get('shared.hult').dependents,3);assert.equal(rows.get('a.hult').downstream,3);
  assert.equal(rows.get('a.hult').downstreamBytes,['left.hult','right.hult','shared.hult'].reduce((n,f)=>n+fs.statSync(path.join(root,f)).size,0));
  assert.equal(path.basename(o.byImpact[0].id),'shared.hult');assert.equal(o.byImpact[0].units,2);assert.deepEqual(o.unconditionalCycles,[]);
});
test('unconditional cycles, self-includes and conditional expansion are distinguished',async t=>{
  const {root,write}=fixture(t),a=write('a.ult','include "a.hult"; include "self.hult"; include "x.hult";');
  write('a.hult','include "b.hult";');write('b.hult','include "a.hult"; @comptime if (true) { include "c.hult"; }');write('c.hult','include "a.hult";');write('self.hult','include "self.hult";');write('x.hult','@comptime if (true) { include "y.hult"; }');write('y.hult','include "x.hult";');
  const g=await analyze(root,[a]),o=optimization(g);
  assert.deepEqual(componentNames(o.unconditionalCycles),['a.hult,b.hult','self.hult']);assert.deepEqual(componentNames(o.conditionalGroups),['a.hult,b.hult,c.hult','x.hult,y.hult']);
  assert.equal(o.byClosure.find(r=>path.basename(r.id)==='self.hult').downstream,0);assert.match(optimization_report(g),/may not coexist/);
});
test('partial scans exclude unreadable nodes and report incomplete coupling',async t=>{
  const {root,write}=fixture(t),a=write('a.ult','include "a.hult";'),h=write('a.hult','include "missing.hult";');
  const g=await analyze(root,[a]),o=optimization(g);assert(g.partial);assert.equal(o.byCoupling.length,1);const canonical=await fs.promises.realpath(h);assert.equal(o.byCoupling[0].id,process.platform==='win32'?canonical.toLowerCase():canonical);assert.equal(o.byCoupling[0].includes,0);assert.match(optimization_report(g),/PARTIAL/);assert.match(optimization_report(g),/NOT measured compiler time/);
});
test('maximum-depth chain does not recurse or double count cyclic closure',()=>{
  const root=path.resolve('synthetic'),ids=Array.from({length:1024},(_,i)=>path.join(root,`${i}.hult`)),nodes=new Map(ids.map(id=>[id,{id,file:id,bytes:1}]));
  const edges=ids.slice(1).map((id,i)=>({from:ids[i],to:id,conditional:false}));edges.push({from:ids.at(-1),to:ids[0],conditional:false});
  const o=optimization({root,roots:[ids[0]],nodes,edges,bytes:1024,partial:false});assert.equal(o.unconditionalCycles[0].length,1024);assert.equal(o.byClosure[0].downstream,1023);assert.equal(o.byClosure[0].downstreamBytes,1023);
});
test('conditional duplicate does not override unconditional direct edge',async t=>{
  const {root,write}=fixture(t),a=write('a.ult','include "a.hult";');write('a.hult','@comptime if (true) { include "b.hult"; } include "b.hult";');write('b.hult','include "a.hult";');
  const g=await analyze(root,[a]),o=optimization(g);assert.equal(o.unconditionalCycles.length,1);assert.equal(o.conditionalGroups.length,0);const row=o.byCoupling.find(r=>path.basename(r.id)==='a.hult');assert.equal(row.includes,1);assert.equal(row.unconditionalIncludes,1);
});
