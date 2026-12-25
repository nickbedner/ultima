'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const { spawn } = require('node:child_process');
const path = require('node:path');
const { CompilerSession, MAX_OUTPUT } = require('../client/compiler-session');
const { CompilerQueries, overlayInput } = require('../client/compiler-queries');
const { pathToFileURL } = require('node:url');
const signal = () => new AbortController().signal;
const envelope = { protocol: 'ultima.ide', version: 1 };
const make = (options = {}) => new CompilerSession('unused', { launch: () => spawn(process.execPath, ['-e', `
  const readline = require('node:readline');
  let count = 0;
  readline.createInterface({input:process.stdin}).on('line', line => {
    const r = JSON.parse(line); count++;
    if (r.mode === 'hang') return;
    if (r.mode === 'exit') return process.exit(3);
    if (r.mode === 'huge') return process.stdout.write('x'.repeat(${MAX_OUTPUT + 1}));
    if (r.mode === 'bad') return process.stdout.write('not json\\n');
    if (r.mode === 'wrong') r.id += 999;
    const data = Buffer.from(JSON.stringify({protocol:'ultima.ide',version:1,id:r.id,status:'ok',result:{count,text:r.text || '😀'}})+'\\n');
    const mid = data.indexOf(Buffer.from('😀')) + 1;
    process.stdout.write(data.subarray(0,mid)); process.stdout.write(data.subarray(mid));
  });`], { stdio: ['pipe','pipe','pipe'], windowsHide: true, env: { ...process.env, ELECTRON_RUN_AS_NODE: '1' } }), ...options });
const req = (s, id, mode, abort = signal()) => s.request(id, JSON.stringify({id, mode}), abort);

test('persistent child exchanges multiple UTF-8 requests on one process', async () => {
  const s = make();
  try {
    const a = await req(s, 1);
    const [b, c] = await Promise.all([req(s, 2), req(s, 3)]);
    assert.deepEqual([a.result.count, b.result.count, c.result.count], [1,2,3]);
    assert.equal(c.result.text, '😀'); assert.equal(s.pending.size, 0);
  } finally { s.stop(); }
});

test('persistent malformed, oversized, wrong-id and exited responses terminate worker', async () => {
  for (const mode of ['huge', 'bad', 'wrong', 'exit']) {
    let failures = 0; const s = make({ onFailure: () => failures++ });
    try { await assert.rejects(req(s, 1, mode)); assert.equal(s.dead, true); assert.equal(failures, 1); }
    finally { s.stop(); }
  }
});

test('session cancellation aborts all pending work; timeout and idle teardown are bounded', async () => {
  const s = make(), c = new AbortController();
  try {
    const both = Promise.allSettled([req(s, 1, 'hang', c.signal), req(s, 2, 'hang')]);
    await assert.rejects(req(s, 3)); c.abort();
    assert.ok((await both).every(r => r.status === 'rejected')); assert.equal(s.dead, true);
  } finally { s.stop(); }
  const t = make({ timeout: 100 });
  try { await assert.rejects(req(t, 1, 'hang'), /timed out/); assert.ok(t.dead); } finally { t.stop(); }
  const idle = make({ idle: 30 });
  try { await new Promise(r => setTimeout(r, 100)); assert.ok(idle.dead); } finally { idle.stop(); }
});

function harness() {
  let version = 'first', now = 100, advertise = 'ndjson-v1', delta, badAck = false, hold, launches = 0, probes = 0, oneShots = 0, fail = false;
  let text = 'i32 f();';
  const workspace = { isTrusted: true, textDocuments: [], getConfiguration: () => ({ get: () => true }) };
  const compiler = path.resolve('Ultima'); const doc = { languageId:'ultima', version:1, uri:{scheme:'file',fsPath:path.resolve('main.ult')}, getText:()=>text };
  workspace.textDocuments.push(doc);
  const sessions = [], snapshots = [];
  const bridge = new CompilerQueries({workspace}, {}, { resolveCompiler:()=>compiler, identity:()=>version, now:()=>now,
    invoke: async (file, flag, input) => {
      if (flag === '--ide-capabilities=json') { probes++; return {...envelope,positionEncoding:'utf-16',overlays:true,methods:['hover'],sessionTransport:advertise,sessionOverlays:delta}; }
      oneShots++; const r = JSON.parse(input); return {...envelope,id:r.id,status:'ok',result:{text:'oneshot'}};
    }, connect: (file, options) => {
      launches++; const session = {dead:false, stop(){ this.dead=true; }, async request(id,input) {
        const r = JSON.parse(input); snapshots.push(r);
        if (hold) await hold;
        if(fail){this.stop(); options.onFailure(new Error('crash')); throw new Error('crash');}
        return {...envelope,id,status:'ok',result:{text:'persistent'}, ...(r.overlay ? {overlayRevision:badAck ? id-1 : id} : {})};
      }}; sessions.push(session); return session;
    } });
  return {bridge,doc,workspace,sessions,snapshots, stats:()=>({launches,probes,oneShots}), edit:t=>{text=t;doc.version++;}, replace:()=>{version='second';}, time:t=>{now=t;}, fail:v=>{fail=v;}, advertise:v=>{advertise=v;}, delta:v=>{delta=v;}, badAck:v=>{badAck=v;}, hold:v=>{hold=v;}};
}
const hover = h => h.bridge.query('hover', h.doc, {line:0,character:4});

