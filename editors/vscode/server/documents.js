'use strict';
const { fileURLToPath } = require('node:url');
const { analyze } = require('../assistance');

function filename(uri) {
  try { return fileURLToPath(uri); } catch { return null; }
}

// LSP positions use UTF-16 code units, as do JS strings. CRLF is one newline.
class Lines {
  constructor(text) {
    this.text = text;
    this.starts = [0];
    this.ends = [];
    const re = /\r\n|\r|\n/g;
    let m;
    while ((m = re.exec(text))) {
      this.ends.push(m.index);
      this.starts.push(re.lastIndex);
    }
    this.ends.push(text.length);
  }
  offset(p) {
    if (!p || !Number.isInteger(p.line) || !Number.isInteger(p.character) || p.line < 0 || p.character < 0) return null;
    if (p.line >= this.starts.length) return this.text.length;
    return Math.min(this.starts[p.line] + p.character, this.ends[p.line]);
  }
  position(offset) {
    offset = Math.max(0, Math.min(offset, this.text.length));
    let lo = 0, hi = this.starts.length;
    while (lo + 1 < hi) {
      const mid = (lo + hi) >>> 1;
      if (this.starts[mid] <= offset) lo = mid; else hi = mid;
    }
    return { line: lo, character: Math.min(offset, this.ends[lo]) - this.starts[lo] };
  }
  range(start, end) { return { start: this.position(start), end: this.position(end) }; }
}

class Document {
  constructor(uri, version, text) {
    this.uri = uri;
    this.filename = filename(uri);
    this.version = version;
    this.text = text;
    this._lines = undefined;
  }
  get lines() { return this._lines ??= new Lines(this.text); }
  getText() { return this.text; }
  update(version, changes) {
    // Changes are sequential, not all relative to the original snapshot.
    // Reject the entire notification if any edit is malformed.
    let text = this.text, lines = this._lines, work = 0;
    for (const change of changes) {
      if (!change || typeof change.text !== 'string') return null;
      if (change.range === undefined) text = change.text;
      else {
        lines ??= new Lines(text);
        const strictOffset = p => {
          const n = lines.offset(p);
          if (n === null || p.line >= lines.starts.length || p.character > lines.ends[p.line] - lines.starts[p.line]) return null;
          return n;
        };
        const start = strictOffset(change.range?.start), end = strictOffset(change.range?.end);
        if (start === null || end === null || end < start ||
            (change.rangeLength !== undefined && change.rangeLength !== end - start)) return null;
        text = text.slice(0, start) + change.text + text.slice(end);
      }
      if (text.length > 8 * 1024 * 1024) return null;
      work += text.length;
      if (work > 64 * 1024 * 1024) return null;
      lines = undefined;
    }
    const next = new Document(this.uri, version, text);
    next._lines = lines;
    if (text === this.text) { next.cached = this.cached; next._lines = this._lines; }
    return next;
  }
  analysis(cancelled) {
    if (cancelled()) return null;
    if (this.cached === undefined) {
      const result = analyze(this.text, cancelled);
      if (!cancelled()) this.cached = result;
      return result;
    }
    return this.cached;
  }
}
module.exports = { Document, Lines, filename };
