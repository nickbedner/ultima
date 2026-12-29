'use strict';
const test=require('node:test'),assert=require('node:assert/strict'),fs=require('node:fs'),os=require('node:os'),path=require('node:path');
const {rss,checked_report,capture,massif,parse,describe,compare,register_memory_profile}=require('../memory-profile');
const data=`desc: --massif-out-file=massif.out
cmd: ./program
time_unit: i
#-----------
snapshot=0
#-----------
time=0
mem_heap_B=0
mem_heap_extra_B=0
mem_stacks_B=0
heap_tree=empty
#-----------
snapshot=1
#-----------
time=100
mem_heap_B=1000
mem_heap_extra_B=24
mem_stacks_B=100
heap_tree=peak
n2: 1000 (heap allocation functions) malloc/new/new[], --alloc-fns, etc.
 n1: 700 0x123: create (main.ult:1)
  n0: 700 0x124: main (main.ult:8)
 n0: 300 in 2 places, all below massif's threshold (1.00%)
#-----------
snapshot=2
#-----------
time=120
mem_heap_B=900
mem_heap_extra_B=24
mem_stacks_B=500
heap_tree=empty
`;
const report={version:1,kind:'gnu-time-rss',platform:'linux',program:'/a',cwd:'/tmp',args:['a b'],peakRSSBytes:1024};
function fixture(t){const dir=fs.mkdtempSync(path.join(os.tmpdir(),'ultima-memory-test-'));t.after(()=>fs.rmSync(dir,{recursive:true,force:true}));return dir;}
test('GNU time parser accepts KiB and rejects failed, extra and unsafe counters',()=>{assert.equal(rss('ULTIMA_RSS_V1\npeak_rss_kib=1024\nexit=0\n'),1048576);for(const s of ['ULTIMA_RSS_V1\npeak_rss_kib=1\nexit=2\n','ULTIMA_RSS_V1\npeak_rss_kib=999999999999999999999\nexit=0\n','garbage'])assert.throws(()=>rss(s));assert.throws(()=>checked_report({...report,peakRSSBytes:1}));});
test('Massif reports recorded peak separately from detailed heap paths, without parent double count',()=>{const p=massif(data);assert.equal(p.count,3);assert.equal(p.peak.total,1424);assert.equal(p.peak.snapshot,2);assert.equal(p.detailed.snapshot,1);assert.deepEqual(p.detailed.leaves.map(l=>l.bytes),[700,300]);assert.match(describe(p),/not RSS/);assert.match(describe(p),/below-threshold/);});
test('Massif rejects malformed, incomplete and inconsistent snapshots',()=>{for(const s of [data.replace('n2: 1000','n3: 1000'),data.replace('n0: 300','n0: 400'),data.replace('mem_heap_B=900\n',''),data.replace('snapshot=2','snapshot=1'),data.replace('time_unit: i','time_unit: nope'),data+'\u0000'])assert.throws(()=>massif(s));});
test('comparison keeps measurement types distinct and handles zero baselines',()=>{const a=parse(JSON.stringify(report));assert.match(compare(a,checked_report({...report,peakRSSBytes:2048})),/\+1024 bytes \(100.00%\)/);assert.match(compare(checked_report({...report,peakRSSBytes:0}),a),/percentage unavailable/);assert.throws(()=>compare(a,checked_report({...report,args:[]})),/matching/);assert.throws(()=>compare(a,massif(data)),/same memory/);assert.throws(()=>compare(massif(data),massif(data.replace('time_unit: i','time_unit: ms'))),/time units/);});
test('capture isolates raw output and refuses stale or failed runs',async t=>{
  const dir=fixture(t),info={platform:'linux',program:'/work/program',tool:'/usr/bin/time',cwd:'/work'};
  const cfg={seconds:10,args:['--flag','a b']};
  const isExecutable=file=>[info.program,info.tool].includes(file);
  await assert.rejects(capture({...info,tool:'/missing'},cfg,dir,null,{isExecutable,execute:async()=>{throw Error('must not launch');}}),/Linux executable/);
  await assert.rejects(capture(info,cfg,dir,null,{isExecutable,execute:async()=>({kind:'exit',code:1})}));
  assert(!fs.existsSync(path.join(dir,'memory.json')));
  let current=true;
  await assert.rejects(capture(info,cfg,dir,null,{isExecutable,current:()=>current,execute:async()=>{current=false;return {kind:'exit',code:0};}}),/Canceled/);
  const p=await capture(info,cfg,dir,null,{isExecutable,execute:async(exe,args,cwd)=>{
    assert.equal(exe,info.tool);assert.equal(cwd,info.cwd);assert.deepEqual(args.slice(-4),['--',info.program,...cfg.args]);
    fs.writeFileSync(args[args.indexOf('-o')+1],'ULTIMA_RSS_V1\npeak_rss_kib=2\nexit=0\n');return {kind:'exit',code:0};
  }});
  assert.equal(p.peakRSSBytes,2048);assert.equal(parse(fs.readFileSync(path.join(dir,'memory.json'),'utf8')).peakRSSBytes,2048);
});
test('real GNU time captures a native child process', {skip:process.platform!=='linux'||!fs.existsSync('/usr/bin/time')},async t=>{const dir=fixture(t);const p=await capture({platform:'linux',program:process.execPath,tool:'/usr/bin/time',cwd:dir},{seconds:10,args:['-e','const b=Buffer.alloc(16*1024*1024,1); console.log(b[0])']},dir,null);assert(p.peakRSSBytes>0);assert(fs.existsSync(path.join(dir,'memory.json')));});
test('commands register and refuse untrusted execution',async()=>{const cmds={},warnings=[];const vscode={workspace:{isTrusted:false},window:{createOutputChannel:()=>({dispose(){}}),showWarningMessage:m=>warnings.push(m)},commands:{registerCommand:(id,fn)=>{cmds[id]=fn;return {dispose(){}};}}};register_memory_profile(vscode,{subscriptions:[]});assert.equal(Object.keys(cmds).length,3);await cmds['ultima.profileMemory']();assert.match(warnings[0],/Trusted/);});
