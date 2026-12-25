'use strict';
const test=require('node:test'), assert=require('node:assert/strict');
const fs=require('node:fs'), os=require('node:os'), path=require('node:path');
const {spawnSync}=require('node:child_process');
const c=require('../cmake');
const {register_build}=require('../build-run');
function fixture(t) {
  const root=fs.mkdtempSync(path.join(os.tmpdir(),'ultima cmake project '));
  t.after(()=>fs.rmSync(root,{recursive:true,force:true}));
  fs.writeFileSync(path.join(root,'CMakeLists.txt'),'cmake_minimum_required(VERSION 3.15)\nproject(Example C)\nadd_executable(game main.c game.ult)\nset_source_files_properties(game.ult PROPERTIES HEADER_FILE_ONLY TRUE)\n');
  fs.writeFileSync(path.join(root,'main.c'),'int main(void) { return 0; }\n');
  fs.writeFileSync(path.join(root,'game.ult'),'i32 helper() { return 0; }\n');
  return root;
}
function metadata(p,names=['game']) {
  c.prepare_query(p);
  fs.writeFileSync(path.join(p.binary,'CMakeCache.txt'),`CMAKE_HOME_DIRECTORY:INTERNAL=${p.source}\nCMAKE_CACHEFILE_DIR:INTERNAL=${p.binary}\nCMAKE_BUILD_TYPE:STRING=${p.configuration}\n`);
  const reply=path.join(p.binary,'.cmake','api','v1','reply');fs.mkdirSync(reply,{recursive:true});
  const put=(n,data)=>fs.writeFileSync(path.join(reply,n),JSON.stringify(data));
  const refs=names.map((name,i)=>({name,id:name+'::id',jsonFile:`target-${i}.json`}));
  put('index-2026-01-01.json',{reply:{'client-ultima':{'codemodel-v2':{kind:'codemodel',version:{major:2},jsonFile:'model.json'}}}});
  put('model.json',{kind:'codemodel',version:{major:2},paths:{source:p.source,build:p.binary},configurations:[{name:p.configuration,targets:refs}]});
  for (const r of refs) put(r.jsonFile,{name:r.name,id:r.id,type:'EXECUTABLE',artifacts:[{path:r.name+(process.platform==='win32'?'.exe':'')}],sources:[{path:'game.ult'},{path:'main.c'}]});
  return reply;
}
test('CMake planner detects explicit projects and maps configurations with literal arguments',t=>{
  const root=fixture(t), p=c.make_cmake_plan({generator:'Ninja Multi-Config',configureArgs:['-DMESSAGE=hello world'],args:['; &',''],target:'game',jobs:4},root);
  assert.equal(c.project(root,{}),root);assert.equal(p.configuration,'RelWithDebInfo');
  assert.deepEqual(p.configureArgs,['-S',root,'-B',p.binary,'-DCMAKE_BUILD_TYPE=RelWithDebInfo','-G','Ninja Multi-Config','-DMESSAGE=hello world']);
  assert.deepEqual(p.driverArgs,['--build',p.binary,'--config','RelWithDebInfo','--parallel','4','--target','game']);
  assert.deepEqual(p.args,['; &','']); assert.equal(c.make_cmake_plan({configuration:'Debug'},root).configuration,'Debug');
  assert(!fs.existsSync(p.binary));
  for(const [cfg,pattern] of [[{sourceDirectory:'absent'},/No CMakeLists/],[{buildDirectory:root},/out-of-source/],[{target:'--clean-first'},/target/],[{configureArgs:['-S','elsewhere']},/individual/],[{configureArgs:['-DCMAKE_BUILD_TYPE=Release']},/individual/],[{args:['${command:surprise}']},/Unsupported/],[{jobs:0},/jobs/]]) assert.throws(()=>c.make_cmake_plan(cfg,root),pattern);
});
test('CMake query and target artifact resolution reject stale and ambiguous metadata',t=>{
  const root=fixture(t),p=c.make_cmake_plan({},root);assert.throws(()=>c.validate_configured(p),/Configure/);
  const reply=metadata(p,['game','editor']);
  const targets=c.read_reply(p);assert.equal(targets.length,2);assert.deepEqual(targets[0].sources,[path.join(root,'game.ult')]);
  assert.throws(()=>c.runnable(p,targets),/exactly one/);
  const selected=c.runnable({...p,target:'game'},targets);assert.equal(selected.target,'game');assert.equal(selected.program,path.join(p.binary,'game'+(process.platform==='win32'?'.exe':'')));assert.deepEqual(selected.driverArgs.slice(-2),['--target','game']);
  assert.throws(()=>c.runnable({...p,target:'missing'},targets),/exactly one/);
  fs.writeFileSync(path.join(reply,'error-2026-01-02.json'),'{}');assert.throws(()=>c.read_reply(p),/No successful/);
  fs.unlinkSync(path.join(reply,'error-2026-01-02.json'));
  const index=path.join(reply,'index-2026-01-01.json');fs.writeFileSync(index,JSON.stringify({reply:{'client-ultima':{'codemodel-v2':{kind:'codemodel',version:{major:2},jsonFile:'../model.json'}}}}));assert.throws(()=>c.read_reply(p),/filename/);
  fs.writeFileSync(path.join(p.binary,'CMakeCache.txt'),'CMAKE_HOME_DIRECTORY:INTERNAL=/foreign\n');assert.throws(()=>c.prepare_query(p),/different source/);
});
test('single and multi-config caches must match the selected configuration',t=>{
  const p=c.make_cmake_plan({configuration:'Debug'},fixture(t));metadata(p);
  const file=path.join(p.binary,'CMakeCache.txt');fs.appendFileSync(file,'CMAKE_BUILD_TYPE:STRING=Release\n');assert.throws(()=>c.validate_configured(p),/configuration differs/);
  fs.appendFileSync(file,'CMAKE_CONFIGURATION_TYPES:STRING=Debug;Release\n');c.validate_configured(p);
  fs.appendFileSync(file,'CMAKE_CONFIGURATION_TYPES:STRING=Release\n');assert.throws(()=>c.validate_configured(p),/configuration differs/);
});
function mock(root){
  const folder={uri:{scheme:'file',fsPath:root}},commands={},calls=[],errors=[],warnings=[],configs={backend:'cmake'},end=new Set(),processEnd=new Set();
  let trusted=true, codes=[0,0,0], provider, saved=true;
  const debugCalls=[];
  const event=set=>fn=>{set.add(fn);return {dispose:()=>set.delete(fn)};};
  const v={extensions:{getExtension:()=>({})},debug:{startDebugging:async (f,cfg)=>{debugCalls.push({folder:f,config:cfg});return true;}},Uri:{file:fsPath=>({fsPath,scheme:'file'})},TaskGroup:{Build:'build'},ConfigurationTarget:{WorkspaceFolder:3},
    ProcessExecution:class {constructor(process,args,options){Object.assign(this,{process,args,options});}},
    Task:class {constructor(definition,scope,name,source,execution,problemMatchers){Object.assign(this,{definition,scope,name,source,execution,problemMatchers});}},
    workspace:{get isTrusted(){return trusted;},workspaceFolders:[folder],getWorkspaceFolder:()=>folder,saveAll:async()=>saved,getConfiguration:()=>({get:(k,d)=>configs[k]??d,update:async(k,v)=>{configs[k]=v;}})},
    window:{activeTextEditor:{document:{uri:{scheme:'file',fsPath:path.join(root,'main.c')}}},showErrorMessage:m=>errors.push(m),showWarningMessage:m=>warnings.push(m),showQuickPick:async options=>options.at(-1)},
    commands:{registerCommand:(k,fn)=>{commands[k]=fn;return {dispose(){}};}},tasks:{registerTaskProvider:(_,p)=>{provider=p;return {dispose(){}};},onDidEndTask:event(end),onDidEndTaskProcess:event(processEnd),executeTask:async task=>{
      const execution={task},code=codes.shift();calls.push(task);
      const p=c.make_cmake_plan({},root);
      if(code===0&&task.definition.target==='configure')metadata(p);
      if(code===0&&task.definition.target==='build')fs.writeFileSync(path.join(p.binary,'game'+(process.platform==='win32'?'.exe':'')),'fixture');
      if(code!==undefined)for(const fn of processEnd)fn({execution,exitCode:code});for(const fn of end)fn({execution});return execution;
    }}};
  register_build(v,{extensionPath:root,subscriptions:[]},{list_presets:async()=>['dev'],find_compiler:()=>{throw Error('native compiler should not be looked up');}});
  return {v,folder,commands,calls,errors,warnings,configs,debugCalls,get provider(){return provider;},set codes(x){codes=x;},set trusted(x){trusted=x;},set saved(x){saved=x;}};
}
test('CMake command configures, builds selected executable and runs only after success',async t=>{
  const root=fixture(t),m=mock(root);assert.deepEqual(m.provider.provideTasks({}),[]);
  await m.commands['ultima.run']();assert.deepEqual(m.errors,[]);assert.deepEqual(m.calls.map(x=>x.definition.target),['configure','build','run']);assert.deepEqual(m.calls[1].execution.args.slice(-2),['--target','game']);
  const tasks=m.provider.provideTasks({});assert.equal(tasks.length,1);assert.equal(tasks[0].definition.backend,'cmake');assert.equal(m.provider.resolveTask(tasks[0],{}),tasks[0]);
  await m.commands['ultima.selectCMakeTarget']();assert.equal(m.configs['cmake.target'],'game');
  m.codes=[1];await m.commands['ultima.run']();assert.equal(m.calls.length,4);assert.match(m.warnings.at(-1),/configure failed/);
  m.codes=[0,undefined];await m.commands['ultima.run']();assert.equal(m.calls.length,6);assert.match(m.warnings.at(-1),/build failed/);
  m.saved=false;await m.commands['ultima.run']();assert.equal(m.calls.length,6);assert.match(m.errors.at(-1),/Save failed/);
  m.trusted=false;await m.commands['ultima.configureCMake']();assert.equal(m.calls.length,6);assert.deepEqual(m.provider.provideTasks({}),[]);
});
const real=process.platform==='linux'&&spawnSync('cmake',['--version']).status===0&&spawnSync('cc',['--version']).status===0;
test('real CMake configures and builds a C target with listed Ultima source', {skip:!real},t=>{
  const p=c.make_cmake_plan({jobs:2},fixture(t));c.prepare_query(p);
  const run=args=>{const r=spawnSync(p.builder,args,{cwd:p.root,encoding:'utf8',timeout:30000});assert.equal(r.status,0,r.stdout+'\n'+r.stderr);};
  run(p.configureArgs);const selected=c.runnable(p,c.read_reply(p));assert.equal(selected.target,'game');assert.deepEqual(c.read_reply(p)[0].sources,[path.join(p.source,'game.ult')]);run(selected.driverArgs);assert.equal(spawnSync(selected.program,[]).status,0);
});
const multi=real&&spawnSync('ninja',['--version']).status===0;
test('real Ninja Multi-Config resolves the selected configuration artifact', {skip:!multi},t=>{
  const p=c.make_cmake_plan({configuration:'Debug',generator:'Ninja Multi-Config',jobs:2},fixture(t));c.prepare_query(p);
  const run=args=>{const r=spawnSync(p.builder,args,{cwd:p.root,encoding:'utf8',timeout:30000});assert.equal(r.status,0,r.stdout+'\n'+r.stderr);};
  run(p.configureArgs);const selected=c.runnable(p,c.read_reply(p));assert.equal(selected.program,path.join(p.binary,'Debug','game'));run(selected.driverArgs);assert.equal(spawnSync(selected.program,[]).status,0);
});

