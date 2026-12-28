'use strict';
// Explicit trusted CLI. Historical builds and generated programs execute code.
const fs=require('node:fs'),fsp=require('node:fs/promises'),path=require('node:path');
const {config:common,search}=require('./profile-bisect');
const {read_json}=require('./profile-history');
const {cancellation}=require('./profile-capture');
const {run_process,output_text}=require('./testing');
const {check_result}=require('./testing-cases');
const {make_plan,validate_files}=require('./build-run');
const fail=m=>{throw new Error(m);};
const text=s=>typeof s==='string'&&s.length>0&&s.length<=4096&&!/[\x00-\x1f\x7f]/.test(s);
const inside=(root,p)=>{const r=path.relative(root,p);return r!==''&&!path.isAbsolute(r)&&r!=='..'&&!r.startsWith('..'+path.sep);};
const live=t=>{if(t?.isCancellationRequested)fail('Bisection canceled.');};
function config(raw,base=process.cwd()){
  if(!raw||typeof raw!=='object'||Array.isArray(raw)||Object.keys(raw).some(k=>!['version','repository','good','bad','build','compiler','builder','workload','mode','expect','trials','buildTimeoutSeconds','runTimeoutSeconds'].includes(k)))fail('Expected version-1 correctness configuration.');
  const {builder,mode,expect,runTimeoutSeconds=15,...rest}=raw;
  if(!text(builder)||path.isAbsolute(builder)||builder.includes(':')||builder.split(/[\\/]/).some(x=>!x||x==='.'||x==='..'))fail('Builder must be a worktree-relative path.');
  if(!['compile','run'].includes(mode))fail('Choose compile or run mode.');
  if(!Number.isInteger(runTimeoutSeconds)||runTimeoutSeconds<1||runTimeoutSeconds>600)fail('Invalid runtime timeout.');
  if(rest.workload?.buildArgs?.length)fail('Correctness workload does not accept extra build arguments or shared caches.');
  if(mode==='compile'&&expect!==undefined)fail('Compile mode does not accept runtime expectations.');
  const e=expect??{};
  if(!e||typeof e!=='object'||Array.isArray(e)||Object.keys(e).some(k=>!['args','stdin','stdout','stderr','exitCode'].includes(k)))fail('Invalid runtime expectations.');
  if(e.args!==undefined&&(!Array.isArray(e.args)||e.args.length>64||!e.args.every(x=>typeof x==='string'&&x.length<=4096&&!x.includes('\0'))))fail('Invalid runtime arguments.');
  for(const k of ['stdin','stdout','stderr'])if(e[k]!==undefined&&(typeof e[k]!=='string'||Buffer.byteLength(e[k])>128*1024))fail('Runtime text exceeds limit or is invalid.');
  if(e.exitCode!==undefined&&(!Number.isInteger(e.exitCode)||e.exitCode<0||e.exitCode>255))fail('Invalid expected exit code.');
  const c=common({...rest,budget:{version:1}},base);
  return {...c,builder,mode,expect:e,runTimeout:runTimeoutSeconds*1000};
}
function tool(tree,rel){const p=fs.realpathSync(path.join(tree,rel));if(!inside(fs.realpathSync(tree),p)||!fs.statSync(p).isFile())fail('Builder must resolve inside historical worktree.');return p;}
async function bisect(raw,{base=process.cwd(),token,execute=run_process,log=()=>{}}={}){
  const c=config(raw,base);
  return search(c,{token,execute,log,kind:'ultima-correctness-bisect',classify:async({compiler,tree,serial,temp,rec,checkWorkload})=>{
    const builder=tool(tree,c.builder);
    for(let i=0;i<c.trials;i++){
      live(token);await checkWorkload();
      const dir=await fsp.mkdtemp(path.join(temp,`case-${serial}-${i}-`));
      try{
        const program=path.join(dir,process.platform==='win32'?'test.exe':'test');
        const plan=make_plan({configuration:c.workload.configuration??'Release',sources:c.workload.sources,program,jobs:1,buildArgs:[]},{root:c.workload.root,compiler,builder,platform:process.platform});validate_files(plan);
        const r=await execute(builder,plan.driverArgs,c.workload.root,c.timeout,token,undefined,{outputLimit:256*1024});
        live(token);await checkWorkload();
        let trial={phase:'compile',kind:r.kind,code:r.code};
        if(r.kind!=='exit'||!Number.isInteger(r.code)||r.truncated){trial.status='inconclusive';trial.reason='Compilation did not produce a complete exit result.';}
        else if(r.code!==0){trial.status=c.mode==='compile'?'bad':'inconclusive';trial.reason='Builder exited nonzero.';}
        else if(!fs.lstatSync(program,{throwIfNoEntry:false})?.isFile()){trial.status='inconclusive';trial.reason='Successful build did not create a regular executable.';}
        else if(c.mode==='compile')trial.status='good';
        else{
          const run=await execute(program,c.expect.args??[],c.workload.root,c.runTimeout,token,undefined,{stdin:c.expect.stdin,outputLimit:256*1024});
          live(token);await checkWorkload();
          trial={phase:'run',kind:run.kind,code:run.code};
          if(run.kind==='signal'){trial.status='bad';trial.reason='Program terminated by signal: '+String(run.error??'unknown');}
          else if(run.kind!=='exit'||!Number.isInteger(run.code)||run.truncated){trial.status='inconclusive';trial.reason='Runtime did not produce a complete exit result.';}
          else{const mismatch=check_result(run,c.expect);trial.status=mismatch?'bad':'good';if(mismatch)trial.reason=mismatch;}
        }
        rec.trials.push(trial);
      }finally{await fsp.rm(dir,{recursive:true,force:true});}
    }
    rec.status=rec.trials.every(t=>t.status==='good')?'good':rec.trials.every(t=>t.status==='bad')?'bad':'inconclusive';
    if(rec.status==='inconclusive')rec.reason='Mixed or inconclusive correctness trials.';
  }});
}
async function cli(args){
  if(args.length!==1)fail('Usage: node correctness-bisect.js CONFIG.json');
  const c=cancellation();process.on('SIGINT',c.stop);process.on('SIGTERM',c.stop);
  try{const r=await bisect(read_json(args[0]),{token:c.token,log:m=>console.error(output_text(m))});console.log(JSON.stringify(r,null,2));if(r.status!=='boundary')process.exitCode=1;}
  finally{process.removeListener('SIGINT',c.stop);process.removeListener('SIGTERM',c.stop);}
}
if(require.main===module)cli(process.argv.slice(2)).catch(e=>{console.error(output_text(e.message));process.exitCode=2;});
module.exports={config,bisect};
