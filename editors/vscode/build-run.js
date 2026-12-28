'use strict';

const fs = require('node:fs');
const {lifetimeFor}=require('./lifetime');
const path = require('node:path');
const { find_compiler } = require('./diagnostics');
const { managedCompiler } = require('./toolchain');
const cmake = require('./cmake');
const { resolve_path, build_options, string_array, make_plan: make_debug_plan } = require('./debugger');

const profiles = Object.freeze({ Development: 'Odev', Debug: 'O0', Release: 'O3' });
function is_file(p) { try { return fs.statSync(p).isFile(); } catch { return false; } }
function is_directory(p) { try { return fs.statSync(p).isDirectory(); } catch { return false; } }
function key(p, platform) { return platform === 'win32' ? p.toLowerCase() : p; }
function check_literal(value) {
  // VS Code also performs variable substitution on process tasks. Do not let
  // paths or program arguments trigger an unexpected command/input expansion.
  if (value.includes('${') || /[\0\r\n]/.test(value)) throw new Error('Unsupported task argument or path (variable or line break).');
  return value;
}

function make_plan(config, { root, active, platform, compiler, builder }) {
  if (!['win32', 'linux', 'darwin'].includes(platform)) throw new Error('Native Ultima builds are not supported on this platform.');
  const profile = config.configuration ?? 'Development';
  if (!Object.hasOwn(profiles, profile)) throw new Error('Invalid Ultima build configuration.');
  if (profile === 'Debug' && platform === 'darwin') throw new Error('Automatic debug linking on macOS is not supported by this compiler snapshot. Use Development or Release, or an external build.');
  const selected = string_array(config.sources ?? [], 'sources');
  const sources = (selected.length ? selected : active ? [active] : []).map(s => resolve_path(s, root, active));
  if (!sources.length || sources.some(s => path.extname(s) !== '.ult')) throw new Error('Open a saved .ult translation unit or configure ultima.build.sources. Headers are not translation units.');
  if (new Set(sources.map(s => key(s, platform))).size !== sources.length) throw new Error('Duplicate translation unit in sources.');
  if (!compiler || !builder) throw new Error('Ultima and UltimaBuild are required. Configure ultima.diagnostics.compilerPath and ultima.debug.builderPath.');
  const suffix = platform === 'win32' ? '.exe' : '';
  // Keep discovery side-effect free. The default output parent already exists,
  // and separate profile names prevent a release build replacing a debug build.
  const basename = selected.length ? 'project' : path.parse(sources[0]).name;
  const program = resolve_path(config.program || path.join(selected.length ? root : path.dirname(sources[0]), `.ultima-${profile.toLowerCase()}-${basename}${suffix}`), root, active);
  if (platform === 'win32' && path.extname(program).toLowerCase() !== '.exe') throw new Error('Windows build output must have an .exe extension.');
  if ([compiler, builder, ...sources].some(p => key(p, platform) === key(program, platform))) throw new Error('Executable output aliases a source or tool.');
  const jobs = config.jobs ?? 8;
  if (!Number.isInteger(jobs) || jobs < 1 || jobs > 64) throw new Error('jobs must be an integer from 1 to 64.');
  const optimization = profiles[profile];
  const extra = build_options(config.buildArgs ?? [], root, active, ['--persistent-workers', '--link-cache-dependencies']);
  const lto = extra.filter(a => a === '--lto' || a === '--lto=thin');
  if (lto.length > 1) throw new Error('Choose one LTO mode.');
  if (lto.length && optimization !== 'O3') throw new Error('LTO requires the Release configuration.');
  if (extra.includes('--thinlto-cache') && lto[0] !== '--lto=thin') throw new Error('--thinlto-cache requires --lto=thin.');
  if (extra.includes('--link-cache') !== extra.includes('--link-cache-stamp')) throw new Error('--link-cache and --link-cache-stamp must be supplied together.');
  if (extra.includes('--link-cache-dependencies') && !extra.includes('--link-cache')) throw new Error('--link-cache-dependencies requires --link-cache and --link-cache-stamp.');
  if (extra.includes('--link-cache-dependencies') && platform === 'darwin') throw new Error('Link-cache dependency discovery is not supported on macOS.');
  const driverArgs = ['--compiler', compiler, ...(profile === 'Debug' ? ['-g'] : []), '-' + optimization, '-j', String(jobs), ...extra, '-o', program, ...sources];
  const cwd = resolve_path(config.cwd || root, root, active);
  const args = string_array(config.args ?? [], 'args');
  [builder, root, program, cwd, ...driverArgs, ...args].forEach(check_literal);
  return { profile, root, program, sources, builder, driverArgs, cwd, args };
}