test('negotiated persistent worker reuses process and sends complete current overlays', async () => {
  const h = harness();
  try {
    assert.equal((await hover(h)).contents.value, 'persistent');
    h.edit('i32 g();'); const header = {...h.doc,uri:{scheme:'file',fsPath:path.resolve('header.hult')}}; h.workspace.textDocuments.push(header);
    await hover(h); h.workspace.textDocuments.pop(); await hover(h);
    assert.deepEqual(h.stats(),{launches:1,probes:1,oneShots:0});
    assert.equal(h.snapshots[1].documents[0].text,'i32 g();'); assert.equal(h.snapshots[1].documents.length,2); assert.equal(h.snapshots[2].documents.length,1);
    h.replace(); await hover(h); assert.equal(h.sessions[0].dead,true); assert.equal(h.stats().launches,2);
  } finally { h.bridge.reset(); }
  assert.ok(h.sessions.every(s=>s.dead));
});

test('failed persistent transport retries one-shot and cools down; older compiler never starts a worker', async () => {
  const h = harness();
  try {
    h.fail(true); assert.equal((await hover(h)).contents.value,'oneshot');
    h.fail(false); assert.equal((await hover(h)).contents.value,'oneshot'); assert.equal(h.stats().launches,1);
    h.time(31000); assert.equal((await hover(h)).contents.value,'persistent'); assert.equal(h.stats().launches,2);
    h.bridge.reset(); h.advertise('unknown'); assert.equal((await hover(h)).contents.value,'oneshot'); assert.equal(h.stats().launches,2);
  } finally { h.bridge.reset(); }
});

const large = 'i32 f();\r\n' + '/* ' + 'x'.repeat(2000) + '😀 */';
function reconstructed(base, wire) {
  if (wire.overlay.base === null) return wire.documents;
  assert.equal(wire.overlay.base, base.id);
  const docs = new Map(base.documents.map(d => [d.uri, d]));
  for (const uri of wire.overlay.removed) assert.ok(docs.delete(uri));
  for (const d of wire.overlay.changed) {
    if (d.splice) {
      const old = docs.get(d.uri); assert.equal(old.version, d.previousVersion);
      const {start,end,text} = d.splice;
      docs.set(d.uri,{uri:d.uri,version:d.version,text:old.text.slice(0,start)+text+old.text.slice(end)});
    } else docs.set(d.uri,d);
  }
  return [...docs.values()];
}
test('overlay delta reconstructs Unicode, CRLF, version-only edits and reopened documents', () => {
  const uri = 'file:///main.ult', header = 'file:///header.hult';
  const make = (id, text, version, extra=[]) => ({...envelope,id,method:'hover',uri,documents:[{uri,version,text},...extra]});
  let base = make(1, large, 8, [{uri:header,version:1,text:'i32 h();'}]);
  for (const next of [make(2,large.replace('😀','😁'),8),make(3,large.replace('😀','😁'),9),
    make(4,large.replace('\r\n','\n'),1,[{uri:header,version:1,text:'i32 g();'}])]) {
    const wire = JSON.parse(overlayInput(next,base));
    assert.deepEqual(reconstructed(base,wire),next.documents);
    if (wire.overlay.base !== null) assert.ok(JSON.stringify(wire).length < JSON.stringify(next).length);
    base = next;
  }
  const reset = JSON.parse(overlayInput(make(5,'x',1),base));
  assert.equal(reset.overlay.base,null);
});

test('negotiated deltas advance only on matching acknowledgements and reset after failure', async () => {
  const h = harness(); h.delta('delta-v1'); h.edit(large);
  try {
    await hover(h); h.edit(large.replace('😀','😁')); await hover(h); await hover(h);
    const [first, second, third] = h.snapshots;
    assert.equal(first.overlay.base,null); assert.equal(second.overlay.base,first.id);
    assert.deepEqual(reconstructed(first,second),[{...first.documents[0],version:3,text:large.replace('😀','😁')}]);
    assert.equal(third.overlay.base,second.id); assert.deepEqual(third.overlay.changed,[]);
    h.badAck(true); assert.equal((await hover(h)).contents.value,'oneshot'); assert.ok(h.sessions[0].dead);
    h.badAck(false); h.time(31000); await hover(h);
    assert.equal(h.snapshots.at(-1).overlay.base,null);
  } finally { h.bridge.reset(); }
});

test('concurrent query uses one-shot without advancing acknowledged delta base', async () => {
  const h = harness(); h.delta('delta-v1'); h.edit(large);
  try {
    await hover(h);
    let release; h.hold(new Promise(r=>{release=r;}));
    const a = hover(h); const b = hover(h);
    assert.equal((await b).contents.value,'oneshot'); release(); await a; h.hold(null);
    await hover(h);
    assert.equal(h.snapshots.length,3);
    assert.equal(h.snapshots[2].overlay.base,h.snapshots[1].id);
  } finally { h.bridge.reset(); }
});

test('unrecognized overlay capability preserves full snapshot transport', async () => {
  const h = harness(); h.delta('unknown'); h.edit(large);
  try { await hover(h); await hover(h); assert.ok(h.snapshots.every(r=>r.documents && !r.overlay)); }
  finally { h.bridge.reset(); }
});

test('closed overlays are removed and reopened overlays are supplied again', async () => {
  const h = harness(); h.delta('delta-v1'); h.edit(large);
  const header = {...h.doc,uri:{scheme:'file',fsPath:path.resolve('header.hult')}};
  h.workspace.textDocuments.push(header);
  try {
    await hover(h); h.workspace.textDocuments.pop(); await hover(h);
    assert.deepEqual(h.snapshots[1].overlay.removed,[pathToFileURL(header.uri.fsPath).href]);
    h.workspace.textDocuments.push(header); await hover(h);
    // A large newly-opened header may be cheaper as a full snapshot.
    const wire = h.snapshots[2];
    assert.ok((wire.documents || wire.overlay.changed).some(d=>d.uri===pathToFileURL(header.uri.fsPath).href && d.text===large));
  } finally { h.bridge.reset(); }
});
