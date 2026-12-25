'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const path = require('node:path');
const os = require('node:os');
const fs = require('node:fs/promises');
const { pathToFileURL } = require('node:url');
const { CompilerQueries, response, run, PROTOCOL, VERSION } = require('../client/compiler-queries');
const { Session } = require('../client/session');
const cap = { protocol: PROTOCOL, version: VERSION, positionEncoding: 'utf-16', overlays: true, methods: ['hover', 'definition'] };
const ok = (request, result) => ({ protocol: PROTOCOL, version: VERSION, id: request.id, status: 'ok', result });
const range = { start: { line: 0, character: 4 }, end: { line: 0, character: 5 } };
const at = { line: 0, character: 4 };
function fixture() {
  let enabled = true, trusted = true, revision = 'one', calls = [], result = (r) => ok(r, { text: 'i32 f()', range }), capability = cap;
  const subscriptions = [], compiler = path.resolve('Ultima');
  const noop = () => ({ dispose() {} });
  const workspace = { get isTrusted() { return trusted; }, textDocuments: [], getConfiguration: () => ({ get: () => enabled }),
    onDidOpenTextDocument: noop, onDidChangeTextDocument: noop, onDidCloseTextDocument: noop, onDidGrantWorkspaceTrust: noop };
  const vscode = { workspace, window: { createOutputChannel: () => ({ appendLine() {}, dispose() {} }) }, commands: { registerCommand: noop } };
  const context = { subscriptions };
  function doc(name, text) {
    const fsPath = path.resolve(name);
    const d = { languageId: 'ultima', uri: { scheme: 'file', fsPath, toString: () => pathToFileURL(fsPath).href }, version: 1, getText: () => text };
    workspace.textDocuments.push(d); return d;
  }
  const bridge = new CompilerQueries(vscode, context, { resolveCompiler: () => compiler, identity: () => revision,
    invoke: async (file, flag, input, signal) => {
      calls.push({ file, flag, input, signal });
      return flag === '--ide-capabilities=json' ? capability : result(JSON.parse(input), signal);
    } });
  return { bridge, doc, calls, vscode, context, enable: v => enabled = v, trust: v => trusted = v, replace: v => revision = v,
    result: v => result = v, capability: v => capability = v };
}

test('native queries negotiate once and include exact unsaved overlays and UTF-16 positions', async () => {
  const h = fixture(), main = h.doc('main.ult', 'i32 f(); // 😀'), header = h.doc('header.hult', 'i32 unsaved();');
  header.version = 7;
  const result = await h.bridge.query('hover', main, at);
  assert.deepEqual(result, { contents: { kind: 'plaintext', value: 'i32 f()' }, range });
  const req = JSON.parse(h.calls[1].input);
  assert.equal(req.position.character, 4); assert.equal(req.documents[1].version, 7);
  assert.equal(req.documents[1].text, 'i32 unsaved();'); assert.equal(req.documents[0].text, main.getText());
  h.result(r => ok(r, [{ uri: header.uri.toString(), range }]));
  assert.deepEqual(await h.bridge.query('definition', main, at), [{ uri: header.uri.toString(), range }]);
  assert.equal(h.calls.filter(c => c.flag === '--ide-capabilities=json').length, 1);
  h.replace('two'); await h.bridge.query('definition', main, at);
  assert.equal(h.calls.filter(c => c.flag === '--ide-capabilities=json').length, 2);
});

test('no compiler process for restricted, disabled, nonlocal or unsupported requests', async () => {
  const h = fixture(), d = h.doc('main.ult', 'i32 f();');
  h.trust(false); assert.equal(await h.bridge.query('hover', d, at), undefined);
  h.trust(true); h.enable(false); assert.equal(await h.bridge.query('hover', d, at), undefined);
  h.enable(true); assert.equal(await h.bridge.query('workspace/symbol', d, at), undefined);
  d.uri.scheme = 'untitled'; assert.equal(await h.bridge.query('hover', d, at), undefined);
  assert.equal(h.calls.length, 0);
});

