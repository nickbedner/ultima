'use strict';
const {spawn}=require('node:child_process');
const {StringDecoder}=require('node:string_decoder');
const DEFAULT_LIMIT=128*1024, MAX_LIMIT=8*1024*1024;

// Amortized linear accumulation, with no retained views into larger pipe
// buffers and no per-chunk object list. Allocate only as output arrives.
class ByteBuffer {
  constructor(limit) { this.limit=limit; this.buffer=Buffer.alloc(0); this.length=0; }
  append(chunk) {
    const count=Math.min(chunk.length,this.limit-this.length);
    if(!count) return 0;
    const size=this.length+count;
    if(size>this.buffer.length) {
      const next=Buffer.allocUnsafe(Math.min(this.limit,Math.max(size,4096,this.buffer.length*2)));
      this.buffer.copy(next,0,0,this.length);this.buffer=next;
    }
    chunk.copy(this.buffer,this.length,0,count);this.length=size;return count;
  }
  text(){return this.buffer.toString('utf8',0,this.length);}
}

// Bounded capture, no shell. POSIX process groups terminate compiler/linker
// descendants. Windows only guarantees direct-child termination.
function run_process(executable,args,cwd,timeout,token,spawnProcess=spawn,options={}) {
  if(token?.isCancellationRequested)return Promise.resolve({kind:'canceled',output:''});
  const limit=options.outputLimit??DEFAULT_LIMIT;
  if(!Number.isInteger(limit)||limit<0||limit>MAX_LIMIT||!Number.isFinite(timeout)||timeout<=0||timeout>2147483647)
    return Promise.resolve({kind:'error',error:'Invalid subprocess output limit or timeout.',output:''});
  return new Promise(resolve=>{
    let child,timer,forceTimer,cancellation,done=false,stopped,truncated=false;
    const combined=new ByteBuffer(limit),stdout=new ByteBuffer(limit),stderr=new ByteBuffer(limit);
    const outDecoder=new StringDecoder('utf8'),errDecoder=new StringDecoder('utf8');
    const emit=text=>{if(text&&options.onOutput) {try{options.onOutput(text);}catch{/* Output channel may have been disposed. */}}};
    const finish=(kind,code,error)=>{
      if(done)return;done=true;clearTimeout(timer);clearTimeout(forceTimer);cancellation?.dispose();
      emit(outDecoder.end());emit(errDecoder.end());if(truncated)emit('\n[output truncated]\n');
      resolve({kind,code,error,output:combined.text()+(truncated?'\n[output truncated]\n':''),truncated,stdout:stdout.text(),stderr:stderr.text()});
    };
    const stop=kind=>{
      if(done||stopped)return;stopped=kind;
      // Arm before killing: a test double or cancellation callback may close synchronously.
      forceTimer=setTimeout(()=>{child.stdin?.destroy();child.stdout?.destroy();child.stderr?.destroy();child.unref?.();finish(kind);},1000);
      try{if(process.platform!=='win32'&&child.pid)process.kill(-child.pid,'SIGKILL');else child.kill('SIGKILL');}
      catch{try{child.kill('SIGKILL');}catch{}}
    };
    try{child=spawnProcess(executable,args,{cwd,shell:false,windowsHide:true,detached:process.platform!=='win32',stdio:[options.stdin===undefined?'ignore':'pipe','pipe','pipe']});}
    catch(error){finish('error',undefined,error.message);return;}
    const capture=(target,decoder)=>data=>{
      if(done)return;
      const chunk=Buffer.isBuffer(data)?data:Buffer.from(data),count=combined.append(chunk);
      if(count){const part=chunk.subarray(0,count);target.append(part);if(options.onOutput)emit(decoder.write(part));}
      if(count<chunk.length)truncated=true;
    };
    child.stdout?.on('data',capture(stdout,outDecoder));child.stderr?.on('data',capture(stderr,errDecoder));
    child.stdout?.on('error',()=>stop('error'));child.stderr?.on('error',()=>stop('error'));
    child.once('error',error=>finish(stopped||'error',undefined,error.message));
    child.once('close',(code,signal)=>finish(stopped||(signal?'signal':'exit'),code,signal));
    timer=setTimeout(()=>stop('timeout'),timeout);
    cancellation=token?.onCancellationRequested?.(()=>stop('canceled'));
    if(done)cancellation?.dispose();else if(token?.isCancellationRequested)stop('canceled');
    if(child.stdin){child.stdin.on('error',()=>{});try{if(!stopped&&!done)child.stdin.end(options.stdin);else child.stdin.destroy();}catch{stop('error');}}
  });
}
module.exports={run_process,ByteBuffer};
