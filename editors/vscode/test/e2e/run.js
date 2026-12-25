'use strict';
// This file runs in ordinary Node, not in the VS Code extension host.
const fs = require('node:fs/promises');
const path = require('node:path');
const os = require('node:os');
const { constants } = require('node:fs');
const root = path.resolve(__dirname, '../..');
const mainSource = 'include "math.hult";\ni32 main(){\ni32 x=1;\nreturn add(x,2);\n}\n';
const renameSource = '// x \u{1f600}\ni32 rename_me(){ i32 x=1; return x+2; }\n';
const diagnosticSource = 'i32 diagnostic(){\n  return 0; // E2E_ERROR\n}\n';

async function fixture(base, env = process.env, platform = process.platform) {
  const workspace = path.join(base, 'workspace with spaces');
  await fs.mkdir(path.join(workspace, '.vscode'), {recursive:true});
  // An explicit nonexistent compiler prevents accidentally executing a local
  // compiler on developer machines. Only this generated fixture is executable.
  let compiler = path.join(base, 'no-compiler');
  let diagnosticMode = 'skip';
  if (env.ULTIMA_E2E_COMPILER) {
    compiler = path.resolve(env.ULTIMA_E2E_COMPILER);
    await fs.access(compiler, constants.X_OK);
    diagnosticMode = 'native';
  } else if (platform !== 'win32') {
    compiler = path.join(base, 'fixture-compiler');
    // Use the actual Node installation running the harness, not Electron.
    // env node resolves the CI/setup-node PATH inherited by the editor.
    await fs.writeFile(compiler, '#!/usr/bin/env node\n' + await fs.readFile(path.join(__dirname,'fixture-compiler.js'),'utf8'), {mode:0o700});
    diagnosticMode = 'fixture';
  }
  const write = (name, text) => fs.writeFile(path.join(workspace,name),text,'utf8');
  await Promise.all([
    write('main.ult',mainSource),
    write('math.hult','/// Adds values.\n/// @param a First value.\n/// @param b Second value.\ni32 add(i32 a, i32 b);\n'),
    write('unopened.ult','i32 unique_workspace_probe(){ return 42; }\n'),
    write('rename.ult',renameSource),
    write('diagnostic.ult',diagnosticMode === 'native' ? 'i32 diagnostic(){ return ; }\n' : diagnosticSource),
    write('.vscode/settings.json',JSON.stringify({
      'ultima.diagnostics.enabled':false,
      'ultima.diagnostics.compilerPath':compiler,
      'ultima.diagnostics.debounceMs':20,
      'ultima.toolchain.checkForUpdates':false,
      'editor.semanticHighlighting.enabled':true,
      'files.autoSave':'off', 'editor.formatOnSave':false,
      'workbench.startupEditor':'none', 'telemetry.telemetryLevel':'off',
      'update.mode':'none', 'extensions.autoUpdate':false,
      'security.workspace.trust.enabled':false
    },null,2))
  ]);
  return {workspace,diagnosticMode};
}

async function launch(runTests, env = process.env) {
  const extensionDevelopmentPath = path.resolve(env.ULTIMA_E2E_EXTENSION_PATH || root);
  const expected = require('../../package.json');
  const actual = JSON.parse(await fs.readFile(path.join(extensionDevelopmentPath,'package.json'),'utf8'));
  for (const key of ['publisher','name','version']) if (actual[key] !== expected[key]) throw Error('E2E extension identity mismatch: '+key);
  const base = await fs.mkdtemp(path.join(os.tmpdir(),'ultima-e2e-'));
  try {
    const {workspace,diagnosticMode} = await fixture(base,env);
    const launchArgs = [workspace,'--disable-extensions','--disable-workspace-trust','--skip-welcome','--skip-release-notes',
      '--user-data-dir',path.join(base,'user-data'),'--extensions-dir',path.join(base,'extensions')];
    const options = {extensionDevelopmentPath,extensionTestsPath:path.join(__dirname,'suite.js'),launchArgs,
      extensionTestsEnv:{ULTIMA_E2E_DIAGNOSTICS:diagnosticMode,ULTIMA_E2E_ID:expected.publisher+'.'+expected.name}};
    if (env.ULTIMA_E2E_VSCODE_EXECUTABLE) options.vscodeExecutablePath = path.resolve(env.ULTIMA_E2E_VSCODE_EXECUTABLE);
    else options.version = env.ULTIMA_E2E_VSCODE_VERSION || 'stable';
    console.log('Running VS Code integration tests against',extensionDevelopmentPath);
    const result = await runTests(options);
    if (result !== 0) throw Error('VS Code test host exited with '+result);
  } finally { await fs.rm(base,{recursive:true,force:true,maxRetries:10,retryDelay:200}); }
}
if (require.main === module) {
  Promise.resolve().then(()=>launch(require('@vscode/test-electron').runTests)).catch(error=>{console.error(error);process.exitCode=1;});
}
module.exports = {fixture,launch,mainSource,renameSource,diagnosticSource};