test('incompatible compilers and unavailable queries fall back; negative probes are cached', async () => {
  const h = fixture(), d = h.doc('main.ult', 'i32 f();');
  h.capability({ ...cap, overlays: false });
  assert.equal(await h.bridge.query('hover', d, at), undefined);
  assert.equal(await h.bridge.query('hover', d, at), undefined); assert.equal(h.calls.length, 1);
  h.bridge.reset(); h.capability(cap); h.result(r => ({ ...ok(r, null), status: 'unavailable' }));
  assert.equal(await h.bridge.query('hover', d, at), undefined);
  h.result(r => ok(r, null)); assert.equal(await h.bridge.query('hover', d, at), null);
  h.result(() => { throw new Error('crash'); }); assert.equal(await h.bridge.query('hover', d, at), undefined);
});

test('malformed and unsafe responses are rejected rather than converted to editor locations', () => {
  const uri = pathToFileURL(path.resolve('main.ult')).href;
  const req = { id: 5, uri, documents: [{ uri, text: 'i32 f();' }] };
  for (const value of [ok(req, { text: 'ok', range: { start: at, end: { line: 0, character: 99 } } }),
    { ...ok(req, { text: 'ok' }), id: 4 }, { ...ok(req, { text: 'ok' }), version: 2 }, ok(req, { text: '' })])
    assert.equal(response('hover', value, req), undefined);
  for (const target of ['https://example.com/main.ult', 'command:evil', 'file:///tmp/data.txt', 'file://remote/main.ult', uri + '#fragment'])
    assert.equal(response('definition', ok(req, [{ uri: target, range }]), req), undefined);
  assert.equal(response('definition', ok(req, [{ uri, range: { start: at, end: { line: 0, character: 1 } } }]), req), undefined);
  assert.deepEqual(response('definition', ok(req, []), req), []);
});

test('cancellation, stale snapshots, reset and bounded concurrency discard native results', async () => {
  const h = fixture(), d = h.doc('main.ult', 'i32 f();');
  await h.bridge.query('hover', d, at);
  let release; const held = new Promise(resolve => { release = resolve; });
  h.result(async r => { await held; return ok(r, { text: 'old' }); });
  let cancel; const token = { isCancellationRequested: false, onCancellationRequested(fn) { cancel = fn; return { dispose() {} }; } };
  let stale = false;
  const a = h.bridge.query('hover', d, at, token), b = h.bridge.query('hover', d, at, undefined, () => stale);
  assert.equal(await h.bridge.query('hover', d, at), undefined);
  token.isCancellationRequested = true; cancel(); stale = true;
  assert.ok(h.calls.at(-2).signal.aborted); release();
  assert.equal(await a, undefined); assert.equal(await b, undefined);
  h.bridge.reset(); h.result(r => ok(r, { text: 'fresh' }));
  assert.equal((await h.bridge.query('hover', d, at)).contents.value, 'fresh');
});

test('oversized snapshots never launch the compiler', async () => {
  const h = fixture(), d = h.doc('main.ult', 'x'.repeat(2 * 1024 * 1024));
  assert.equal(await h.bridge.query('hover', d, at), undefined); assert.equal(h.calls.length, 0);
});

test('VS Code session prefers negotiated native answers and falls back to real LSP', { timeout: 10000 }, async () => {
  const h = fixture(), d = h.doc('main.ult', 'i32 f(); i32 main(){ return f(); }');
  const session = new Session(h.vscode, h.context, { compilerQueries: h.bridge });
  try {
    assert.equal((await session.feature('hover', d, at)).result.contents.kind, 'plaintext');
    assert.equal(session.connection, null);
    h.result(r => ({ ...ok(r, null), status: 'unavailable' }));
    const fallback = await session.feature('hover', d, at);
    assert.match(fallback.result.contents.value, /i32 f\(\)/);
    assert.ok(session.connection);
    h.result(r => ok(r, null)); assert.equal((await session.feature('hover', d, at)).result, null);
  } finally { await session.dispose(); }
});

