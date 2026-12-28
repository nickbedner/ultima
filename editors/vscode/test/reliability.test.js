'use strict';
const test=require('node:test');
const assert=require('node:assert/strict');
const {EventEmitter}=require('node:events');
const {linkedToken,lifetimeFor,withToolProgress}=require('../lifetime');
const {registerLazyGroup}=require('../command-groups');
const {run_process,ByteBuffer}=require('../process-runner');
const {execute_and_wait}=require('../build-run');
const {run_build}=require('../debugger');
const {CompilerSession}=require('../client/compiler-session');
const cwd=process.cwd();

function observableToken(){const listeners=new Set();let canceled=false;return {listeners,token:{get isCancellationRequested(){return canceled;},onCancellationRequested(fn){listeners.add(fn);return {dispose(){listeners.delete(fn);}};}},cancel(){canceled=true;for(const fn of [...listeners])fn();}};}
test('linked tokens release parent listeners on completion and cancellation, including synchronous notification',async()=>{
  const a=observableToken(),b=observableToken(),context={subscriptions:[]},lifetime=lifetimeFor(context);
  const link=linkedToken(a.token,b.token);let n=0;link.token.onCancellationRequested(()=>n++);a.cancel();b.cancel();assert.equal(n,1);assert.equal(a.listeners.size+b.listeners.size,0);
  const c=observableToken();assert.equal(await lifetime.run(c.token,async t=>{assert(!t.isCancellationRequested);return 42;}),42);assert.equal(c.listeners.size,0);assert.equal(lifetime.active.size,0);
  let removed=0;const sync=linkedToken({isCancellationRequested:false,onCancellationRequested(fn){fn();return {dispose(){removed++;}};}});assert(sync.token.isCancellationRequested);assert.equal(removed,1);
});
test('root shutdown cancels an active lazy tool subprocess and drains tracked work',async()=>{
  const context={subscriptions:[]},root=lifetimeFor(context),ui=observableToken(),commands=new Map();let canceled=false,disposed=false;
  const vscode={commands:{registerCommand(id,fn){commands.set(id,fn);return {dispose(){commands.delete(id);}};}},window:{withProgress(_opts,fn){return fn({},ui.token);},showErrorMessage(){assert.fail('unexpected error');}}};
  registerLazyGroup(vscode,context,['tool'],(v,c)=>{c.subscriptions.push({dispose(){disposed=true;}});return {tool:()=>withToolProgress(v,c,{},async(_p,t)=>{const r=await run_process(process.execPath,['-e','setInterval(()=>{},1000)'],cwd,10000,t);canceled=r.kind==='canceled';return r;})};});
  const pending=commands.get('tool')();root.dispose();await root.drain();assert.equal((await pending).kind,'canceled');assert(canceled&&disposed);assert.equal(commands.size,0);assert.equal(ui.listeners.size,0);assert.equal(root.active.size,0);
});
test('progress cancellation is independent of group lifetime and drain has a deadline',async()=>{
  const context={subscriptions:[]},root=lifetimeFor(context),ui=observableToken(),v={window:{withProgress(_o,fn){return fn({},ui.token);}}};
  const p=withToolProgress(v,context,{},(_p,t)=>new Promise(resolve=>t.onCancellationRequested(()=>resolve('canceled'))));ui.cancel();assert.equal(await p,'canceled');assert(!root.token.isCancellationRequested);assert.equal(ui.listeners.size,0);
  let finish;const pending=root.track(new Promise(resolve=>{finish=resolve;}));await root.drain(5);assert.equal(root.active.size,1);finish();await pending;assert.equal(root.active.size,0);root.dispose();
});
test('byte storage copies only retained bytes and keeps capacity bounded under fragmented output',()=>{
  const buffer=new ByteBuffer(8193),one=Buffer.from('x');for(let i=0;i<8193;i++)assert.equal(buffer.append(one),1);one[0]=121;assert.equal(buffer.append(one),0);assert.equal(buffer.length,8193);assert.equal(buffer.buffer.length,8193);assert.equal(buffer.text(),'x'.repeat(8193));
  const huge=Buffer.alloc(1024*1024,65),small=new ByteBuffer(5);assert.equal(small.append(huge),5);huge[0]=66;assert.equal(small.text(),'AAAAA');assert.equal(small.buffer.length,5);
});
test('bounded runner preserves separate streams, combined order and streaming Unicode across chunks',async()=>{
  const child=new EventEmitter();child.stdout=new EventEmitter();child.stderr=new EventEmitter();child.kill=()=>{};
  const text=[],p=run_process('fixture',[],cwd,1000,null,()=>child,{outputLimit:8,onOutput:s=>text.push(s)});
  const emoji=Buffer.from('😀');child.stdout.emit('data',emoji.subarray(0,2));child.stdout.emit('data',emoji.subarray(2));child.stderr.emit('data',Buffer.from('!'));child.stdout.emit('data',Buffer.from('abcdef'));child.emit('close',0,null);
  const r=await p;assert.equal(r.stdout,'😀abc');assert.equal(r.stderr,'!');assert.equal(r.output,'😀!abc\n[output truncated]\n');assert.equal(text.join(''),r.output);assert(r.truncated);
  assert.equal((await run_process('never',[],cwd,1,null,()=>assert.fail('unexpected spawn'),{outputLimit:Infinity})).kind,'error');
});
test('runner releases synchronous cancellation subscriptions and handles synchronous close on kill',async()=>{
  const child=new EventEmitter();child.stdout=new EventEmitter();child.stderr=new EventEmitter();child.kill=()=>child.emit('close',null,'SIGKILL');let removed=0;
  const token={isCancellationRequested:false,onCancellationRequested(fn){fn();return {dispose(){removed++;}};}};
  const r=await run_process('fixture',[],cwd,1000,token,()=>child);assert.equal(r.kind,'canceled');assert.equal(removed,1);
});
function tasks(){const end=new Set(),processEnd=new Set();const event=s=>fn=>{s.add(fn);return {dispose(){s.delete(fn);}};};let resolve;const vscode={tasks:{onDidEndTask:event(end),onDidEndTaskProcess:event(processEnd),executeTask:()=>new Promise(r=>{resolve=r;})}};return {vscode,end,processEnd,started:x=>resolve(x)};}
test('shutdown settles a pending task and terminates only its late execution handle',async()=>{
  const f=tasks(),token=observableToken();let terminated=0;const p=execute_and_wait(f.vscode,{},token.token);token.cancel();assert.equal(await p,undefined);assert.equal(f.end.size+f.processEnd.size+token.listeners.size,0);f.started({terminate(){terminated++;}});await Promise.resolve();assert.equal(terminated,1);
});
test('shutdown terminates an active task and does not report a successful exit',async()=>{
  const f=tasks(),token=observableToken();let terminated=0;const execution={terminate(){terminated++;for(const fn of f.processEnd)fn({execution,exitCode:0});}};const p=execute_and_wait(f.vscode,{},token.token);f.started(execution);await Promise.resolve();token.cancel();assert.equal(await p,undefined);assert.equal(terminated,1);assert.equal(token.listeners.size+f.end.size+f.processEnd.size,0);
});
test('debug build streams output and cancels the real child process',async()=>{
  const lines=[],token=observableToken();const output={append:s=>lines.push(s)};
  await run_build({builder:process.execPath,driverArgs:['-e','console.log("ok")'],root:cwd},output,token.token);assert.match(lines.join(''),/ok/);
  const p=run_build({builder:process.execPath,driverArgs:['-e','setInterval(()=>{},1000)'],root:cwd},output,token.token);token.cancel();await assert.rejects(p,/canceled/);assert.equal(token.listeners.size,0);
});
test('compiler session handles byte-fragmented large frames and reuses bounded response storage',async()=>{
  const child=new EventEmitter();child.stdout=new EventEmitter();child.stderr=new EventEmitter();child.stderr.resume=()=>{};child.stdin=new EventEmitter();child.stdin.writableLength=0;child.stdin.write=()=>{};child.stdin.destroy=()=>{};child.kill=()=>{};
  const session=new CompilerSession('fixture',{launch:()=>child,timeout:1000});try{
    const controller=new AbortController(),p=session.request(1,'{}',controller.signal);const frame=Buffer.from(JSON.stringify({id:1,protocol:'ultima.ide',version:1,status:'ok',result:'x'.repeat(50000)})+'\n');
    for(let i=0;i<frame.length;i++)child.stdout.emit('data',frame.subarray(i,i+1));assert.equal((await p).result.length,50000);assert.equal(session.buffer.length,0);const previous=session.buffer.buffer;
    const q=session.request(2,'{}',controller.signal);child.stdout.emit('data',Buffer.from('{"id":2,"protocol":"ultima.ide","version":1,"status":"ok","result":42}\n'));assert.equal((await q).result,42);assert.equal(session.buffer.buffer,previous);
  }finally{session.stop();}
});
