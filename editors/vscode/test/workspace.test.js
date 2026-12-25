'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs/promises');
const path = require('node:path');
const os = require('node:os');
const { pathToFileURL } = require('node:url');
const { Document } = require('../server/documents');
const { WorkspaceIndex, LIMITS, rootsFrom, entriesFor, ranked } = require('../server/workspace');
const { Service } = require('../server/service');
const { Session } = require('../client/session');
const { register_workspace } = require('../client/workspace');
const uri = f => pathToFileURL(f).href;
const folder = f => ({ uri: uri(f), name: path.basename(f) });
async function fixture(t) {
  const root = await fs.mkdtemp(path.join(os.tmpdir(), 'ultima workspace '));
  t.after(() => fs.rm(root, { recursive: true, force: true }));
  return root;
}
const names = hits => hits.map(s => s.name);
const search = (index, q = '', docs = [], trusted = true) => index.search(q, docs, () => false, trusted);

test('workspace indexing ranks names, aliases, aggregate members and UTF-16 selections', () => {
  const doc = new Document('untitled:code', 1, '// 😀\r\nstruct Body alias BodyAlias { i32 velocity; }\ni32 velocity_update(){}\ni32 update_velocity(){}');
  const entries = entriesFor(doc, () => false);
  assert.deepEqual(names(ranked(entries, 'velocity')), ['velocity','velocity_update','update_velocity']);
  assert.deepEqual(names(ranked(entries, 'body.velocity')), ['velocity']);
  assert.deepEqual(names(ranked(entries, 'bda')), ['BodyAlias']);
  const alias = entries.find(s => s.name === 'BodyAlias');
  assert.equal(alias.kind, 23); assert.equal(alias.location.range.start.line, 1);
  assert.equal(alias.location.range.start.character, 18);
});

test('trusted roots include unopened files and ignore output, hidden and linked directories', async t => {
  const root = await fixture(t), other = await fixture(t);
  await fs.mkdir(path.join(root, 'src')); await fs.mkdir(path.join(root, 'build-dev')); await fs.mkdir(path.join(root, '.git'));
  await fs.writeFile(path.join(root, 'src', 'a.ult'), 'i32 alpha(){}');
  await fs.writeFile(path.join(root, 'main.hult'), 'i32 beta();');
  await fs.writeFile(path.join(root, 'build-dev', 'gen.ult'), 'i32 generated();');
  await fs.writeFile(path.join(root, '.git', 'hidden.ult'), 'i32 hidden();');
  await fs.writeFile(path.join(other, 'secret.ult'), 'i32 secret();');
  try { await fs.symlink(other, path.join(root, 'linked'), process.platform === 'win32' ? 'junction' : 'dir'); } catch (e) { if (!['EPERM','EACCES','ENOSYS'].includes(e.code)) throw e; }
  const index = new WorkspaceIndex(); index.configure([root, path.join(root, 'src')]);
  assert.deepEqual(names(await search(index)), ['beta','alpha']);
  index.configure([root, other]); assert.ok(names(await search(index)).includes('secret'));
});

test('incremental refresh reuses unchanged entries, replaces modified and deleted entries', async t => {
  const root = await fixture(t), a = path.join(root, 'a.ult'), b = path.join(root, 'b.hult');
  await fs.writeFile(a, 'i32 alpha();'); await fs.writeFile(b, 'i32 beta();');
  const index = new WorkspaceIndex(); index.configure([root]); await search(index);
  const before = [...index.cache.values()].find(x => x.entries[0].name === 'beta');
  await fs.writeFile(a, 'i32 revised_longer();'); index.invalidate();
  assert.deepEqual(names(await search(index)), ['beta','revised_longer']);
  assert.ok([...index.cache.values()].includes(before));
  await fs.unlink(a); index.invalidate(); assert.deepEqual(names(await search(index)), ['beta']);
});

test('unsaved overlays, untitled documents and restricted mode never expose closed files', async t => {
  const root = await fixture(t), a = path.join(root, 'a.ult'), b = path.join(root, 'b.hult');
  await fs.writeFile(a, 'i32 disk();'); await fs.writeFile(b, 'i32 secret();');
  const docs = [new Document(uri(a), 2, 'i32 fresh();'), new Document('untitled:main', 1, 'i32 scratch();')];
  const index = new WorkspaceIndex(); index.configure([root]);
  assert.deepEqual(names(await search(index, '', docs)), ['fresh','secret','scratch']);
  assert.deepEqual(names(await search(index, '', docs, false)), ['fresh','scratch']);
  assert.deepEqual(names(await search(index, '', [], false)), []);
});

