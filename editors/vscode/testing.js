'use strict';
const fs = require('node:fs');
const fsp = require('node:fs/promises');
const os = require('node:os');
const path = require('node:path');
const { spawn } = require('node:child_process');
const { find_compiler } = require('./diagnostics');
const { managedCompiler } = require('./toolchain');
const { resolve_path, make_plan: debug_plan } = require('./debugger');
const { make_plan, validate_files } = require('./build-run');
const { cases_for, check_result, ctest_plan, ctest_names, exact_regex, ctest_status } = require('./testing-cases');

const GLOB = '**/*.test.ult';
const EXCLUDE = '**/{.git,.cache,node_modules,build,build-*,cmake-build-*,out,dist,.ultima-debug}/**';
const LIMIT = 512;
const OUTPUT_LIMIT = 128 * 1024;
function within(root, file) {
  const rel = path.relative(root, file);
  return !!rel && !path.isAbsolute(rel) && rel !== '..' && !rel.startsWith('..' + path.sep);
}
function test_source(root, file) {
  if (!file.endsWith('.test.ult') || !within(root, file)) return false;
  try { return fs.statSync(file).isFile() && within(fs.realpathSync(root), fs.realpathSync(file)); }
  catch { return false; }
}
function duration(value, fallback) {
  value = value ?? fallback;
  if (!Number.isInteger(value) || value < 1 || value > 600) throw new Error('Test timeout must be an integer from 1 to 600 seconds.');
  return value * 1000;
}
function plan_test(config, info, directory, debug) {
  if (!test_source(info.root, info.active)) throw new Error('Test must be a saved .test.ult file within its workspace.');
  const program = path.join(directory, info.platform === 'win32' ? 'test.exe' : 'test');
  // No application source list, output path, or link-cache configuration is inherited.
  const plan = make_plan({configuration: debug ? 'Debug' : 'Development', sources: [], program,
    jobs: config.jobs ?? 4, buildArgs: config.buildArgs ?? [], cwd: info.root, args: config.args ?? []}, info);
  validate_files(plan);
  return {...plan, buildTimeout: duration(config.buildTimeout, 60), runTimeout: duration(config.runTimeout, 15)};
}

// Bounded capture, no shell, no interactive stdin. POSIX process groups also
// terminate compiler/linker descendants. Windows only guarantees direct-child kill.
function run_process(executable, args, cwd, timeout, token, spawnProcess = spawn, options = {}) {
  if (token?.isCancellationRequested) return Promise.resolve({kind:'canceled', output:''});
  return new Promise(resolve => {
    let child, timer, forceTimer, cancellation, done = false, stopped, bytes = 0, truncated = false;
    const chunks = [], stdout = [], stderr = [];
    const limit = options.outputLimit ?? OUTPUT_LIMIT;
    const finish = (kind, code, error) => {
      if (done) return; done = true; clearTimeout(timer); clearTimeout(forceTimer); cancellation?.dispose();
      const output = Buffer.concat(chunks).toString('utf8') + (truncated ? '\n[output truncated]\n' : '');
      resolve({kind, code, error, output, truncated, stdout:Buffer.concat(stdout).toString('utf8'), stderr:Buffer.concat(stderr).toString('utf8')});
    };
    const stop = kind => {
      if (done || stopped) return; stopped = kind;
      try {
        if (process.platform !== 'win32' && child.pid) process.kill(-child.pid, 'SIGKILL');
        else child.kill('SIGKILL');
      } catch { try { child.kill('SIGKILL'); } catch {} }
      // A descendant may keep inherited pipes open, especially on Windows.
      forceTimer = setTimeout(() => {
        child.stdout?.destroy(); child.stderr?.destroy(); child.unref?.(); finish(kind);
      }, 1000);
    };
    try { child = spawnProcess(executable, args, {cwd, shell:false, windowsHide:true,
      detached: process.platform !== 'win32', stdio:[options.stdin === undefined ? 'ignore' : 'pipe','pipe','pipe']}); }
    catch (error) { finish('error', undefined, error.message); return; }
    const capture = target => data => {
      const chunk = Buffer.from(data), remaining = limit - bytes;
      if (remaining > 0) { const part = chunk.subarray(0, remaining); chunks.push(part); target.push(part); bytes += part.length; }
      if (chunk.length > remaining) truncated = true;
    };
    child.stdout?.on('data', capture(stdout)); child.stderr?.on('data', capture(stderr));
    if(child.stdin){child.stdin.on('error',()=>{});child.stdin.end(options.stdin);}
    child.once('error', error => finish(stopped || 'error', undefined, error.message));
    child.once('close', (code, signal) => finish(stopped || (signal ? 'signal' : 'exit'), code, signal));
    timer = setTimeout(() => stop('timeout'), timeout);
    cancellation = token?.onCancellationRequested(() => stop('canceled'));
    if (token?.isCancellationRequested) stop('canceled');
  });
}
function output_text(value) {
  return String(value).replace(/[\x00-\x08\x0b\x0c\x0e-\x1f\x7f-\x9f]/g,'').replace(/\r\n|\r|\n/g,'\r\n');
}
function status_message(result, phase) {
  if (result.kind === 'timeout') return `${phase} timed out.`;
  if (result.kind === 'error') return `${phase} could not start: ${result.error || 'unknown error'}`;
  if (result.kind === 'signal') return `${phase} terminated by ${result.error || 'a signal'}.`;
  return `${phase} exited with code ${result.code}.`;
}

