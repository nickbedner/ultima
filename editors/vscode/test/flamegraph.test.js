'use strict';
const test=require('node:test');
const assert=require('node:assert/strict');
const fs=require('node:fs/promises');
const os=require('node:os');
const path=require('node:path');
const vm=require('node:vm');
const {parse_folded,parse_perf,build_tree,read_profile,import_profile,html,register_flamegraph}=require('../flamegraph');
const sample='  12 123.456: cpu-clock:u:\n\t1234 hot+0x20 (/tmp/a/profile)\n\t2345 main (/tmp/a/profile)\n\n  13 123.457: cpu-clock:uhH: 1234 other (/lib/libc.so)\n';
test('folded import merges identical stacks, keeps recursion and self weights',()=>{
 const p=parse_folded('root;foo 2\r\nroot;foo 3\r\nroot;foo;foo 4\nroot 1\n');assert.equal(p.total,10);assert.equal(p.stacks.length,3);
 const n=build_tree(p).root.children[0];assert.equal(n.a,10);assert.equal(n.selfA,1);assert.equal(n.children[0].a,9);assert.equal(n.children[0].selfA,5);assert.equal(n.children[0].children[0].a,4);
});
test('malformed, empty, oversized weights, depth and unique stack limits fail closed',()=>{
 for(const text of ['', 'root; 2','root -1','root 1.5','root 0','root 1000000000001','root\x00 1','root;'.repeat(128)+'leaf 1','x'.repeat(8*1024*1024+1),Array.from({length:10001},(_,i)=>`root;f${i} 1`).join('\n')])assert.throws(()=>parse_folded(text));
 const p=parse_folded(Array.from({length:200},(_,i)=>Array.from({length:110},(_,j)=>`f${i}_${j}`).join(';')+' 1').join('\n'));assert.throws(()=>build_tree(p),/20,000/);
});
test('perf importer reverses leaf-first stacks, normalizes module basename and supports inline leaf',()=>{
 const p=parse_perf(sample);assert.equal(p.total,2);assert.deepEqual(p.stacks,[{frames:['main [profile]','hot [profile]'],count:1},{frames:['other [libc.so]'],count:1}]);
 for(const text of ['12 1.2: cycles:u:\n 1234 foo (a)','12 1.2: cpu-clock:u:\n','12 1.2: cpu-clock:u:\nnot a frame','12 1.2: cpu-clock:u:\n 12 foo (a)\n\nLOST 5 events'])assert.throws(()=>parse_perf(text));
});
test('comparison preserves baseline-only, current-only and shared paths with unequal totals',()=>{
 const p=build_tree(parse_folded('root;a 3\nroot;b 1'),parse_folded('root;a 30\nroot;c 70'));
 const n=p.root.children[0];assert.equal(n.a,4);assert.equal(n.b,100);assert.deepEqual(Object.fromEntries(n.children.map(c=>[c.name,[c.a,c.b]])),{a:[3,30],b:[1,0],c:[0,70]});assert.equal(p.totalA,4);assert.equal(p.totalB,100);
});
test('webview escapes malicious labels and uses restrictive CSP, no host messages or network',()=>{
 const malicious='</script><img src=x onerror=alert(1)>';const doc=html(build_tree(parse_folded(malicious+' 1')),'testNonce');
 assert(!doc.includes(malicious));assert(doc.includes('\\u003c/script\\u003e'));assert(doc.includes("default-src 'none'"));assert(!doc.includes('unsafe-inline'));assert(!doc.includes('innerHTML'));assert(!doc.includes('postMessage'));assert.throws(()=>html({},'"'));
 const code=doc.match(/<script nonce="testNonce">([\s\S]*?)<\/script>/)[1];new vm.Script(code);
});
test('binary import uses literal arguments and refuses truncated, lost or failed decoder output',async t=>{
 const dir=await fs.mkdtemp(path.join(os.tmpdir(),'ultima-flame-'));t.after(()=>fs.rm(dir,{recursive:true,force:true}));const file=path.join(dir,'profile; data');await fs.writeFile(file,'fixture');const info={format:'perf-data',platform:'linux',tool:'/usr/bin/perf',cwd:dir};
 const p=await import_profile(file,info,null,async(exe,args,cwd)=>{assert.equal(exe,info.tool);assert.deepEqual(args,['script','-i',file,'-F','tid,time,event,ip,sym,dso']);assert.equal(cwd,dir);return {kind:'exit',code:0,stdout:sample};});assert.equal(p.total,2);
 for(const result of [{kind:'exit',code:1},{kind:'exit',code:0,truncated:true,stdout:sample},{kind:'exit',code:0,stderr:'lost 3 events',stdout:sample}])await assert.rejects(import_profile(file,info,null,async()=>result));
 await assert.rejects(import_profile(file,info,{isCancellationRequested:true}));await assert.rejects(import_profile(file,{...info,platform:'win32'},null));
 await fs.writeFile(file,'root;foo 1');assert.equal((await import_profile(file,{format:'folded'},null)).total,1);await fs.writeFile(file,Buffer.from([255]));await assert.rejects(read_profile(file));await assert.rejects(read_profile(dir));
});
test('commands register, require trust and create a resource-isolated webview only after valid import',async t=>{
 const dir=await fs.mkdtemp(path.join(os.tmpdir(),'ultima-flame-'));t.after(()=>fs.rm(dir,{recursive:true,force:true}));const file=path.join(dir,'profile.folded');await fs.writeFile(file,'root;main 2');
 const commands={},warnings=[],panels=[];const vscode={workspace:{isTrusted:false,getWorkspaceFolder:()=>undefined,getConfiguration:()=>({get:(_,d)=>d})},Uri:{file:fsPath=>({fsPath})},ViewColumn:{Beside:2},ProgressLocation:{Notification:1},commands:{registerCommand:(id,fn)=>{commands[id]=fn;return {dispose(){}};}},window:{showWarningMessage:async m=>{warnings.push(m);return 'Compare';},showQuickPick:async x=>x[0],showOpenDialog:async()=>[{scheme:'file',fsPath:file}],withProgress:async(_,fn)=>fn(null,{}),createWebviewPanel:(...args)=>{const panel={webview:{},args};panels.push(panel);return panel;}}};
 register_flamegraph(vscode,{subscriptions:[]});await commands['ultima.openFlameGraph']();assert.match(warnings[0],/trust/);assert.equal(panels.length,0);vscode.workspace.isTrusted=true;await commands['ultima.openFlameGraph']();assert.equal(panels.length,1);assert.deepEqual(panels[0].args[3],{enableScripts:true,localResourceRoots:[]});assert.match(panels[0].webview.html,/main/);await commands['ultima.compareProfiles']();assert.equal(panels.length,2);
});
test('webview script renders, zooms, highlights and resets with a simulated DOM',()=>{
 class E{constructor(){this.attrs={};this.children=[];this.handlers={};this.value='';}setAttribute(k,v){this.attrs[k]=String(v);}append(...x){this.children.push(...x);}replaceChildren(){this.children=[];}addEventListener(k,f){this.handlers[k]=f;}}
 const elements=Object.fromEntries(['graph','search','focus','back','reset','notice','detail','summary','rows','comparison-columns','delta-column'].map(k=>[k,new E()]));
 const document={getElementById:k=>elements[k],createElementNS:()=>new E(),createElement:()=>new E()};
 const d=build_tree(parse_folded('root;hot 3\nroot;cold 1'),parse_folded('root;hot 2\nroot;new 8'));
 const code=html(d,'testNonce').match(/<script nonce="testNonce">([\s\S]*?)<\/script>/)[1];vm.runInNewContext(code,{document});
 assert.equal(elements.graph.children.length,5);assert.equal(elements.rows.children.length,3);assert.match(elements.summary.textContent,/average normalized share/);assert.equal(elements.graph.children[0].attrs.transform,'translate(0 50)');
 const hot=elements.graph.children.find(g=>g.attrs['aria-label'].startsWith('hot |'));assert(hot);hot.handlers.click();assert.match(elements.focus.textContent,/^hot/);assert.equal(elements.graph.children.length,1);elements.back.handlers.click();assert.match(elements.focus.textContent,/^root/);elements.reset.handlers.click();assert.match(elements.focus.textContent,/^All samples/);
 elements.search.value='hot';elements.search.handlers.input();assert.equal(elements.graph.children.find(g=>g.attrs['aria-label'].startsWith('hot |')).children[0].attrs.opacity,'1');assert.equal(elements.graph.children.find(g=>g.attrs['aria-label'].startsWith('cold |')).children[0].attrs.opacity,'0.35');
});