test('limits cap files, results and symbol counts; cancellation returns no results', async t => {
  const root = await fixture(t);
  for (let i = 0; i < 5; i++) await fs.writeFile(path.join(root, `${i}.ult`), `i32 f${i}(); i32 g${i}();`);
  const index = new WorkspaceIndex({ ...LIMITS, files: 2, results: 2, symbols: 3 }); index.configure([root]);
  assert.equal((await search(index)).length, 2); assert.ok(index.cache.size <= 2);
  assert.ok([...index.cache.values()].reduce((n, x) => n+x.entries.length,0) <= 3);
  assert.deepEqual(await index.search('', [], () => true, true), []);
  assert.deepEqual(rootsFrom({ workspaceFolders: [{ uri:'https://example.com' }, folder(root), folder(root)] }), [root]);
});

test('LSP workspace/symbol supports root changes, watched changes and invalid queries', async t => {
  const a = await fixture(t), b = await fixture(t);
  await fs.writeFile(path.join(a, 'a.ult'), 'i32 alpha();'); await fs.writeFile(path.join(b, 'b.ult'), 'i32 beta();');
  const messages = []; const service = new Service(m => messages.push(m), () => {}); let id = 0;
  const request = async (method, params) => { const n = ++id; await service.receive({jsonrpc:'2.0', id:n, method, params}); return messages.find(m => m.id === n); };
  const notify = (method, params) => service.receive({jsonrpc:'2.0', method, params});
  assert.equal((await request('initialize', { capabilities:{}, workspaceFolders:[folder(a)], initializationOptions:{trustedIncludes:true} })).result.capabilities.workspaceSymbolProvider, true);
  assert.deepEqual(names((await request('workspace/symbol', {query:''})).result), ['alpha']);
  await fs.writeFile(path.join(a,'a.ult'), 'i32 modified();');
  await notify('workspace/didChangeWatchedFiles', {changes:[]});
  assert.deepEqual(names((await request('workspace/symbol', {query:''})).result), ['modified']);
  await notify('workspace/didChangeWorkspaceFolders', {event:{added:[folder(b)],removed:[folder(a)]}});
  assert.deepEqual(names((await request('workspace/symbol', {query:''})).result), ['beta']);
  assert.equal((await request('workspace/symbol', {query:123})).error.code, -32602);
  await request('shutdown'); assert.equal(service.workspace.cache.size, 0);
});

test('real VS Code session searches without active documents and replays unsaved text', {timeout:10000}, async t => {
  const root = await fixture(t), a = path.join(root,'a.ult'); await fs.writeFile(a,'i32 disk();');
  const disposable = () => ({dispose(){}}), context = {subscriptions:[]};
  const workspace = {isTrusted:true, workspaceFolders:[{uri:{scheme:'file',fsPath:root},name:'root'}], textDocuments:[],
    onDidOpenTextDocument:disposable,onDidChangeTextDocument:disposable,onDidCloseTextDocument:disposable,onDidGrantWorkspaceTrust:disposable,onDidChangeWorkspaceFolders:disposable};
  const vscode = {workspace,window:{createOutputChannel:()=>({appendLine(){},dispose(){}})},commands:{registerCommand:disposable}};
  const session = new Session(vscode,context); t.after(()=>session.dispose());
  assert.deepEqual(names((await session.workspaceSymbols('')).result),['disk']);
  workspace.textDocuments.push({languageId:'ultima',uri:{scheme:'file',fsPath:a},version:1,getText:()=> 'i32 unsaved();'});
  assert.deepEqual(names((await session.workspaceSymbols('')).result),['unsaved']);
  await session.dispose();
});

test('workspace provider converts LSP kinds and uses open-only fallback', async () => {
  let provider; const disposable = () => ({dispose(){}});
  class Obj { constructor(...args){this.args=args;} }
  const vscode = { SymbolInformation:Obj, Location:Obj, Range:Obj, Uri:{parse:s=>s}, languages:{registerWorkspaceSymbolProvider:p=>{provider=p;return disposable();}},
    workspace:{textDocuments:[{languageId:'ultima',uri:{scheme:'untitled',toString:()=> 'untitled:main'},version:1,getText:()=> 'i32 local();'}],createFileSystemWatcher:()=>({dispose(){},onDidCreate:disposable,onDidChange:disposable,onDidDelete:disposable})} };
  const session={workspaceSymbols:async()=>({fallback:true})};
  register_workspace(vscode,{subscriptions:[]},session);
  const found=await provider.provideWorkspaceSymbols('loc'); assert.equal(found[0].args[0],'local'); assert.equal(found[0].args[1],11);
  assert.deepEqual(await provider.provideWorkspaceSymbols('loc',{isCancellationRequested:true}),[]);
});
