'use strict';
const fs = require('node:fs/promises');
const { constants } = require('node:fs');
const path = require('node:path');
const { performance } = require('node:perf_hooks');
const { pathToFileURL } = require('node:url');
const { Document, filename } = require('./documents');

const KINDS = Object.fromEntries('File Module Namespace Package Class Method Property Field Constructor Enum Interface Function Variable Constant String Number Boolean Array Object Key Null EnumMember Struct Event Operator TypeParameter'.split(' ').map((v, i) => [v, i + 1]));
const LIMITS = Object.freeze({ files: 4096, entries: 24000, bytes: 32 * 1024 * 1024,
  source: 1024 * 1024, symbols: 60000, results: 250, ms: 2000, ttl: 1000 });
const SKIP = /^(?:\..*|node_modules|build(?:[-_].*)?|cmake-build.*|dist|out|__pycache__)$/i;
const sourceFile = name => /\.h?ult$/i.test(name);
const key = f => process.platform === 'win32' ? path.resolve(f).toLowerCase() : path.resolve(f);
const stamp = st => `${st.dev}:${st.ino}:${st.size}:${st.mtimeMs}:${st.ctimeMs}`;
function rootsFrom(p) {
  const values = Array.isArray(p?.workspaceFolders) ? p.workspaceFolders.map(f => f?.uri) : [p?.rootUri];
  return [...new Set(values.filter(u => typeof u === 'string').map(filename).filter(Boolean).map(f => path.resolve(f)))].slice(0, 32);
}
function entriesFor(doc, cancelled, max = LIMITS.symbols) {
  const a = doc.analysis(cancelled), entries = [];
  if (!a) return entries;
  function visit(s, containerName) {
    if (cancelled() || entries.length >= max) return;
    const add = (name, start, end) => {
      if (name.length > 256 || entries.length >= max) return;
      entries.push({ name, kind: KINDS[s.kind] || 13,
        location: { uri: doc.uri, range: doc.lines.range(start, end) },
        ...(containerName ? { containerName: containerName.slice(0, 256) } : {}) });
    };
    add(s.name, s.selectionStart, s.selectionEnd);
    if (s.alias && s.alias.name !== s.name) add(s.alias.name, s.alias.selectionStart, s.alias.selectionEnd);
    for (const c of s.children) visit(c, containerName ? `${containerName}.${s.name}` : s.name);
  }
  for (const s of a.index.symbols) { if (cancelled() || entries.length >= max) break; visit(s, ''); }
  return entries;
}
function score(s, query) {
  const name = s.name.toLowerCase(), qualified = s.containerName ? `${s.containerName.toLowerCase()}.${name}` : name;
  if (!query) return 0;
  if (name === query || qualified === query) return 0;
  if (name.startsWith(query)) return 1;
  if (qualified.startsWith(query)) return 2;
  if (name.includes(query)) return 3;
  if (qualified.includes(query)) return 4;
  let i = 0;
  for (const c of name) if (c === query[i]) i++;
  return i === query.length ? 5 : -1;
}
function ranked(entries, query, limit = LIMITS.results) {
  query = query.trim().toLowerCase();
  return entries.map(s => ({ s, score: score(s, query) })).filter(x => x.score >= 0)
    .sort((a, b) => a.score - b.score || a.s.name.length - b.s.name.length || a.s.name.localeCompare(b.s.name) ||
      a.s.location.uri.localeCompare(b.s.location.uri) || a.s.location.range.start.line - b.s.location.range.start.line ||
      a.s.location.range.start.character - b.s.location.range.start.character)
    .slice(0, limit).map(x => x.s);
}
async function readFile(file, expected) {
  let handle;
  try {
    handle = await fs.open(file, constants.O_RDONLY | (constants.O_NONBLOCK || 0) | (constants.O_NOFOLLOW || 0));
    const st = await handle.stat();
    if (!st.isFile() || stamp(st) !== stamp(expected)) return null;
    const buffer = Buffer.alloc(st.size + 1);
    let total = 0;
    while (total < buffer.length) {
      const { bytesRead } = await handle.read(buffer, total, buffer.length - total, total);
      if (!bytesRead) break;
      total += bytesRead;
    }
    if (total !== st.size || stamp(await handle.stat()) !== stamp(st)) return null;
    return buffer.subarray(0, total).toString('utf8');
  } catch { return null; }
  finally { if (handle) await handle.close().catch(() => {}); }
}
class WorkspaceIndex {
  constructor(limits = LIMITS) {
    this.limits = limits; this.roots = []; this.cache = new Map(); this.generation = 0;
    this.refreshed = -Infinity; this.refreshing = null;
  }
  configure(roots) { this.roots = roots; this.cache.clear(); this.invalidate(); }
  invalidate() { this.generation++; this.refreshed = -Infinity; this.refreshing = null; }
  async refresh() {
    if (performance.now() - this.refreshed < this.limits.ttl) return;
    if (this.refreshing) return this.refreshing;
    const generation = this.generation, previous = this.cache, next = new Map(), l = this.limits;
    const deadline = performance.now() + l.ms;
    const stopped = () => generation !== this.generation || performance.now() >= deadline;
    const job = (async () => {
      let entries = 0, files = 0, bytes = 0, symbols = 0;
      const seenDirs = new Set(), queue = [...this.roots];
      // Explicit workspace roots may be symlinks; resolve the chosen root once.
      const canonical = [];
      for (const root of queue) { if (stopped()) break; try { canonical.push(await fs.realpath(root)); } catch {} }
      queue.splice(0, queue.length, ...canonical);
      for (let i = 0; i < queue.length && !stopped() && entries < l.entries && files < l.files && bytes < l.bytes && symbols < l.symbols; i++) {
        const dir = queue[i], dk = key(dir);
        if (seenDirs.has(dk)) continue;
        seenDirs.add(dk);
        try {
          // Never descend through discovered symlinks/junctions.
          if (key(await fs.realpath(dir)) !== dk) continue;
          const handle = await fs.opendir(dir);
          for await (const entry of handle) {
            if (stopped() || ++entries > l.entries || files >= l.files || bytes >= l.bytes || symbols >= l.symbols) break;
            if (entry.isSymbolicLink()) continue;
            const file = path.join(dir, entry.name);
            if (entry.isDirectory()) { if (!SKIP.test(entry.name)) queue.push(file); continue; }
            if (!entry.isFile() || !sourceFile(entry.name)) continue;
            const k = key(file);
            if (next.has(k)) continue;
            files++;
            try {
              const st = await fs.lstat(file);
              if (!st.isFile() || st.size > l.source || st.size > l.bytes - bytes) continue;
              bytes += st.size;
              const old = previous.get(k), signature = stamp(st);
              let value = old?.signature === signature && old.complete ? old : null;
              if (!value) {
                const uri = pathToFileURL(file).href;
                if (uri.length > 4096) continue;
                const text = await readFile(file, st);
                if (text === null || stopped()) continue;
                const found = entriesFor(new Document(uri, 0, text), stopped, l.symbols - symbols);
                if (stopped()) break;
                value = { signature, entries: found, complete: found.length < l.symbols - symbols };
              }
              if (value.entries.length > l.symbols - symbols) value = { ...value, entries: value.entries.slice(0, l.symbols - symbols), complete: false };
              symbols += value.entries.length; next.set(k, value);
            } catch { /* inaccessible or changing file */ }
          }
        } catch { /* inaccessible or changing directory */ }
      }
      if (generation === this.generation) { this.cache = next; this.refreshed = performance.now(); }
    })();
    this.refreshing = job;
    try { await job; } finally { if (this.refreshing === job) this.refreshing = null; }
  }
  async search(query, documents, cancelled, trusted) {
    if (cancelled()) return [];
    if (trusted && this.roots.length) await this.refresh();
    if (cancelled()) return [];
    const entries = [], open = new Set();
    const deadline = performance.now() + this.limits.ms;
    const stop = () => cancelled() || performance.now() >= deadline;
    let openBytes = 0, openFiles = 0;
    for (const doc of documents) {
      if (cancelled()) return [];
      if (doc.filename) {
        open.add(key(doc.filename));
        if (trusted && !stop() && openFiles < this.limits.files) { try { open.add(key(await fs.realpath(doc.filename))); } catch {} }
      }
      if (!stop() && doc.uri.length <= 4096 && entries.length < this.limits.symbols &&
          openFiles < this.limits.files && doc.text.length <= this.limits.source && doc.text.length * 2 <= this.limits.bytes - openBytes) {
        openFiles++; openBytes += doc.text.length * 2;
        const found = entriesFor(doc, stop, this.limits.symbols - entries.length);
        if (!stop()) entries.push(...found);
      }
    }
    if (trusted) for (const [k, value] of this.cache) {
      if (cancelled()) return [];
      if (!open.has(k)) entries.push(...value.entries.slice(0, this.limits.symbols - entries.length));
      if (entries.length >= this.limits.symbols) break;
    }
    return cancelled() ? [] : ranked(entries, query, this.limits.results);
  }
}
module.exports = { WorkspaceIndex, rootsFrom, entriesFor, ranked, LIMITS };