function validate_files(plan) {
  for (const f of [plan.builder, ...plan.sources]) if (!is_file(f)) throw new Error(`Required file not found: ${f}`);
  if (!is_directory(path.dirname(plan.program))) throw new Error('Create the executable output directory before building: ' + path.dirname(plan.program));
  // The driver itself additionally rejects unsafe output aliases and files.
}

function task_for(vscode, folder, definition, plan, run = false, name) {
  const execution = run ? new vscode.ProcessExecution(plan.program, plan.args, { cwd: plan.cwd }) :
    new vscode.ProcessExecution(plan.builder, plan.driverArgs, { cwd: plan.root });
  const task = new vscode.Task(definition, folder, name || (definition.backend === 'cmake' ? 'Build CMake' : run ? 'Run' : definition.source ? 'Build ' + path.basename(definition.source) : 'Build project'), 'Ultima', execution, run ? [] : ['$ultima-build']);
  if (!run) task.group = vscode.TaskGroup.Build;
  task.detail = `${plan.profile}: ${plan.program || plan.binary}`;
  return task;
}

// Register before executeTask: a very fast process may exit before that
// promise resolves. Match only the returned TaskExecution, not task names.
async function execute_and_wait(vscode, task, token) {
  if(token?.isCancellationRequested)return undefined;
  let execution, finish, settled=false, canceled=false;
  const early=new Map(),result=new Promise(resolve=>{finish=resolve;});
  const settle=code=>{if(!settled){settled=true;finish(code);}};
  const terminate=()=>{try{execution?.terminate?.();}catch{/* Already ended. */}};
  const cancel=()=>{canceled=true;settle(undefined);terminate();};
  const record=(e,code)=>{
    if(settled)return;
    if(execution){if(e.execution===execution)settle(code);}
    else if(!early.has(e.execution)||code!==undefined)early.set(e.execution,code);
  };
  const processEnd=vscode.tasks.onDidEndTaskProcess(e=>record(e,e.exitCode));
  const taskEnd=vscode.tasks.onDidEndTask(e=>record(e,undefined));
  let subscription;
  try {
    subscription=token?.onCancellationRequested?.(cancel);
    if(token?.isCancellationRequested)cancel();
    if(canceled)return undefined;
    const start=Promise.resolve(vscode.tasks.executeTask(task)).then(value=>{
      execution=value;
      if(canceled)terminate();else if(early.has(execution))settle(early.get(execution));
      early.clear();return result;
    });
    // Cancel even if VS Code has not yet returned the TaskExecution. If it
    // arrives later, the continuation terminates only that owned execution.
    return await Promise.race([start,result]);
  } finally {early.clear();subscription?.dispose();processEnd.dispose();taskEnd.dispose();}
}

