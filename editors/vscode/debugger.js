'use strict';

const fs = require('node:fs');
const fsp = require('node:fs/promises');
const path = require('node:path');
const {run_process}=require('./process-runner');
const {lifetimeFor,withToolProgress,linkedToken}=require('./lifetime');
const { find_compiler } = require('./diagnostics');
const { managedCompiler } = require('./toolchain');

function file_exists(file) {
  try { return fs.statSync(file).isFile(); } catch { return false; }
}

function expand(value, root, active) {
  if (typeof value !== 'string' || !value.length || value.includes('\0'))
    throw new Error('Expected a nonempty path or argument.');
  const replacements = {
    workspaceFolder: root, file: active,
    fileDirname: active && path.dirname(active),
    fileBasename: active && path.basename(active),
    fileBasenameNoExtension: active && path.parse(active).name
  };
  return value.replace(/\$\{([^}]+)\}/g, (_, key) => {
    if (!Object.hasOwn(replacements, key) || !replacements[key])
      throw new Error(`Unsupported or unavailable build variable: \${${key}}`);
    return replacements[key];
  });
}

function resolve_path(value, root, active) {
  return path.resolve(root, expand(value, root, active));
}

function native_adapter(platform) {
  if (platform === 'win32') return { type: 'cppvsdbg', extension: 'ms-vscode.cpptools', label: 'Microsoft C/C++' };
  if (platform === 'linux' || platform === 'darwin') return { type: 'lldb', extension: 'vadimcn.vscode-lldb', label: 'CodeLLDB' };
  throw new Error('Ultima debugging is not supported on this platform.');
}

function string_array(value, label) {
  if (!Array.isArray(value) || value.some(v => typeof v !== 'string' || v.includes('\0')))
    throw new Error(`${label} must be an array of strings.`);
  return value;
}

// Only documented driver options are accepted here. In particular a launch
// cannot silently override -g, -o, the compiler path, or the selected sources.
function build_options(values, root, active, extra_switches = []) {
  const path_options = new Set(['--link', '--object-cache', '--header-cache', '--link-cache', '--link-cache-stamp', '--thinlto-cache']);
  const value_options = new Set(['--cpu', '--features', '--library']);
  const switch_options = new Set(['--object-cache-stats', '--header-cache-stats', '--runtime-source', '--lto', '--lto=thin', ...extra_switches]);
  const result = [];
  const args = string_array(values, 'buildArgs');
  for (let i = 0; i < args.length; i++) {
    const option = args[i];
    if (switch_options.has(option)) { result.push(option); continue; }
    if (!path_options.has(option) && !value_options.has(option))
      throw new Error(`Unsupported debug build option: ${option}`);
    const value = args[++i];
    if (!value || value.startsWith('--')) throw new Error(`Missing value for ${option}`);
    result.push(option, path_options.has(option) ? resolve_path(value, root, active) : expand(value, root, active));
  }
  return result;
}

