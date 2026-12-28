'use strict';
// Explicit, offline conformance checks for the core compiler maintainer.
// This is source-repository tooling, not an extension runtime or a sandbox.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const fsp = require('node:fs/promises');
const os = require('node:os');
const path = require('node:path');
const crypto = require('node:crypto');
const { pathToFileURL } = require('node:url');
const { run, response, negotiateCapabilities, overlayInput, PROTOCOL, VERSION } = require('../client/compiler-queries');
const { CompilerSession } = require('../client/compiler-session');
const { target, chooseRelease, assetOf, validateManifest } = require('../toolchain');

async function verifyIde(compiler, { invoke = run, connect = file => new CompilerSession(file) } = {}) {
  compiler = path.resolve(compiler);
  const signal = new AbortController().signal;
  const cap = await invoke(compiler, '--ide-capabilities=json', '', signal);
  const negotiation = negotiateCapabilities(cap);
  assert(negotiation, 'Incompatible IDE protocol, position encoding or overlays');
  const { methods, persistent, delta } = negotiation;
  assert(methods.includes('hover') && methods.includes('definition'), 'Initial IDE milestone requires hover and definition');
  // A compiler must not advertise recognized methods that the editor rejects.
  const { METHODS } = require('../client/compiler-queries');
  for (const method of cap.methods) if (METHODS.has(method)) assert(methods.includes(method), `Inconsistent advertised method: ${method}`);
  assert(cap.sessionOverlays !== 'delta-v1' || delta, 'Delta requires NDJSON transport');
  const dir = await fsp.mkdtemp(path.join(os.tmpdir(), 'ultima ide contract '));
  const files = { main: path.join(dir, 'main.ult'), bridge: path.join(dir, 'bridge.hult'), api: path.join(dir, 'api.hult') };
  const uri = Object.fromEntries(Object.entries(files).map(([key, file]) => [key, pathToFileURL(file).href]));
  const disk = { main: 'i64 main() { return 0; }\n', bridge: 'include "./api.hult";\n', api: 'i64 probe_value();\n' };
  const text = 'include "./bridge.hult";\r\ni64 main() { return probe_value(); }\r\n// ' + 'root '.repeat(256) + '\r\n';
  const prefix = '// ' + 'padding '.repeat(256) + '😀\r\n';
  const header = line => prefix + '\r\n'.repeat(line - 1) + disk.api;
  let id = 0, session;
  const completed = [];
  function request(method, line, version = 1) {
    const documents = [{ uri: uri.main, version: 1, text }];
    if (line !== 0) documents.push({ uri: uri.api, version, text: header(line) });
    return { protocol: PROTOCOL, version: VERSION, id: ++id, method, uri: uri.main,
      position: { line: 1, character: text.split('\r\n')[1].indexOf('probe_value') }, documents };
  }
  function check(req, reply, line) {
    const value = response(req.method, reply, req);
    assert(value, `${req.method}: missing, unavailable or invalid result`);
    if (req.method === 'hover') assert.match(value.contents.value, /probe_value/, 'Hover did not describe the overlaid call');
    else assert(value.some(v => v.uri === uri.api && v.range.start.line === line && v.range.start.character === 4 &&
      v.range.end.line === line && v.range.end.character === 15), `Definition did not select the identifier at expected header line ${line}`);
  }
  try {
    for (const [key, file] of Object.entries(files)) await fsp.writeFile(file, disk[key]);
    for (const [method, line] of [['hover', 1], ['definition', 1], ['definition', 2], ['definition', 0]]) {
      const req = request(method, line);
      check(req, await invoke(compiler, '--ide-query=json', JSON.stringify(req), signal), line);
    }
    completed.push('one-shot hover/definition; unsaved root; transitive overlay; reused version; closed header');
    if (persistent) {
      session = connect(compiler);
      let base = null;
      for (const line of [1, 2, 0]) {
        const req = request('definition', line);
        const input = delta ? overlayInput(req, base) : JSON.stringify(req);
        if (delta && base) assert.equal(JSON.parse(input).overlay.base, base.id, 'Probe failed to construct incremental overlay');
        const reply = await session.request(req.id, input, signal);
        if (delta) assert.equal(reply.overlayRevision, req.id, 'Incorrect overlay acknowledgement');
        check(req, reply, line); base = req;
      }
      completed.push(delta ? 'NDJSON session and acknowledged delta updates/removal' : 'NDJSON full snapshots and overlay removal');
    }
    for (const [key, file] of Object.entries(files)) assert.equal(await fsp.readFile(file, 'utf8'), disk[key], `Compiler wrote source: ${key}`);
    assert.deepEqual((await fsp.readdir(dir)).sort(), Object.values(files).map(f => path.basename(f)).sort(), 'Unexpected artifacts in fixture directory');
    return { status: 'passed-smoke', completed, advertised: methods, notExercised: methods.filter(m => !['hover', 'definition'].includes(m)) };
  } finally { session?.stop(); await fsp.rm(dir, { recursive: true, force: true }); }
}

