'use strict';
const {registerHandlers}=require('./command-groups');
const fs=require('node:fs');
const path=require('node:path');
const os=require('node:os');
const {createHash}=require('node:crypto');
const MAX_BYTES=8*1024*1024, MAX_UNITS=256;
const fail=m=>{throw new Error(m);};
const ms=x=>typeof x==='number'&&Number.isFinite(x)&&x>=0&&x<=1e12;
const obj=x=>x!==null&&typeof x==='object'&&!Array.isArray(x);
const str=(x,n=512)=>typeof x==='string'&&x.length>0&&x.length<=n&&!/[\x00-\x1f\x7f]/.test(x);
const hex=x=>typeof x==='string'&&/^[0-9a-f]{64}$/.test(x);
const hash=x=>createHash('sha256').update(JSON.stringify(x)).digest('hex');
const key=x=>typeof x==='string'&&/^[a-z][a-z_0-9]{0,63}$/.test(x)&&!['constructor','prototype','__proto__'].includes(x);
const file=x=>str(x,1024)&&x.endsWith('.ult')&&!x.includes('\\')&&!x.includes(':')&&x.split('/').every(p=>p&&p!=='.'&&p!=='..');
const same=(a,b)=>JSON.stringify(a)===JSON.stringify(b);
const keys=o=>Object.keys(o).sort();
function table(v){
  if(!obj(v)||!keys(v).length||keys(v).length>64||!keys(v).every(k=>key(k)&&obj(v[k])&&ms(v[k].ms)&&Number.isSafeInteger(v[k].calls)&&v[k].calls>=0))fail('Invalid profile stage table.');
  return Object.fromEntries(keys(v).map(k=>[k,{ms:v[k].ms,calls:v[k].calls}]));
}
function validate(s){
  if(!obj(s)||s.version!==1||s.kind!=='ultima-unit-profile'||!str(s.date,32)||!Number.isFinite(Date.parse(s.date))||!hex(s.environment)||!hex(s.compiler)||!['Development','Debug','Release'].includes(s.configuration)||!Array.isArray(s.flags)||s.flags.length>16||!s.flags.every(x=>str(x))||!Array.isArray(s.units)||!s.units.length||s.units.length>MAX_UNITS)fail('Invalid version-1 translation-unit snapshot.');
  const seen=new Set();
  const units=s.units.map(r=>{
    if(!obj(r)||!file(r.file)||seen.has(r.file)||!ms(r.totalMs)||!ms(r.wallMs))fail('Invalid or duplicate translation unit.');
    seen.add(r.file);return {file:r.file,totalMs:r.totalMs,wallMs:r.wallMs,stages:table(r.stages),detail:table(r.detail)};
  }).sort((a,b)=>a.file<b.file?-1:a.file>b.file?1:0);
  for(const u of units)for(const k of ['stages','detail'])if(!same(keys(u[k]),keys(units[0][k])))fail('Inconsistent profile stage schema.');
  return {version:1,kind:s.kind,date:s.date,environment:s.environment,compiler:s.compiler,configuration:s.configuration,flags:[...s.flags],units};
}
function compiler_identity(compiler){const s=fs.statSync(compiler);return hash([fs.realpathSync(compiler),s.size,s.mtimeMs,s.ctimeMs]);}
function snapshot(plan,result,compiler=compiler_identity(plan.compiler)){
  return validate({version:1,kind:'ultima-unit-profile',date:new Date().toISOString(),environment:hash([os.hostname(),os.platform(),os.arch(),os.release(),os.cpus()[0]?.model,os.cpus().length]),compiler,configuration:plan.profile,flags:plan.flags,units:result.ranked.map(r=>({file:path.relative(plan.root,r.source).split(path.sep).join('/'),totalMs:r.profile.total_ms,wallMs:r.wallMs,stages:r.profile.stages,detail:r.profile.detail}))});
}
function read_json(name){
  const fd=fs.openSync(name,fs.constants.O_RDONLY | (fs.constants.O_NONBLOCK??0));try{const st=fs.fstatSync(fd);if(!st.isFile()||st.size>MAX_BYTES)fail('Expected a local JSON file of at most 8 MiB.');const buf=Buffer.alloc(st.size+1);let n=0;while(n<buf.length){const got=fs.readSync(fd,buf,n,buf.length-n,null);if(!got)break;n+=got;}if(n!==st.size)fail('JSON file changed during read.');return JSON.parse(buf.subarray(0,n).toString('utf8'));}finally{fs.closeSync(fd);}
}
function metrics(s){
  const sum=xs=>xs.reduce((a,b)=>a+b,0);
  return {totalMs:sum(s.units.map(u=>u.totalMs)),wallMs:sum(s.units.map(u=>u.wallMs)),stages:Object.fromEntries(keys(s.units[0].stages).map(k=>[k,sum(s.units.map(u=>u.stages[k].ms))])),units:Object.fromEntries(s.units.map(u=>[u.file,u.totalMs]))};
}
function compare(before,after){
  const a=validate(before),b=validate(after);
  if(a.environment!==b.environment)fail('Measurement environments differ; timing comparisons are not comparable.');
  if(a.configuration!==b.configuration||!same(a.flags,b.flags)||!same(a.units.map(u=>u.file),b.units.map(u=>u.file)))fail('Configuration, compiler flags or translation-unit sets differ.');
  for(const k of ['stages','detail'])if(!same(keys(a.units[0][k]),keys(b.units[0][k])))fail('Compiler profile stage schemas differ.');
  const x=metrics(a),y=metrics(b),delta=(name,old,now)=>({name,old,now,change:now-old,percent:old===0?null:(now-old)/old*100});
  const rows=k=>keys(x[k]).map(n=>delta(n,x[k][n],y[k][n])).sort((p,q)=>q.change-p.change||p.name.localeCompare(q.name));
  return {compilerChanged:a.compiler!==b.compiler,total:delta('Compiler total',x.totalMs,y.totalMs),wall:delta('Process wall',x.wallMs,y.wallMs),stages:rows('stages'),units:rows('units')};
}
// Budgets are absolute current timings or allowed positive growth (milliseconds).
function budgets(spec,current,baseline){
  const s=validate(current),m=metrics(s);
  if(!obj(spec)||spec.version!==1||keys(spec).some(k=>!['version','maxTotalMs','maxTotalGrowthMs','stages','units','stageGrowthMs','unitGrowthMs'].includes(k)))fail('Invalid version-1 profile budget.');
  const growth=['maxTotalGrowthMs','stageGrowthMs','unitGrowthMs'].some(k=>Object.hasOwn(spec,k));
  if(growth&&!baseline)fail('Growth budgets require a baseline.');
  const cmp=growth?compare(baseline,s):null, checks=[];
  function check(name,value,limit){if(!ms(limit)||!Number.isFinite(value))fail('Invalid or unknown budget metric: '+name);checks.push({name,value,limit,passed:value<=limit});}
  if(Object.hasOwn(spec,'maxTotalMs'))check('total',m.totalMs,spec.maxTotalMs);
  if(Object.hasOwn(spec,'maxTotalGrowthMs'))check('total growth',cmp.total.change,spec.maxTotalGrowthMs);
  for(const [k,values] of [['stages',m.stages],['units',m.units],['stageGrowthMs',cmp&&Object.fromEntries(cmp.stages.map(r=>[r.name,r.change]))],['unitGrowthMs',cmp&&Object.fromEntries(cmp.units.map(r=>[r.name,r.change]))]]){
    if(!Object.hasOwn(spec,k))continue;
    if(!obj(spec[k])||keys(spec[k]).length>MAX_UNITS)fail('Invalid budget table: '+k);
    for(const name of keys(spec[k])){if(!Object.hasOwn(values,name))fail('Unknown budget metric: '+name);check(k+' / '+name,values[name],spec[k][name]);}
  }
  if(!checks.length)fail('No budget limits configured.');return {checks,passed:checks.every(c=>c.passed),compilerChanged:cmp?.compilerChanged??false};
}
const fmt=n=>n.toFixed(2)+' ms';
function report(c){const line=r=>`${r.name}: ${fmt(r.old)} -> ${fmt(r.now)} (${r.change>=0?'+':''}${fmt(r.change)}, ${r.percent===null?'n/a':r.percent.toFixed(1)+'%'})`;return ['Ultima profile comparison',c.compilerChanged?'Compiler identity changed (binary path/metadata fingerprint).':'Compiler identity unchanged.', 'Single serial samples; source/header contents and OS cache state are not controlled. Detail stages are not added to totals.',line(c.total),line(c.wall),'','Stage changes:',...c.stages.map(line),'','Translation-unit changes:',...c.units.map(line)].join('\n');}
function budget_report(r){return ['Ultima profile budgets',r.compilerChanged?'Compiler identity changed.':'',...r.checks.map(c=>`${c.passed?'PASS':'FAIL'} ${c.name}: ${fmt(c.value)} <= ${fmt(c.limit)}`),r.passed?'All budgets passed.':'One or more budgets exceeded.'].filter(Boolean).join('\n');}
function create_profile_history_commands(vscode,context,getLatest,output){
  const trusted=()=>{if(context.toolingDisposed||vscode.workspace.isTrusted!==true)fail('Trusted workspace required.');};
  const pick=async label=>{trusted();const r=await vscode.window.showOpenDialog({canSelectMany:false,canSelectFolders:false,openLabel:label,filters:{JSON:['json']}});trusted();if(!r?.length)return null;if(r[0].scheme!=='file')fail('Select a local file.');return read_json(r[0].fsPath);};
  const run=fn=>async()=>{try{trusted();await fn();}catch(e){vscode.window.showWarningMessage('Ultima profile: '+e.message);}};
  const show=text=>{output.show(true);output.appendLine(text);};
  return {
    'ultima.exportUnitProfile':run(async()=>{
    const s=getLatest();if(!s)fail('Run Profile Translation Units first.');const u=await vscode.window.showSaveDialog({filters:{JSON:['json']},saveLabel:'Export profile'});trusted();if(!u)return;if(u.scheme!=='file')fail('Select a local file.');fs.writeFileSync(u.fsPath,JSON.stringify(validate(s),null,2)+'\n',{flag:'wx'});vscode.window.showInformationMessage('Ultima profile exported.');
  }),
    'ultima.compareUnitProfiles':run(async()=>{
    const a=await pick('Select baseline profile');if(!a)return;const b=await pick('Select current profile');if(!b)return;show(report(compare(a,b)));
  }),
    'ultima.checkProfileBudgets':run(async()=>{
    const spec=await pick('Select budget configuration');if(!spec)return;const current=await pick('Select current profile');if(!current)return;let base;if(['maxTotalGrowthMs','stageGrowthMs','unitGrowthMs'].some(k=>Object.hasOwn(spec,k))){base=await pick('Select baseline profile');if(!base)return;}show(budget_report(budgets(spec,current,base)));
  })};
}
if(require.main===module){try{const [mode,...args]=process.argv.slice(2);if(mode==='compare'&&args.length===2)console.log(report(compare(read_json(args[0]),read_json(args[1]))));else if(mode==='check'&&(args.length===2||args.length===3)){const r=budgets(read_json(args[0]),read_json(args[1]),args[2]?read_json(args[2]):undefined);console.log(budget_report(r));if(!r.passed)process.exitCode=1;}else fail('Usage: node profile-history.js compare BASE CURRENT | check BUDGET CURRENT [BASE]');}catch(e){console.error(e.message);process.exitCode=2;}}
function register_profile_history(vscode,context,...args){registerHandlers(vscode,context,create_profile_history_commands(vscode,context,...args));}
module.exports={create_profile_history_commands,validate,snapshot,compiler_identity,read_json,compare,budgets,report,budget_report,register_profile_history};