test('real child process exchanges JSON over stdin and stdout; cancellation terminates it', { skip: process.platform === 'win32', timeout: 6000 }, async () => {
  const dir = await fs.mkdtemp(path.join(os.tmpdir(), 'ultima ide '));
  try {
    const exe = path.join(dir, 'fake compiler');
    await fs.writeFile(exe, '#!/bin/sh\nif [ "$1" = "--wait" ]; then exec sleep 20; fi\ncat\n', { mode: 0o755 });
    assert.deepEqual(await run(exe, '--ide-query=json', '{"id":1}', new AbortController().signal), { id: 1 });
    const controller = new AbortController(); const pending = run(exe, '--wait', '', controller.signal);
    controller.abort(); await assert.rejects(pending);
    await assert.rejects(run(exe, '--wait', '', new AbortController().signal));
  } finally { await fs.rm(dir, { recursive: true, force: true }); }
});

const { legend } = require('../semantic');
const allCap = { ...cap, methods: [...cap.methods, 'completion', 'signatureHelp', 'semanticTokens/full'], semanticTokensLegend: legend };
const candidate = { label: 'foo', kind: 3, detail: 'i32 foo()', sortText: '001', textEdit: { range, newText: 'foo' } };
const signature = { signatures: [{ label: 'i32 foo(i32 x)', parameters: [{ label: [8,13], documentation: '<b>plain</b>' }], activeParameter: 0 }], activeSignature: 0, activeParameter: 0 };
const tokens = { data: [0,0,3,0,4,0,4,1,3,1] };

test('completion, signatures and full tokens negotiate individually; token requests omit position', async () => {
  const h = fixture(), d = h.doc('main.ult', 'i32 f();');
  h.capability(allCap);
  h.result(r => ok(r, { completion: [candidate], signatureHelp: signature, 'semanticTokens/full': tokens }[r.method]));
  assert.deepEqual(await h.bridge.query('completion', d, at), [candidate]);
  const s = await h.bridge.query('signatureHelp', d, at);
  assert.deepEqual(s.signatures[0].parameters[0].documentation, { kind: 'plaintext', value: '<b>plain</b>' });
  assert.deepEqual(s.signatures[0].parameters[0].label, [8,13]);
  assert.deepEqual(await h.bridge.query('semanticTokens/full', d), tokens);
  assert.equal(Object.hasOwn(JSON.parse(h.calls.at(-1).input), 'position'), false);
  assert.equal(h.calls.filter(c => c.flag === '--ide-capabilities=json').length, 1);
  h.result(r => ok(r, null));
  assert.deepEqual(await h.bridge.query('semanticTokens/full', d), { data: [] });
  assert.equal(await h.bridge.query('signatureHelp', d, at), null);
});

test('legacy capability and incompatible legend keep the appropriate methods on LSP', async () => {
  const h = fixture(), d = h.doc('main.ult', 'i32 f();');
  assert.equal(await h.bridge.query('completion', d, at), undefined);
  assert.equal(await h.bridge.query('semanticTokens/full', d), undefined);
  assert.equal(h.calls.length, 1);
  for (const wrong of [undefined, { ...legend, tokenTypes: [...legend.tokenTypes].reverse() }, { ...legend, tokenModifiers: [] }]) {
    h.bridge.reset(); h.capability({ ...allCap, semanticTokensLegend: wrong });
    h.result(r => ok(r, [candidate]));
    assert.deepEqual(await h.bridge.query('completion', d, at), [candidate]);
    const n = h.calls.length;
    assert.equal(await h.bridge.query('semanticTokens/full', d), undefined);
    assert.equal(h.calls.length, n);
  }
});

