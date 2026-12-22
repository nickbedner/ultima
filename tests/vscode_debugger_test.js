'use strict';
const assert = require('node:assert/strict');
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');
const { make_plan, create_debugger, run_build } = require('../editors/vscode/debugger');
const manifest = require('../editors/vscode/package.json');

async function main() {
  const root = fs.mkdtempSync(path.join(os.tmpdir(), 'ultima debug test '));
  try {
    const active = path.join(root, 'main file.ult');
    const header = path.join(root, 'shared.hult');
    const second = path.join(root, 'other.ult');
    const compiler = path.join(root, 'Ultima.exe');
    const builder = path.join(root, 'UltimaBuild.exe');
    for (const file of [active, header, second, compiler, builder]) fs.writeFileSync(file, 'fixture');
    const context = { root, active, compiler, builder, platform: 'win32' };
    const config = { type: 'ultima', request: 'launch' };
    const win = make_plan(config, context);
    assert.equal(win.native.type, 'cppvsdbg');
    assert.equal(win.native.console, 'integratedTerminal');
    assert.equal(win.native.program, path.join(root, '.ultima-debug', 'main file.exe'));
    assert.deepEqual(win.driverArgs, ['--compiler', compiler, '-g', '-O0', '-j', '8', '-o', win.native.program, active]);
    assert(!Object.hasOwn(win.native, 'buildArgs'));
    const multi = make_plan({ ...config, sources: ['${workspaceFolder}/main file.ult', 'other.ult'], program: 'build/game.exe', args: ['a b', 'x; y'], cwd: 'assets', optimization: 'Odev', jobs: 4, stopAtEntry: true,
      buildArgs: ['--link', 'lib files/input.obj', '--library', 'math', '--object-cache', 'cache'] }, context);
    assert.deepEqual(multi.sources, [active, second]);
    assert.equal(multi.native.cwd, path.join(root, 'assets'));
    assert.equal(multi.native.stopAtEntry, true);
    assert.deepEqual(multi.native.args, ['a b', 'x; y']);
    assert.deepEqual(multi.driverArgs, ['--compiler', compiler, '-g', '-Odev', '-j', '4', '--link', path.join(root, 'lib files/input.obj'), '--library', 'math', '--object-cache', path.join(root, 'cache'), '-o', path.join(root, 'build/game.exe'), active, second]);
    const lto = make_plan({ ...config, optimization: 'O3', buildArgs: ['--lto=thin', '--thinlto-cache', 'backend cache'] }, context);
    assert(lto.driverArgs.includes('--lto=thin'));
    assert(lto.driverArgs.includes(path.join(root, 'backend cache')));
    assert(make_plan({ ...config, optimization: 'O2', buildArgs: ['--lto'] }, context).driverArgs.includes('--lto'));
    const linux = make_plan({ ...config, stopAtEntry: true }, { ...context, platform: 'linux' });
    assert.equal(linux.native.type, 'lldb');
    assert.equal(linux.native.stopOnEntry, true);
    assert.equal(linux.native.terminal, 'integrated');
    assert(!Object.hasOwn(linux.native, 'stopAtEntry'));
    assert.equal(linux.native.program, path.join(root, '.ultima-debug/main file'));
    const prebuilt = make_plan({ ...config, build: false, program: 'build/game', preLaunchTask: 'my build' }, { ...context, platform: 'darwin', compiler: null, builder: null });
    assert.equal(prebuilt.native.type, 'lldb'); assert.equal(prebuilt.native.preLaunchTask, 'my build');
    assert.equal(prebuilt.build, false);
    for (const [cfg, ctx, diagnostic] of [
      [config, { ...context, active: header }, /Headers/],
      [config, { ...context, active: undefined }, /saved .ult/],
      [{ ...config, sources: [active, active] }, context, /Duplicate/],
      [{ ...config, program: 'game.bin' }, context, /\.exe/],
      [{ ...config, buildArgs: ['-o', 'wrong.exe'] }, context, /Unsupported debug build option/],
      [{ ...config, buildArgs: ['--lto'] }, context, /optimization/],
      [{ ...config, optimization: 'O2', buildArgs: ['--lto', '--lto=thin'] }, context, /one LTO/],
      [{ ...config, buildArgs: ['--thinlto-cache', 'cache'] }, context, /requires --lto=thin/],
      [{ ...config, buildArgs: ['--link'] }, context, /Missing value/],
      [{ ...config, program: '${command:danger}' }, context, /Unsupported or unavailable/],
      [{ ...config, jobs: 65 }, context, /jobs/],
      [{ ...config, optimization: 'O9' }, context, /optimization/],
      [{ ...config, build: false }, context, /requires program/],
      [{ ...config, preLaunchTask: 'custom' }, context, /build: false/],
      [config, { ...context, platform: 'darwin' }, /macOS/],
      [config, { ...context, compiler: null }, /required/]
    ]) assert.throws(() => make_plan(cfg, ctx), diagnostic);

    // Exercise provider behavior without a real editor host. Fake builder writes
    // the files only on success, verifying no debugger handoff on failures.
    let saved = true, installed = true, trusted = true, fail = false, omitPdb = false;
    let builds = 0, started = [], errors = [], lines = [], commands = {}, registered;
    let cancelDuringBuild = false, token = { isCancellationRequested: false };
    const folder = { uri: { fsPath: root } };
    const vscode = {
      Uri: { file: fsPath => ({ fsPath, scheme: 'file' }) },
      ProgressLocation: { Notification: 15 },
      workspace: {
        get isTrusted() { return trusted; },
        getWorkspaceFolder: () => folder,
        saveAll: async () => saved,
        getConfiguration: section => ({ get: key => section === 'ultima.diagnostics' ? compiler : builder })
      },
      extensions: { getExtension: () => installed ? {} : undefined },
      window: {
        activeTextEditor: { document: { uri: { fsPath: active, scheme: 'file' } } },
        createOutputChannel: () => ({ appendLine: s => lines.push(s), append: s => lines.push(s), clear: () => {}, show: () => {} }),
        showErrorMessage: s => errors.push(s),
        withProgress: async (options, task) => { assert.equal(options.cancellable, false); return task(); }
      },
      debug: { registerDebugConfigurationProvider: (type, p) => { assert.equal(type, 'ultima'); registered = p; return {}; },
        startDebugging: async (f, c) => { started.push([f, c]); return true; } },
      commands: { registerCommand: (name, fn) => { commands[name] = fn; return {}; } }
    };
    const provider = create_debugger(vscode, { extensionPath: root, subscriptions: [] }, {
      platform: 'win32', run_build: async plan => {
        builds++;
        if (fail) throw new Error('simulated compiler error');
        fs.writeFileSync(plan.native.program, 'native executable');
        if (!omitPdb) fs.writeFileSync(plan.native.program.replace(/\.exe$/i, '.pdb'), 'pdb');
        if (cancelDuringBuild) token.isCancellationRequested = true;
      }
    });
    assert.equal(provider, registered);
    const resolved = await provider.resolveDebugConfiguration(folder, {}, token);
    assert.equal(resolved.type, 'cppvsdbg'); assert.equal(builds, 1);
    assert(fs.existsSync(resolved.program));
    assert(fs.existsSync(resolved.program.replace(/\.exe$/, '.pdb')));
    await commands['ultima.debugCurrentFile']();
    assert.equal(started[0][1].type, 'ultima');
    vscode.window.activeTextEditor.document.uri.fsPath = header;
    await commands['ultima.debugCurrentFile'](); assert.equal(started.length, 1);
    const explicit = await provider.resolveDebugConfiguration(folder, { ...config, sources: [active, second], program: 'project.exe' }, token);
    assert.equal(explicit.program, path.join(root, 'project.exe'));
    vscode.window.activeTextEditor.document.uri.fsPath = active;
    fail = true;
    assert.equal(await provider.resolveDebugConfiguration(folder, config, token), undefined);
    assert.match(errors.at(-1), /simulated compiler error/);
    assert(fs.existsSync(resolved.program)); // previous executable is not launched
    fail = false; omitPdb = true;
    assert.equal(await provider.resolveDebugConfiguration(folder, { ...config, program: 'missing.exe' }, token), undefined);
    assert.match(errors.at(-1), /matching PDB/);
    omitPdb = false; saved = false;
    assert.equal(await provider.resolveDebugConfiguration(folder, config, token), undefined);
    assert.match(errors.at(-1), /Save failed/);
    saved = true; installed = false;
    assert.equal(await provider.resolveDebugConfiguration(folder, config, token), undefined);
    assert.match(errors.at(-1), /Microsoft C\/C\+\+/);
    installed = true; trusted = false;
    assert.equal(await provider.resolveDebugConfiguration(folder, config, token), undefined);
    assert.match(errors.at(-1), /Trust this workspace/);
    trusted = true;
    const before = builds;
    const existing = await provider.resolveDebugConfiguration(folder, { ...config, build: false, program: resolved.program }, token);
    assert.equal(existing.program, resolved.program); assert.equal(builds, before);
    token.isCancellationRequested = true;
    assert.equal(await provider.resolveDebugConfiguration(folder, config, token), undefined);
    assert.equal(builds, before);
    token.isCancellationRequested = false; cancelDuringBuild = true;
    assert.equal(await provider.resolveDebugConfiguration(folder, config, token), undefined);
    assert.equal(builds, before + 1);

    // Real child process: stdout and stderr stream, spaces/metacharacters stay
    // literal, and nonzero exit is rejected rather than launching stale output.
    const child = path.join(root, 'worker script.js');
    fs.writeFileSync(child, 'console.log(JSON.stringify(process.argv.slice(2))); console.error("worker stderr"); process.exit(process.argv[2] === "fail" ? 7 : 0);');
    let log = '';
    await run_build({ builder: process.execPath, driverArgs: [child, 'a b; $literal'], root }, { append: s => log += s });
    assert(log.includes('["a b; $literal"]')); assert(log.includes('worker stderr'));
    await assert.rejects(run_build({ builder: process.execPath, driverArgs: [child, 'fail'], root }, { append() {} }), /exit 7/);
    assert(manifest.contributes.breakpoints.some(b => b.language === 'ultima'));
    assert(manifest.contributes.debuggers.some(d => d.type === 'ultima' && d.languages.includes('ultima')));
    assert(manifest.activationEvents.includes('onDebugResolve:ultima'));
    console.log('Ultima debugger plan, provider, failure handling and process tests passed.');
  } finally { fs.rmSync(root, { recursive: true, force: true }); }
}
main().catch(error => { console.error(error); process.exitCode = 1; });
