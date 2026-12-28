'use strict';
const test=require('node:test'),assert=require('node:assert/strict'),fs=require('node:fs'),os=require('node:os'),path=require('node:path'),{spawnSync}=require('node:child_process');
const {config,bisect}=require('../correctness-bisect'),{run_process}=require('../testing'),{cancellation}=require('../profile-capture');
const available=spawnSync('git',['--version']).status===0;
function setup(t,values=[0,0,1,1]){
  const dir=fs.mkdtempSync(path.join(os.tmpdir(),'ultima-correct-test-')),repo=path.join(dir,'repo'),workload=path.join(dir,'workload');fs.mkdirSync(repo);fs.mkdirSync(workload);t.after(()=>fs.rmSync(dir,{recursive:true,force:true}));
  const git=(...args)=>{const r=spawnSync('git',['-C',repo,...args],{encoding:'utf8'});assert.equal(r.status,0,r.stderr);return r.stdout.trim();};
  git('init','-b','main');git('config','user.name','Test');git('config','user.email','test@example.invalid');git('config','commit.gpgsign','false');git('config','core.autocrlf','false');
  const ids=[];for(let i=0;i<values.length;i++){fs.writeFileSync(path.join(repo,'value'),String(values[i]));fs.writeFileSync(path.join(repo,'sequence'),String(i));git('add','.');git('commit','-m','revision '+i);ids.push(git('rev-parse','HEAD'));}
  fs.writeFileSync(path.join(workload,'main.ult'),'include "a.hult";\ni64 main() { return 0; }');fs.writeFileSync(path.join(workload,'a.hult'),'i32 a;');fs.writeFileSync(path.join(repo,'sequence'),'dirty');
  const raw={version:1,repository:repo,good:ids[0],bad:ids.at(-1),build:[[process.execPath,'-e',`const f=require('fs');f.copyFileSync('value','compiler');f.copyFileSync('value','builder');`]],compiler:'compiler',builder:'builder',workload:{version:1,root:workload,sources:['main.ult']},mode:'compile',trials:1};
  const clean=()=>{assert.equal(git('rev-parse','HEAD'),ids.at(-1));assert.equal(fs.readFileSync(path.join(repo,'sequence'),'utf8'),'dirty');assert.equal(git('worktree','list','--porcelain').split('\n').filter(x=>x.startsWith('worktree ')).length,1);};
  return {raw,ids,clean,dir,workload};
}
const exit=(code,stdout='',stderr='')=>({kind:'exit',code,stdout,stderr,truncated:false});
function fake({compile=false,runKind,change}={}){return async(exe,args,cwd,timeout,token,spawn,options)=>{
  if(path.basename(exe)==='builder'){
    const n=Number(fs.readFileSync(exe,'utf8'));if(compile&&n)return exit(1);
    fs.writeFileSync(args[args.indexOf('-o')+1],String(n));return exit(0);
  }
  if(['test','test.exe'].includes(path.basename(exe))){const n=Number(fs.readFileSync(exe,'utf8'));change?.();if(runKind&&n)return {kind:runKind,error:'SIGSEGV'};return exit(0,n?'wrong\n':(options.stdin??'ok\n'));}
  return run_process(exe,args,cwd,timeout,token,spawn,options);
};}
test('validates correctness settings',{skip:!available},t=>{const {raw}=setup(t);assert.equal(config(raw).mode,'compile');for(const x of [{builder:'../x'},{mode:'other'},{expect:{}},{mode:'run',expect:{exitCode:-1}},{mode:'run',expect:{args:[42]}},{workload:{...raw.workload,buildArgs:['--cache']}}])assert.throws(()=>config({...raw,...x}));});
test('compile mode finds measured nonzero exit boundary',{skip:!available},async t=>{const {raw,ids,clean}=setup(t);const r=await bisect(raw,{execute:fake({compile:true})});assert.equal(r.kind,'ultima-correctness-bisect');assert.equal(r.firstBad,ids[2]);assert.equal(r.lastGood,ids[1]);clean();});
test('runtime stdout and stdin checked, compile failure is inconclusive',{skip:!available},async t=>{const {raw,ids,clean}=setup(t);const cfg={...raw,mode:'run',expect:{stdin:'abc\n',stdout:'abc\n'}};const r=await bisect(cfg,{execute:fake()});assert.equal(r.firstBad,ids[2]);const b=await bisect(cfg,{execute:fake({compile:true})});assert.equal(b.status,'inconclusive');assert(!b.firstBad);clean();});
test('signals classify as bad but timeout is inconclusive',{skip:!available},async t=>{const {raw,ids,clean}=setup(t);const cfg={...raw,mode:'run'};assert.equal((await bisect(cfg,{execute:fake({runKind:'signal'})})).firstBad,ids[2]);const r=await bisect(cfg,{execute:fake({runKind:'timeout'})});assert.equal(r.status,'inconclusive');clean();});
test('header changes and cancellation do not produce a culprit',{skip:!available},async t=>{const {raw,workload,clean}=setup(t);let r=await bisect({...raw,mode:'run'},{execute:fake({change:()=>fs.appendFileSync(path.join(workload,'a.hult'),'\n// changed')})});assert.equal(r.status,'inconclusive');assert.match(r.records[0].reason,/headers changed/);const c=cancellation();await assert.rejects(bisect({...raw,mode:'run'},{token:c.token,execute:fake({change:c.stop})}),/canceled/i);clean();});
test('real CLI runs historical executable test doubles',{skip:!available||process.platform==='win32'},t=>{const {raw,dir,ids,clean}=setup(t,[0,1,1]);raw.mode='run';raw.expect={stdout:'ok\n'};raw.build=[[process.execPath,'-e',`const f=require('fs'),n=Number(f.readFileSync('value','utf8'));f.writeFileSync('compiler','test');const program='#!'+process.execPath+'\\nconsole.log('+JSON.stringify(n?'wrong':'ok')+');\\n';const builder='#!'+process.execPath+'\\nconst f=require("fs"),a=process.argv.slice(2);f.writeFileSync(a[a.indexOf("-o")+1],'+JSON.stringify(program)+',{mode:0o700});\\n';f.writeFileSync('builder',builder,{mode:0o700});`]];const conf=path.join(dir,'config.json');fs.writeFileSync(conf,JSON.stringify(raw));const run=spawnSync(process.execPath,[path.join(__dirname,'../correctness-bisect.js'),conf],{encoding:'utf8',timeout:30000});assert.equal(run.status,0,run.stderr+'\n'+run.stdout);assert.equal(JSON.parse(run.stdout).firstBad,ids[1]);clean();});
