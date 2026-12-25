'use strict';
const { analyze } = require('../assistance');
const { Lines } = require('../server/documents');
const { folding_ranges, selection_ranges, MAX_POSITIONS } = require('../structure');

function register_structure(vscode, context, session) {
  const cache = new WeakMap();
  function local(doc, token, method, positions) {
    const cancelled = () => !!token?.isCancellationRequested;
    if (cancelled()) return [];
    let entry = cache.get(doc);
    if (entry?.version !== doc.version) {
      const text = doc.getText(), a = analyze(text, cancelled);
      if (cancelled() || !a) return [];
      entry = { version: doc.version, a, lines: new Lines(text) }; cache.set(doc, entry);
    }
    return method === 'foldingRange' ? folding_ranges(entry.a, entry.lines, cancelled) : selection_ranges(entry.a, entry.lines, positions, cancelled);
  }
  async function query(doc, token, method, positions) {
    const version = doc.version;
    if (token?.isCancellationRequested) return [];
    const result = await session.feature(method, doc, undefined, token, positions ? { positions } : {});
    if (result.stale || token?.isCancellationRequested || version !== doc.version) return [];
    return result.fallback ? local(doc, token, method, positions) : result.result || [];
  }
  const range = r => new vscode.Range(r.start.line, r.start.character, r.end.line, r.end.character);
  const selection = r => new vscode.SelectionRange(range(r.range), r.parent ? selection(r.parent) : undefined);
  context.subscriptions.push(vscode.languages.registerFoldingRangeProvider('ultima', {
    async provideFoldingRanges(doc, _context, token) {
      const ranges = await query(doc, token, 'foldingRange');
      return ranges.map(r => new vscode.FoldingRange(r.startLine, r.endLine,
        r.kind === 'comment' ? vscode.FoldingRangeKind.Comment : r.kind === 'imports' ? vscode.FoldingRangeKind.Imports : undefined));
    }
  }), vscode.languages.registerSelectionRangeProvider('ultima', {
    async provideSelectionRanges(doc, positions, token) {
      if (positions.length > MAX_POSITIONS) return undefined;
      const result = await query(doc, token, 'selectionRange', positions.map(p => ({ line: p.line, character: p.character })));
      return result.length === positions.length ? result.map(selection) : undefined;
    }
  }));
}
module.exports = { register_structure };
