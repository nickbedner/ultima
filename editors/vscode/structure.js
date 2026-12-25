'use strict';

// Shared syntax-only structure for the LSP and local editor fallback. All
// offsets are UTF-16; never inspect disk files or invoke the compiler.
const MAX_FOLDS = 5000, MAX_POSITIONS = 128, MAX_DEPTH = 64;
const contains = (r, p) => r.start <= p && p <= r.end;

function folding_ranges(a, lines, cancelled = () => false) {
  if (!a || cancelled()) return [];
  const candidates = [];
  const add = (start, end, kind) => {
    if (end > start) candidates.push({ startLine: start, endLine: end, ...(kind ? { kind } : {}) });
  };
  // Keep a closing delimiter on its own line visible. Inline closing
  // delimiters are part of the folded line, as are multiline expressions.
  const stack = [{ tokens: a.tokens, i: 0 }];
  let work = 0;
  while (stack.length) {
    if ((++work & 1023) === 0 && cancelled()) return [];
    const frame = stack.at(-1);
    if (frame.i >= frame.tokens.length) { stack.pop(); continue; }
    const t = frame.tokens[frame.i++];
    if (!t.children) continue;
    if (t.closed) {
      const start = lines.position(t.start).line, close = lines.position(t.end - 1).line;
      const end = /^\s*$/.test(a.source.slice(lines.starts[close], t.end - 1)) ? close - 1 : close;
      add(start, end);
    }
    stack.push({ tokens: t.children, i: 0 });
  }
  // Fold adjacent full-line // comments, or adjacent single-line includes.
  // Never merge across a blank line or across intervening source code.
  function runs(items, kind) {
    let first = -1, last = -1;
    for (const line of items) {
      if (line !== last + 1) { if (first >= 0) add(first, last, kind); first = line; }
      if (first < 0) first = line;
      last = line;
    }
    if (first >= 0) add(first, last, kind);
  }
  const comments = [];
  for (const t of a.trivia) {
    if ((++work & 1023) === 0 && cancelled()) return [];
    if (t.kind !== 'comment') continue;
    const line = lines.position(t.start).line;
    if (/^\s*$/.test(a.source.slice(lines.starts[line], t.start))) comments.push(line);
  }
  runs(comments, 'comment');
  const includes = [];
  for (const t of a.index.includes) {
    if ((++work & 1023) === 0 && cancelled()) return [];
    const line = lines.position(t.start).line;
    if (/^\s*include\s*"$/.test(a.source.slice(lines.starts[line], t.start)) &&
        /^"\s*;\s*(?:\/\/.*)?$/.test(a.source.slice(t.end, lines.ends[line]))) includes.push(line);
  }
  runs([...new Set(includes)].sort((a,b) => a-b), 'imports');
  // Line-only ranges must be nested or disjoint, with one range per start.
  // Prefer the widest range when several groups begin on the same line.
  candidates.sort((a,b) => a.startLine-b.startLine || b.endLine-a.endLine);
  const out = [], parents = [];
  for (const r of candidates) {
    if ((++work & 1023) === 0 && cancelled()) return [];
    while (parents.length && r.startLine > parents.at(-1).endLine) parents.pop();
    const parent = parents.at(-1);
    if (parent && (r.startLine === parent.startLine || r.endLine > parent.endLine)) continue;
    out.push(r); parents.push(r);
    if (out.length >= MAX_FOLDS) break;
  }
  return cancelled() ? [] : out;
}

// Find the containing token/group from sorted sibling offsets, preferring
// the token to the right at a shared boundary. No scan per cursor per token.
function covering(items, p) {
  let lo = 0, hi = items.length;
  while (lo < hi) {
    const mid = (lo + hi) >>> 1;
    if (items[mid].start <= p) lo = mid + 1; else hi = mid;
  }
  const t = items[lo - 1];
  return t && contains(t, p) ? t : undefined;
}
function selection_ranges(a, lines, positions, cancelled = () => false) {
  if (!a || cancelled() || !Array.isArray(positions) || positions.length > MAX_POSITIONS) return [];
  const out = [];
  for (const pos of positions) {
    if (cancelled()) return [];
    const p = lines.offset(pos);
    if (p === null || pos.line >= lines.starts.length || pos.character > lines.ends[pos.line]-lines.starts[pos.line]) return [];
    const candidates = [];
    const add = (start, end) => {
      if (start <= p && p <= end && end > start) candidates.push({ start, end });
    };
    let tokens = a.tokens;
    for (let depth = 0; depth < MAX_DEPTH; depth++) {
      const t = covering(tokens, p);
      if (!t) break;
      add(t.start, t.end);
      if (!t.children) break;
      // Delimiter interior, with a smaller content range when possible.
      const end = t.closed ? t.end - 1 : t.end;
      add(t.start + 1, end);
      if (t.children.length) add(t.children[0].start, t.children.at(-1).end);
      tokens = t.children;
    }
    const trivia = covering(a.trivia, p);
    if (trivia) {
      add(trivia.start, trivia.end);
      const start = trivia.start + (trivia.kind === 'comment' ? 2 : 1);
      add(start, trivia.end - (trivia.kind === 'string' && trivia.closed ? 1 : 0));
    }
    let symbols = a.index.symbols;
    // Multiple fields from a single declaration can overlap. Only add ranges
    // containing this cursor; choose a strictly nested chain below.
    for (let depth = 0; depth < MAX_DEPTH && symbols.length; depth++) {
      let next = [];
      for (const s of symbols) {
        if (cancelled()) return [];
        if (!contains(s, p)) continue;
        add(s.selectionStart, s.selectionEnd); add(s.start, s.end);
        if (s.children.length) next = s.children;
      }
      symbols = next;
    }
    add(lines.starts[pos.line], lines.ends[pos.line]);
    add(0, a.source.length);
    // Smallest to largest; equal ranges and partially overlapping ranges are
    // dropped. LSP requires each parent to fully contain the previous range.
    candidates.sort((a,b) => (a.end-a.start)-(b.end-b.start) || b.start-a.start);
    const chain = [];
    for (const r of candidates) {
      const prev = chain.at(-1);
      if (!prev || (r.start <= prev.start && r.end >= prev.end && (r.start !== prev.start || r.end !== prev.end))) chain.push(r);
    }
    let parent;
    for (let i = chain.length - 1; i >= 0; i--) {
      const r = chain[i]; parent = { range: lines.range(r.start, r.end), ...(parent ? { parent } : {}) };
    }
    out.push(parent || { range: lines.range(p,p) });
  }
  return cancelled() ? [] : out;
}
module.exports = { folding_ranges, selection_ranges, MAX_POSITIONS };
