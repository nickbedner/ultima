'use strict';
const fs = require('node:fs/promises');
const path = require('node:path');
const { fileURLToPath } = require('node:url');
const { performance } = require('node:perf_hooks');
const { resolve_include } = require('./navigation');
const MAX_SOURCE = 1024 * 1024;
const safePart = /^[^\\"\x00-\x1f\x7f:]*$/;
const key = p => process.platform === 'win32' ? p.toLowerCase() : p;
function within(root, target) {
  const rel = path.relative(root, target);
  return rel === '' || (!path.isAbsolute(rel) && rel !== '..' && !rel.startsWith('..' + path.sep));
}
// Match the actual include token, not a comment or a string containing "include".
function include_context(a, offset) {
  if (!a || !Number.isInteger(offset) || offset < 0 || offset > a.source.length) return null;
  const literal = a.trivia.find(t => t.kind === 'string' && t.start < offset && offset <= t.end - (t.closed ? 1 : 0));
  if (!literal || a.source[literal.start] !== '"') return null;
  // Includes are only accepted at file scope or inside compile-time branches.
  let tokens = a.tokens;
  for (let depth = 0; depth <= 64; depth++) {
    const i = tokens.findIndex(t => t.start === literal.start);
    if (i >= 0) {
      if (tokens[i-1]?.text !== 'include' || (i > 1 && ![';', '{'].includes(tokens[i-2].text))) return null;
      const start = literal.start + 1, end = literal.end - (literal.closed ? 1 : 0);
      return { start, end, prefix: a.source.slice(start, offset), raw: a.source.slice(start,end) };
    }
    const j = tokens.findIndex(t => t.text === '{' && t.start < literal.start && t.end >= literal.end);
    if (j < 0) return null;
    const direct = tokens[j-4]?.text === '@' && tokens[j-3]?.text === 'comptime' && tokens[j-2]?.text === 'if' && tokens[j-1]?.text === '(';
    const alternate = tokens[j-1]?.text === 'else' && tokens[j-2]?.text === '{' && tokens[j-6]?.text === '@' && tokens[j-5]?.text === 'comptime' && tokens[j-4]?.text === 'if' && tokens[j-3]?.text === '(';
    if (!direct && !alternate) return null;
    tokens = tokens[j].children;
  }
  return null;
}
async function realRoot(filename, roots) {
  if (!filename || !path.isAbsolute(filename)) return null;
  try {
    const directory = await fs.realpath(path.dirname(filename));
    const candidates = roots.length ? roots.filter(r => within(r, filename)) : [path.dirname(filename)];
    for (const root of candidates.sort((a,b)=>b.length-a.length)) {
      const real = await fs.realpath(root).catch(()=>null);
      if (real && within(real,directory)) return { root: real, directory };
    }
  } catch {}
  return null;
}
async function path_candidates(ctx, filename, roots, trusted, cancelled = () => false) {
  if (!ctx || !trusted || cancelled() || ctx.raw.length > 1024 || !safePart.test(ctx.raw) || ctx.raw.startsWith('/')) return [];
  const base = await realRoot(filename, roots);
  if (!base || cancelled()) return [];
  const slash = ctx.prefix.lastIndexOf('/') + 1, parent = ctx.prefix.slice(0,slash), prefix = ctx.prefix.slice(slash);
  const directory = path.resolve(base.directory, parent);
  if (!within(base.root,directory)) return [];
  const results = []; const deadline = performance.now()+300;
  try {
    if (key(await fs.realpath(directory)) !== key(directory)) return [];
    const handle = await fs.opendir(directory);
    let visited = 0;
    for await (const entry of handle) {
      if (cancelled() || performance.now() > deadline || ++visited > 4096) break;
      if (!safePart.test(entry.name) || entry.name.startsWith('.') || entry.isSymbolicLink() || !entry.name.toLowerCase().startsWith(prefix.toLowerCase())) continue;
      if (!entry.isDirectory() && !(entry.isFile() && /\.hult$/i.test(entry.name))) continue;
      const name = entry.name + (entry.isDirectory() ? '/' : '');
      results.push({ name, kind: entry.isDirectory() ? 'Folder' : 'File', text: parent+name });
    }
  } catch { return []; }
  return cancelled() ? [] : results.sort((a,b)=>a.kind.localeCompare(b.kind)*-1 || a.name.localeCompare(b.name)).slice(0,100);
}
function missing_name(diagnostic, source, start, end) {
  if (diagnostic?.source !== 'Ultima' || typeof diagnostic.message !== 'string') return null;
  const m = /^unknown (identifier|function): ([A-Za-z_][A-Za-z_0-9]*)$/.exec(diagnostic.message.trim());
  if (!m || source.slice(start,end) !== m[2]) return null;
  const before = source.slice(0,start).trimEnd();
  if (/(?:\.|->)$/.test(before)) return null;
  if (/\w/.test(source[start-1] || '') || /\w/.test(source[end] || '')) return null;
  return { name:m[2], functionOnly:m[1]==='function' };
}
function header_decl(a, name, functionOnly) {
  return a?.index.symbols.some(s => (s.name === name || s.alias?.name === name) &&
    (functionOnly ? s.kind === 'Function' : ['Function','Struct','Enum','TypeParameter','Constant','Variable'].includes(s.kind)) &&
    !s.detail.includes('[conditional]') && !/\binternal\b/.test(a.source.slice(s.start,s.selectionStart)));
}
async function header_candidates({a, filename, roots, entries, name, functionOnly, headers, read, cancelled}) {
  const base = await realRoot(filename,roots);
  if (!base || cancelled()) return [];
  if (header_decl(a,name,functionOnly) || headers.some(h=>h.symbols.some(s=>s.name===name || s.alias?.name===name))) return [];
  const canonicalSource = path.join(base.directory,path.basename(filename));
  const seen = new Set([key(path.resolve(filename)),key(canonicalSource),...headers.map(h=>key(path.resolve(h.filename)))]);
  for (const i of a.index.includes) {
    const f = resolve_include(canonicalSource,i.name); if (f) seen.add(key(f));
  }
  const out = []; let checked = 0;
  const deadline = performance.now() + 500;
  for (const e of entries.slice(0,250)) {
    if (cancelled() || out.length >= 8 || checked >= 16 || performance.now() >= deadline) break;
    if (e.name !== name || e.containerName || (functionOnly && e.kind !== 12)) continue;
    let file;
    try { file = fileURLToPath(e.location.uri); } catch { continue; }
    if (!/\.hult$/i.test(file) || seen.has(key(file)) || !within(base.root,file)) continue;
    try { if (key(await fs.realpath(file)) !== key(file)) continue; } catch { continue; }
    seen.add(key(file));
    const relative = path.relative(base.directory,file).split(path.sep).join('/');
    if (!safePart.test(relative) || !relative || relative.length > 1024) continue;
    checked++;
    const candidate = await read(file);
    if (cancelled() || !header_decl(candidate,name,functionOnly)) continue;
    // Do not propose an include that directly includes the source itself.
    if (candidate.index.includes.some(i=>key(resolve_include(file,i.name)||'')===key(canonicalSource))) continue;
    out.push({file,relative});
  }
  return cancelled() ? [] : out;
}
function include_edit(source, relative) {
  const newline = /\r\n|\n|\r/.exec(source)?.[0] || '\n';
  // Insert before the first declaration and any attached documentation.
  return { offset: source.charCodeAt(0)===0xfeff?1:0, text:`include "${relative}";${newline}` };
}
module.exports = { include_context, path_candidates, missing_name, header_decl, header_candidates, include_edit, MAX_SOURCE };