async function localAsset(directory, asset, limit = 256 * 1024 * 1024, collect = false) {
  assert(/^[A-Za-z0-9][A-Za-z0-9_.-]{0,119}$/.test(asset.name), 'Unsafe asset name');
  assert(asset.size <= limit, `Asset exceeds local limit: ${asset.name}`);
  const file = path.join(directory, asset.name);
  const stat = await fsp.lstat(file);
  assert(stat.isFile() && !stat.isSymbolicLink() && stat.size === asset.size, `Asset missing, unsafe or wrong size: ${asset.name}`);
  const hash = crypto.createHash('sha256'), chunks = [];
  let size = 0;
  for await (const chunk of fs.createReadStream(file)) {
    size += chunk.length;
    assert(size <= asset.size, `Asset grew: ${asset.name}`);
    hash.update(chunk); if (collect) chunks.push(chunk);
  }
  assert(size === asset.size && hash.digest('hex') === asset.sha256, `Asset digest or size mismatch: ${asset.name}`);
  return collect ? Buffer.concat(chunks, size) : undefined;
}
async function verifyRelease(release, t, directory) {
  assert(typeof t === 'string' && target(...t.split('-')) === t, 'Unsupported target');
  const candidate = chooseRelease([release], t);
  assert(candidate, 'Not an installable stable compiler release for this target');
  directory = await fsp.realpath(directory);
  const manifestAsset = assetOf(release, `ultima-toolchain-${t}.json`);
  const manifest = JSON.parse(await localAsset(directory, manifestAsset, 256 * 1024, true));
  const files = validateManifest(manifest, candidate, t);
  for (const asset of files) await localAsset(directory, asset);
  return { status: 'passed-manifest-and-assets', target: t, version: candidate.version, files: files.length,
    note: 'Native executable architecture, runtime layout, linking and SDK compatibility still require platform smoke tests.' };
}
async function main(args) {
  if (args[0] === 'ide' && args.length === 2) return verifyIde(args[1]);
  if (args[0] === 'release' && args.length === 4) {
    const file = args[1], stat = await fsp.stat(file);
    assert(stat.isFile() && stat.size <= 8 * 1024 * 1024, 'Release metadata exceeds limit');
    return verifyRelease(JSON.parse(await fsp.readFile(file, 'utf8')), args[2], args[3]);
  }
  throw new Error('Usage: node test/compiler-contract.js ide <trusted Ultima executable>\n       node test/compiler-contract.js release <GitHub release JSON> <target> <local asset directory>');
}
if (require.main === module) main(process.argv.slice(2)).then(result => console.log(JSON.stringify(result, null, 2)), error => {
  console.error(`Compiler contract check failed: ${error.message}`); process.exitCode = 1;
});
module.exports = { verifyIde, verifyRelease };