test('native completion rejects invalid edits and kinds; strips unsupported actions', () => {
  const uri = pathToFileURL(path.resolve('main.ult')).href;
  const req = { id: 1, uri, position: at, documents: [{ uri, text: 'i32 f();\r\ni32 g();' }] };
  const get = r => response('completion', ok(req, r), req);
  assert.deepEqual(get([{ ...candidate, command: { command: 'evil' }, additionalTextEdits: [candidate.textEdit], insertTextFormat: 2 }]), [candidate]);
  assert.deepEqual(get([]), []);
  for (const item of [{ ...candidate, kind: 15 }, { ...candidate, kind: 26 }, { ...candidate, label: 'a\nb' },
    { ...candidate, textEdit: undefined }, { ...candidate, textEdit: { ...candidate.textEdit, newText: 'a\nb' } },
    { ...candidate, textEdit: { ...candidate.textEdit, range: { start: { line: 0, character: 0 }, end: { line: 0, character: 1 } } } },
    { ...candidate, textEdit: { ...candidate.textEdit, range: { start: at, end: { line: 1, character: 1 } } } },
    { ...candidate, textEdit: { ...candidate.textEdit, range: { start: at, end: { line: 0, character: 99 } } } }])
    assert.equal(get([candidate, item]), undefined);
  assert.equal(get(Array(513).fill(candidate)), undefined);
});

test('signature validation rejects invalid parameter spans, docs and active indices', () => {
  const req = { id: 1, uri: 'file:///main.ult', documents: [] };
  const get = r => response('signatureHelp', ok(req, r), req);
  assert.equal(get(signature).activeParameter, 0);
  for (const r of [{ ...signature, activeSignature: 1 }, { ...signature, activeParameter: 1 }, { ...signature, signatures: [] },
    ...[[8,99], [13,8], 'not present', [0,0]].map(label => ({ ...signature, signatures: [{ ...signature.signatures[0], parameters: [{ label }] }] })),
    { ...signature, signatures: [{ ...signature.signatures[0], documentation: { kind: 'markdown', value: 'unsafe' } }] }])
    assert.equal(get(r), undefined);
  assert.equal(get({ signatures: [{ label: 'i32 f()', parameters: [] }], activeSignature: 0, activeParameter: 0 }).activeParameter, 0);
});

test('native token validation rejects out-of-range or overlapping tokens and accepts UTF-16', () => {
  const req = { id: 1, uri: 'file:///main.ult', documents: [{ uri: 'file:///main.ult', text: '// 😀\r\ni32 f();' }] };
  const get = data => response('semanticTokens/full', ok(req, { data }), req);
  assert.deepEqual(get([0,3,2,6,0,1,4,1,3,1]), { data: [0,3,2,6,0,1,4,1,3,1] });
  for (const data of [[0], [0,3,3,6,0], [2,0,1,0,0], [0,0,1,10,0], [0,0,1,0,8], [0,0,3,0,0,0,2,1,0,0], [0,-1,1,0,0], [0,0,1.5,0,0]])
    assert.equal(get(data), undefined);
});

test('new native methods route through Session and malformed responses fall back to actual LSP', { timeout: 10000 }, async () => {
  const h = fixture(), d = h.doc('main.ult', 'i32 f(i32 x); i32 main(){ return f(1); }');
  h.capability(allCap);
  const pos = { line: 0, character: 35 };
  const c = { ...candidate, textEdit: { ...candidate.textEdit, range: { start: pos, end: pos } } };
  h.result(r => ok(r, { completion: [c], signatureHelp: signature, 'semanticTokens/full': tokens }[r.method]));
  const session = new Session(h.vscode, h.context, { compilerQueries: h.bridge });
  try {
    assert.deepEqual((await session.feature('completion', d, pos)).result, [c]);
    assert.equal((await session.feature('signatureHelp', d, pos)).result.signatures[0].label, signature.signatures[0].label);
    assert.deepEqual((await session.feature('semanticTokens/full', d)).result, tokens);
    assert.equal(session.connection, null);
    h.result(r => ok(r, { invalid: true }));
    assert.ok(Array.isArray((await session.feature('completion', d, pos)).result));
    assert.match((await session.feature('signatureHelp', d, pos)).result.signatures[0].label, /i32 f/);
    assert.ok((await session.feature('semanticTokens/full', d)).result.data.length > tokens.data.length);
    assert.ok(session.connection);
    h.result(r => ok(r, []));
    assert.deepEqual((await session.feature('completion', d, pos)).result, []);
  } finally { await session.dispose(); }
});