test('configure preset selection delegates to CMake and isolates extension binary directories',async t=>{
  const root=fixture(t),m=mock(root);
  await m.commands['ultima.selectCMakePreset']();assert.equal(m.configs['cmake.preset'],'dev');
  const p=c.make_cmake_plan({preset:'dev'},root);
  assert.deepEqual(p.configureArgs,['-S',root,'--preset','dev','-B',p.binary,'-DCMAKE_BUILD_TYPE=RelWithDebInfo']);
  assert.notEqual(p.binary,c.make_cmake_plan({},root).binary);
  assert.notEqual(p.binary,c.make_cmake_plan({preset:'other'},root).binary);
  assert.throws(()=>c.make_cmake_plan({preset:'../bad'},root),/preset name/);
  assert.throws(()=>c.make_cmake_plan({preset:'dev',generator:'Ninja'},root),/Clear/);
  m.trusted=false;await m.commands['ultima.selectCMakePreset']();assert.match(m.errors.at(-1),/trust/);
});
test('opt-in compiler cache injection uses sibling runtime, clears stale paths and respects explicit options',t=>{
  const root=fixture(t), compiler=path.join(root,'Ultima'),runtime=path.join(root,'ultima-runtime.obj');
  fs.writeFileSync(compiler,'compiler');fs.writeFileSync(runtime,'object');
  assert.deepEqual(c.toolchain_args(['-DFOO=ON'],compiler),['-DFOO=ON','-DULTIMA_COMPILER:FILEPATH='+compiler,'-DULTIMA_RUNTIME_SOURCE:FILEPATH=','-DULTIMA_RUNTIME_OBJECT:FILEPATH='+runtime]);
  assert.deepEqual(c.toolchain_args(['-DULTIMA_COMPILER=custom'],undefined),['-DULTIMA_COMPILER=custom']);
  const explicit=c.toolchain_args(['-DULTIMA_RUNTIME_SOURCE=runtime.c'],compiler);assert(explicit.includes('-DULTIMA_RUNTIME_OBJECT:FILEPATH='));assert(!explicit.includes('-DULTIMA_RUNTIME_SOURCE:FILEPATH='));
  fs.unlinkSync(runtime);assert(c.toolchain_args([],compiler).includes('-DULTIMA_RUNTIME_OBJECT:FILEPATH='));
  assert.throws(()=>c.toolchain_args([],undefined),/Cannot discover/);
});
test('CMake debug command launches native adapter only after configure and build succeed',async t=>{
  const root=fixture(t),m=mock(root);await m.commands['ultima.debugCMake']();
  assert.deepEqual(m.errors,[]);assert.deepEqual(m.calls.map(x=>x.definition.target),['configure','build']);
  assert.equal(m.debugCalls.length,1);const cfg=m.debugCalls[0].config;
  assert.equal(cfg.type,process.platform==='win32'?'cppvsdbg':'lldb');assert.equal(cfg.program,path.join(c.make_cmake_plan({},root).binary,'game'+(process.platform==='win32'?'.exe':'')));
  m.codes=[0,1];await m.commands['ultima.debugCMake']();assert.equal(m.debugCalls.length,1);
  m.configs.configuration='Release';await m.commands['ultima.debugCMake']();assert.match(m.errors.at(-1),/Select Debug or Development/);assert.equal(m.calls.length,4);
  m.configs.configuration='Development';m.v.extensions.getExtension=()=>undefined;await m.commands['ultima.debugCMake']();assert.match(m.errors.at(-1),/Install/);assert.equal(m.calls.length,4);
});
test('real CMake configure preset inheritance and user preset listing', {skip:!multi},async t=>{
  const root=fixture(t);
  fs.appendFileSync(path.join(root,'CMakeLists.txt'),'\nif(NOT FROM_PRESET STREQUAL "inherited")\nmessage(FATAL_ERROR "preset missing")\nendif()\n');
  fs.writeFileSync(path.join(root,'CMakePresets.json'),JSON.stringify({version:3,configurePresets:[{name:'base',hidden:true,generator:'Ninja',binaryDir:'${sourceDir}/preset-build',cacheVariables:{FROM_PRESET:'inherited'}},{name:'dev',inherits:'base'}]}));
  fs.writeFileSync(path.join(root,'CMakeUserPresets.json'),JSON.stringify({version:3,configurePresets:[{name:'user',inherits:'dev'}]}));
  assert.deepEqual((await c.list_presets('cmake',root)).sort(),['dev','user']);
  const p=c.make_cmake_plan({preset:'user',configuration:'Debug'},root);c.prepare_query(p);
  const run=args=>{const r=spawnSync(p.builder,args,{cwd:p.source,encoding:'utf8',timeout:30000});assert.equal(r.status,0,r.stdout+'\n'+r.stderr);};
  run(p.configureArgs);assert(!fs.existsSync(path.join(root,'preset-build')));
  const selected=c.runnable(p,c.read_reply(p));run(selected.driverArgs);assert.equal(spawnSync(selected.program,[]).status,0);
});