function make_plan(config, { root, active, platform, compiler, builder }) {
  const adapter = native_adapter(platform);
  const build = config.build !== false;
  if (config.build !== undefined && typeof config.build !== 'boolean') throw new Error('build must be a boolean.');
  const args = string_array(config.args ?? [], 'args');
  const cwd = resolve_path(config.cwd ?? root, root, active);
  if (build && platform === 'darwin')
    throw new Error('Automatic debug executable linking is not supported on macOS yet. Use build: false with an externally linked debug executable.');
  if (build && config.preLaunchTask)
    throw new Error('Use build: false with preLaunchTask for a custom build.');
  let sources = [];
  if (build) {
    sources = string_array(config.sources ?? (active ? [active] : []), 'sources').map(s => resolve_path(s, root, active));
    if (!sources.length || sources.some(s => path.extname(s) !== '.ult'))
      throw new Error('Open a saved .ult file or specify sources in launch.json. Headers (.hult) are not translation units.');
    if (new Set(sources.map(s => platform === 'win32' ? s.toLowerCase() : s)).size !== sources.length)
      throw new Error('Duplicate translation unit in sources.');
  }
  if (!build && !config.program) throw new Error('build: false requires program.');
  const program = resolve_path(config.program ?? path.join(path.dirname(sources[0]), '.ultima-debug', path.parse(sources[0]).name + (platform === 'win32' ? '.exe' : '')), root, active);
  if (build && platform === 'win32' && path.extname(program).toLowerCase() !== '.exe')
    throw new Error('Windows debug output must have an .exe extension.');
  const native = { type: adapter.type, request: 'launch', name: config.name || 'Ultima: Debug', program, cwd, args };
  if (config.noDebug !== undefined) native.noDebug = config.noDebug;
  if (adapter.type === 'cppvsdbg') {
    native.stopAtEntry = config.stopAtEntry ?? false;
    native.console = 'integratedTerminal';
  } else {
    native.stopOnEntry = config.stopAtEntry ?? false;
    native.terminal = 'integrated';
  }
  if (!build) {
    if (config.preLaunchTask) native.preLaunchTask = config.preLaunchTask;
    return { adapter, native, build: false };
  }
  if (!compiler || !builder) throw new Error('Ultima and UltimaBuild are required. Build the compiler or set ultima.diagnostics.compilerPath and ultima.debug.builderPath.');
  const optimization = config.optimization ?? 'O0';
  if (!['O0', 'Odev', 'O1', 'O2', 'O3', 'Os', 'Oz'].includes(optimization)) throw new Error('Invalid debug optimization level.');
  const jobs = config.jobs ?? 8;
  if (!Number.isInteger(jobs) || jobs < 1 || jobs > 64) throw new Error('jobs must be an integer from 1 to 64.');
  const extra = build_options(config.buildArgs ?? [], root, active);
  const lto = extra.filter(a => a === '--lto' || a === '--lto=thin');
  if (lto.length > 1) throw new Error('Choose one LTO mode.');
  if (lto.length && !['O2', 'O3'].includes(optimization)) throw new Error('LTO debug builds require optimization O2 or O3.');
  if (extra.includes('--thinlto-cache') && lto[0] !== '--lto=thin') throw new Error('--thinlto-cache requires --lto=thin.');
  const driverArgs = ['--compiler', compiler, '-g', '-' + optimization, '-j', String(jobs),
    ...extra, '-o', program, ...sources];
  return { adapter, native, build: true, builder, driverArgs, sources, root };
}

async function run_build(plan, output, token) {
  const result = await run_process(plan.builder,plan.driverArgs,plan.root,600000,token,undefined,{
    outputLimit:2*1024*1024,onOutput:text=>output.append(text)
  });
  if(result.kind==='exit'&&result.code===0)return;
  throw Error(`UltimaBuild failed (${result.kind==='exit'?'exit '+result.code:result.kind==='canceled'||result.kind==='timeout'?result.kind:result.error||result.kind}). See Output > Ultima Debug.`);
}