const refactorCap = { ...allCap, methods: [...allCap.methods, 'references', 'documentHighlight', 'prepareRename', 'rename'] };
const editFor = (d, r = range, newText = 'renamed') => ({ textDocument: { uri: d.uri.toString(), version: d.version }, edits: [{ range: r, newText }] });

test('native references forward declaration preference; highlights and paired rename negotiate', async () => {
  const h = fixture(), main = h.doc('main.ult', 'i32 f();'), header = h.doc('header.hult', 'i32 f();');
  h.capability(refactorCap);
  const locations = [main, header].map(d => ({ uri: d.uri.toString(), range }));
  const plan = { documentChanges: [editFor(main), editFor(header)] };
  h.result(r => ok(r, { references: locations, documentHighlight: [{ range, kind: 2 }], prepareRename: { range, placeholder: 'f' }, rename: plan }[r.method]));
  assert.deepEqual(await h.bridge.query('references', main, at, undefined, undefined, { context: { includeDeclaration: true } }), locations);
  assert.deepEqual(JSON.parse(h.calls.at(-1).input).context, { includeDeclaration: true });
  await h.bridge.query('references', main, at);
  assert.deepEqual(JSON.parse(h.calls.at(-1).input).context, { includeDeclaration: false });
  assert.deepEqual(await h.bridge.query('documentHighlight', main, at), [{ range, kind: 2 }]);
  assert.deepEqual(await h.bridge.query('prepareRename', main, at), { range, placeholder: 'f' });
  assert.deepEqual(await h.bridge.query('rename', main, at, undefined, undefined, { newName: 'renamed' }), plan);
  assert.equal(JSON.parse(h.calls.at(-1).input).newName, 'renamed');
  h.bridge.reset(); h.capability({ ...refactorCap, methods: refactorCap.methods.filter(m => m !== 'rename') });
  assert.equal(await h.bridge.query('prepareRename', main, at), undefined);
});

test('native rename rejects incomplete, unversioned, overlapping, partial and nonlocal edits', () => {
  const h = fixture(), main = h.doc('main.ult', 'i32 f(); i32 ff();'), header = h.doc('header.hult', 'i32 f();');
  const req = { id: 1, uri: main.uri.toString(), position: at, newName: 'renamed', documents: [main, header].map(d => ({ uri: d.uri.toString(), version: d.version, text: d.getText() })) };
  const get = r => response('rename', ok(req, r), req);
  const a = editFor(main), b = editFor(header);
  assert.deepEqual(get({ documentChanges: [a,b] }), { documentChanges: [a,b] });
  const badRange = { start: {line:0, character:13}, end: {line:0, character:14} }; // first half of ff
  for (const bad of [[], [b], [a,a], [a,{...b,textDocument:{...b.textDocument,version:0}}],
      [a,{...b,textDocument:{uri:'file:///closed.ult',version:1}}], [a,{...b,textDocument:{uri:'https://example.com/h.ult',version:1}}],
      [{...a,edits:[...a.edits,...a.edits]}], [{...a,edits:[...a.edits,{range:badRange,newText:'renamed'}]}],
      [a,{kind:'delete',uri:b.textDocument.uri}], [a,{...b,edits:[{range,newText:'other'}]}]])
    assert.equal(get({documentChanges:bad}), undefined, JSON.stringify(bad));
  assert.equal(get({documentChanges:[a],changes:{}}), undefined);
  assert.equal(response('rename',ok(req,{documentChanges:[a]}),{...req,newName:'return'}),undefined);
  assert.equal(response('prepareRename',ok(req,{range,placeholder:'other'}),req),undefined);
  assert.equal(response('prepareRename',ok(req,{range,placeholder:'f'}),{...req,position:{line:0,character:0}}),undefined);
  assert.equal(response('documentHighlight',ok(req,[{range,kind:4}]),req),undefined);
  assert.equal(response('documentHighlight',ok(req,[{range,kind:1},{range,kind:2}]),req),undefined);
});

