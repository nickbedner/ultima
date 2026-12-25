'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs/promises');
const path = require('node:path');
const os = require('node:os');
const { pathToFileURL } = require('node:url');
const { contentChange } = require('../client/session');
const { Document } = require('../server/documents');
const { Service } = require('../server/service');
const { HeaderCache, collect_includes, analyze } = require('../assistance');
const no = () => false;
const uri = 'untitled:performance.ult';

test('coalesced edits round-trip CRLF, surrogate pairs, insertions and deletions', () => {
  const base = '// filler\r\n'.repeat(30);
  const cases = [['a\r\nb','a\rX\nb'], ['a\rb','a\r\nb'], ['a\r\nb','a\nb'], ['a😀b','a😁b'], ['a😀b','aXb'], ['abc','abcc'], ['abc','ab'], ['', 'a'], ['a',''], ['same','same']];
  for (const [a,b] of cases) {
    const old = base+a+base, next = base+b+base;
    const change = contentChange(old,next);
    assert.equal(new Document(uri,1,old).update(2,[change]).text,next);
  }
  // Exhaust all short combinations including arbitrary UTF-16 code units.
  const parts = ['', 'a', '\r', '\n', '\r\n', '😀', '\ud83d', '\ude00'];
  const values = parts.flatMap(a=>parts.map(b=>a+b));
  for (const a of values) for (const b of values) {
    const old=base+a+base, next=base+b+base;
    assert.equal(new Document(uri,1,old).update(2,[contentChange(old,next)]).text,next);
  }
});

test('small edit transmits a bounded delta rather than a large source snapshot', () => {
  const old = '// padding\r\n'.repeat(12000)+'i32 foo();\n';
  const next = old.replace('foo','bar');
  const change = contentChange(old,next);
  assert.ok(change.range); assert.equal(change.text,'bar');
  assert.ok(Buffer.byteLength(JSON.stringify(change)) < 150);
  assert.equal(new Document(uri,1,old).update(2,[change]).text,next);
  assert.deepEqual(contentChange(undefined,'x'),{text:'x'});
  assert.deepEqual(contentChange('a','b'),{text:'b'});
});

test('document edits are sequential and atomic; identical text reuses analysis', () => {
  const d = new Document(uri,1,'i32 foo();\r\ni32 bar();');
  const first = d.analysis(no);
  assert.equal(d.update(2,[{text:d.text}]).analysis(no),first);
  const edits = [{range:{start:{line:0,character:4},end:{line:0,character:7}},text:'longer'}, {range:{start:{line:0,character:10},end:{line:0,character:12}},text:'(i32 n)'}];
  assert.equal(d.update(2,edits).text,'i32 longer(i32 n);\r\ni32 bar();');
  assert.equal(d.update(2,[...edits,{range:{start:{line:0,character:999},end:{line:1,character:0}},text:'oops'}]),null);
  assert.equal(d.update(2,[{range:{start:{line:0,character:0},end:{line:0,character:2}},rangeLength:1,text:'x'}]),null);
  assert.equal(d.text,'i32 foo();\r\ni32 bar();');
});

test('server applies incremental notifications, rejects bad edits, and invalidates header cache', async () => {
  const messages=[], service=new Service(m=>messages.push(m),()=>{});
  const send=(method,params,id)=>service.receive({jsonrpc:'2.0',method,params,...(id===undefined?{}:{id})});
  await send('initialize',{capabilities:{}},1);
  const old='// padding\n'.repeat(20)+'i32 foo();', next=old.replace('foo','bar');
  await send('textDocument/didOpen',{textDocument:{uri,version:1,languageId:'ultima',text:old}});
  await send('textDocument/didChange',{textDocument:{uri,version:2},contentChanges:[contentChange(old,next)]});
  await send('textDocument/documentSymbol',{textDocument:{uri}},2);
  assert.equal(messages.at(-1).result[0].name,'bar');
  await send('textDocument/didChange',{textDocument:{uri,version:3},contentChanges:[{range:{start:{line:999,character:0},end:{line:999,character:0}},text:'bad'}]});
  assert.equal(service.documents.get(uri).version,2);
  const generation=service.headers.generation;
  await send('workspace/didChangeWatchedFiles',{changes:[]});
  assert.equal(service.headers.generation,generation+1);
});

test('header cache reuses unchanged indexes, refreshes changed files, and evicts LRU', async () => {
  const dir=await fs.mkdtemp(path.join(os.tmpdir(),'ultima-header-cache-'));
  try {
    const a=path.join(dir,'a.hult'), b=path.join(dir,'b.hult'), c=path.join(dir,'c.hult');
    for (const [file,name] of [[a,'foo'],[b,'bar'],[c,'baz']]) await fs.writeFile(file,`i32 ${name}();`);
    const cache=new HeaderCache({maxEntries:2,maxBytes:64});
    const first=await cache.read(a,64,no);
    await cache.read(b,64,no); assert.equal(await cache.read(a,64,no),first);
    await cache.read(c,64,no); assert.ok(!cache.entries.has(b));
    await fs.writeFile(a,'i32 changed(i32 x);');
    const changed=await cache.read(a,64,no);
    assert.notEqual(changed,first); assert.equal(changed.index.symbols[0].name,'changed');
    assert.equal(await cache.read(a,1,no),null);
    assert.equal(await cache.read(c,64,()=>true),null);
    await fs.unlink(c); assert.equal(await cache.read(c,64,no),null);
    cache.clear(); assert.equal(cache.entries.size,0); assert.equal(cache.bytes,0);
    const tiny=new HeaderCache({maxEntries:4,maxBytes:10});
    await tiny.read(b,64,no); await tiny.read(a,64,no); assert.equal(tiny.bytes,10); assert.equal(tiny.entries.size,1);
  } finally { await fs.rm(dir,{recursive:true,force:true}); }
});

test('conditional header results never contaminate cached disk or unsaved indexes', async () => {
  const dir=await fs.mkdtemp(path.join(os.tmpdir(),'ultima-header-context-'));
  try {
    const header=path.join(dir,'h.hult'); await fs.writeFile(header,'i32 disk();');
    const cache=new HeaderCache(), filename=path.join(dir,'main.ult');
    const conditional=analyze('@comptime if(true){ include "h.hult"; }');
    const plain=analyze('include "h.hult";');
    const load=(a,documents=[])=>collect_includes({trusted:true,filename,documents},a,no,cache.read);
    assert.match((await load(conditional))[0].symbols[0].detail,/conditional/);
    assert.doesNotMatch((await load(plain))[0].symbols[0].detail,/conditional/);
    const doc=new Document(pathToFileURL(header).href,1,'i32 unsaved();');
    const docs=[{filename:header,document:doc}];
    assert.match((await load(conditional,docs))[0].symbols[0].detail,/conditional/);
    const open=(await load(plain,docs))[0].symbols[0];
    assert.equal(open,doc.analysis(no).index.symbols[0]);
    assert.equal(open.name,'unsaved'); assert.doesNotMatch(open.detail,/conditional/);
    assert.equal((await load(plain))[0].symbols[0].name,'disk');
  } finally { await fs.rm(dir,{recursive:true,force:true}); }
});
