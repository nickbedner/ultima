'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const crypto = require('node:crypto');
const fs = require('node:fs/promises');
const os = require('node:os');
const path = require('node:path');
const { target, compare, chooseRelease, assetOf, validateManifest, allowedUrl, download, verify, latest, install, selected, register_toolchain, STATE } = require('../toolchain');
const { find_compiler } = require('../diagnostics');
const t = target();
const hash = b => crypto.createHash('sha256').update(b).digest('hex');
function fixture(version='1.2.3') {
  const tag_name = 'v'+version, assets = [], payload = new Map();
  function add(name, bytes) {
    const b = Buffer.from(bytes), url = `https://github.com/nickbedner/ultima/releases/download/${tag_name}/${name}`;
    const a = {name, browser_download_url:url, size:b.length, digest:'sha256:'+hash(b), state:'uploaded'};
    assets.push(a); payload.set(url,b); return a;
  }
  const suffix = process.platform === 'win32' ? '.exe' : '';
  const files = ['Ultima','UltimaBuild'].map(name => {const a=add(name+suffix,'fixture '+name);return {asset:a.name,path:'bin/'+a.name,sha256:a.digest.slice(7),size:a.size,executable:true};});
  const manifest = {schema:1,version,target:t,files};
  const m = add(`ultima-toolchain-${t}.json`,JSON.stringify(manifest));
  return {candidate:{version,release:{tag_name,assets,draft:false,prerelease:false}},manifest,payload,m, get:async url=>{assert.ok(payload.has(url),url);return payload.get(url);}};
}
async function contextFor(fn) {
  const dir=await fs.mkdtemp(path.join(os.tmpdir(),'ultima-toolchain-')); const state=new Map();
  const c={globalStorageUri:{scheme:'file',fsPath:dir},globalState:{get:k=>state.get(k),update:async(k,v)=>state.set(k,v)}};
  try { await fn(c,dir,state); } finally {await fs.rm(dir,{recursive:true,force:true});}
}
test('stable release discovery filters extension tags, unsupported targets, drafts and prereleases', async () => {
  const a=fixture('1.2.9').candidate.release, b=fixture('1.2.10').candidate.release;
  assert.equal(compare('1.2.10','1.2.9'),1); assert.equal(target('freebsd','x64'),null); assert.equal(target('linux','ia32'),null);
  const releases=[a,b,{...b,tag_name:'vscode-v9.0.0'},{...b,tag_name:'v9.0.0',draft:true},{...b,tag_name:'v9.0.1',prerelease:true},{...b,tag_name:'v9.0.2',assets:[]}];
  assert.equal(chooseRelease(releases,t).version,'1.2.10');
  assert.equal((await latest(t,undefined,async url=>{assert.match(url,/page=1$/);return JSON.stringify(releases);})).version,'1.2.10');
  assert.equal(chooseRelease([],t),null);
});
test('manifest requires exact checksums, safe unique paths, exact platform and companion builder', () => {
  const {candidate,manifest}=fixture(); assert.equal(validateManifest(manifest,candidate,t).length,2);
  for (const unsafe of ['../Ultima','bin/../Ultima','C:/Ultima','bin\\Ultima','/tmp/Ultima','bin/CON.dll','bin/Ultima.','bin//Ultima','bin/a:b','bin/a ']) {
    const m=structuredClone(manifest);m.files[0].path=unsafe;assert.throws(()=>validateManifest(m,candidate,t),/Unsafe/);
  }
  for (const mutate of [m=>m.files[0].sha256='0'.repeat(64),m=>m.files[0].size++,m=>m.files.pop(),m=>m.files[0].path=m.files[1].path.toUpperCase(),m=>m.target='wrong',m=>m.files[0].path='BIN/Ultima',m=>m.files[0].path=m.files[1].path+'/sub']) {
    const m=structuredClone(manifest); mutate(m); assert.throws(()=>validateManifest(m,candidate,t));
  }
  const missing=structuredClone(candidate.release);delete missing.assets[0].digest;assert.throws(()=>assetOf(missing,missing.assets[0].name),/SHA-256/);
});
test('downloads reject non-GitHub redirects, excess bytes, bad HTTP and corrupt assets', async () => {
  const url='https://github.com/nickbedner/ultima/releases/download/v1.2.3/test';
  assert.equal(allowedUrl(url),true);assert.equal(allowedUrl('https://github.com/elsewhere/ultima/releases/download/v1/test'),false);
  assert.equal(allowedUrl('http://release-assets.githubusercontent.com/test'),false);
  await assert.rejects(download(url,8,undefined,async()=>new Response(null,{status:302,headers:{location:'https://evil.example/file'}})),/Untrusted/);
  await assert.rejects(download(url,1,undefined,async()=>new Response('too big')),/size limit/);
  await assert.rejects(download(url,8,undefined,async()=>new Response(null,{status:404})),/404/);
  let calls=0;const bytes=await download(url,8,undefined,async()=>++calls===1?new Response(null,{status:302,headers:{location:'https://release-assets.githubusercontent.com/test'}}):new Response('good'));
  assert.equal(bytes.toString(),'good'); assert.throws(()=>verify(bytes,{name:'test',size:4,sha256:'0'.repeat(64)}),/mismatch/);
});
test('install commits only complete verified files, with discovery fallback and retained old versions', async () => contextFor(async(c,dir,state)=>{
  const a=fixture();const current=await install(c,a.candidate,t,undefined,a.get);assert.equal(current.version,'1.2.3');assert.equal(selected(c).compiler,current.compiler);
  assert.equal(find_compiler([],dir,'','',{},current.compiler),current.compiler);
  assert.equal(find_compiler([],dir,'missing','',{},current.compiler),null);
  const bin=path.join(dir,'path');await fs.mkdir(bin);const local=path.join(bin,path.basename(current.compiler));await fs.writeFile(local,'local',{mode:0o755});
  assert.equal(find_compiler([],dir,'','',{PATH:bin},current.compiler),local);
  const b=fixture('1.2.4');const updated=await install(c,b.candidate,t,undefined,b.get);assert.equal(updated.version,'1.2.4');assert.notEqual(updated.id,current.id);
  assert.ok(await fs.stat(current.compiler));assert.equal(state.get(STATE).id,updated.id);
}));
test('failed checksum, canceled download or state write failure preserve previous selection', async () => contextFor(async(c,dir,state)=>{
  const a=fixture(); const old=await install(c,a.candidate,t,undefined,a.get);const b=fixture('1.2.4');
  const corrupt=async url=>url===b.m.browser_download_url?b.get(url):Buffer.from('bad');
  await assert.rejects(install(c,b.candidate,t,undefined,corrupt),/mismatch/);assert.equal(selected(c).id,old.id);
  const controller=new AbortController(); const canceled=async url=>{const data=await b.get(url);if(url!==b.m.browser_download_url)controller.abort();return data;};
  await assert.rejects(install(c,b.candidate,t,controller.signal,canceled),/canceled/);assert.equal(selected(c).id,old.id);
  c.globalState.update=async()=>{throw new Error('state unavailable');};
  await assert.rejects(install(c,b.candidate,t,undefined,b.get),/state unavailable/);
  assert.equal(state.get(STATE).id,old.id);assert.deepEqual(await fs.readdir(path.join(dir,'toolchains')),[old.id]);
}));
test('restricted workspace never offers installation or initiates network access', async () => {
  const commands=new Map(), warnings=[];const disposable=()=>({dispose(){}});
  const context={subscriptions:[],globalStorageUri:{scheme:'file',fsPath:os.tmpdir()}};
  const vscode={workspace:{isTrusted:false, getConfiguration(){throw new Error('unexpected config');}},window:{activeTextEditor:{document:{languageId:'ultima',uri:{scheme:'file'}}},onDidChangeActiveTextEditor:disposable,showWarningMessage:m=>warnings.push(m),showInformationMessage(){throw new Error('unexpected offer');}},commands:{registerCommand:(name,fn)=>{commands.set(name,fn);return disposable();}}};
  register_toolchain(vscode,context);await commands.get('ultima.installCompiler')();await commands.get('ultima.checkCompilerUpdates')();assert.equal(warnings.length,2);
  context.subscriptions.forEach(s=>s.dispose());
});