test('negotiated rename refuses native failures while read-only queries fall back to actual LSP', {timeout:10000}, async () => {
  const h = fixture(), d = h.doc('main.ult','i32 f(){ i32 x=1; return x; }');
  const pos = {line:0,character:d.getText().indexOf('x')};
  const session = new Session(h.vscode,h.context,{compilerQueries:h.bridge});
  try {
    h.capability(refactorCap); h.result(r => ({...ok(r,null),status:'unavailable'}));
    assert.deepEqual(await session.feature('prepareRename',d,pos), {result:null});
    assert.deepEqual(await session.feature('rename',d,pos,undefined,{newName:'renamed'}), {result:null,native:true});
    assert.equal(session.connection,null);
    h.result(() => {throw new Error('crash');});
    assert.equal((await session.feature('rename',d,pos,undefined,{newName:'renamed'})).result,null);
    assert.equal((await session.feature('references',d,pos,undefined,{context:{includeDeclaration:true}})).result.length,2);
    assert.equal((await session.feature('documentHighlight',d,pos)).result.length,2);
    h.bridge.reset(); h.capability(cap);
    assert.equal((await session.feature('rename',d,pos,undefined,{newName:'renamed'})).result.documentChanges[0].edits.length,2);
  } finally {await session.dispose();}
});

test('native workspace edits revalidate live versions, trust, folder and real paths', async () => {
  const { provider } = require('../client/occurrences');
  const dir = await fs.mkdtemp(path.join(os.tmpdir(),'ultima-rename-'));
  try {
    const h = fixture(), folder = path.join(dir,'project'); await fs.mkdir(folder);
    const main = h.doc(path.join(folder,'main.ult'),'i32 f();'), header = h.doc(path.join(folder,'h.hult'),'i32 f();');
    await fs.writeFile(main.uri.fsPath,main.getText()); await fs.writeFile(header.uri.fsPath,header.getText());
    h.vscode.workspace.getWorkspaceFolder = () => ({uri:{fsPath:folder}});
    h.vscode.Range = class { constructor(...a){this.args=a;} };
    h.vscode.WorkspaceEdit = class { constructor(){this.edits=[];} replace(...a){this.edits.push(a);} };
    let result = {documentChanges:[editFor(main),editFor(header)]};
    const p = provider(h.vscode,{feature:async()=>({result,native:true})});
    assert.equal((await p.provideRenameEdits(main,at,'renamed')).edits.length,2);
    header.version++; assert.equal(await p.provideRenameEdits(main,at,'renamed'),undefined); header.version--;
    h.trust(false); assert.equal(await p.provideRenameEdits(main,at,'renamed'),undefined); h.trust(true);
    h.vscode.workspace.textDocuments.pop(); assert.equal(await p.provideRenameEdits(main,at,'renamed'),undefined);
    h.vscode.workspace.textDocuments.push(header);
    const outside = h.doc(path.join(dir,'outside.ult'),'i32 f();'); await fs.writeFile(outside.uri.fsPath,outside.getText());
    result = {documentChanges:[editFor(main),editFor(outside)]};
    assert.equal(await p.provideRenameEdits(main,at,'renamed'),undefined);
    if (process.platform !== 'win32') {
      const alias = h.doc(path.join(folder,'alias.hult'),'i32 f();'); await fs.symlink(outside.uri.fsPath,alias.uri.fsPath);
      result = {documentChanges:[editFor(main),editFor(alias)]};
      assert.equal(await p.provideRenameEdits(main,at,'renamed'),undefined);
    }
  } finally {await fs.rm(dir,{recursive:true,force:true});}
});
