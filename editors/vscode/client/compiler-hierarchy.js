'use strict';
const { Lines } = require('../server/documents');
const PREPARE = ['prepareCallHierarchy', 'prepareTypeHierarchy'];
const FOLLOW = ['callHierarchy/incomingCalls', 'callHierarchy/outgoingCalls', 'typeHierarchy/supertypes', 'typeHierarchy/subtypes'];
const METHODS = [...PREPARE, ...FOLLOW];
const callMethod = m => m === PREPARE[0] || m.startsWith('callHierarchy/');
const isPrepare = m => PREPARE.includes(m);
const isFollow = m => FOLLOW.includes(m);
const supported = d => d?.languageId === 'ultima' && d.uri.scheme === 'file';
const only = (o, keys) => !!o && typeof o === 'object' && !Array.isArray(o) && Object.keys(o).every(k => keys.includes(k));
const plain = (s, max) => typeof s === 'string' && s.length <= max && !/[\u0000-\u001f\u007f-\u009f\u061c\u200e\u200f\u2028-\u202e\u2066-\u2069]/u.test(s);
const key = item => JSON.stringify([item.uri, item.selectionRange]);
const includes = (outer, inner, lines) => lines.offset(outer.start) <= lines.offset(inner.start) && lines.offset(inner.end) <= lines.offset(outer.end);

// All returned items must be backed by an exact open source snapshot. Do not
// guess closed-file positions or accept compiler-supplied opaque handles.
function validators(request, { canonicalUri, validRange, cleanRange, identifierAt }) {
  const sources = new Map(request.documents.map(d => [d.uri, d.text]));
  const cache = new Map();
  const linesFor = uri => {
    if (!sources.has(uri)) return undefined;
    if (!cache.has(uri)) cache.set(uri, new Lines(sources.get(uri)));
    return cache.get(uri);
  };
  function range(r, lines) {
    if (!lines || !validRange(r, lines)) return false;
    const start = lines.offset(r.start), end = lines.offset(r.end);
    const splits = i => lines.text.charCodeAt(i-1) >= 0xd800 && lines.text.charCodeAt(i-1) <= 0xdbff &&
      lines.text.charCodeAt(i) >= 0xdc00 && lines.text.charCodeAt(i) <= 0xdfff;
    return start < end && !splits(start) && !splits(end);
  }
  function item(value, method) {
    if (!only(value, ['uri','name','kind','detail','range','selectionRange'])) return undefined;
    const uri = canonicalUri(value.uri), lines = linesFor(uri);
    // LSP one-based SymbolKind: Method/Function, or Class (named alias or
    // typedef)/Enum/Struct. No invented inheritance or anonymous builtins.
    if (!uri || uri !== value.uri || !lines || !(callMethod(method) ? [6,12] : [5,10,23]).includes(value.kind) ||
        !range(value.range, lines) || !range(value.selectionRange, lines) || !includes(value.range, value.selectionRange, lines)) return undefined;
    const id = identifierAt(value.selectionRange, lines);
    if (!id || value.name !== id.name || (value.detail !== undefined && !plain(value.detail, 2048))) return undefined;
    return { uri, name: id.name, kind: value.kind, detail: value.detail ?? '', range: cleanRange(value.range), selectionRange: cleanRange(value.selectionRange) };
  }
  return { item, range, linesFor };
}
function validateHierarchyItem(value, request, helpers) {
  return validators(request, helpers).item(value, request.method);
}
function validateHierarchy(result, request, helpers) {
  const { method } = request;
  if (!METHODS.includes(method) || !Array.isArray(result) || result.length > 128) return undefined;
  const { item, range, linesFor } = validators(request, helpers);
  const anchor = isFollow(method) ? item(request.item, method) : undefined;
  if (isFollow(method) && !anchor) return undefined;
  const edges = method === FOLLOW[0] || method === FOLLOW[1];
  const direction = method === FOLLOW[0] ? 'from' : 'to';
  const seen = new Set(), clean = [];
  let total = 0;
  for (const entry of result) {
    if (edges && !only(entry, [direction,'fromRanges'])) return undefined;
    const target = item(edges ? entry[direction] : entry, method);
    if (!target || seen.has(key(target)) || (!callMethod(method) && anchor && key(target) === key(anchor))) return undefined;
    seen.add(key(target));
    if (!edges) { clean.push(target); continue; }
    // Both incoming and outgoing ranges are relative to the caller, not
    // necessarily the URI of the returned item.
    const caller = direction === 'from' ? target : anchor;
    const lines = linesFor(caller.uri), ranges = entry.fromRanges;
    if (!Array.isArray(ranges) || !ranges.length || ranges.length > 128 || (total += ranges.length) > 512) return undefined;
    let last = -1;
    const fromRanges = [];
    for (const r of ranges) {
      if (!range(r, lines) || !includes(caller.range, r, lines) || lines.offset(r.start) < last) return undefined;
      last = lines.offset(r.end); fromRanges.push(helpers.cleanRange(r));
    }
    clean.push({ [direction]: target, fromRanges });
  }
  return clean;
}

