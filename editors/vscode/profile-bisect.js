'use strict';
// Explicit CLI: historical build commands execute trusted repository code.
const fs=require('node:fs'),fsp=require('node:fs/promises'),os=require('node:os'),path=require('node:path');
const {capture,cancellation,parse_config}=require('./profile-capture');
const {validate,budgets,compare,read_json}=require('./profile-history');
const {run_process,output_text}=require('./testing');
const {analyze,select_roots}=require('./dependency-graph');
const {createHash}=require('node:crypto');
const fail=m=>{throw new Error(m);};
const text=x=>typeof x==='string'&&x.length>0&&x.length<=4096&&!/[\x00-\x1f\x7f]/.test(x);
const hash=x=>typeof x==='string'&&/^(?:[0-9a-f]{40}|[0-9a-f]{64})$/.test(x);
const inside=(root,p)=>{const rel=path.relative(root,p);return rel!==''&&!path.isAbsolute(rel)&&rel!=='..'&&!rel.startsWith('..'+path.sep);};
function config(raw,base=process.cwd()){
  if(!raw||typeof raw!=='object'||Array.isArray(raw)||raw.version!==1||Object.keys(raw).some(k=>!['version','repository','good','bad','build','compiler','workload','budget','trials','buildTimeoutSeconds'].includes(k)))fail('Expected version-1 bisect configuration.');
  if(![raw.repository,raw.good,raw.bad,raw.compiler].every(text)||[raw.good,raw.bad].some(x=>x.startsWith('-')))fail('Specify repository, good, bad and compiler.');
  if(path.isAbsolute(raw.compiler)||raw.compiler.split(/[\\/]/).some(x=>!x||x==='.'||x==='..')||raw.compiler.includes(':'))fail('Compiler must be a worktree-relative path.');
  if(!Array.isArray(raw.build)||!raw.build.length||raw.build.length>8||!raw.build.every(x=>Array.isArray(x)&&x.length>0&&x.length<=128&&x.every(text)))fail('Specify 1–8 build commands as argument arrays.');
  const trials=raw.trials??3,timeout=raw.buildTimeoutSeconds??600;
  if(!Number.isInteger(trials)||trials<1||trials>5||trials%2===0||!Number.isInteger(timeout)||timeout<1||timeout>3600)fail('Trials must be 1, 3 or 5; build timeout must be 1–3600 seconds.');
  if(!raw.workload||typeof raw.workload!=='object'||Array.isArray(raw.workload)||Object.hasOwn(raw.workload,'compiler'))fail('Workload uses capture settings without a compiler field.');
  // Resolve the fixed workload relative to the caller once, not relative to historical checkouts.
  const w=parse_config({...raw.workload,compiler:process.execPath},base);
  if(!raw.budget||typeof raw.budget!=='object'||Array.isArray(raw.budget))fail('Specify a profile budget.');
  return {repository:path.resolve(base,raw.repository),good:raw.good,bad:raw.bad,compiler:raw.compiler,build:raw.build.map(x=>[...x]),workload:{...raw.workload,root:fs.realpathSync(w.root)},budget:raw.budget,trials,timeout:timeout*1000};
}
const live=token=>{if(token?.isCancellationRequested)fail('Bisection canceled.');};
async function workload_stamp(workload,token){
  const graph=await analyze(workload.root,select_roots(workload,workload.root),{cancelled:()=>!!token?.isCancellationRequested});
  if(graph.partial)fail('Workload dependency scan incomplete; use a fixed, self-contained workload with all conditional includes present.');
  const h=createHash('sha256');
  for(const n of [...graph.nodes.values()].sort((a,b)=>a.file.localeCompare(b.file))){
    live(token);const st=await fsp.stat(n.file);if(!st.isFile()||st.size!==n.bytes)fail('Workload changed during scan.');
    const f=await fsp.open(n.file,'r');try{const buf=Buffer.alloc(n.bytes+1);let pos=0;while(pos<buf.length){const r=await f.read(buf,pos,buf.length-pos,pos);if(!r.bytesRead)break;pos+=r.bytesRead;}const after=await f.stat();if(pos!==n.bytes||after.mtimeMs!==st.mtimeMs||after.ctimeMs!==st.ctimeMs)fail('Workload changed during scan.');h.update(JSON.stringify([path.relative(workload.root,n.file),n.bytes]));h.update(buf.subarray(0,pos));}finally{await f.close();}
  }
  return h.digest('hex');
}
async function bisect(raw,{base=process.cwd(),token,execute=run_process,captureProfile=capture,log=()=>{}}={}){
  const c=config(raw,base);let baseline;
  return search(c,{token,execute,log,kind:'ultima-profile-bisect',classify:async ({compiler,serial,temp,rec,checkWorkload})=>{
    const samples=[];
    for(let i=0;i<c.trials;i++){
      live(token);await checkWorkload();log(`Capture ${i+1}/${c.trials}: ${rec.commit}`);
      samples.push(validate(await captureProfile({...c.workload,compiler},path.join(temp,`capture-${serial}-${i}.json`),{token,log,report:log})));
      await checkWorkload();
    }
    if(!baseline){
      const total=s=>s.units.reduce((n,u)=>n+u.totalMs,0);
      baseline=[...samples].sort((a,b)=>total(a)-total(b))[Math.floor(samples.length/2)];
    }
    for(const s of samples){
      const cmp=compare(baseline,s),r=budgets(c.budget,s,baseline);
      rec.trials.push({totalMs:cmp.total.now,wallMs:cmp.wall.now,compiler:s.compiler,checks:r.checks,passed:r.passed});
    }
    rec.status=rec.trials.every(t=>t.passed)?'good':rec.trials.every(t=>!t.passed)?'bad':'inconclusive';
    if(rec.status==='inconclusive')rec.reason='Mixed budget results across trials.';
  }});
}
// Shared trusted-worktree lifecycle; each caller owns classification of trials.
async function search(c,{token,execute=run_process,log=()=>{},kind,classify}){
  const records=[];
  const invoke=async(exe,args,cwd,timeout,tok=token)=>{
    const r=await execute(exe,args,cwd,timeout,tok,undefined,{outputLimit:2*1024*1024});
    if(r.kind!=='exit'||r.code!==0)fail(`${exe} failed (${r.kind}${r.code===undefined?'':': '+r.code}): ${output_text((r.stderr||r.output||'').slice(-2000))}`);
    return r;
  };
  const git=async(args,cwd=c.repository,tok=token)=>{const r=await invoke('git',['--no-pager',...args],cwd,120000,tok);if(r.truncated)fail('Git output exceeded limit.');return r.stdout.trim();};
  live(token);
  const repository=fs.realpathSync(await git(['rev-parse','--show-toplevel']));
  const resolve=async ref=>{const h=await git(['rev-parse','--verify','--end-of-options',ref+'^{commit}'],repository);if(!hash(h))fail('Invalid Git commit ID.');return h;};
  const good=await resolve(c.good),bad=await resolve(c.bad);
  if(good===bad)fail('Good and bad commits must differ.');
  const range=(await git(['rev-list','--first-parent','--max-count=1025',`${good}..${bad}`],repository)).split(/\r?\n/).filter(Boolean);
  if(!range.length||range.length>1024||range.some(h=>!hash(h))||range[0]!==bad||await resolve(range.at(-1)+'^1')!==good)fail('Good must be a first-parent ancestor of bad, at most 1024 commits away.');
  const chain=[good,...range.reverse()];
  const originalStamp=await workload_stamp(c.workload,token);
  const checkWorkload=async()=>{if(await workload_stamp(c.workload,token)!==originalStamp)fail('Workload sources or discovered headers changed during bisection.');};
  const temp=await fsp.mkdtemp(path.join(os.tmpdir(),'ultima-bisect-'));
  const hooks=path.join(temp,'empty-hooks');await fsp.mkdir(hooks);
  let preserve=false,serial=0;
  const result=(status,extra={})=>({version:1,kind,status,good,bad,trials:c.trials,workloadFingerprint:originalStamp,records,...extra});
  async function measure(commit){
    live(token);log(`Measuring ${commit} (${c.trials} trial(s))`);
    const tree=path.join(temp,'tree-'+serial++),rec={commit,status:'inconclusive',trials:[]};records.push(rec);
    let attempted=false;
    try{
      attempted=true;
      // No checkout hooks; repository filters and build scripts still execute trusted code.
      await git(['-c','core.hooksPath='+hooks,'worktree','add','--detach','--',tree,commit],repository,null);
      live(token);
      for(const [exe,...args] of c.build){live(token);log(`Building ${commit}: ${exe}`);await invoke(exe,args,tree,c.timeout);}
      live(token);
      const compiler=fs.realpathSync(path.join(tree,c.compiler));
      if(!inside(fs.realpathSync(tree),compiler)||!fs.statSync(compiler).isFile())fail('Built compiler must be a regular file inside the isolated worktree.');
      await classify({compiler,tree,serial,temp,rec,checkWorkload});
    }catch(e){if(token?.isCancellationRequested)throw e;rec.reason=output_text(e.message);}
    finally{
      if(attempted){try{await git(['worktree','remove','--force','--',tree],repository,null);}catch(e){preserve=true;fail(`Worktree cleanup failed; retained ${temp}. Remove the registered worktree manually: ${e.message}`);}}
    }
    return rec;
  }
  try{
    let lo=0,hi=chain.length-1;
    const a=await measure(chain[lo]);if(a.status!=='good')return result('inconclusive',{reason:'Good endpoint did not consistently pass: '+(a.reason??a.status)});
    const b=await measure(chain[hi]);if(b.status!=='bad')return result('inconclusive',{reason:'Bad endpoint did not consistently fail: '+(b.reason??b.status)});
    while(hi-lo>1){live(token);const mid=lo+Math.floor((hi-lo)/2),r=await measure(chain[mid]);if(r.status==='inconclusive')return result('inconclusive',{reason:r.reason,commit:r.commit});if(r.status==='good')lo=mid;else hi=mid;}
    live(token);return result('boundary',{lastGood:chain[lo],firstBad:chain[hi],assumption:'Monotonic regression on the first-parent chain; unmeasured commits may violate this assumption.'});
  }finally{if(!preserve)await fsp.rm(temp,{recursive:true,force:true});}
}
async function cli(args){
  if(args.length!==1)fail('Usage: node profile-bisect.js CONFIG.json');
  const c=cancellation();process.on('SIGINT',c.stop);process.on('SIGTERM',c.stop);
  try{const r=await bisect(read_json(args[0]),{token:c.token,log:m=>console.error(output_text(m))});console.log(JSON.stringify(r,null,2));if(r.status!=='boundary')process.exitCode=1;}
  finally{process.removeListener('SIGINT',c.stop);process.removeListener('SIGTERM',c.stop);}
}
if(require.main===module)cli(process.argv.slice(2)).catch(e=>{console.error(output_text(e.message));process.exitCode=2;});
module.exports={config,bisect,search};