function register_build(vscode, context, dependencies = {}) {
  const platform = dependencies.platform ?? process.platform;
  let running = false;
  const lifetime=lifetimeFor(context), token=lifetime.token;
  const trusted = () => !token.isCancellationRequested && vscode.workspace.isTrusted === true;
  const wait=task=>lifetime.track(execute_and_wait(vscode,task,token));
  const active_file = () => {
    const d = vscode.window.activeTextEditor?.document;
    return d?.uri.scheme === 'file' ? d.uri.fsPath : undefined;
  };
  const local_folder = f => f?.uri?.scheme === 'file';
  const folder_for = active => active ? vscode.workspace.getWorkspaceFolder(vscode.Uri.file(active)) :
    (vscode.workspace.workspaceFolders?.length === 1 ? vscode.workspace.workspaceFolders[0] : undefined);
  const config_for = folder => vscode.workspace.getConfiguration('ultima.build', folder.uri);
  const project_sources = folder => config_for(folder).get('sources', []);
  const cmake_selected = folder => config_for(folder).get('backend', 'native') === 'cmake';
  const cmake_config = folder => {
    const cfg = config_for(folder);
    return {...Object.fromEntries(['configuration','jobs','cwd','args'].map(k=>[k,cfg.get(k)])),
      ...Object.fromEntries(['sourceDirectory','buildDirectory','cmakePath','generator','configureArgs','target','preset','autoToolchain'].map(k=>[k,cfg.get('cmake.'+k)]))};
  };
  const cmake_plan = folder => {
    if (!trusted() || !local_folder(folder)) throw new Error('Open and trust a local workspace before using CMake.');
    const config=cmake_config(folder),root=folder.uri.fsPath;
    if (config.autoToolchain && !(config.configureArgs??[]).some(a=>typeof a==='string' && /^-DULTIMA_COMPILER(?::|=)/.test(a))) {
      const configured=vscode.workspace.getConfiguration('ultima.diagnostics',folder.uri).get('compilerPath','');
      const compiler=(dependencies.find_compiler ?? find_compiler)([folder],context.extensionPath,configured ? resolve_path(configured,root) : '', '',process.env,managedCompiler(context));
      config.configureArgs=cmake.toolchain_args(string_array(config.configureArgs??[],'CMake configureArgs'),compiler);
    }
    return cmake.make_cmake_plan(config,root);
  };
  const configure = async (folder, plan) => {
    if (!trusted()) throw new Error('Workspace trust is required.');
    cmake.prepare_query(plan);
    const task = new vscode.Task({type:'ultima',target:'configure',backend:'cmake'},folder,'Configure CMake','Ultima',
      new vscode.ProcessExecution(plan.builder,plan.configureArgs,{cwd:plan.source}),[]);
    return await wait(task);
  };
  const plan_for = (folder, definition) => {
    if (!trusted() || !local_folder(folder)) throw new Error('Open and trust a local workspace before building or running Ultima.');
    if (definition.backend === 'cmake') {
      if (definition.source) throw new Error('CMake tasks build targets, not individual source files.');
      const plan = cmake_plan(folder); cmake.validate_configured(plan); return plan;
    }
    const root = folder.uri.fsPath;
    const active = definition.source ? resolve_path(definition.source, root) : undefined;
    const cfg = config_for(folder);
    const config = Object.fromEntries(['configuration', 'jobs', 'program', 'cwd', 'args', 'buildArgs'].map(k => [k, cfg.get(k)]));
    config.sources = definition.source ? [] : project_sources(folder);
    const configured = vscode.workspace.getConfiguration('ultima.diagnostics', folder.uri).get('compilerPath', '');
    const compiler = (dependencies.find_compiler ?? find_compiler)([folder], context.extensionPath, configured ? resolve_path(configured, root, active) : '', active || '', process.env, managedCompiler(context));
    const configuredBuilder = vscode.workspace.getConfiguration('ultima.debug', folder.uri).get('builderPath', '');
    const builder = configuredBuilder ? resolve_path(configuredBuilder, root, active) : compiler && path.join(path.dirname(compiler), platform === 'win32' ? 'UltimaBuild.exe' : 'UltimaBuild');
    const plan = make_plan(config, { root, active, platform, compiler, builder });
    validate_files(plan);
    return plan;
  };
  const definition_for = (folder, active) => {
    if (cmake_selected(folder)) return {type:'ultima',target:'build',backend:'cmake'};
    if (project_sources(folder).length) return { type: 'ultima', target: 'build' };
    if (active && path.extname(active) === '.ult' && vscode.workspace.getWorkspaceFolder(vscode.Uri.file(active))?.uri.fsPath === folder.uri.fsPath)
      return { type: 'ultima', target: 'build', source: path.relative(folder.uri.fsPath, active) };
    return undefined;
  };
  const provider = {
    provideTasks(token) {
      if (!trusted() || token?.isCancellationRequested) return [];
      const result = [], active = active_file();
      for (const folder of vscode.workspace.workspaceFolders ?? []) {
        if (!local_folder(folder)) continue;
        try {
          const definition = definition_for(folder, active);
          if (definition) result.push(task_for(vscode, folder, definition, plan_for(folder, definition)));
        } catch { /* Discovery must not display errors for unrelated folders. */ }
      }
      return result;
    },
    resolveTask(task, token) {
      if (!trusted() || token?.isCancellationRequested || !local_folder(task.scope) || task.definition?.target !== 'build') return undefined;
      try {
        const plan = plan_for(task.scope, task.definition);
        // Retain the exact TaskDefinition object and user customizations.
        task.execution = new vscode.ProcessExecution(plan.builder, plan.driverArgs, { cwd: plan.root });
        if (!task.group) task.group = vscode.TaskGroup.Build;
        return task;
      } catch (error) { vscode.window.showErrorMessage(error.message); return undefined; }
    }
  };
  const command = (run, configureOnly = false, debug = false) => async () => {
    if (running) { vscode.window.showWarningMessage('An Ultima build or run command is already active.'); return; }
    running = true;
    try {
      if (!trusted()) throw new Error('Trust this workspace before building or running Ultima.');
      const active = active_file(), folder = folder_for(active);
      if (!local_folder(folder)) throw new Error('Open a local workspace containing your Ultima project.');
      if (configureOnly || debug || cmake_selected(folder)) {
        let plan = cmake_plan(folder);
        if (debug) {
          if (plan.profile === 'Release') throw new Error('Select Debug or Development before debugging a CMake target.');
          const adapter=make_debug_plan({build:false,program:path.join(plan.binary,'placeholder'),cwd:plan.cwd,args:plan.args}, {root:plan.root,platform}).adapter;
          if (!vscode.extensions.getExtension(adapter.extension)) throw new Error(`Install ${adapter.label} (${adapter.extension}) to debug CMake targets.`);
        }
        if (!await vscode.workspace.saveAll(false)) throw new Error('Save failed; CMake build canceled.');
        if (await configure(folder,plan)!==0) { if(!token.isCancellationRequested)vscode.window.showWarningMessage('CMake configure failed or was canceled; no executable was launched.'); return; }
        if (!trusted()) throw new Error('Workspace trust is required.');
        cmake.validate_configured(plan);
        if (configureOnly) return;
        if (run) plan=cmake.runnable(plan,cmake.read_reply(plan));
        const definition={type:'ultima',target:'build',backend:'cmake'};
        if (await wait(task_for(vscode,folder,definition,plan,false,'Build CMake'+(plan.target?' '+plan.target:'')))!==0) {
          if(!token.isCancellationRequested)vscode.window.showWarningMessage('CMake build failed or was canceled; no executable was launched.'); return;
        }
        if (!run) return;
        if (!trusted()) throw new Error('Workspace trust is required.');
        // The native build tool may regenerate the codemodel. Re-read the
        // selected target's output before launching; never pick another target.
        plan=cmake.runnable(plan,cmake.read_reply(plan));
        if (!is_file(plan.program)) throw new Error('CMake did not produce the selected executable.');
        if (!is_directory(plan.cwd)) throw new Error('Run working directory does not exist: '+plan.cwd);
        if (debug) {
          const native=make_debug_plan({build:false,program:plan.program,cwd:plan.cwd,args:plan.args,name:'Ultima: Debug CMake '+plan.target},{root:plan.root,platform}).native;
          if (!await vscode.debug.startDebugging(folder,native)) throw new Error('Native debugger did not start.');
        } else await wait(task_for(vscode,folder,{...definition,target:'run'},plan,true,'Run CMake '+plan.target));
        return;
      }
      const definition = definition_for(folder, active);
      if (!definition) throw new Error('Open a saved .ult file or configure ultima.build.sources.');
      const plan = plan_for(folder, definition);
      if (!await vscode.workspace.saveAll(false)) throw new Error('Save failed; Ultima build canceled.');
      if (!trusted()) throw new Error('Workspace trust is required.');
      const code = await wait(task_for(vscode, folder, definition, plan));
      if (code !== 0) { if (run && !token.isCancellationRequested) vscode.window.showWarningMessage('Ultima build failed or was canceled; no executable was launched.'); return; }
      if (!run) return;
      if (!trusted()) throw new Error('Workspace trust is required.');
      if (!is_file(plan.program)) throw new Error('UltimaBuild did not produce the executable.');
      if (!is_directory(plan.cwd)) throw new Error('Run working directory does not exist: ' + plan.cwd);
      const runDefinition = { ...definition, target: 'run' };
      await wait(task_for(vscode, folder, runDefinition, plan, true));
    } catch (error) { if(!token.isCancellationRequested)vscode.window.showErrorMessage(error.message); }
    finally { running = false; }
  };
  const select = async () => {
    try {
      if (!trusted()) throw new Error('Trust this workspace before selecting a build configuration.');
      const folder = folder_for(active_file());
      if (!local_folder(folder)) throw new Error('Open a local Ultima workspace.');
      const profile = await vscode.window.showQuickPick(Object.keys(profiles), { placeHolder: 'Select Ultima build configuration' });
      if (profile && trusted()) await config_for(folder).update('configuration', profile, vscode.ConfigurationTarget.WorkspaceFolder);
    } catch (error) { vscode.window.showErrorMessage(error.message); }
  };
  const select_backend = async () => {
    try {
      if (!trusted()) throw new Error('Trust this workspace before selecting a build backend.');
      const folder=folder_for(active_file());
      if (!local_folder(folder)) throw new Error('Open a local workspace.');
      const options=['native'];
      if (cmake.project(folder.uri.fsPath,cmake_config(folder))) options.push('cmake');
      const value=await vscode.window.showQuickPick(options,{placeHolder:'Select build backend (native UltimaBuild or CMake project)'});
      if (value && trusted()) await config_for(folder).update('backend',value,vscode.ConfigurationTarget.WorkspaceFolder);
    } catch(error) { vscode.window.showErrorMessage(error.message); }
  };
  const select_preset = async () => {
    try {
      const folder=folder_for(active_file());
      if (!trusted() || !local_folder(folder)) throw new Error('Open and trust a local workspace before selecting CMake presets.');
      const cfg=cmake_config(folder), root=folder.uri.fsPath;
      const source=cmake.project(root,cfg);
      if (!source) throw new Error('No CMakeLists.txt in the selected CMake source directory.');
      const builder=cfg.cmakePath ? resolve_path(cfg.cmakePath,root) : 'cmake';
      const names=await (dependencies.list_presets??cmake.list_presets)(builder,source,token);
      if (!trusted()) return;
      const choice=await vscode.window.showQuickPick([{label:'(no preset)',preset:''},...names.map(p=>({label:p,preset:p}))],{placeHolder:'Select CMake configure preset'});
      if (choice && trusted()) {
        await config_for(folder).update('cmake.preset',choice.preset,vscode.ConfigurationTarget.WorkspaceFolder);
        if (choice.preset && cfg.generator) vscode.window.showWarningMessage('Clear ultima.build.cmake.generator before configuring with the preset.');
      }
    } catch(error) { vscode.window.showErrorMessage(error.message); }
  };
  const select_target = async () => {
    try {
      const folder=folder_for(active_file()), plan=cmake_plan(folder);
      const targets=cmake.read_reply(plan);
      const options=[{label:'(default build target)',target:''},...targets.map(t=>({label:t.name,description:t.type,detail:t.sources.length+' Ultima files in CMake codemodel',target:t.name}))];
      const choice=await vscode.window.showQuickPick(options,{placeHolder:'Select CMake build target (executable for Build and Run)'});
      if (choice && trusted()) await config_for(folder).update('cmake.target',choice.target,vscode.ConfigurationTarget.WorkspaceFolder);
    } catch(error) { vscode.window.showErrorMessage(error.message); }
  };
  context.subscriptions.push(vscode.tasks.registerTaskProvider('ultima', provider),
    vscode.commands.registerCommand('ultima.build', command(false)),
    vscode.commands.registerCommand('ultima.run', command(true)),
    vscode.commands.registerCommand('ultima.selectBuildConfiguration', select),
    vscode.commands.registerCommand('ultima.selectBuildBackend',select_backend),
    vscode.commands.registerCommand('ultima.configureCMake',command(false,true)),
    vscode.commands.registerCommand('ultima.selectCMakeTarget',select_target),
    vscode.commands.registerCommand('ultima.selectCMakePreset',select_preset),
    vscode.commands.registerCommand('ultima.debugCMake',command(true,false,true)));
  return provider;
}
module.exports = { make_plan, validate_files, execute_and_wait, register_build };