function create_debugger(vscode, context, dependencies = {}) {
  const platform = dependencies.platform ?? process.platform;
  const execute = dependencies.run_build ?? run_build;
  const output = vscode.window.createOutputChannel('Ultima Debug');
  const lifetime=lifetimeFor(context);
  let building = false;
  const active_file = () => {
    const doc = vscode.window.activeTextEditor?.document;
    return doc?.uri.scheme === 'file' ? doc.uri.fsPath : undefined;
  };
  const initial = () => ({ type: 'ultima', request: 'launch', name: 'Ultima: Debug Active File', stopAtEntry: false });
  const provider = {
    async resolveDebugConfiguration(folder, config, token) {
      try {
        if (token?.isCancellationRequested || lifetime.token.isCancellationRequested) return undefined;
        if (vscode.workspace.isTrusted === false) throw new Error('Trust this workspace before building or debugging native code.');
        if (!config.type) config = { ...initial(), ...config };
        if (config.type !== 'ultima' || config.request !== 'launch') throw new Error('Ultima supports launch configurations only.');
        const active = active_file();
        const owner = folder ?? (active && vscode.workspace.getWorkspaceFolder(vscode.Uri.file(active)));
        const root = owner?.uri.fsPath ?? (active && path.dirname(active));
        if (!root) throw new Error('Open an Ultima source file or a workspace.');
        const adapter = native_adapter(platform);
        if (!vscode.extensions.getExtension(adapter.extension))
          throw new Error(`Install the ${adapter.label} extension (${adapter.extension}) to debug Ultima programs.`);
        let compiler, builder;
        if (config.build !== false) {
          const resource = owner?.uri ?? (active && vscode.Uri.file(active));
          const configured = vscode.workspace.getConfiguration('ultima.diagnostics', resource).get('compilerPath', '');
          compiler = find_compiler(owner ? [owner] : [], context.extensionPath, configured ? resolve_path(configured, root, active) : '', active || '', process.env, managedCompiler(context));
          const configured_builder = vscode.workspace.getConfiguration('ultima.debug', resource).get('builderPath', '');
          builder = configured_builder ? resolve_path(configured_builder, root, active) : compiler && path.join(path.dirname(compiler), platform === 'win32' ? 'UltimaBuild.exe' : 'UltimaBuild');
          if (!builder || !file_exists(builder)) builder = undefined;
        }
        const plan = make_plan(config, { root, active, platform, compiler, builder });
        if (plan.build) {
          if (building) throw new Error('An Ultima debug build is already running.');
          building = true;
          try {
            if (!await vscode.workspace.saveAll(false)) throw new Error('Save failed; debug build canceled.');
            if (token?.isCancellationRequested || lifetime.token.isCancellationRequested) return undefined;
            for (const source of plan.sources) if (!file_exists(source)) throw new Error(`Source file not found: ${source}`);
            await fsp.mkdir(path.dirname(plan.native.program), { recursive: true });
            output.clear(); output.show(true);
            output.appendLine(`Building ${plan.native.program}`);
            if (token?.isCancellationRequested || lifetime.token.isCancellationRequested) return undefined;
            await lifetime.run(token,outer=>withToolProgress(vscode,context,{ location: vscode.ProgressLocation.Notification,
              title: 'Building Ultima debug executable', cancellable: true }, (_progress,uiToken)=>{
                const linked=linkedToken(outer,uiToken);
                return Promise.resolve().then(()=>{
                  if(linked.token.isCancellationRequested)throw Error('Debug build canceled.');
                  return execute(plan,output,linked.token);
                }).then(()=>{if(linked.token.isCancellationRequested)throw Error('Debug build canceled.');}).finally(()=>linked.dispose());
              }));
            if (!file_exists(plan.native.program)) throw new Error('Build did not produce the debug executable.');
            if (platform === 'win32' && !file_exists(path.join(path.dirname(plan.native.program), path.parse(plan.native.program).name + '.pdb')))
              throw new Error('Build did not produce the matching PDB.');
          } finally { building = false; }
        } else if (!plan.native.preLaunchTask && !file_exists(plan.native.program)) {
          throw new Error(`Debug executable not found: ${plan.native.program}`);
        }
        if (token?.isCancellationRequested || lifetime.token.isCancellationRequested) return undefined;
        // VS Code permits a provider to return a different debug type. Native
        // adapters own breakpoints, stepping, memory/register views and DAP.
        return plan.native;
      } catch (error) {
        if (!lifetime.token.isCancellationRequested && !token?.isCancellationRequested) {
          output.appendLine(error.message);
          vscode.window.showErrorMessage(error.message);
        }
        return undefined;
      }
    }
  };
  context.subscriptions.push(output, vscode.debug.registerDebugConfigurationProvider('ultima', provider),
    vscode.commands.registerCommand('ultima.debugCurrentFile', async () => {
      if (lifetime.token.isCancellationRequested) return;
      const file = active_file();
      if (!file || path.extname(file) !== '.ult') {
        vscode.window.showErrorMessage('Open a saved .ult translation unit to debug it.'); return;
      }
      await vscode.debug.startDebugging(vscode.workspace.getWorkspaceFolder(vscode.Uri.file(file)), initial());
    }));
  return provider;
}

module.exports = { make_plan, create_debugger, run_build, resolve_path, string_array, build_options };
