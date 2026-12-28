'use strict';
const {lifetimeFor}=require('./lifetime');

// Managed toolchains are optional and never override explicit paths, source
// builds or PATH. All downloads come from the extension's fixed public repo.
const fs = require('node:fs');
const fsp = require('node:fs/promises');
const path = require('node:path');
const crypto = require('node:crypto');
const { find_compiler } = require('./diagnostics');
const REPO = 'nickbedner/ultima';
const STATE = 'ultima.managedToolchain.v1';
const MAX_FILE = 256 * 1024 * 1024;
const MAX_TOTAL = 1024 * 1024 * 1024;
const SHA = /^[a-f0-9]{64}$/;
const VERSION = /^(0|[1-9]\d{0,8})\.(0|[1-9]\d{0,8})\.(0|[1-9]\d{0,8})$/;
const ID = /^install-[a-f0-9]{32}$/;
function target(platform = process.platform, arch = process.arch) {
  return ['win32', 'linux', 'darwin'].includes(platform) && ['x64', 'arm64'].includes(arch) ? `${platform}-${arch}` : null;
}
function compare(a, b) {
  if (!VERSION.test(a) || !VERSION.test(b)) throw new Error('Invalid compiler version.');
  const x = a.split('.').map(Number), y = b.split('.').map(Number);
  for (let i = 0; i < 3; i++) if (x[i] !== y[i]) return x[i] - y[i];
  return 0;
}
function executables(t) {
  const suffix = t.startsWith('win32-') ? '.exe' : '';
  return [`bin/Ultima${suffix}`, `bin/UltimaBuild${suffix}`];
}
function rootFor(context) {
  const uri = context.globalStorageUri;
  return uri?.scheme === 'file' && path.isAbsolute(uri.fsPath) ? path.join(uri.fsPath, 'toolchains') : null;
}
function selected(context, t = target(), record = context.globalState?.get(STATE)) {
  const root = rootFor(context);
  if (!root || !t || !record || record.target !== t || !ID.test(record.id) || !VERSION.test(record.version)) return null;
  const directory = path.join(root, record.id);
  try {
    const files = executables(t).map(p => path.join(directory, p));
    // Refuse links/reparse destinations that escape the selected directory.
    if (fs.realpathSync(directory) !== path.join(fs.realpathSync(root), record.id)) return null;
    for (const file of files) {
      if (!fs.lstatSync(file).isFile() || fs.realpathSync(file) !== path.join(fs.realpathSync(directory), 'bin', path.basename(file))) return null;
      if (!t.startsWith('win32-')) fs.accessSync(file, fs.constants.X_OK);
    }
    return { ...record, compiler: files[0], builder: files[1] };
  } catch { return null; }
}
function managedCompiler(context) { return selected(context)?.compiler; }
function manifestName(t) { return `ultima-toolchain-${t}.json`; }
function assetOf(release, name) {
  const assets = release.assets?.filter(a => a.name === name) ?? [];
  if (assets.length !== 1) throw new Error(`Missing or ambiguous release asset: ${name}`);
  const a = assets[0];
  if (!Number.isSafeInteger(a.size) || a.size <= 0 || a.size > MAX_FILE || typeof a.digest !== 'string' || !SHA.test(a.digest.slice(7)) || !a.digest.startsWith('sha256:'))
    throw new Error(`Missing or invalid SHA-256 metadata: ${name}`);
  const expected = `https://github.com/${REPO}/releases/download/${release.tag_name}/${name}`;
  if (a.browser_download_url !== expected || a.state !== 'uploaded') throw new Error(`Unexpected release asset URL or state: ${name}`);
  return { name, url: expected, size: a.size, sha256: a.digest.slice(7) };
}
function chooseRelease(releases, t) {
  if (!Array.isArray(releases)) throw new Error('Unexpected GitHub release response.');
  const candidates = releases.flatMap(r => {
    const v = typeof r?.tag_name === 'string' ? r.tag_name.replace(/^(?:ultima-)?v/, '') : '';
    return !r?.draft && !r?.prerelease && /^(?:ultima-)?v/.test(r?.tag_name) && VERSION.test(v) &&
      Array.isArray(r.assets) && r.assets.some(a => a.name === manifestName(t)) ? [{release:r, version:v}] : [];
  });
  return candidates.sort((a,b) => compare(b.version,a.version))[0] ?? null;
}
function safePath(p) {
  return typeof p === 'string' && p.length <= 200 && p.split('/').every(s =>
    /^[A-Za-z0-9_][A-Za-z0-9_.-]{0,79}$/.test(s) && !s.endsWith('.') &&
    !/^(?:con|prn|aux|nul|com[0-9]|lpt[0-9])(?:\.|$)/i.test(s));
}
function validateManifest(value, candidate, t) {
  if (!value || value.schema !== 1 || value.version !== candidate.version || value.target !== t || !Array.isArray(value.files) || !value.files.length || value.files.length > 100)
    throw new Error('Unsupported Ultima toolchain manifest.');
  const paths = new Set(), prefixes = new Map(), assets = new Set();
  let total = 0;
  const files = value.files.map(file => {
    if (!file || !safePath(file.path) || !/^[A-Za-z0-9][A-Za-z0-9_.-]{0,119}$/.test(file.asset) || file.asset === manifestName(t) || typeof file.executable !== 'boolean')
      throw new Error('Unsafe toolchain file entry.');
    const lower = file.path.toLowerCase();
    if (paths.has(lower) || assets.has(file.asset)) throw new Error('Duplicate toolchain file or asset.');
    paths.add(lower); assets.add(file.asset);
    const parts = file.path.split('/');
    for (let i = 1; i <= parts.length; i++) {
      const prefix = parts.slice(0,i).join('/'), key = prefix.toLowerCase();
      if (prefixes.has(key) && prefixes.get(key) !== prefix) throw new Error('Case-conflicting toolchain paths.');
      prefixes.set(key,prefix);
    }
    const asset = assetOf(candidate.release, file.asset);
    if (file.sha256 !== asset.sha256 || file.size !== asset.size) throw new Error('Toolchain manifest and release checksum disagree.');
    total += asset.size;
    if (total > MAX_TOTAL) throw new Error('Toolchain is too large.');
    return { ...asset, path:file.path, executable:file.executable };
  });
  for (const f of files) {
    const parts = f.path.toLowerCase().split('/');
    for (let i = 1; i < parts.length; i++) if (paths.has(parts.slice(0,i).join('/'))) throw new Error('Conflicting toolchain paths.');
  }
  for (const required of executables(t)) if (!files.some(f => f.path === required && f.executable)) throw new Error(`Missing executable: ${required}`);
  return files;
}
function allowedUrl(raw) {
  const u = new URL(raw);
  if (u.protocol !== 'https:' || u.username || u.password || u.port || u.hash) return false;
  return (u.hostname === 'api.github.com' && u.pathname.startsWith(`/repos/${REPO}/releases`)) ||
    (u.hostname === 'github.com' && u.pathname.startsWith(`/${REPO}/releases/download/`)) ||
    ['release-assets.githubusercontent.com','objects.githubusercontent.com','github-releases.githubusercontent.com'].includes(u.hostname);
}
async function download(url, limit, signal, fetcher = fetch) {
  const deadline = AbortSignal.timeout(120000);
  const controller = new AbortController();
  const abort = () => controller.abort();
  deadline.addEventListener('abort', abort, {once:true});
  signal?.addEventListener('abort', abort, {once:true});
  if (signal?.aborted) abort();
  try {
    for (let i = 0; i < 6; i++) {
      if (!allowedUrl(url)) throw new Error('Untrusted toolchain download URL.');
      const response = await fetcher(url, {redirect:'manual', signal:controller.signal, headers:{'User-Agent':'Ultima-VSCode', Accept: new URL(url).hostname === 'api.github.com' ? 'application/vnd.github+json' : 'application/octet-stream'}});
      if ([301,302,303,307,308].includes(response.status)) {
        const next = response.headers.get('location');
        await response.body?.cancel();
        if (!next) throw new Error('Missing download redirect.');
        url = new URL(next,url).href; continue;
      }
      if (response.status !== 200 || !response.body) { await response.body?.cancel(); throw new Error(`GitHub request failed (HTTP ${response.status}).`); }
      const chunks = []; let size = 0;
      for await (const chunk of response.body) {
        size += chunk.length;
        if (size > limit) { controller.abort(); throw new Error('Download exceeds size limit.'); }
        chunks.push(chunk);
      }
      return Buffer.concat(chunks,size);
    }
    throw new Error('Too many GitHub redirects.');
  } finally {
    deadline.removeEventListener('abort',abort); signal?.removeEventListener('abort',abort);
  }
}
function verify(bytes, asset) {
  if (bytes.length !== asset.size || crypto.createHash('sha256').update(bytes).digest('hex') !== asset.sha256) throw new Error(`SHA-256 or size mismatch: ${asset.name}`);
  return bytes;
}
async function latest(t, signal, get = download) {
  const all = [];
  for (let page = 1; page <= 5; page++) {
    const data = JSON.parse(await get(`https://api.github.com/repos/${REPO}/releases?per_page=30&page=${page}`, 8*1024*1024, signal));
    if (!Array.isArray(data)) throw new Error('Unexpected GitHub release response.');
    all.push(...data);
    if (data.length < 30) break;
  }
  return chooseRelease(all,t);
}
async function install(context, candidate, t, signal, get = download, progress = () => {}) {
  const root = rootFor(context);
  if (!root || !t) throw new Error('Managed toolchains require a supported local extension host.');
  const manifest = assetOf(candidate.release, manifestName(t));
  if (manifest.size > 256*1024) throw new Error('Toolchain manifest too large.');
  const files = validateManifest(JSON.parse(verify(await get(manifest.url,manifest.size,signal),manifest)),candidate,t);
  const id = 'install-' + crypto.randomBytes(16).toString('hex');
  const directory = path.join(root,id);
  await fsp.mkdir(root,{recursive:true,mode:0o700});
  await fsp.mkdir(directory,{mode:0o700});
  let committed = false;
  try {
    for (let i = 0; i < files.length; i++) {
      const file = files[i];
      if (signal?.aborted) throw new Error('Installation canceled.');
      progress(`Downloading ${file.path} (${i+1}/${files.length})`);
      const data = verify(await get(file.url,file.size,signal),file);
      const dest = path.join(directory,file.path);
      await fsp.mkdir(path.dirname(dest),{recursive:true,mode:0o700});
      await fsp.writeFile(dest,data,{flag:'wx',mode:file.executable ? 0o755 : 0o644});
    }
    if (signal?.aborted) throw new Error('Installation canceled.');
    // One state update commits the new selection; old installations are kept
    // because another window or an active build might still be using them.
    const record = {id,version:candidate.version,target:t};
    const verified = selected(context,t,record);
    if (!verified) throw new Error('Installed compiler files are not usable.');
    await context.globalState.update(STATE,record);
    committed = true;
    return verified;
  } finally { if (!committed) await fsp.rm(directory,{recursive:true,force:true}); }
}
function register_toolchain(vscode, context, refresh = () => {}) {
  const lifetime=lifetimeFor(context);
  let running = false, offered = false, disposed = false, controller;
  const shutdown=lifetime.token.onCancellationRequested(()=>{disposed=true;controller?.abort();});
  const t = target();
  const trusted = () => !disposed && vscode.workspace.isTrusted === true && rootFor(context) && !(vscode.workspace.workspaceFolders ?? []).some(f => f.uri.scheme !== 'file') && (!active() || ['file','untitled'].includes(active().uri.scheme));
  const active = () => vscode.window.activeTextEditor?.document;
  const existing = () => {
    const d = active();
    const configured = vscode.workspace.getConfiguration('ultima.diagnostics',d?.uri).get('compilerPath','').trim();
    return configured || find_compiler(vscode.workspace.workspaceFolders,context.extensionPath,'',d?.uri.scheme === 'file' ? d.uri.fsPath : '',process.env,managedCompiler(context));
  };
  const check = (manual=true)=>lifetime.track(checkImpl(manual));
  async function checkImpl(manual) {
    if (disposed) return;
    if (!trusted() || !t) { if (manual) vscode.window.showWarningMessage('Managed Ultima requires a trusted local workspace and a supported host.'); return; }
    if (running) return;
    running = true; controller = new AbortController();
    const signal = controller.signal;
    try {
      const candidate = await latest(t,signal);
      if (!trusted()) return;
      if (!candidate) { if (manual) vscode.window.showInformationMessage(`No compatible stable Ultima compiler release is published for ${t}. You can still build from source or configure a compiler path.`); return; }
      const current = selected(context,t);
      if (current && compare(candidate.version,current.version) <= 0) { if (manual) vscode.window.showInformationMessage(`Managed Ultima ${current.version} is up to date.`); return; }
      const action = current ? 'Update' : 'Install';
      const choice = await vscode.window.showInformationMessage(`${action} Ultima ${candidate.version} for ${t} from github.com/${REPO}? Existing configured, local and PATH compilers retain priority.`,{modal:true},action);
      if (choice !== action || !trusted() || signal.aborted) return;
      const installed = await vscode.window.withProgress({location:vscode.ProgressLocation.Notification,title:`${action} Ultima ${candidate.version}`,cancellable:true},async (progress,token) => {
        const cancel = token.onCancellationRequested(() => controller.abort());
        if (token.isCancellationRequested) controller.abort();
        try { return await install(context,candidate,t,signal,download,message => progress.report({message})); }
        finally { cancel.dispose(); }
      });
      if (installed && trusted()) { refresh(); vscode.window.showInformationMessage(`Managed Ultima ${installed.version} installed. Used when no configured, local or PATH compiler is available.`); }
    } catch (error) { if (!signal.aborted && trusted() && manual) vscode.window.showErrorMessage(`Ultima toolchain: ${error.message}`); }
    finally { running = false; controller = undefined; }
  }
  function offer() {
    if (offered || running || !trusted() || !t || active()?.languageId !== 'ultima' || active()?.uri.scheme !== 'file') return;
    if (existing()) return;
    offered = true;
    void vscode.window.showInformationMessage('No Ultima compiler found. Look for a managed compiler release?', 'Find Compiler').then(choice => { if (choice === 'Find Compiler') void check(); });
  }
  context.subscriptions.push(vscode.commands.registerCommand('ultima.installCompiler',() => check()),
    vscode.commands.registerCommand('ultima.checkCompilerUpdates',() => check()),
    vscode.commands.registerCommand('ultima.compilerStatus',() => {
      const current = selected(context,t);
      vscode.window.showInformationMessage(current ? `Managed Ultima ${current.version}: ${current.compiler}` : 'No managed Ultima compiler installed.');
    }),
    vscode.window.onDidChangeActiveTextEditor(offer),{dispose(){shutdown.dispose();disposed = true; controller?.abort();}});
  if (vscode.workspace.onDidGrantWorkspaceTrust) context.subscriptions.push(vscode.workspace.onDidGrantWorkspaceTrust(offer));
  offer();
  if (trusted() && t && selected(context,t) && vscode.workspace.getConfiguration('ultima.toolchain').get('checkForUpdates',false)) void check(false);
}
module.exports = { target, compare, chooseRelease, assetOf, validateManifest, allowedUrl, download, verify, latest, install, selected, managedCompiler, register_toolchain, STATE };