function register_testing(vscode, context, dependencies = {}) {
  const controller = vscode.tests.createTestController('ultima.tests', 'Ultima');
  const output = vscode.window.createOutputChannel('Ultima Tests');
  const platform = dependencies.platform ?? process.platform;
  const execute = dependencies.run_process ?? ((exe,args,cwd,timeout,token,options)=>run_process(exe,args,cwd,timeout,token,spawn,options));
  let generation = 0, disposed = false, busy = false, refreshTimer;
  const trusted = () => vscode.workspace.isTrusted === true;
  const enabled = folder => vscode.workspace.getConfiguration('ultima.testing', folder.uri).get('enabled', true);
  const local = folder => folder?.uri?.scheme === 'file';
  const current = new Map();
  const metadata = new Map();
  const activeDebug = new Map();
  const remove = dir => fsp.rm(dir,{recursive:true,force:true}).catch(error => output.appendLine('Test cleanup: '+error.message));
  async function refresh(token) {
    const revision = ++generation, found = new Map(), details = new Map();
    if (trusted()) {
      try {
        for (const folder of vscode.workspace.workspaceFolders || []) {
          if (!local(folder) || !enabled(folder) || found.size >= LIMIT) continue;
          const config = vscode.workspace.getConfiguration('ultima.testing',folder.uri);
          const uris = await vscode.workspace.findFiles(new vscode.RelativePattern(folder,GLOB), EXCLUDE, LIMIT + 1, token);
          if (disposed || revision !== generation || token?.isCancellationRequested || !trusted()) return;
          if (uris.length > LIMIT || found.size + uris.length > LIMIT) output.appendLine(`Test discovery limited to ${LIMIT} files.`);
          for (const uri of uris.sort((a,b)=>a.fsPath.localeCompare(b.fsPath))) {
            if (found.size >= LIMIT) break;
            if (uri.scheme !== 'file' || !test_source(folder.uri.fsPath,uri.fsPath)) continue;
            const owner = vscode.workspace.getWorkspaceFolder(uri);
            if (owner?.uri.fsPath !== folder.uri.fsPath) continue;
            try {
              for(const c of cases_for(config,folder.uri.fsPath,uri.fsPath)) {
                if(found.size>=LIMIT)break;
                const id = c.name===null ? uri.toString() : 'case:'+JSON.stringify([uri.toString(),c.name]);
                const label=path.relative(folder.uri.fsPath,uri.fsPath)+(c.name===null?'':' ['+c.name+']');
                const item=current.get(id)||controller.createTestItem(id,label,uri);
                item.description=folder.name; found.set(id,item);details.set(id,{folder,caseName:c.name});
              }
            }catch(error){output.appendLine('Test configuration: '+error.message);}
          }
          try {
            const plan=ctest_plan(folder.uri.fsPath,config);
            if(plan&&found.size<LIMIT) {
              const response=await execute(plan.exe,[...plan.args,'--show-only=json-v1'],plan.dir,10000,token,{outputLimit:2*1024*1024});
              if(disposed||revision!==generation||token?.isCancellationRequested||!trusted())return;
              const names=ctest_names(response);
              if(found.size+names.length>LIMIT)output.appendLine(`Test discovery limited to ${LIMIT} items.`);
              for(const name of names) {
                if(found.size>=LIMIT)break;
                const id='ctest:'+JSON.stringify([folder.uri.toString(),plan.dir,name]);
                const item=current.get(id)||controller.createTestItem(id,'CTest: '+name);
                item.description=folder.name;found.set(id,item);details.set(id,{folder,ctest:name,dir:plan.dir});
              }
            }
          }catch(error){if(!disposed)output.appendLine('CTest discovery: '+error.message);}
        }
      } catch (error) { if (!disposed) output.appendLine('Test discovery: '+error.message); return; }
    }
    if (disposed || revision !== generation || token?.isCancellationRequested) return;
    // Trust may have changed while an asynchronous discovery was in flight.
    if (!trusted()) found.clear();
    current.clear(); metadata.clear(); for (const [id,item] of found) {current.set(id,item);metadata.set(id,details.get(id));}
    controller.items.replace([...current.values()]);
  }
  function schedule() { clearTimeout(refreshTimer); if (!disposed) refreshTimer = setTimeout(()=>void refresh(),150); }
  controller.refreshHandler = refresh;
  controller.resolveHandler = item => item ? undefined : refresh();
  const watcher = vscode.workspace.createFileSystemWatcher(GLOB);
  context.subscriptions.push(controller, output, watcher, watcher.onDidCreate(schedule), watcher.onDidDelete(schedule),
    vscode.workspace.onDidChangeWorkspaceFolders(schedule), vscode.workspace.onDidGrantWorkspaceTrust(schedule),
    vscode.workspace.onDidChangeConfiguration(e=>{if(e.affectsConfiguration('ultima.testing')) schedule();}),
    vscode.debug.onDidTerminateDebugSession(session=>{
      const entry = activeDebug.get(session.configuration?.name);
      if (entry && session.configuration?.program === entry.program) {
        activeDebug.delete(session.configuration.name); void remove(entry.directory);
      }
    }), {dispose(){disposed=true; generation++; clearTimeout(refreshTimer);}});

  function tool_info(folder, active) {
    const root = folder.uri.fsPath;
    const configured = vscode.workspace.getConfiguration('ultima.diagnostics',folder.uri).get('compilerPath','');
    const compiler = (dependencies.find_compiler ?? find_compiler)([folder],context.extensionPath,
      configured ? resolve_path(configured,root,active) : '',active,process.env,managedCompiler(context));
    const configuredBuilder = vscode.workspace.getConfiguration('ultima.debug',folder.uri).get('builderPath','');
    const builder = configuredBuilder ? resolve_path(configuredBuilder,root,active) : compiler && path.join(path.dirname(compiler),platform==='win32'?'UltimaBuild.exe':'UltimaBuild');
    return {root,active,compiler,builder,platform};
  }
  async function run_tests(request, token, debug = false) {
    const run = controller.createTestRun(request);
    const excluded = new Set((request.exclude || []).map(i=>i.id));
    const items = [...new Map((request.include || [...current.values()]).filter(i=>!excluded.has(i.id)).map(i=>[i.id,i])).values()];
    let owns = false;
    const message = text => new vscode.TestMessage(text);
    const append = (item,text) => { if(text) run.appendOutput(output_text(text)+'\r\n',undefined,item); };
    const canceled = () => disposed || token?.isCancellationRequested || !trusted();
    try {
      if (busy || canceled() || (debug && items.length !== 1)) {
        run.appendOutput('Tests require a trusted local workspace, no concurrent run, and exactly one selected test for debugging.\r\n');
        for(const item of items) run.skipped(item); return;
      }
      busy = true; owns = true;
      for (const item of items) run.enqueued(item);
      if (!items.length) return;
      if (!await vscode.workspace.saveAll(false)) {
        for(const item of items) run.errored(item,message('Save failed; no test was executed.')); return;
      }
      for (const item of items) {
        if (canceled()) {run.skipped(item); continue;}
        const start = Date.now(); let directory, keep = false, debugName;
        run.started(item);
        try {
          const detail=metadata.get(item.id);
          const folder = detail?.ctest!==undefined ? detail.folder : item.uri && vscode.workspace.getWorkspaceFolder(item.uri);
          if (!current.has(item.id)||!detail||!local(folder)||!enabled(folder)||!(vscode.workspace.workspaceFolders||[]).some(f=>f.uri.fsPath===folder.uri.fsPath)) throw new Error('Test no longer exists in an enabled local workspace.');
          const config = vscode.workspace.getConfiguration('ultima.testing',folder.uri);
          if(detail.ctest!==undefined) {
            if(debug){append(item,'CTest debugging is not supported; use a project debugger configuration.');run.skipped(item);continue;}
            const plan=ctest_plan(folder.uri.fsPath,config);
            if(!plan||plan.dir!==detail.dir)throw new Error('CTest configuration changed; refresh tests.');
            const names=ctest_names(await execute(plan.exe,[...plan.args,'--show-only=json-v1'],plan.dir,10000,token,{outputLimit:2*1024*1024}));
            if(canceled()){run.skipped(item);continue;}
            if(!names.includes(detail.ctest))throw new Error('CTest test no longer exists; refresh tests.');
            directory=await fsp.mkdtemp(path.join(os.tmpdir(),'ultima-ctest-'));
            const report=path.join(directory,'result.xml');
            if(canceled()){run.skipped(item);continue;}
            const result=await execute(plan.exe,[...plan.args,'-R',exact_regex(detail.ctest),'--no-tests=error','--output-on-failure','--output-junit',report],plan.dir,duration(config.get('runTimeout'),15),token);
            append(item,result.output);
            if(canceled()||result.kind==='canceled'){run.skipped(item);continue;}
            if(result.kind!=='exit'){run.errored(item,message(status_message(result,'CTest')),Date.now()-start);continue;}
            if(!fs.existsSync(report)||fs.statSync(report).size>2*1024*1024)throw new Error('CTest report missing or oversized.');
            const status=ctest_status(await fsp.readFile(report,'utf8'),detail.ctest);
            if(status==='failed')run.failed(item,message('CTest reported failure.'),Date.now()-start);
            else if(result.code!==0)run.errored(item,message(status_message(result,'CTest (including fixtures)')),Date.now()-start);
            else if(status==='skipped')run.skipped(item);
            else run.passed(item,Date.now()-start);
            continue;
          }
          if(!test_source(folder.uri.fsPath,item.uri.fsPath))throw new Error('Test source no longer exists.');
          const c=cases_for(config,folder.uri.fsPath,item.uri.fsPath).find(c=>c.name===detail.caseName);
          if(!c)throw new Error('Test case configuration changed; refresh tests.');
          if(debug&&c.stdin!==undefined){append(item,'Debugging configured stdin is not supported.');run.skipped(item);continue;}
          const info = tool_info(folder,item.uri.fsPath);
          directory = await fsp.mkdtemp(path.join(os.tmpdir(),'ultima-test-'));
          const plan = plan_test({...Object.fromEntries(['jobs','buildArgs','args','buildTimeout','runTimeout'].map(k=>[k,config.get(k)])),...(c.args!==undefined?{args:c.args}:{})},info,directory,debug);
          let native;
          if (debug) {
            debugName = 'Ultima Test: '+item.label+' ['+path.basename(directory)+']';
            native = debug_plan({build:false,program:plan.program,cwd:plan.cwd,args:plan.args,name:debugName},info);
            if (!vscode.extensions.getExtension(native.adapter.extension)) throw new Error('Install '+native.adapter.label+' to debug Ultima tests.');
          }
          if(canceled()){run.skipped(item);continue;}
          // Build in the isolated directory, with absolute sources and link paths.
          const built = await execute(plan.builder,plan.driverArgs,directory,plan.buildTimeout,token);
          append(item,built.output);
          if(canceled() || built.kind==='canceled'){run.skipped(item);continue;}
          if(built.kind!=='exit' || built.code!==0){run.errored(item,message(status_message(built,'Build')),Date.now()-start);continue;}
          if(!fs.existsSync(plan.program) || !fs.statSync(plan.program).isFile()) throw new Error('Build did not produce the test executable.');
          if (debug) {
            activeDebug.set(debugName,{program:plan.program,directory});
            if (!await vscode.debug.startDebugging(folder,native.native)) throw new Error('Native debugger did not start.');
            keep = true;
            append(item,'Debugger launched; test exit status is not tracked.'); run.skipped(item); continue;
          }
          if(canceled()){run.skipped(item);continue;}
          const result = await execute(plan.program,plan.args,plan.cwd,plan.runTimeout,token,{stdin:c.stdin});
          append(item,result.output);
          if(canceled() || result.kind==='canceled')run.skipped(item);
          else if(result.kind==='exit') {const mismatch=check_result(result,c);if(mismatch)run.failed(item,message(mismatch),Date.now()-start);else run.passed(item,Date.now()-start);}
          else if(result.kind==='error')run.errored(item,message(status_message(result,'Test')),Date.now()-start);
          else run.failed(item,message(status_message(result,'Test')),Date.now()-start);
        } catch(error) { if(canceled()) run.skipped(item); else run.errored(item,message(error.message),Date.now()-start); }
        finally { if (!keep) {if(debugName)activeDebug.delete(debugName); if(directory) await remove(directory);} }
      }
    } catch(error) { for(const item of items)run.errored(item,message(error.message)); }
    finally {if(owns)busy=false;run.end();}
  }
  context.subscriptions.push(controller.createRunProfile('Run',vscode.TestRunProfileKind.Run,(request,token)=>run_tests(request,token),true),
    controller.createRunProfile('Debug',vscode.TestRunProfileKind.Debug,(request,token)=>run_tests(request,token,true),true));
  void refresh();
  return {refresh,run_tests};
}
module.exports = { register_testing, test_source, plan_test, run_process, output_text, status_message };
