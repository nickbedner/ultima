'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs/promises');
const path = require('node:path');
const os = require('node:os');
const {spawnSync} = require('node:child_process');
const {fixture,launch,mainSource} = require('./e2e/run');
const {documentationText} = require('./e2e/documentation');

test('editor harness launches isolated fixture, passes exact extension identity and cleans up',async()=>{
  let workspace, profile;
  await launch(async opts=>{
    workspace=opts.launchArgs[0]; profile=opts.launchArgs[opts.launchArgs.indexOf('--user-data-dir')+1];
    assert.equal(opts.version,'1.90.2');
    assert.ok(opts.launchArgs.includes('--disable-extensions'));
    assert.ok(opts.launchArgs.includes('--disable-workspace-trust'));
    assert.equal(await fs.readFile(path.join(workspace,'main.ult'),'utf8'),mainSource);
    assert.match(opts.extensionTestsEnv.ULTIMA_E2E_ID,/\.ultima-language$/);
    assert.equal(path.basename(opts.extensionTestsPath),'suite.js');
    return 0;
  },{ULTIMA_E2E_VSCODE_VERSION:'1.90.2'});
  await assert.rejects(fs.stat(workspace),{code:'ENOENT'});
  await assert.rejects(fs.stat(profile),{code:'ENOENT'});
});
test('editor harness reports nonzero exits and cleans temporary workspace on failure',async()=>{
  let workspace;
  await assert.rejects(launch(async opts=>{workspace=opts.launchArgs[0];return 1;},{}),/exited with 1/);
  await assert.rejects(fs.stat(workspace),{code:'ENOENT'});
});
test('fixture prevents arbitrary compiler discovery, Windows skips diagnostics unless explicitly configured',async()=>{
  const base=await fs.mkdtemp(path.join(os.tmpdir(),'ultima-fixture-'));
  try {
    const {workspace,diagnosticMode}=await fixture(base,{},'win32');
    assert.equal(diagnosticMode,'skip');
    const settings=JSON.parse(await fs.readFile(path.join(workspace,'.vscode/settings.json'),'utf8'));
    assert.equal(settings['ultima.diagnostics.enabled'],false);
    await assert.rejects(fs.stat(settings['ultima.diagnostics.compilerPath']),{code:'ENOENT'});
  } finally {await fs.rm(base,{recursive:true,force:true});}
});
test('diagnostic fixture uses original source path and exclusive byte ranges', {skip:process.platform==='win32'},async()=>{
  const base=await fs.mkdtemp(path.join(os.tmpdir(),'ultima-fixture-'));
  try {
    const {workspace,diagnosticMode}=await fixture(base,{});
    assert.equal(diagnosticMode,'fixture');
    const settings=JSON.parse(await fs.readFile(path.join(workspace,'.vscode/settings.json'),'utf8'));
    const input=path.join(workspace,'diagnostic.ult');
    await fs.writeFile(input,'// \u{1f600} E2E_ERROR\n');
    const invoke=()=>spawnSync(settings['ultima.diagnostics.compilerPath'],['--check','-c','--diagnostic-format=json',input,'--source-path',input],{encoding:'utf8'});
    const result=invoke();assert.equal(result.status,1,result.stderr);
    const {diagnostics}=JSON.parse(result.stdout);assert.equal(diagnostics[0].file,input);
    assert.deepEqual(diagnostics[0].range,{start:{line:1,column:9},end:{line:1,column:18}});
    await fs.writeFile(input,'i32 main(){ return 0; }');
    const cleared=invoke();assert.equal(cleared.status,0);assert.deepEqual(JSON.parse(cleared.stdout).diagnostics,[]);
  } finally {await fs.rm(base,{recursive:true,force:true});}
});


test('documentation checks accept visible text in plain and MarkdownString forms',()=>{
  for (const space of [' ', '\u00a0', '&nbsp;', '&#160;', '&#xA0;']) {
    const summary = ['Adds','values.'].join(space);
    const parameter = ['Second','value.'].join(space);
    assert.equal(documentationText(summary),'Adds values.');
    assert.match(documentationText({value:summary}),/Adds values/);
    assert.match(documentationText({value:parameter}),/Second value/);
  }
  assert.equal(documentationText(undefined),'');
  assert.equal(documentationText({value:'Adds&amp;nbsp;values.'}),'Adds&amp;nbsp;values.');
  assert.doesNotMatch(documentationText({value:'Adds&nbsp;different.'}),/Adds values/);
});
