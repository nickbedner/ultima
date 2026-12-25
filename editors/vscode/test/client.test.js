'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const { mkdtemp, writeFile, rm } = require('node:fs/promises');
const path = require('node:path');
const os = require('node:os');
const { pathToFileURL } = require('node:url');
const { once } = require('node:events');
const { Connection, Cancelled } = require('../client/connection');
const { Session } = require('../client/session');
const { routeProviders, converters } = require('../client/providers');
function fixture(trusted = true) {
  const hooks = {}, logs = [], context = { subscriptions: [] };
  const on = name => fn => { hooks[name] = fn; return { dispose() {} }; };
  const workspace = { isTrusted: trusted, textDocuments: [], onDidOpenTextDocument: on('open'),
    onDidChangeTextDocument: on('change'), onDidCloseTextDocument: on('close'), onDidGrantWorkspaceTrust: on('trust') };
  const vscode = { workspace, window: { createOutputChannel: () => ({ appendLine: s => logs.push(s), dispose() {} }) },
    commands: { registerCommand: (_, fn) => on('restart')(fn) } };
  const doc = (fsPath, text) => {
    const d = { languageId: 'ultima', uri: { scheme: 'file', fsPath, toString: () => pathToFileURL(fsPath).href }, version: 1, getText: () => text };
    workspace.textDocuments.push(d); hooks.open?.(d); return d;
  };
  const edit = (d, text) => { d.getText = () => text; d.version++; hooks.change?.({ document: d }); };
  const close = d => { workspace.textDocuments.splice(workspace.textDocuments.indexOf(d), 1); hooks.close?.(d); };
  return { vscode, context, workspace, hooks, logs, doc, edit, close };
}
const pos = (text, word) => ({ line: 0, character: text.lastIndexOf(word) });

test('real client synchronizes all seven features, open edits, close and process shutdown', { timeout: 10000 }, async () => {
  const dir = await mkdtemp(path.join(os.tmpdir(), 'ultima client '));
  const h = fixture(); const session = new Session(h.vscode, h.context);
  try {
    const headerPath = path.join(dir, 'header.hult');
    await writeFile(headerPath, 'i32 disk(i32 x);');
    const text = 'include "header.hult"; i64 main(){ fresh(1); }';
    const main = h.doc(path.join(dir, 'main.ult'), text);
    const header = h.doc(headerPath, '/// Fresh result.\n/// @param a Input.\ni32 fresh(i32 a);');
    const request = (method, position) => session.feature(method, main, position);
    const [symbols, links, hover, definition, completion, signature, semantic] = await Promise.all([
      request('documentSymbol'), request('documentLink'), request('hover', pos(text, 'fresh')),
      request('definition', pos(text, 'fresh')), request('completion', pos(text, 'fresh')),
      request('signatureHelp', pos(text, '1)')), request('semanticTokens/full')]);
    assert.equal(symbols.result[0].name, 'main');
    assert.equal(links.result[0].target, pathToFileURL(headerPath).href);
    assert.match(hover.result.contents.value, /i32 fresh\(i32 a\)/);
    assert.equal(definition.result[0].uri, pathToFileURL(headerPath).href);
    assert.ok(completion.result.some(s => s.label === 'fresh'));
    assert.match(hover.result.contents.value, /Fresh result/);
    assert.match(completion.result.find(s=>s.label==='fresh').documentation.value,/Fresh result/);
    assert.equal(signature.result.signatures[0].parameters[0].documentation.value,'Input.');
    assert.equal(signature.result.signatures[0].label, 'i32 fresh(i32 a)');
    const { legend } = require('../semantic');
    const hasFresh = result => { let column=0; for (let i=0; i<result.data.length; i+=5) { column+=result.data[i+1]; if (column===text.indexOf('fresh') && legend.tokenTypes[result.data[i+3]]==='function') return true; } return false; };
    assert.ok(hasFresh(semantic.result));
    h.edit(header, '/// Updated result.\ni32 updated(i32 a);');
    assert.ok(!hasFresh((await request('semanticTokens/full')).result));
    assert.match((await request('completion', pos(text, 'fresh'))).result.find(s => s.label === 'updated').documentation.value,/Updated result/);
    h.close(header);
    assert.ok((await request('completion', pos(text, 'fresh'))).result.some(s => s.label === 'disk'));
    const child = session.connection.child; const closed = once(child, 'close');
    await session.dispose(); assert.equal((await closed)[0], 0);
  } finally { await session.dispose(); await rm(dir, { recursive: true, force: true }); }
});

