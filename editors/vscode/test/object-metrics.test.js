'use strict';
const test=require('node:test');
const assert=require('node:assert/strict');
const fs=require('node:fs');
const os=require('node:os');
const path=require('node:path');
const {spawnSync}=require('node:child_process');
const {parse_metrics,render_metrics}=require('../object-metrics');
const {inspect,plan,find_tool,create_store}=require('../code-inspection');
const {run_process}=require('../testing');
const elf=`unit.o: file format elf64-x86-64

Sections:
Idx Name Size VMA Type
  0      00000000 0000000000000000
  1 .text 00000010 0000000000000000 TEXT
  2 .data 00000004 0000000000000000 DATA
  3 .bss  00000020 0000000000000000 BSS
  4 .text 00000002 0000000000000000 TEXT

SYMBOL TABLE:
0000000000000000 l    df *ABS* 0000000000000000 unit.c
0000000000000000 g     F .text 0000000000000010 run
0000000000000000 g     F .text 0000000000000010 alias
0000000000000000 g     O .data 0000000000000004 value
0000000000000000 g       *UND* 0000000000000000 other

Disassembly of section .text:
0000000000000000 <run>:
 0: pushq %rbp
 1: movq %rsp, %rbp
 4: .word 0x1234
 8: <unknown>
 a: retq
Disassembly of section .text:
 0: nop
 1: retq
`;
test('ELF explicit sizes, duplicate sections, aliases and decoded row counts',()=>{
  const m=parse_metrics(elf,1000);assert.equal(m.textBytes,18);assert.equal(m.dataBytes,4);assert.equal(m.bssBytes,32);assert.equal(m.fileBytes,1000);assert.equal(m.sections[0].name,'(null)');
  assert.deepEqual(m.symbols.map(s=>[s.name,s.bytes]),[['run',16],['alias',16],['value',4]]);assert.equal(m.instructions,5);assert.equal(m.other,2);assert.equal(m.blocks[1].label,'(no label)');
});
test('COFF and Mach-O never fabricate symbol sizes',()=>{
  for(const format of ['coff-x86-64','mach-o arm64']){const m=parse_metrics(elf.replace('elf64-x86-64',format),1000);assert.equal(m.symbolSizes,false);assert.deepEqual(m.symbols,[]);assert.match(render_metrics([{level:'O0',metrics:m}]),/Unavailable in this format/);}
});
test('unsupported formats, missing tables, unsafe numbers and missing disassembly fail closed',()=>{
  assert.throws(()=>parse_metrics(elf.replace('elf64-x86-64','wasm'),100),/Unsupported/);
  assert.throws(()=>parse_metrics(elf.replace('SYMBOL TABLE:',''),100),/section|symbol/);
  assert.throws(()=>parse_metrics(elf.replace('00000010','ffffffffffffffff'),100),/safe integer/);
  assert.throws(()=>parse_metrics(elf.split('Disassembly of section')[0],100),/missing disassembly/);
  assert.throws(()=>parse_metrics(elf,0),/Invalid/);
});
test('comparison reports signed deltas and unique explicit symbol changes',()=>{
  const a=parse_metrics(elf,1000),b=parse_metrics(elf.replace('00000010','00000008').replace('0000000000000010 run','0000000000000008 run'),800);
  const r=render_metrics([{level:'O0',metrics:a},{level:'O3',metrics:b}]);assert.match(r,/Object file bytes: 1000 -> 800 \(-200\)/);assert.match(r,/\.text \[TEXT\]: 18 -> 10 \(-8\)/);assert.match(r,/F \.text run: 16 -> 8 \(-8\)/);
  assert.throws(()=>render_metrics([{level:'O0',metrics:a},{level:'O3',metrics:{...b,format:'coff-x86-64'}}]),/different object formats/);
});
function fixture(t){const root=fs.mkdtempSync(path.join(os.tmpdir(),'ultima-metrics-'));t.after(()=>fs.rmSync(root,{recursive:true,force:true}));const active=path.join(root,'unit.ult'),dir=path.join(root,'private');fs.writeFileSync(active,'');fs.mkdirSync(dir);return {root,active,dir,compiler:process.execPath,tool:process.execPath,platform:process.platform};}
const ok=stdout=>({kind:'exit',code:0,stdout,stderr:'',output:''});
test('metrics inspection uses actual artifact size, native compilation, bounded capture and immutable text output',async t=>{
  const f=fixture(t),p=plan(f,'metrics','Odev',f.dir);assert(!p.compilerArgs.includes('--lto'));assert.deepEqual(p.toolArgs.slice(0,-1),['-h','-t','-d','--no-show-raw-insn','--disassemble-zeroes']);
  const results=await inspect(f,'metrics',['O0','O3'],f.dir,null,{execute:async(_,args)=>{if(args.includes('-c')){fs.writeFileSync(args[args.indexOf('-o')+1],Buffer.alloc(args.includes('-O0')?100:80));return ok('');}return ok(elf);}});
  assert.deepEqual(results.map(r=>r.metrics.fileBytes),[100,80]);
  const store=create_store({Uri:{from:x=>({...x,toString:()=>x.path})},workspace:{textDocuments:[]}});const uri=store.add(f.active,'metrics',[{level:'O0-vs-O3',text:render_metrics(results)}])[0];assert.match(uri.path,/\.txt$/);assert.match(store.provideTextDocumentContent(uri),/100 -> 80 \(-20\)/);
  await assert.rejects(inspect(f,'metrics',['O1'],f.dir,null,{execute:async(_,args)=>{if(args.includes('-c')){fs.writeFileSync(args[args.indexOf('-o')+1],'test');return ok('');}return {...ok(elf),truncated:true};}}),/limit/);
});
test('real ELF, COFF and Mach-O object metrics when compatible clang and llvm-objdump are installed',async t=>{
  const f=fixture(t),tool=find_tool('metrics','',f);if(!tool||spawnSync('clang',['--version']).status!==0){t.skip('clang and llvm-objdump required');return;}
  const input=path.join(f.root,'native.c');fs.writeFileSync(input,'int g=3; int z[10]; int twice(int x){return x+x+g+z[0];}\n');
  let tested=0;
  for(const target of ['x86_64-linux-gnu','aarch64-linux-gnu','x86_64-pc-windows-msvc','arm64-apple-macos11']){
    const out=path.join(f.root,target+'.o');const c=spawnSync('clang',['-target',target,'-c',input,'-o',out]);if(c.status!==0)continue;
    const result=await run_process(tool,['-h','-t','-d','--no-show-raw-insn','--disassemble-zeroes',out],f.root,10000,null);assert.equal(result.code,0,result.output);const m=parse_metrics(result.stdout,fs.statSync(out).size);assert(m.instructions>0);assert(m.textBytes>0);assert.equal(m.bssBytes,40);assert.equal(m.symbolSizes,target.includes('linux'));if(m.symbolSizes)assert(m.symbols.some(s=>s.name==='twice'&&s.bytes>0));tested++;
  }
  if(!tested)t.skip('clang does not support fixture targets');else t.diagnostic(`${tested} object target formats tested`);
});
