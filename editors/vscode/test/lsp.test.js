'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs/promises');
const os = require('node:os');
const path = require('node:path');
const { pathToFileURL } = require('node:url');
const { spawn } = require('node:child_process');
const { once } = require('node:events');
const { Decoder, encode, MAX_MESSAGE } = require('../server/transport');
const { Lines } = require('../server/documents');
const { Service } = require('../server/service');

const uri = 'untitled:main.ult';
const rpc = (method, params, id) => ({ jsonrpc: '2.0', method, params, ...(id === undefined ? {} : { id }) });
const pos = (source, offset) => new Lines(source).position(offset);
function harness() {
  const messages = [], exits = [];
  const service = new Service(m => messages.push(m), code => exits.push(code));
  let id = 0;
  const notify = (method, params) => service.receive(rpc(method, params));
  const request = async (method, params) => { const n = ++id; await service.receive(rpc(method, params, n)); return messages.find(m => m.id === n); };
  const open = (uri, text, version = 1) => notify('textDocument/didOpen', { textDocument: { uri, text, version, languageId: 'ultima' } });
  const change = (uri, text, version) => notify('textDocument/didChange', { textDocument: { uri, version }, contentChanges: [{ text }] });
  const initialize = (trusted = false, hierarchical = true) => request('initialize', { capabilities: { textDocument: { documentSymbol: { hierarchicalDocumentSymbolSupport: hierarchical } } }, initializationOptions: { trustedIncludes: trusted } });
  const feature = (method, uri, position) => request('textDocument/' + method, { textDocument: { uri }, position });
  return { service, messages, exits, notify, request, open, change, initialize, feature };
}

test('LSP transport accepts every byte boundary and multiple Unicode frames', () => {
  const messages = [], errors = [];
  const d = new Decoder(m => messages.push(m), () => errors.push(1));
  const input = [{ text: 'x😀\r\n' }, { id: 'two', result: null }];
  const bytes = Buffer.concat(input.map(encode));
  for (const b of bytes) d.push(Buffer.from([b]));
  d.push(bytes);
  assert.deepEqual(messages, [...input, ...input]);
  assert.deepEqual(errors, []);
  d.push(Buffer.concat([Buffer.from('Content-Length: 1\r\n\r\n{'), encode(input[0])]));
  assert.deepEqual(errors, [1]); assert.deepEqual(messages.at(-1), input[0]);
  for (const header of ['Content-Length: 0', 'Content-Length: -1', 'Content-Length: 3\r\ncontent-length: 3', `Content-Length: ${MAX_MESSAGE + 1}`, 'Other: 3'])
    assert.throws(() => new Decoder(() => {}, () => {}).push(Buffer.from(header + '\r\n\r\n')));
  assert.throws(() => new Decoder(() => {}, () => {}).push(Buffer.alloc(9000, 65)));
});

test('line mapping handles UTF-16, CRLF, LF, lone CR and clamping', () => {
  const l = new Lines('a😀b\r\nx\ry\n');
  assert.deepEqual(l.position(3), { line: 0, character: 3 });
  assert.deepEqual(l.position(5), { line: 0, character: 4 });
  assert.equal(l.offset({ line: 0, character: 99 }), 4);
  assert.deepEqual(l.position(6), { line: 1, character: 0 });
  assert.deepEqual(l.position(8), { line: 2, character: 0 });
  assert.deepEqual(l.position(10), { line: 3, character: 0 });
  assert.equal(l.offset({ line: -1, character: 0 }), null);
});

test('server lifecycle, capability negotiation and invalid requests', async () => {
  const h = harness();
  assert.equal((await h.feature('hover', uri, { line: 0, character: 0 })).error.code, -32002);
  const init = (await h.initialize()).result;
  assert.equal(init.capabilities.positionEncoding, 'utf-16');
  assert.equal(init.capabilities.textDocumentSync.change, 2);
  assert.equal(init.capabilities.definitionProvider, true);
  assert.equal((await h.initialize()).error.code, -32600);
  assert.equal((await h.request('unknown', {})).error.code, -32601);
  await h.open(uri, 'i32 f(){}');
  assert.equal((await h.feature('hover', uri, { line: -1, character: 0 })).error.code, -32602);
  assert.equal((await h.request('shutdown')).result, null);
  assert.equal((await h.feature('documentSymbol', uri)).error.code, -32600);
  await h.notify('exit'); assert.deepEqual(h.exits, [0]);
  const bad = harness(); await bad.notify('exit'); assert.deepEqual(bad.exits, [1]);
});

test('document symbols support hierarchical and flat clients with LSP enum values', async () => {
  const code = 'struct Body { i32 x; }\r\ni32 f(i32 a){}';
  const h = harness(); await h.initialize(); await h.open(uri, code);
  const out = (await h.feature('documentSymbol', uri)).result;
  assert.equal(out[0].kind, 23); assert.equal(out[0].children[0].kind, 8);
  assert.equal(out[1].kind, 12); assert.deepEqual(out[1].selectionRange.start, { line: 1, character: 4 });
  const flat = harness(); await flat.initialize(false, false); await flat.open(uri, code);
  const list = (await flat.feature('documentSymbol', uri)).result;
  assert.equal(list[1].containerName, 'Body'); assert.equal(list[1].location.uri, uri);
});

