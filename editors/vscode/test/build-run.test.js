'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');
const { make_plan, validate_files, execute_and_wait, register_build } = require('../build-run');
const manifest = require('../package.json');
function fixture(t) {
  const root = fs.mkdtempSync(path.join(os.tmpdir(), 'ultima build test '));
  t.after(() => fs.rmSync(root, { recursive:true, force:true }));
  const active = path.join(root, 'main file.ult'), second = path.join(root, 'math.ult');
  const compiler = path.join(root, 'Ultima'), builder = path.join(root, 'UltimaBuild');
  for (const f of [active, second, compiler, builder]) fs.writeFileSync(f, 'fixture');
  return { root, active, second, compiler, builder, platform:'linux' };
}
test('build plans preserve literal argument boundaries and distinct configurations', t => {
  const f = fixture(t), p = make_plan({}, f);
  assert.equal(p.program, path.join(f.root, '.ultima-development-main file'));
  assert.deepEqual(p.driverArgs, ['--compiler', f.compiler, '-Odev', '-j', '8', '-o', p.program, f.active]);
  validate_files(p);
  const win = make_plan({ configuration:'Debug' }, {...f, platform:'win32'});
  assert(win.program.endsWith('.exe')); assert(win.driverArgs.includes('-g')); assert(win.driverArgs.includes('-O0'));
  const release = make_plan({configuration:'Release', sources:['${workspaceFolder}/main file.ult', 'math.ult'], jobs:4,
    args:['space here','; & $(not a shell)', ''], buildArgs:['--persistent-workers','--lto=thin','--thinlto-cache','cache folder','--link','my file.obj']}, f);
  assert.deepEqual(release.sources,[f.active,f.second]); assert.equal(release.program,path.join(f.root,'.ultima-release-project'));
  assert.deepEqual(release.args,['space here','; & $(not a shell)','']);
  assert(release.driverArgs.includes(path.join(f.root,'my file.obj'))); assert(release.driverArgs.includes('-O3'));
  assert(make_plan({}, {...f,platform:'darwin'}).driverArgs.includes('-Odev'));
});
test('build planner rejects invalid targets and unsafe driver overrides', t => {
  const f = fixture(t);
  for (const [cfg,ctx,pattern] of [
    [{},{...f,active:undefined},/translation unit/], [{sources:['header.hult']},f,/Headers/],
    [{sources:[f.active,f.active]},f,/Duplicate/], [{program:f.active},f,/aliases/],
    [{configuration:'Debug'},{...f,platform:'darwin'},/macOS/],
    [{configuration:'Fast'},f,/configuration/], [{jobs:0},f,/jobs/],
    [{program:'bad'},{...f,platform:'win32'},/\.exe/], [{}, {...f,builder:undefined}, /required/],
    [{buildArgs:['-o','oops']},f,/Unsupported/], [{buildArgs:['--lto']},f,/Release/],
    [{configuration:'Release',buildArgs:['--lto','--lto=thin']},f,/one LTO/],
    [{buildArgs:['--thinlto-cache','cache']},f,/requires/], [{buildArgs:['--link-cache','cache']},f,/together/],
    [{buildArgs:['--link-cache-dependencies']},f,/requires/], [{args:['${command:surprise}']},f,/Unsupported/],
    [{program:'${command:surprise}'},f,/Unsupported/]
  ]) assert.throws(()=>make_plan(cfg,ctx),pattern);
  assert.throws(()=>validate_files(make_plan({program:'missing/game'},f)),/output directory/);
  assert.throws(()=>validate_files(make_plan({sources:['missing.ult']},f)),/Required file/);
});
function mock(f) {
  const end = new Set(), processEnd = new Set(), calls=[], commands={}, errors=[], warnings=[], configs={}, folder={uri:{scheme:'file',fsPath:f.root}};
  const event = set => fn => {set.add(fn);return {dispose:()=>set.delete(fn)};};
  let trusted=true, save=true, nextCodes=[0,0], selected='Release', provider, saveCalls=0;
  const v = { Uri:{file:fsPath=>({scheme:'file',fsPath})}, ConfigurationTarget:{WorkspaceFolder:3}, TaskGroup:{Build:'build'},
    ProcessExecution:class {constructor(process,args,options){Object.assign(this,{process,args,options});}},
    Task:class {constructor(definition,scope,name,source,execution,problemMatchers){Object.assign(this,{definition,scope,name,source,execution,problemMatchers});}},
    workspace:{get isTrusted(){return trusted;},workspaceFolders:[folder],getWorkspaceFolder:uri=>uri.fsPath.startsWith(f.root+path.sep)?folder:undefined,
      saveAll:async()=>{saveCalls++;return save;},getConfiguration:section=>({get:(k,d)=>section==='ultima.diagnostics'?f.compiler:section==='ultima.debug'?f.builder:configs[k]??d,update:async(k,val,target)=>{assert.equal(target,3);configs[k]=val;}})},
    window:{activeTextEditor:{document:{uri:{scheme:'file',fsPath:f.active}}},showErrorMessage:m=>errors.push(m),showWarningMessage:m=>warnings.push(m),showQuickPick:async()=>selected},
    commands:{registerCommand:(k,fn)=>{commands[k]=fn;return {dispose(){}};}},
    tasks:{registerTaskProvider:(k,p)=>{provider=p;return {dispose(){}};},onDidEndTaskProcess:event(processEnd),onDidEndTask:event(end),
      executeTask:async task=>{const execution={task}; calls.push(task);const code=nextCodes.shift();
        if(code===0&&task.definition.target==='build')fs.writeFileSync(task.execution.args[task.execution.args.indexOf('-o')+1],'executable');
        // Simulate an unrelated task and a process finishing before executeTask resolves.
        for(const fn of processEnd)fn({execution:{task},exitCode:17});
        if(code!==undefined)for(const fn of processEnd)fn({execution,exitCode:code});
        for(const fn of end)fn({execution});return execution;}}
  };
  return {v,folder,calls,commands,errors,warnings,configs,get provider(){return provider;},get saveCalls(){return saveCalls;},
    set trusted(x){trusted=x;},set save(x){save=x;},set nextCodes(x){nextCodes=x;},set selected(x){selected=x;},end,processEnd};
}
test('task provider discovers explicit or active-file builds and resolves persisted definitions',t=>{
  const f=fixture(t), m=mock(f);register_build(m.v,{extensionPath:f.root,subscriptions:[]},{find_compiler:()=>f.compiler});
  const tasks=m.provider.provideTasks({});assert.equal(tasks.length,1);assert.equal(tasks[0].definition.source,'main file.ult');assert.equal(tasks[0].group,'build');
  assert.deepEqual(tasks[0].problemMatchers,['$ultima-build']);assert.equal(m.saveCalls,0);assert.equal(m.calls.length,0);
  m.configs.sources=['main file.ult','math.ult'];m.v.window.activeTextEditor=undefined;
  const project=m.provider.provideTasks({})[0];assert.equal(project.definition.source,undefined);assert(project.execution.args.includes(f.second));
  const d={type:'ultima',target:'build',source:'math.ult'}, customized={definition:d,scope:m.folder,name:'custom'};
  assert.equal(m.provider.resolveTask(customized,{}),customized);assert.equal(customized.definition,d);assert(customized.execution.args.includes(f.second));assert(!customized.execution.args.includes(f.active));
  m.trusted=false;assert.deepEqual(m.provider.provideTasks({}),[]);assert.equal(m.provider.resolveTask(customized,{}),undefined);
});
test('build and run saves, selects configuration, passes arguments and never runs a failed or canceled build',async t=>{
  const f=fixture(t),m=mock(f);register_build(m.v,{extensionPath:f.root,subscriptions:[]},{find_compiler:()=>f.compiler});
  m.configs.args=['one two','; &'];await m.commands['ultima.selectBuildConfiguration']();assert.equal(m.configs.configuration,'Release');
  await m.commands['ultima.run']();assert.equal(m.saveCalls,1);assert.equal(m.calls.length,2);assert(m.calls[0].execution.args.includes('-O3'));assert.equal(m.calls[1].definition.target,'run');assert.deepEqual(m.calls[1].execution.args,m.configs.args);
  assert.equal(m.end.size,0);assert.equal(m.processEnd.size,0);
  m.nextCodes=[1];await m.commands['ultima.run']();assert.equal(m.calls.length,3);assert.match(m.warnings.at(-1),/no executable/);
  m.nextCodes=[undefined];await m.commands['ultima.run']();assert.equal(m.calls.length,4);assert.match(m.warnings.at(-1),/no executable/);
  m.save=false;await m.commands['ultima.run']();assert.equal(m.calls.length,4);assert.match(m.errors.at(-1),/Save failed/);
  m.trusted=false;await m.commands['ultima.build']();assert.equal(m.calls.length,4);assert.match(m.errors.at(-1),/Trust/);
});
test('waiter handles asynchronous process exit, execute rejection and disposes listeners',async t=>{
  const m=mock(fixture(t)),execution={};m.v.tasks.executeTask=async()=>execution;
  const promise=execute_and_wait(m.v,{});await Promise.resolve();for(const fn of m.processEnd)fn({execution,exitCode:0});assert.equal(await promise,0);
  m.v.tasks.executeTask=async()=>{throw new Error('no process support');};await assert.rejects(execute_and_wait(m.v,{}),/no process/);
  assert.equal(m.end.size,0);assert.equal(m.processEnd.size,0);
});
test('manifest registers native tasks, build commands and a Windows-safe diagnostic matcher',()=>{
  const c=manifest.contributes;assert(c.taskDefinitions.some(d=>d.type==='ultima'));assert(manifest.activationEvents.includes('onTaskType:ultima'));
  for(const command of ['ultima.build','ultima.run','ultima.selectBuildConfiguration'])assert(c.commands.some(d=>d.command===command));
  const pattern=c.problemMatchers[0].pattern;const match=new RegExp(pattern.regexp).exec('C:\\a b\\main.ult:4:12: error: bad value');
  assert.deepEqual(match.slice(1),['C:\\a b\\main.ult','4','12','error','bad value']);
});
