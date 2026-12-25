'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const { analyze } = require('../assistance');
const { Lines } = require('../server/documents');
const { folding_ranges, selection_ranges } = require('../structure');
const { register_structure } = require('../client/structure');
const { Service } = require('../server/service');
const source = [
  'include "a.hult";', 'include "b.hult"; // trailing', '',
  '// a {', '// b }', 'struct Body {', '  i32 x;', '  i32 f(i32 n) {',
  '    if (n) {', '      print("😀 } {");', '      return n;', '    } else {',
  '      return 0;', '    }', '  }', '}', '', '@comptime if (true) {',
  '  i32 g() {', '    return 1;', '  }', '}', 'i32 incomplete() {', '  return 0;'
].join('\r\n');
const lines = new Lines(source), a = analyze(source);
const chain = (r, l=lines) => {const result=[];while(r){result.push(l.text.slice(l.offset(r.range.start),l.offset(r.range.end)));r=r.parent;}return result;};
test('folds balanced structures, comments and includes without folding unclosed groups', () => {
  const f=folding_ranges(a,lines);
  assert.deepEqual(f,[{startLine:0,endLine:1,kind:'imports'},{startLine:3,endLine:4,kind:'comment'},
    {startLine:5,endLine:14},{startLine:7,endLine:13},{startLine:8,endLine:10},{startLine:11,endLine:12},
    {startLine:17,endLine:20},{startLine:18,endLine:19}]);
  assert.deepEqual(folding_ranges(a,lines,()=>true),[]);
});
test('folds multiline expressions, ignores strings and prevents crossing line ranges',()=>{
  const text='i32 f() {\n  call(\n    arr[\n      1\n    ],\n    "{ }"\n  );\n}\n// lone\n// second\n\n// third';
  assert.deepEqual(folding_ranges(analyze(text),new Lines(text)),[
    {startLine:0,endLine:6},{startLine:1,endLine:5},{startLine:2,endLine:3},{startLine:8,endLine:9,kind:'comment'}]);
});
test('selection expands Unicode string, group, declaration and whole document in strict nesting',()=>{
  const p=lines.position(source.indexOf('😀')+2);
  const [r]=selection_ranges(a,lines,[p]);const values=chain(r);
  assert.equal(values[0],'😀 } {');assert.equal(values[1],'"😀 } {"');
  assert.ok(values.some(v=>v.startsWith('i32 f(')));assert.ok(values.some(v=>v.startsWith('struct Body')));assert.equal(values.at(-1),source);
  for(let curr=r;curr.parent;curr=curr.parent){const outer=curr.parent.range,inner=curr.range;
    assert.ok(lines.offset(outer.start)<=lines.offset(inner.start));assert.ok(lines.offset(outer.end)>=lines.offset(inner.end));assert.notDeepEqual(outer,inner);}
});
test('selection handles multiple cursors, comments, empty and incomplete source',()=>{
  const positions=[lines.position(source.indexOf('return n')+7),lines.position(source.indexOf('// b')+3),lines.position(source.length)];
  const results=selection_ranges(a,lines,positions);assert.equal(results.length,3);
  assert.equal(chain(results[0])[0],'n');assert.equal(chain(results[1])[0],' b }');assert.ok(chain(results[2]).some(v=>v.startsWith('i32 incomplete()')));
  const empty=selection_ranges(analyze(''),new Lines(''),[{line:0,character:0}]);assert.deepEqual(empty,[{range:{start:{line:0,character:0},end:{line:0,character:0}}}]);
  assert.deepEqual(selection_ranges(a,lines,[{line:0,character:999}]),[]);
  assert.deepEqual(selection_ranges(a,lines,Array(129).fill(positions[0])),[]);
  assert.deepEqual(selection_ranges(a,lines,positions,()=>true),[]);
});
test('LSP advertises structure, updates unsaved documents and validates positions',async()=>{
  const messages=[];let id=0;const s=new Service(m=>messages.push(m),()=>{});
  const request=async(method,params)=>{const n=++id;await s.receive({jsonrpc:'2.0',method,params,id:n});return messages.find(m=>m.id===n);};
  const notify=(method,params)=>s.receive({jsonrpc:'2.0',method,params});
  const uri='untitled:structure.ult',doc={uri,languageId:'ultima',version:1,text:source};
  const caps=(await request('initialize',{})).result.capabilities;assert.equal(caps.foldingRangeProvider,true);assert.equal(caps.selectionRangeProvider,true);
  await notify('textDocument/didOpen',{textDocument:doc});
  const params={textDocument:{uri}};assert.deepEqual((await request('textDocument/foldingRange',params)).result,folding_ranges(a,lines));
  const positions=[{line:6,character:6},{line:9,character:15}];
  assert.deepEqual((await request('textDocument/selectionRange',{...params,positions})).result,selection_ranges(a,lines,positions));
  assert.equal((await request('textDocument/selectionRange',{...params,positions:[{line:999,character:0}]})).error.code,-32602);
  await notify('textDocument/didChange',{textDocument:{uri,version:2},contentChanges:[{text:'i32 x;'}]});
  assert.deepEqual((await request('textDocument/foldingRange',params)).result,[]);
});
test('VS Code providers route requests, use local fallback and discard stale results',async()=>{
  let folding,selection,mode='fallback',calls=0;const doc={version:1,getText:()=>source};
  const context={subscriptions:[]};const vscode={languages:{registerFoldingRangeProvider:(s,p)=>{assert.equal(s,'ultima');folding=p;return{};},registerSelectionRangeProvider:(s,p)=>{assert.equal(s,'ultima');selection=p;return{};}},
    FoldingRange:class{constructor(start,end,kind){Object.assign(this,{start,end,kind});}},FoldingRangeKind:{Comment:1,Imports:2},Range:class{constructor(...args){this.args=args;}},SelectionRange:class{constructor(range,parent){Object.assign(this,{range,parent});}}};
  const session={async feature(method,d,p,t,extra){calls++;assert.equal(d,doc);assert.equal(p,undefined);if(mode==='stale'){doc.version++;return {result:[]};}if(mode==='server'){assert.deepEqual(extra.positions,[{line:6,character:6}]);return {result:selection_ranges(a,lines,extra.positions)};}return{fallback:true};}};
  register_structure(vscode,context,session);assert.equal(context.subscriptions.length,2);
  assert.equal((await folding.provideFoldingRanges(doc,{},{}))[0].kind,2);
  const p=[{line:6,character:6}];assert.ok((await selection.provideSelectionRanges(doc,p,{}))[0].parent);
  mode='server';assert.ok((await selection.provideSelectionRanges(doc,p,{}))[0].parent);
  mode='stale';assert.deepEqual(await folding.provideFoldingRanges(doc,{},{}),[]);
  assert.equal(await selection.provideSelectionRanges(doc,p,{isCancellationRequested:true}),undefined);assert.equal(calls,4);
});
