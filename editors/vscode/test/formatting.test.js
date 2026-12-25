'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const vm = require('node:vm');
const path = require('node:path');
const source = fs.readFileSync(path.join(__dirname,'../extension.js'),'utf8');
const helpers = vm.runInNewContext(source.slice(0,source.indexOf('function activate(context)'))
  .replace("const vscode = require('vscode');",'')+'\n({format_lines,format_ultima,register_formatting,MAX_FORMAT_SOURCE,MAX_FORMAT_LINE,MAX_FORMAT_DEPTH})');
const {format_lines,format_ultima,register_formatting,MAX_FORMAT_SOURCE,MAX_FORMAT_LINE,MAX_FORMAT_DEPTH} = helpers;
const plain = value=>JSON.parse(JSON.stringify(value));
const range = (sl,sc,el,ec)=>({start:{line:sl,character:sc},end:{line:el,character:ec}});
const apply = (text,edits)=>{const lines=text.split('\n');for(const e of edits)lines[e.line]=e.text;return lines.join('\n');};

test('range formatting derives nested depth from unselected source and excludes end at column zero',()=>{
  const text='i32 f(){\nif(true){\ni32 x=1;\nreturn x+2;\n}\n}';
  const changes = format_lines(text,range(2,0,4,0),{tabSize:4,insertSpaces:true});
  assert.deepEqual(plain(changes),[{line:2,length:8,text:'        i32 x = 1;'},{line:3,length:11,text:'        return x + 2;'}]);
  assert.equal(apply(text,changes),'i32 f(){\nif(true){\n        i32 x = 1;\n        return x + 2;\n}\n}');
});
test('paste preserves code outside selected boundaries and accepts whitespace-only boundaries',()=>{
  const text='f(){\n  i32 a=1; i32 b=2;\n i32 c=3;\n return a+b;  \n}';
  const changes=format_lines(text,range(1,12,3,7),{tabSize:2});
  assert.deepEqual(plain(changes),[{line:2,length:9,text:'  i32 c = 3;'}]);
  assert.deepEqual(plain(format_lines(text,range(2,1,3,12),{tabSize:2})),[
    {line:2,length:9,text:'  i32 c = 3;'},{line:3,length:14,text:'  return a + b;'}]);
  assert.deepEqual(plain(format_lines(text,range(1,3,1,3))),[]);
});
test('full formatting honors tabs, spaces, trailing whitespace and existing operator style',()=>{
  const text='i32 f(){\r\n  i32 x=1;  \r\n \t\r\nreturn x+1;\r\n}\r\n';
  assert.equal(format_ultima(text,'\r\n',{tabSize:8,insertSpaces:false},{spaceAroundOperators:false,trimTrailingWhitespace:false}),
    'i32 f(){\r\n\ti32 x=1;  \r\n \t\r\n\treturn x+1;\r\n}\r\n');
  assert.equal(format_ultima(text,'\r\n',{tabSize:4,insertSpaces:true}),
    'i32 f(){\r\n    i32 x = 1;\r\n\r\n    return x + 1;\r\n}\r\n');
  const formatted=format_ultima(text,'\r\n');assert.equal(format_ultima(formatted,'\r\n'),formatted);
});
test('brace context ignores quoted literals, escaped quotes, characters and comments',()=>{
  const text='f(){\nprint("😀 \\" } { + ="); // }\nchar c=\'}\';\n// {\nreturn 1.25e-3;\n}';
  const formatted=format_ultima(text,'\n');
  assert.equal(formatted,'f(){\n  print("😀 \\" } { + ="); // }\n  char c = \'}\';\n  // {\n  return 1.25e-3;\n}');
  assert.deepEqual(plain(format_lines('f(){\n"broken\nreturn x+2;',null)),[]);
  assert.equal(format_lines('f(){\nx=1;\n"broken',range(1,0,2,0)).length,1);
});
test('formatting refuses malformed ranges, cancellation and over-budget inputs',()=>{
  for (const r of [range(-1,0,0,3),range(0,1,0,0),range(0,0,4,0),range(0,0,0,99)])
    assert.deepEqual(plain(format_lines('x=1;',r)),[]);
  assert.deepEqual(plain(format_lines('x=1;',null,{}, {},()=>true)),[]);
  assert.deepEqual(plain(format_lines('x=1;\n'+' '.repeat(MAX_FORMAT_LINE+1),null)),[]);
  assert.deepEqual(plain(format_lines(' '.repeat(MAX_FORMAT_SOURCE+1),null)),[]);
  assert.deepEqual(plain(format_lines('{'.repeat(MAX_FORMAT_DEPTH+1)+'\nx=1;',null)),[]);
  assert.deepEqual(plain(format_lines('{'.repeat(MAX_FORMAT_DEPTH)+'\n'+'x=1;\n'.repeat(150),null,{tabSize:32})),[]);
});
test('both providers use scoped settings, preserve EOL, and reject stale or canceled edits',()=>{
  let full, partial, reads=0, stale=false;
  const context={subscriptions:[]};
  const text='f(){\r\nx=1;  \r\n}';
  const doc={version:1,uri:'file:///f.ult',lineCount:3,lineAt:()=>({range:{end:{line:2,character:1}}}),offsetAt:()=>text.length,getText:()=>{reads++;if(stale)doc.version++;return text;}};
  const disposable=()=>({dispose(){}});
  const vscode={Range:class{constructor(...args){this.args=args;}},TextEdit:{replace:(range,text)=>({range:range.args,text})},
    workspace:{getConfiguration:(section,uri)=>{assert.equal(section,'ultima.format');assert.equal(uri,doc.uri);return {get:(key)=>key==='spaceAroundOperators'?false:true};}},
    languages:{registerDocumentFormattingEditProvider:(id,p)=>{assert.equal(id,'ultima');full=p;return disposable();},registerDocumentRangeFormattingEditProvider:(id,p)=>{assert.equal(id,'ultima');partial=p;return disposable();}}};
  register_formatting(vscode,context);assert.equal(context.subscriptions.length,2);
  const options={tabSize:8,insertSpaces:false};
  assert.deepEqual(plain(full.provideDocumentFormattingEdits(doc,options,{})),[{range:[1,0,1,6],text:'\tx=1;'}]);
  assert.deepEqual(plain(partial.provideDocumentRangeFormattingEdits(doc,range(1,0,2,0),options,{})),[{range:[1,0,1,6],text:'\tx=1;'}]);
  assert.deepEqual(plain(full.provideDocumentFormattingEdits(doc,options,{isCancellationRequested:true})),[]);assert.equal(reads,2);
  stale=true;assert.deepEqual(plain(full.provideDocumentFormattingEdits(doc,options,{})),[]);
  doc.offsetAt=()=>MAX_FORMAT_SOURCE+1;assert.deepEqual(plain(full.provideDocumentFormattingEdits(doc,options,{})),[]);assert.equal(reads,3);
});