test('completion, signature, hover and definition use unsaved text and correct ranges', async () => {
  const h = harness(); await h.initialize();
  const code = '// 😀\r\ni32 sum(i32 a, i32 b){}\r\ni64 main(){ sum(1, 2); su; }';
  await h.open(uri, code);
  const completion = (await h.feature('completion', uri, pos(code, code.lastIndexOf('su') + 2))).result.find(i => i.label === 'sum');
  assert.equal(completion.kind, 3); assert.equal(completion.textEdit.newText, 'sum');
  assert.equal(completion.textEdit.range.start.character, code.split('\r\n')[2].lastIndexOf('su'));
  const signature = (await h.feature('signatureHelp', uri, pos(code, code.indexOf('2);')))).result;
  assert.equal(signature.activeParameter, 1); assert.equal(signature.signatures[0].label, 'i32 sum(i32 a, i32 b)');
  const call = pos(code, code.lastIndexOf('sum('));
  const hover = (await h.feature('hover', uri, call)).result;
  assert.match(hover.contents.value, /i32 sum\(i32 a, i32 b\)/);
  const definition = (await h.feature('definition', uri, call)).result;
  assert.deepEqual(definition, [{ uri, range: { start: { line: 1, character: 4 }, end: { line: 1, character: 7 } } }]);
  await h.change(uri, 'i32 fresh(){}', 2);
  await h.change(uri, 'i32 stale(){}', 1);
  assert.equal((await h.feature('documentSymbol', uri)).result[0].name, 'fresh');
  await h.notify('textDocument/didClose', { textDocument: { uri } });
  assert.deepEqual((await h.feature('documentSymbol', uri)).result, []);
});

test('trusted includes resolve file URI, unsaved headers and transitive disk headers; restricted default does not', async () => {
  const dir = await fs.mkdtemp(path.join(os.tmpdir(), 'ultima lsp '));
  try {
    const main = pathToFileURL(path.join(dir, 'main.ult')).href;
    const header = pathToFileURL(path.join(dir, 'header file.hult')).href;
    const nestedPath = path.join(dir, 'nested.hult');
    await fs.writeFile(nestedPath, 'i32 nested(i32 x);');
    await fs.writeFile(path.join(dir, 'header file.hult'), 'i32 old();');
    const code = 'include "header file.hult"; i64 main(){ fresh(1); nested(2); }';
    for (const trusted of [false, true]) {
      const h = harness(); await h.initialize(trusted); await h.open(main, code);
      await h.open(header, 'include "nested.hult";\r\ni32 fresh(i32 x);');
      const links = (await h.feature('documentLink', main)).result;
      assert.equal(links[0].target, header);
      const fresh = (await h.feature('definition', main, pos(code, code.indexOf('fresh')))).result;
      const nested = (await h.feature('definition', main, pos(code, code.indexOf('nested')))).result;
      if (trusted) {
        assert.equal(fresh[0].uri, header); assert.deepEqual(fresh[0].range.start, { line: 1, character: 4 });
        assert.equal(nested[0].uri, pathToFileURL(nestedPath).href);
      } else { assert.equal(fresh, null); assert.equal(nested, null); }
    }
  } finally { await fs.rm(dir, { recursive: true, force: true }); }
});

test('cancelled and stale requests cannot return previous document results', async () => {
  const h = harness(); await h.initialize(); await h.open(uri, 'i32 f(){}');
  const params = { textDocument: { uri } };
  const pending = h.service.receive(rpc('textDocument/documentSymbol', params, 'cancel'));
  await h.notify('$/cancelRequest', { id: 'cancel' }); await pending;
  assert.equal(h.messages.find(m => m.id === 'cancel').error.code, -32800);
  const stale = h.service.receive(rpc('textDocument/documentSymbol', params, 'stale'));
  await h.change(uri, 'i32 g(){}', 2); await stale;
  assert.equal(h.messages.find(m => m.id === 'stale').error.code, -32801);
  assert.equal((await h.feature('documentSymbol', uri)).result[0].name, 'g');
});

test('real stdio child process responds to LSP handshake, symbols and shutdown', { timeout: 5000 }, async () => {
  const child = spawn(process.execPath, [path.join(__dirname, '../server/main.js')], { stdio: ['pipe', 'pipe', 'pipe'] });
  const waiters = new Map(); let stderr = '';
  const decoder = new Decoder(m => { const fn = waiters.get(m.id); if (fn) { waiters.delete(m.id); fn(m); } }, () => assert.fail('bad response JSON'));
  child.stdout.on('data', b => decoder.push(b)); child.stderr.on('data', b => { stderr += b; });
  const write = (method, params, id) => child.stdin.write(encode(rpc(method, params, id)));
  const request = (method, params, id) => new Promise(resolve => { waiters.set(id, resolve); write(method, params, id); });
  try {
    assert.equal((await request('initialize', { capabilities: {} }, 1)).result.serverInfo.name, 'Ultima Language Server');
    write('initialized', {});
    write('textDocument/didOpen', { textDocument: { uri, languageId: 'ultima', version: 1, text: '// 😀\ni32 f(){\n  return 1;\n}' } });
    const response = await request('textDocument/documentSymbol', { textDocument: { uri } }, 2);
    assert.equal(response.result[0].name, 'f');
    assert.deepEqual((await request('textDocument/foldingRange', { textDocument: { uri } }, 3)).result, [{ startLine: 1, endLine: 2 }]);
    const selection = await request('textDocument/selectionRange', { textDocument: { uri }, positions: [{ line: 2, character: 9 }] }, 4);
    assert.ok(selection.result[0].parent);
    assert.equal((await request('shutdown', null, 5)).result, null);
    const closed = once(child, 'close'); write('exit'); child.stdin.end();
    const [code] = await closed; assert.equal(code, 0); assert.equal(stderr, '');
  } finally { child.kill(); }
});
