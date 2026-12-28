'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs/promises');
const path = require('node:path');
const os = require('node:os');
const crypto = require('node:crypto');
const { pathToFileURL } = require('node:url');
const { verifyIde, verifyRelease } = require('./compiler-contract');
const { response, negotiateCapabilities, run } = require('../client/compiler-queries');
const { legend, validate_tokens } = require('../semantic');
const cap = { protocol:'ultima.ide', version:1, positionEncoding:'utf-16', overlays:true, methods:['hover','definition'] };
const ok = (req,result) => ({protocol:cap.protocol,version:1,id:req.id,status:'ok',result});
const p = (line,character) => ({line,character});
const range = (line,start,end) => ({start:p(line,start),end:p(line,end)});
function reply(req, docs = req.documents) {
  const main = docs.find(d => d.uri === req.uri);
  assert.match(main.text,/return probe_value/);
  const headerUri = new URL('api.hult', req.uri).href;
  const header = docs.find(d => d.uri === headerUri);
  const line = header ? header.text.split(/\r?\n/).findIndex(s => s.includes('probe_value')) : 0;
  return req.method === 'hover' ? ok(req,{text:'i64 probe_value()'}) : ok(req,[{uri:headerUri,range:range(line,4,15)}]);
}
test('shared capability negotiation requires exact v1 overlays and filters incomplete optional methods', () => {
  assert.equal(negotiateCapabilities({...cap,overlays:false}),null);
  const result = negotiateCapabilities({...cap,methods:['hover','hover','definition','semanticTokens/full','rename','callHierarchy/incomingCalls','future'],sessionOverlays:'delta-v1'});
  assert.deepEqual(result,{methods:['hover','definition'],persistent:false,delta:false});
  const both = negotiateCapabilities({...cap,methods:['prepareRename','rename','semanticTokens/full'],semanticTokensLegend:legend,sessionTransport:'ndjson-v1',sessionOverlays:'delta-v1'});
  assert.deepEqual(both,{methods:['prepareRename','rename','semanticTokens/full'],persistent:true,delta:true});
});
test('one-shot and session conformance probe checks overlay reuse and closure without claiming optional method coverage', async () => {
  let docs = new Map(), base = null, closed = false, deltas = 0;
  const result = await verifyIde('fake',{
    invoke:async (_compiler,flag,input) => flag.includes('capabilities') ? {...cap,methods:[...cap.methods,'diagnostics'],sessionTransport:'ndjson-v1',sessionOverlays:'delta-v1'} : reply(JSON.parse(input)),
    connect:() => ({async request(id,input){
      const req = JSON.parse(input); assert.equal(req.id,id);
      if (req.overlay.base === null) { docs = new Map(req.documents.map(d => [d.uri,d])); }
      else { assert.equal(req.overlay.base,base); deltas++;
        for (const uri of req.overlay.removed) docs.delete(uri);
        for (const d of req.overlay.changed) {
          if (d.splice) { const old = docs.get(d.uri); assert.equal(d.previousVersion,old.version); docs.set(d.uri,{...old,version:d.version,text:old.text.slice(0,d.splice.start)+d.splice.text+old.text.slice(d.splice.end)}); }
          else docs.set(d.uri,d);
        }
      }
      base = id; return {...reply(req,[...docs.values()]),overlayRevision:id};
    },stop(){closed=true;}})
  });
  assert.equal(result.status,'passed-smoke'); assert.equal(deltas,2); assert(closed); assert.deepEqual(result.notExercised,['diagnostics']);
});
test('conformance probe rejects stale header ranges and unavailable responses', async () => {
  for (const broken of [req => ok(req,[{uri:new URL('api.hult',req.uri).href,range:range(0,4,15)}]),req => ({...ok(req,null),status:'unavailable'})]) {
    await assert.rejects(verifyIde('fake',{invoke:async (_c,f,i) => f.includes('capabilities') ? cap : (JSON.parse(i).method === 'hover' ? reply(JSON.parse(i)) : broken(JSON.parse(i)))}),/expected header line|missing, unavailable/);
  }
});
test('native result validators reject UTF-16 surrogate splits in edits, navigation, signatures and semantic tokens', () => {
  const uri=pathToFileURL(path.resolve('main.ult')).href, req={id:1,uri,position:p(0,2),documents:[{uri,text:'a😀b'}]};
  assert.equal(response('hover',ok(req,{text:'bad',range:range(0,1,2)}),req),undefined);
  assert.equal(response('definition',ok(req,[{uri,range:range(0,2,3)}]),req),undefined);
  assert.equal(response('completion',ok(req,[{label:'b',kind:1,textEdit:{range:range(0,1,3),newText:'b'}}]),req),undefined);
  assert.equal(response('signatureHelp',ok(req,{signatures:[{label:'f(😀)',parameters:[{label:[2,3]}]}],activeSignature:0,activeParameter:0}),req),undefined);
  const doc={lineCount:1,lineAt:()=>({text:req.documents[0].text})};
  assert.equal(validate_tokens([0,1,1,0,0],doc),false); assert.equal(validate_tokens([0,2,1,0,0],doc),false); assert.equal(validate_tokens([0,1,2,0,0],doc),true);
  assert.equal(response('hover',ok(req,{text:'ok',range:range(0,1,3)}),req).contents.value,'ok');
});
test('offline release verification uses exact installer metadata rules and checks local bytes', async () => {
  const dir=await fs.mkdtemp(path.join(os.tmpdir(),'ultima contract assets '));
  const t='linux-arm64', version='1.2.3', tag_name='v'+version, assets=[];
  try {
    async function asset(name, text){const b=Buffer.from(text); await fs.writeFile(path.join(dir,name),b); const a={name,size:b.length,digest:'sha256:'+crypto.createHash('sha256').update(b).digest('hex'),state:'uploaded',browser_download_url:`https://github.com/nickbedner/ultima/releases/download/${tag_name}/${name}`};assets.push(a);return a;}
    const files=[];
    for (const name of ['Ultima','UltimaBuild']) {const a=await asset(name,'fixture '+name);files.push({asset:name,path:'bin/'+name,size:a.size,sha256:a.digest.slice(7),executable:true});}
    await asset(`ultima-toolchain-${t}.json`,JSON.stringify({schema:1,version,target:t,files}));
    const release={tag_name,draft:false,prerelease:false,assets};
    assert.equal((await verifyRelease(release,t,dir)).files,2);
    await assert.rejects(verifyRelease({...release,prerelease:true},t,dir),/stable/);
    await fs.writeFile(path.join(dir,'Ultima'),'fixture ultima');
    await assert.rejects(verifyRelease(release,t,dir),/digest or size mismatch/);
    await fs.writeFile(path.join(dir,'Ultima'),'fixture Ultima');
    await fs.rm(path.join(dir,'UltimaBuild'));
    await assert.rejects(verifyRelease(release,t,dir));
  } finally {await fs.rm(dir,{recursive:true,force:true});}
});
test('one-shot transport rejects invalid UTF-8 just like the session transport', {skip:process.platform==='win32'}, async () => {
  const dir=await fs.mkdtemp(path.join(os.tmpdir(),'ultima invalid utf8 '));
  try {const exe=path.join(dir,'compiler');await fs.writeFile(exe,"#!/usr/bin/env node\nprocess.stdout.write(Buffer.from([123,34,120,34,58,34,255,34,125]));\n",{mode:0o755});
    await assert.rejects(run(exe,'--ide-capabilities=json','',new AbortController().signal),/encoded data|UTF-8/i);
  } finally {await fs.rm(dir,{recursive:true,force:true});}
});
