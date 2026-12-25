'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs/promises');
const os = require('node:os');
const path = require('node:path');
const { validateName, projectFiles, createProject, register_projects } = require('../projects');
const { make_plan } = require('../build-run');
const manifest = require('../package.json');

async function parent(t) {
  const dir = await fs.mkdtemp(path.join(os.tmpdir(), 'ultima projects '));
  t.after(() => fs.rm(dir, { recursive: true, force: true }));
  return fs.realpath(dir);
}

test('project names are portable and reject traversal, reserved names and injection', () => {
  for (const name of ['game', 'my-game_2', 'A', 'a'.repeat(64)]) assert.equal(validateName(name), name);
  for (const name of ['', '.', '..', '../x', 'a/b', 'a\\b', 'C:x', '${workspaceFolder}', 'a\n', 'a ', '-a', 'NUL', 'com1', 'LPT9', 'a'.repeat(65), undefined])
    assert.throws(() => validateName(name), /letters/);
  assert.throws(() => projectFiles('unknown', 'game'), /Unknown/);
});

test('both templates create portable files and feed the existing native build planner', async t => {
  const dir = await parent(t);
  for (const template of ['console','multi']) {
    const { root, entry } = await createProject(dir, template, template);
    const settings = JSON.parse(await fs.readFile(path.join(root,'.vscode/settings.json'),'utf8'));
    const expected = template === 'multi' ? ['src/main.ult','src/math.ult'] : ['src/main.ult'];
    assert.deepEqual(settings['ultima.build.sources'], expected);
    assert.equal(settings['ultima.build.backend'],'native');
    const plan = make_plan({ sources: expected, configuration: settings['ultima.build.configuration'] },
      {root, platform:process.platform, compiler:path.join(dir,'Ultima'), builder:path.join(dir,'UltimaBuild')});
    assert.deepEqual(plan.sources, expected.map(f => path.join(root,f)));
    assert.equal(path.dirname(plan.program),root);
    for (const source of plan.sources) assert.ok((await fs.stat(source)).isFile());
    assert.match(await fs.readFile(entry,'utf8'),/i64 main\(\)/);
    if (template === 'multi') {
      assert.match(await fs.readFile(entry,'utf8'),/include "math.hult";/);
      assert.match(await fs.readFile(path.join(root,'src/math.hult'),'utf8'),/i32 add\(i32 a, i32 b\);/);
    }
    assert.match(await fs.readFile(path.join(root,'.gitignore'),'utf8'),/\.ultima-development-\*/);
  }
});

test('creation refuses existing files and folders without modifying them, including races', async t => {
  const dir = await parent(t);
  const existing = path.join(dir,'existing'); await fs.mkdir(existing); await fs.writeFile(path.join(existing,'keep'),'keep');
  await assert.rejects(createProject(dir,'existing','console'),/already exists/);
  assert.deepEqual(await fs.readdir(existing),['keep']);
  await fs.writeFile(path.join(dir,'file'),'original');
  await assert.rejects(createProject(dir,'file','multi'),/already exists/);
  assert.equal(await fs.readFile(path.join(dir,'file'),'utf8'),'original');
  const attempts = await Promise.allSettled([createProject(dir,'race','console'),createProject(dir,'race','multi')]);
  assert.equal(attempts.filter(a => a.status === 'fulfilled').length,1);
  assert.equal(attempts.filter(a => a.status === 'rejected').length,1);
});

test('invalid path and invalid template do not create folders', async t => {
  const dir = await parent(t);
  await assert.rejects(createProject(dir,'../outside','console'),/letters/);
  await assert.rejects(createProject(dir,'game','bad'),/Unknown/);
  await assert.rejects(createProject('relative','game','console'),/absolute/);
  const unsafe = path.join(dir,'${input:test}');
  // Colon is illegal in Windows filenames, but the variable prefix alone suffices.
  const variable = process.platform === 'win32' ? path.join(dir,'${test}') : unsafe;
  await fs.mkdir(variable);
  await assert.rejects(createProject(variable,'game','console'),/unsupported task characters/);
  assert.deepEqual(await fs.readdir(variable),[]);
  assert.deepEqual(await fs.readdir(dir),[path.basename(variable)]);
});

function mock(options = {}) {
  const state = { writes:[], commands:[], warnings:[], errors:[], registered:{} };
  let trust = options.trusted ?? true;
  const vscode = {
    env:{remoteName:options.remote},
    workspace:{get isTrusted(){return trust;},workspaceFolders:options.folders ?? []},
    Uri:{file:fsPath=>({scheme:'file',fsPath})},
    commands:{registerCommand(id,fn){state.registered[id]=fn;return {dispose(){}};},async executeCommand(...args){state.commands.push(args);}},
    window:{async showQuickPick(){return options.cancel==='template'?undefined:{id:'console'};},
      async showOpenDialog(){return options.cancel==='folder'?undefined:[{scheme:options.scheme??'file',fsPath:'/project'}];},
      async showInputBox(){if(options.revoke)trust=false;return options.cancel==='name'?undefined:'game';},
      async showInformationMessage(){return options.open;}, showWarningMessage(s){state.warnings.push(s);}, showErrorMessage(s){state.errors.push(s);},
      async showTextDocument(uri){state.commands.push(['showTextDocument',uri]);}},
  };
  register_projects(vscode,{subscriptions:[]},async(...args)=>{state.writes.push(args);return {root:'/project/game',entry:'/project/game/src/main.ult'};});
  return state;
}

test('wizard cancels without writing and rechecks trust before creation', async () => {
  for (const cancel of ['template','folder','name']) {
    const m=mock({cancel}); await m.registered['ultima.newProject'](); assert.equal(m.writes.length,0);
  }
  for (const opts of [{trusted:false},{remote:'ssh-remote'},{folders:[{uri:{scheme:'virtual'}}]},{revoke:true},{scheme:'virtual'}]) {
    const m=mock(opts); await m.registered['ultima.newProject'](); assert.equal(m.writes.length,0); assert.ok(m.warnings.length+m.errors.length);
  }
});

test('wizard opens only an explicitly chosen destination and never builds or installs', async () => {
  for (const open of [undefined,'Open in New Window','Open Source']) {
    const m=mock({open}); await m.registered['ultima.newProject'](); assert.deepEqual(m.writes,[['/project','game','console']]);
    assert.equal(m.commands.length,open?1:0);
    if(open==='Open in New Window') assert.deepEqual(m.commands[0],['vscode.openFolder',{scheme:'file',fsPath:'/project/game'},{forceNewWindow:true}]);
    if(open==='Open Source') assert.equal(m.commands[0][0],'showTextDocument');
    await m.registered['ultima.openCompilerSettings'](); assert.deepEqual(m.commands.at(-1),['workbench.action.openSettings','ultima.diagnostics.compilerPath']);
  }
});

test('walkthrough media and commands are contributed and available without an open Ultima file', async () => {
  const commands = new Set(manifest.contributes.commands.map(c=>c.command));
  for (const step of manifest.contributes.walkthroughs[0].steps) {
    assert.ok((await fs.stat(path.resolve(__dirname,'..',step.media.markdown))).isFile());
    for (const link of step.description.matchAll(/\(command:([^\)]+)\)/g)) assert.ok(commands.has(link[1]),link[1]);
  }
  for (const id of ['ultima.newProject','ultima.openCompilerSettings']) assert.ok(manifest.activationEvents.includes('onCommand:'+id));
});