test('restricted mode does not traverse headers; restart grants access and replays snapshots', { timeout: 10000 }, async () => {
  const h = fixture(false); const dir = await mkdtemp(path.join(os.tmpdir(), 'ultima trust '));
  const session = new Session(h.vscode, h.context);
  try {
    const text = 'include "h.hult"; i64 main(){ secret(); }';
    const main = h.doc(path.join(dir, 'main.ult'), text);
    await writeFile(path.join(dir, 'h.hult'), 'i32 secret();');
    assert.equal((await session.feature('definition', main, pos(text, 'secret'))).result, null);
    const previous = session.connection;
    h.workspace.isTrusted = true; await h.hooks.trust();
    assert.notEqual(session.connection, previous);
    assert.equal((await session.feature('definition', main, pos(text, 'secret'))).result.length, 1);
  } finally { await session.dispose(); await rm(dir, { recursive: true, force: true }); }
});

test('crash causes local fallback, backoff and lazy restart', { timeout: 10000 }, async () => {
  let now = 100;
  const h = fixture(); const session = new Session(h.vscode, h.context, { now: () => now });
  try {
    const main = h.doc(path.resolve('main.ult'), 'i32 fresh();');
    assert.equal((await session.feature('documentSymbol', main)).result[0].name, 'fresh');
    const previous = session.connection; const close = once(previous.child, 'close'); previous.child.kill(); await close;
    assert.deepEqual(await session.feature('documentSymbol', main), { fallback: true });
    now += 1001;
    assert.equal((await session.feature('documentSymbol', main)).result[0].name, 'fresh');
    assert.notEqual(session.connection, previous); assert.ok(h.logs.some(s => s.includes('local providers')));
  } finally { await session.dispose(); }
});

test('cancelled or stale requests never return old results', { timeout: 10000 }, async () => {
  const h = fixture(); const session = new Session(h.vscode, h.context);
  try {
    const main = h.doc(path.resolve('main.ult'), 'i32 fresh();');
    const pending = session.feature('documentSymbol', main); h.edit(main, 'i32 updated();');
    assert.deepEqual(await pending, { stale: true });
    let cancel, disposed = 0;
    const token = { isCancellationRequested: false, onCancellationRequested(fn) { cancel = fn; return { dispose() { disposed++; } }; } };
    const request = session.connection.request('textDocument/documentSymbol', { textDocument: { uri: main.uri.toString() } }, token);
    token.isCancellationRequested = true; cancel(); await assert.rejects(request, Cancelled); assert.equal(disposed, 1);
    assert.equal((await session.feature('documentSymbol', main)).result[0].name, 'updated');
  } finally { await session.dispose(); }
});

test('provider routing converts successful results, falls back only for failures, never cancelled or empty results', async () => {
  let result, calls = 0;
  const session = { feature: async () => result, log() {} };
  const provider = routeProviders({}, session)('definition', { provideDefinition() { calls++; return ['local']; } });
  const doc = { version: 1 }, position = { line: 0, character: 0 };
  result = { result: null }; assert.equal(await provider.provideDefinition(doc, position), undefined);
  result = { stale: true }; assert.equal(await provider.provideDefinition(doc, position), undefined);
  result = { fallback: true }; assert.deepEqual(await provider.provideDefinition(doc, position), ['local']);
  assert.equal(await provider.provideDefinition(doc, position, { isCancellationRequested: true }), undefined);
  assert.equal(calls, 1);
});

