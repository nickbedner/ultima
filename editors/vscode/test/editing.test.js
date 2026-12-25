'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const { closing_indent, register_editing, MAX_PREFIX, MAX_DEPTH } = require('../editing');
const config = require('../language-configuration.json');
const manifest = require('../package.json');

test('aligns leading closing delimiters to the actual opening line, including tabs', () => {
  assert.deepEqual(closing_indent('i32 f() {\n  if (true) {\n    return 1;\n      }', '}'), {length:6,text:'  '});
  assert.deepEqual(closing_indent('\tcall(\r\n\t\t1,\r\n    )', ')'), {length:4,text:'\t'});
  assert.deepEqual(closing_indent('  arr[\n    2\n]', ']'), {length:0,text:'  '});
  assert.equal(closing_indent('  if (true) {\n  }', '}'), null);
  assert.equal(closing_indent('foo(bar[0])', ')'), null);
});
test('ignores brackets in escaped strings, character literals and comments', () => {
  const text = 'i32 f() {\r\n  print("😀 } \\" [");\r\n  char ch = \'}\'; // ) ] }\r\n  }';
  assert.deepEqual(closing_indent(text, '}'), {length:2,text:''});
  assert.equal(closing_indent('f() {\n  // }', '}'), null);
  assert.equal(closing_indent('f() {\n  print("}", 1);\n}', '}'), null);
  assert.equal(closing_indent('f() {\n  "unterminated\n  }', '}'), null);
});
test('refuses malformed, canceled, unmatched or over-budget prefixes', () => {
  for (const text of ['  }','f( {\n  }\n  ]','f() {\n  ]\n  }','f() {\n  } else {\n  )']) assert.equal(closing_indent(text,text.at(-1)), null);
  assert.equal(closing_indent('f() {\n  }', '}', () => true), null);
  assert.equal(closing_indent(' '.repeat(MAX_PREFIX)+'{\n }','}'),null);
  assert.equal(closing_indent('{'.repeat(MAX_DEPTH+1)+'\n }','}'),null);
  assert.equal(closing_indent('f() {\n  }',';'),null);
});
test('on-type provider registers only closing triggers and edits only leading whitespace', () => {
  let provider, reads=0; const context={subscriptions:[]};
  const Range=class {constructor(...args){this.args=args;}};
  const vscode={Range,TextEdit:{replace:(range,text)=>({range:range.args,text})},languages:{registerOnTypeFormattingEditProvider:(selector,p,...triggers)=>{assert.equal(selector,'ultima');assert.deepEqual(triggers,['}',')',']']);provider=p;return {dispose(){}};}}};
  register_editing(vscode,context);assert.equal(context.subscriptions.length,1);
  const pos={line:2,character:5};const text='i32 f() {\r\n  return 0;\r\n    }';
  const doc={version:1,offsetAt:()=>text.length,getText:r=>{reads++;assert.deepEqual(r.args,[0,0,2,5]);return text;}};
  const invoke=(p=pos,ch='}',token={})=>provider.provideOnTypeFormattingEdits(doc,p,ch,{tabSize:4,insertSpaces:false},token);
  assert.deepEqual(invoke(),[{range:[2,0,2,4],text:''}]);
  assert.deepEqual(invoke(pos,'}',{isCancellationRequested:true}),[]);assert.equal(reads,1);
  doc.offsetAt=()=>MAX_PREFIX+1;assert.deepEqual(invoke(),[]);assert.equal(reads,1);
  doc.offsetAt=()=>text.length;doc.getText=()=>{doc.version++;return text;};assert.deepEqual(invoke(),[]);
});
test('language configuration prevents auto-closing in literals and comments', () => {
  assert.deepEqual(config.autoClosingPairs.map(p=>p.open),['{','(','[','"',"'"]);
  for (const pair of config.autoClosingPairs) assert.deepEqual(pair.notIn,['string','comment']);
  assert.equal(config.comments.lineComment,'//');assert.equal(config.comments.blockComment,undefined);
  assert.ok(config.autoCloseBefore.includes(';'));assert.ok(!config.autoCloseBefore.includes('a'));
  assert.deepEqual(manifest.contributes.configurationDefaults['[ultima]'],{'editor.semanticHighlighting.enabled':true,'editor.tabSize':2,'editor.insertSpaces':true,'editor.formatOnType':true,'editor.formatOnPaste':true});
});
test('Enter rules continue nonempty standalone comments and indent after an opener with trailing comment', () => {
  const action=(before,after='')=>config.onEnterRules.find(r=>new RegExp(r.beforeText).test(before)&&(!r.afterText||new RegExp(r.afterText).test(after)))?.action;
  assert.deepEqual(action('  // explanation'),{indent:'none',appendText:'// '});
  assert.deepEqual(action('  /// docs'),{indent:'none',appendText:'/// '});
  for(const text of ['  // ','  /// ','//// banner','i32 x; // trailing','print("// text");','//']) assert.equal(action(text),undefined,text);
  for(const text of ['if (true) { // body','call( // arguments','arr[ // index','if (s == "//") { // body']) assert.deepEqual(action(text),{indent:'indent'},text);
  for(const text of ['print("{ // text");','x; // { // comment','print("{ // text','if (true) {} // body']) assert.equal(action(text),undefined,text);
  assert.equal(action('if (true) { // body','remaining text'),undefined);
});
