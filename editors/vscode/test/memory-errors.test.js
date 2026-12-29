'use strict';
const test=require('node:test'),assert=require('node:assert/strict'),fs=require('node:fs'),os=require('node:os'),path=require('node:path');
const {parse,describe,capture,source_target,register_memory_errors}=require('../memory-errors');
const mem=`==42== Memcheck, a memory error detector
==42== Invalid write of size 4
==42==    at 0x123: main (main.ult:8)
==42==    by 0x456: start (/some dir/start.c:1)
==42==  Address 0x42 is not stack'd, malloc'd or (recently) free'd
==42==
==42== 12 bytes in 1 blocks are definitely lost in loss record 1 of 1
==42==    at 0x123: malloc (vg_replace_malloc.c:11)
==42==    by 0x456: main (main.ult:7)
==42==
==42== ERROR SUMMARY: 2 errors from 2 contexts (suppressed: 0 from 0)
`;
const asan=`==123==ERROR: AddressSanitizer: heap-use-after-free on address 0xabc
READ of size 4
    #0 0x123 in use /tmp/my dir/main.ult:12:4
    #1 0x456 in main C:\\Project\\main.ult:9:2
    #2 0x789  (/lib/libc.so.6+0x13)
freed by thread T0 here:
    #0 0x987 in release src/alloc.ult:4:1
SUMMARY: AddressSanitizer: heap-use-after-free
`;
function dir(t){const d=fs.mkdtempSync(path.join(os.tmpdir(),'ultima-mem-errors-'));t.after(()=>fs.rmSync(d,{recursive:true,force:true}));return d;}
test('Memcheck preserves error and leak stacks and reported counters',()=>{const r=parse(mem);assert.equal(r.kind,'memcheck');assert(r.complete);assert.deepEqual(r.summary,{errors:2,contexts:2});assert.equal(r.errors.length,2);assert.deepEqual(r.errors[0].frames[0].location,{file:'main.ult',line:8,column:1});assert.match(describe(r),/not proof/);assert.equal(parse(mem.replace('2 errors','1,234 errors')).summary.errors,1234);});
test('sanitizer frames support paths with spaces, Windows paths and relative paths',()=>{const r=parse(asan);assert(r.complete);assert.equal(r.errors[0].frames.length,4);assert.deepEqual(r.errors[0].frames.map(f=>f.location?.file??null),['/tmp/my dir/main.ult','C:\\Project\\main.ult',null,'src/alloc.ult']);assert.equal(r.errors[0].frames[0].location.column,4);assert(!parse(asan.replace(/SUMMARY:.*/,'')).complete);assert(!parse(asan.replace(/SUMMARY:.*/,'')+asan).complete);});
test('leak sanitizer imports multiple allocation stacks and colored headers',()=>{const r=parse('\x1b[31m==1==ERROR: LeakSanitizer: detected memory leaks\x1b[0m\n\nDirect leak of 8 byte(s) in 1 object(s) allocated from:\n    #0 0x12 in main x.ult:4:2\nIndirect leak of 4 byte(s) in 1 object(s) allocated from:\n    #0 0x13 in other y.ult:9:1\nSUMMARY: AddressSanitizer: 12 byte(s) leaked\n');assert(r.complete);assert.equal(r.errors.length,3);assert.equal(r.errors[2].frames[0].location.file,'y.ult');});
test('incomplete, mixed-process, malformed and oversized reports are not clean runs',()=>{assert(!parse(mem.replace(/==42== ERROR SUMMARY:.*/, '')).complete);assert.throws(()=>parse(mem+'==43== Invalid read of size 1'),/Mixed/);assert.throws(()=>parse('garbage'));assert.throws(()=>parse(mem+'\0'));assert.throws(()=>parse('x'.repeat(8*1024*1024+1)),/8 MiB/);const clean=parse('==1== Memcheck, a memory error detector\n==1== ERROR SUMMARY: 0 errors from 0 contexts\n');assert(clean.complete);assert.equal(clean.errors.length,0);});
test('capture records nonzero exits with complete reports, refuses incomplete and canceled runs', {skip:process.platform!=='linux'},async t=>{const d=dir(t),info={platform:'linux',program:process.execPath,tool:process.execPath,cwd:d},cfg={args:['--hello','a b'],seconds:2};let calls=0;const execute=async(exe,args,cwd,timeout)=>{calls++;assert.equal(exe,process.execPath);assert.equal(timeout,2000);assert.deepEqual(args.slice(-4),['--',process.execPath,...cfg.args]);assert(args.includes('--error-exitcode=97'));fs.writeFileSync(args.find(a=>a.startsWith('--log-file=')).slice(11),mem);return {kind:'exit',code:97};};const p=await capture(info,cfg,d,null,{execute});assert.equal(p.exitCode,97);assert.equal(p.report.summary.errors,2);assert.equal(calls,1);await assert.rejects(capture(info,cfg,d,{isCancellationRequested:true},{execute}),/Canceled/);await assert.rejects(capture(info,cfg,d,null,{execute:async()=>{fs.writeFileSync(path.join(d,'memcheck.txt'),mem.split('ERROR SUMMARY')[0]);return {kind:'exit',code:0};}}),/complete/);await assert.rejects(capture(info,cfg,d,null,{execute:async()=>({kind:'timeout'})}),/timed out/);});
test('source navigation stays inside workspace and refuses outside paths and unsupported extensions',async t=>{const root=dir(t),outside=dir(t);fs.writeFileSync(path.join(root,'main.ult'),'x\n');fs.writeFileSync(path.join(outside,'main.ult'),'x\n');const loc={file:'main.ult',line:1,column:1};assert.equal((await source_target(root,loc)).file,await fs.promises.realpath(path.join(root,'main.ult')));assert.equal(await source_target(root,{...loc,file:path.join(outside,'main.ult')}),null);assert.equal(await source_target(root,{...loc,file:'missing.ult'}),null);if(process.platform!=='win32'){fs.symlinkSync(path.join(outside,'main.ult'),path.join(root,'escape.ult'));assert.equal(await source_target(root,{...loc,file:'escape.ult'}),null);}});
test('commands register and refuse untrusted execution',async()=>{const cmds={},warnings=[];const vscode={workspace:{isTrusted:false},window:{createOutputChannel:()=>({dispose(){}}),showWarningMessage:m=>warnings.push(m)},commands:{registerCommand:(id,fn)=>{cmds[id]=fn;return {dispose(){}};}}};register_memory_errors(vscode,{subscriptions:[]});assert.equal(Object.keys(cmds).length,2);await cmds['ultima.runMemcheck']();assert.match(warnings[0],/Trusted/);await cmds['ultima.openMemoryErrors']();assert.equal(warnings.length,2);});