test('LSP conversions preserve ranges, enum offsets, edits and untrusted markdown', () => {
  class Range { constructor(...args) { this.args = args; } }
  class MarkdownString { appendMarkdown(value) { this.value = value; } }
  class Obj { constructor(...args) { this.args = args; } }
  const c = converters({ Range, MarkdownString, DocumentSymbol: Obj, CompletionItem: Obj, Hover: Obj });
  const r = { start: { line: 1, character: 2 }, end: { line: 3, character: 4 } };
  assert.equal(c.documentSymbol([{ name: 'x', kind: 23, range: r, selectionRange: r }])[0].args[2], 22);
  const item = c.completion([{ label: 'x', kind: 3, textEdit: { range: r, newText: 'x' } }])[0];
  assert.equal(item.args[1], 2); assert.deepEqual(item.range.args, [1, 2, 3, 4]); assert.equal(item.insertText, 'x');
  const hover = c.hover({ contents: { kind: 'markdown', value: '[bad](command:bad)' }, range: r });
  assert.equal(hover.args[0].isTrusted, undefined); assert.equal(hover.args[0].supportHtml, undefined);
});

test('request timeout terminates the child and clears pending requests', { timeout: 5000 }, async () => {
  const { spawn } = require('node:child_process');
  let failures = 0;
  const c = new Connection({ launch: () => spawn(process.execPath, ['-e', 'setInterval(()=>{}, 1000)'], { stdio: ['pipe', 'pipe', 'pipe'] }), timeout: 75, onFailure: () => failures++ });
  const close = once(c.child, 'close');
  await assert.rejects(c.request('initialize', {}), /timed out/); await close;
  assert.equal(c.pending.size, 0); assert.equal(failures, 1); assert.equal(c.dead, true);
});


test('real client forwards reference options and rename names to the language server', { timeout: 10000 }, async () => {
  const h = fixture(); const session = new Session(h.vscode, h.context);
  try {
    const text = 'i32 f(){ i32 value=1; return value; }';
    const main = h.doc(path.resolve('main.ult'), text);
    const position = pos(text, 'value');
    assert.equal((await session.feature('references',main,position,undefined,{context:{includeDeclaration:false}})).result.length,1);
    assert.equal((await session.feature('references',main,position,undefined,{context:{includeDeclaration:true}})).result.length,2);
    assert.equal((await session.feature('documentHighlight',main,position)).result.length,2);
    assert.equal((await session.feature('prepareRename',main,position)).result.placeholder,'value');
    const edits=(await session.feature('rename',main,position,undefined,{newName:'next'})).result.documentChanges;
    assert.equal(edits[0].textDocument.version,main.version);
    assert.deepEqual(edits[0].edits.map(e=>e.newText),['next','next']);
  } finally { await session.dispose(); }
});

test('real client sends coalesced incremental edits for large buffers', { timeout: 10000 }, async () => {
  const h=fixture(), session=new Session(h.vscode,h.context);
  try {
    const base='// 😀 padding\r\n'.repeat(1000)+'i32 foo();';
    const doc=h.doc(path.resolve('delta.ult'),base);
    assert.equal((await session.feature('documentSymbol',doc)).result[0].name,'foo');
    const sent=[], original=session.connection.notify.bind(session.connection);
    session.connection.notify=(method,params)=>{sent.push({method,params});return original(method,params);};
    h.edit(doc,base.replace('foo','mid'));
    h.edit(doc,base.replace('foo','final_name'));
    assert.equal((await session.feature('documentSymbol',doc)).result[0].name,'final_name');
    const changes=sent.filter(m=>m.method==='textDocument/didChange');
    assert.equal(changes.length,1); assert.equal(changes[0].params.textDocument.version,3);
    assert.ok(changes[0].params.contentChanges[0].range);
    assert.equal(changes[0].params.contentChanges[0].text,'inal_name');
  } finally { await session.dispose(); }
});
