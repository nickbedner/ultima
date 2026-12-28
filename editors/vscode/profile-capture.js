'use strict';
// Explicit, headless capture; never reads VS Code settings or runs a build product.
const fs=require('node:fs');
const fsp=require('node:fs/promises');
const os=require('node:os');
const path=require('node:path');
const {unit_profile_plan,measure_units}=require('./build-performance');
const {snapshot,compiler_identity,read_json}=require('./profile-history');
const {output_text}=require('./testing');
const fail=m=>{throw new Error(m);};
function parse_config(raw,base=process.cwd()){
  if(!raw||typeof raw!=='object'||Array.isArray(raw)||raw.version!==1||Object.keys(raw).some(k=>!['version','root','compiler','sources','configuration','buildArgs','timeoutSeconds'].includes(k)))fail('Expected a version-1 capture configuration.');
  const text=x=>typeof x==='string'&&x.length>0&&x.length<=4096&&!/[\x00-\x1f\x7f]/.test(x);
  if(!text(raw.root)||!text(raw.compiler)||!Array.isArray(raw.sources)||!raw.sources.length||raw.sources.length>256||!raw.sources.every(text))fail('Specify root, compiler and 1–256 source paths.');
  const configuration=raw.configuration??'Release',buildArgs=raw.buildArgs??[],timeoutSeconds=raw.timeoutSeconds??120;
  if(!['Development','Debug','Release'].includes(configuration)||!Array.isArray(buildArgs)||buildArgs.length>64||!buildArgs.every(text)||!Number.isInteger(timeoutSeconds)||timeoutSeconds<1||timeoutSeconds>600)fail('Invalid configuration, buildArgs or timeoutSeconds.');
  const root=path.resolve(base,raw.root),compiler=path.resolve(root,raw.compiler);
  if(!fs.statSync(root,{throwIfNoEntry:false})?.isDirectory())fail('Capture root must be an existing directory.');
  return {root,compiler,config:{backend:'native',configuration,sources:[...raw.sources],buildArgs:[...buildArgs]},timeout:timeoutSeconds*1000};
}
function cancellation(){let stopped=false;const listeners=new Set();const stop=()=>{stopped=true;for(const f of [...listeners])f();};return {stop,token:{get isCancellationRequested(){return stopped;},onCancellationRequested(f){listeners.add(f);return {dispose(){listeners.delete(f);}};}}};}
async function capture(raw,destination,{base=process.cwd(),token,execute,report=()=>{},log=()=>{}}={}){
  const info=parse_config(raw,base),output=path.resolve(destination);
  // Refuse existing destinations before launching any compiler, and again at publication.
  if(fs.lstatSync(output,{throwIfNoEntry:false}))fail('Profile destination already exists.');
  if(!fs.statSync(path.dirname(output),{throwIfNoEntry:false})?.isDirectory())fail('Profile destination parent must exist.');
  const dir=await fsp.mkdtemp(path.join(os.tmpdir(),'ultima-profile-ci-'));
  try{
    const plan=unit_profile_plan(info.config,{root:info.root,compiler:info.compiler,platform:process.platform},dir);
    const id=compiler_identity(plan.compiler);
    const result=await measure_units(plan,{token,execute,timeout:info.timeout,report,log});
    if(token?.isCancellationRequested)fail('Capture canceled.');
    if(compiler_identity(plan.compiler)!==id)fail('Compiler changed during capture.');
    const s=snapshot(plan,result,id),data=JSON.stringify(s,null,2)+'\n';
    if(Buffer.byteLength(data)>8*1024*1024)fail('Profile exceeds 8 MiB export limit.');
    // Write to a private sibling, then publish exclusively with a hard link. No partial output on failure.
    const staging=await fsp.mkdtemp(path.join(path.dirname(output),'.ultima-profile-'));
    try{const file=path.join(staging,'profile.json');await fsp.writeFile(file,data,{flag:'wx'});if(token?.isCancellationRequested)fail('Capture canceled.');await fsp.link(file,output);}finally{await fsp.rm(staging,{recursive:true,force:true});}
    return s;
  }finally{await fsp.rm(dir,{recursive:true,force:true});}
}
async function cli(args){
  if(args.length!==2)fail('Usage: node profile-capture.js CONFIG.json OUTPUT.json');
  const [config,output]=args,c=cancellation();process.on('SIGINT',c.stop);process.on('SIGTERM',c.stop);
  try{const s=await capture(read_json(config),output,{token:c.token,report:m=>console.error(output_text(m)),log:m=>console.error(output_text(m))});console.log(`Captured ${s.units.length} translation unit(s).`);}
  finally{process.removeListener('SIGINT',c.stop);process.removeListener('SIGTERM',c.stop);}
}
if(require.main===module)cli(process.argv.slice(2)).catch(e=>{console.error(output_text(e.message));process.exitCode=2;});
module.exports={parse_config,cancellation,capture};
