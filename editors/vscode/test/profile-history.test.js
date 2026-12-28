'use strict';
const test=require('node:test'),assert=require('node:assert/strict'),fs=require('node:fs'),os=require('node:os'),path=require('node:path'),{spawnSync}=require('node:child_process');
const {validate,compare,budgets,snapshot,read_json,register_profile_history}=require('../profile-history');
const sample=(n=10)=>({version:1,kind:'ultima-unit-profile',date:'2026-01-01T00:00:00.000Z',environment:'a'.repeat(64),compiler:'b'.repeat(64),configuration:'Release',flags:['-O3'],units:[{file:'src/a.ult',totalMs:n,wallMs:n+5,stages:{parse:{ms:n/2,calls:1},link:{ms:0,calls:0}},detail:{comptime:{ms:1,calls:1}}}]});
test('snapshots canonicalize units and stages, reject paths and malformed timing',()=>{
 const a=sample();a.units.push({...a.units[0],file:'a.ult'});assert.equal(validate(a).units[0].file,'a.ult');
 for(const bad of ['../a.ult','/a.ult','C:/a.ult','a\\b.ult','a.hult']){const b=sample();b.units[0].file=bad;assert.throws(()=>validate(b));}
 a.units.push(a.units[0]);assert.throws(()=>validate(a),/duplicate/);const b=sample();b.units[0].stages.parse.ms=NaN;assert.throws(()=>validate(b));
});
test('comparison separates total, wall, stage and unit changes, allows compiler changes',()=>{
 const b=sample(20);b.compiler='c'.repeat(64);const c=compare(sample(),b);assert.equal(c.compilerChanged,true);assert.equal(c.total.change,10);assert.equal(c.wall.change,10);assert.equal(c.stages[0].name,'parse');assert.equal(c.stages[0].change,5);assert.equal(c.stages.find(s=>s.name==='link').percent,null);assert.equal(c.units[0].change,10);
 for(const mutate of [s=>s.environment='c'.repeat(64),s=>s.flags=['-O0'],s=>s.units[0].file='b.ult',s=>s.units[0].stages.extra={ms:1,calls:1}]){const s=sample();mutate(s);assert.throws(()=>compare(sample(),s));}
});
test('budgets enforce absolute and growth limits, reject missing and unknown metrics',()=>{
 const s=sample(20),a=sample();assert.equal(budgets({version:1,maxTotalMs:20,stages:{parse:10}},s).passed,true);
 const b=budgets({version:1,maxTotalGrowthMs:9,unitGrowthMs:{'src/a.ult':10}},s,a);assert.equal(b.passed,false);assert.equal(b.checks[1].passed,true);
 for(const spec of [{version:1},{version:1,units:{'missing.ult':1}},{version:1,maxTotalGrowthMs:5},{version:1,maxTotalMs:-1},{version:1,unknown:2}])assert.throws(()=>budgets(spec,s));
});
test('exported snapshots omit source text and use relative paths',()=>{
 const s=sample(),root=path.resolve('workspace'),u=s.units[0];const snap=snapshot({root,profile:'Release',flags:['-O3']},{ranked:[{source:path.join(root,u.file),wallMs:u.wallMs,profile:{total_ms:u.totalMs,stages:u.stages,detail:u.detail}}]},s.compiler);assert.equal(snap.units[0].file,u.file);assert.equal(snap.compiler,s.compiler);assert(!JSON.stringify(snap).includes(root));
});
test('CLI returns distinct success, budget failure and invalid-input exit codes',t=>{
 const dir=fs.mkdtempSync(path.join(os.tmpdir(),'ultima-profile-history-'));t.after(()=>fs.rmSync(dir,{recursive:true,force:true}));const write=(name,value)=>{const p=path.join(dir,name);fs.writeFileSync(p,JSON.stringify(value));return p;};
 const a=write('a.json',sample()),b=write('b.json',sample(20)),budget=write('budget.json',{version:1,maxTotalMs:19}),good=write('good.json',{version:1,maxTotalMs:20});
 const run=(...args)=>spawnSync(process.execPath,[path.join(__dirname,'../profile-history.js'),...args],{encoding:'utf8'});
 assert.equal(run('compare',a,b).status,0);assert.equal(run('check',good,b).status,0);assert.equal(run('check',budget,b).status,1);assert.equal(run('check',budget,'missing.json').status,2);
 const huge=path.join(dir,'huge.json');fs.closeSync(fs.openSync(huge,'w'));fs.truncateSync(huge,8*1024*1024+1);assert.throws(()=>read_json(huge),/8 MiB/);
});
test('export is explicit, trust-gated, and refuses overwrites',async t=>{
 const dir=fs.mkdtempSync(path.join(os.tmpdir(),'ultima-export-'));t.after(()=>fs.rmSync(dir,{recursive:true,force:true}));const dest=path.join(dir,'profile.json'),commands={},warnings=[];let trusted=false;
 const v={workspace:{get isTrusted(){return trusted;}},commands:{registerCommand:(id,fn)=>{commands[id]=fn;return {dispose(){}};}},window:{showSaveDialog:async()=>({scheme:'file',fsPath:dest}),showWarningMessage:m=>warnings.push(m),showInformationMessage(){}}};
 register_profile_history(v,{subscriptions:[]},()=>sample(),{show(){},appendLine(){}});await commands['ultima.exportUnitProfile']();assert(!fs.existsSync(dest));trusted=true;await commands['ultima.exportUnitProfile']();assert.equal(read_json(dest).kind,'ultima-unit-profile');fs.writeFileSync(dest,'keep');await commands['ultima.exportUnitProfile']();assert.equal(fs.readFileSync(dest,'utf8'),'keep');assert.equal(warnings.length,2);
});