function providers(vscode, session) {
  const bridge = session.compilerQueries;
  // VS Code keeps provider-returned hierarchy items for subsequent requests.
  // Weak keys avoid retaining closed hierarchy views. Keep the original root
  // translation unit, not the file containing a subsequently selected node.
  const anchors = new WeakMap();
  const range = r => new vscode.Range(r.start.line, r.start.character, r.end.line, r.end.character);
  const stale = (state, token) => session.disposed || token?.isCancellationRequested ||
    state.epoch !== session.epoch || state.generation !== bridge.generation || state.doc.version !== state.version ||
    !supported(state.doc) || !vscode.workspace.textDocuments.includes(state.doc) || !bridge.enabled(state.doc);
  function convert(value, state, method) {
    const Item = callMethod(method) ? vscode.CallHierarchyItem : vscode.TypeHierarchyItem;
    const node = new Item(value.kind - 1, value.name, value.detail, vscode.Uri.parse(value.uri, true), range(value.range), range(value.selectionRange));
    anchors.set(node, { state, item: value, call: callMethod(method) });
    return node;
  }
  async function prepare(method, doc, position, token) {
    if (!supported(doc)) return [];
    const state = { doc, version: doc.version, epoch: session.epoch, generation: bridge.generation };
    const invalid = () => stale(state, token);
    if (invalid()) return [];
    const result = await bridge.query(method, doc, position, token, invalid);
    if (invalid() || !Array.isArray(result)) return [];
    return result.map(item => convert(item, state, method));
  }
  async function follow(method, node, token) {
    const record = anchors.get(node);
    if (!record || record.call !== callMethod(method)) return [];
    const { state, item } = record, invalid = () => stale(state, token);
    if (invalid()) return [];
    const result = await bridge.query(method, state.doc, undefined, token, invalid, { item });
    if (invalid() || !Array.isArray(result)) return [];
    return result.map(entry => {
      if (method === FOLLOW[0]) return new vscode.CallHierarchyIncomingCall(convert(entry.from, state, method), entry.fromRanges.map(range));
      if (method === FOLLOW[1]) return new vscode.CallHierarchyOutgoingCall(convert(entry.to, state, method), entry.fromRanges.map(range));
      return convert(entry, state, method);
    });
  }
  return { call: {
    prepareCallHierarchy: (...args) => prepare(PREPARE[0], ...args),
    provideCallHierarchyIncomingCalls: (...args) => follow(FOLLOW[0], ...args),
    provideCallHierarchyOutgoingCalls: (...args) => follow(FOLLOW[1], ...args)
  }, type: {
    prepareTypeHierarchy: (...args) => prepare(PREPARE[1], ...args),
    provideTypeHierarchySupertypes: (...args) => follow(FOLLOW[2], ...args),
    provideTypeHierarchySubtypes: (...args) => follow(FOLLOW[3], ...args)
  } };
}
function register_hierarchy(vscode, context, session) {
  const { call, type } = providers(vscode, session), selector = { language: 'ultima', scheme: 'file' };
  context.subscriptions.push(vscode.languages.registerCallHierarchyProvider(selector, call),
    vscode.languages.registerTypeHierarchyProvider(selector, type));
}
module.exports = { METHODS, isPrepare, isFollow, validateHierarchyItem, validateHierarchy, providers, register_hierarchy };
