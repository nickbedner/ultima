'use strict';
const test=require('node:test');
const assert=require('node:assert/strict');
const {repeated_includes,register_include_organization}=require('../client/include-organization');
const {Lines}=require('../server/documents');
const remove=(s,edits)=>edits.slice().reverse().reduce((v,e)=>v.slice(0,e.start)+v.slice(e.end),s);
test('include cleanup preserves original ordering, first occurrences, comments and CRLF',()=>{
  const s='// 😀 header\r\ninclude "b.hult";\r\ninclude "a.hult";\r\n// comment\r\n  include "b.hult";  \r\ninclude "a.hult";\r\ni32 x;\r\n';
  const edits=repeated_includes(s);
  assert.deepEqual(edits.map(e=>e.name),['b.hult','a.hult']);
  const result=remove(s,edits);
  assert.equal(result,'// 😀 header\r\ninclude "b.hult";\r\ninclude "a.hult";\r\n// comment\r\ni32 x;\r\n');
  assert.deepEqual(repeated_includes(result),[]);
});
test('no cleanup for conditional, late, alternate path, escaped or commented directives',()=>{
  for(const s of [
    'include "a.hult";\n@comptime if (true) { include "a.hult"; }\ninclude "a.hult";',
    'include "a.hult";\ni32 x;\ninclude "a.hult";',
    'include "a.hult";\ninclude "./a.hult";',
    'include "a.hult";\ninclude "a.hult"; // keep me\ninclude "a.hult";',
    'include "a.hult"; include "a.hult";',
    'include "a.hult";\ninclude\n "a.hult";',
    'include "a\\.hult";\ninclude "a\\.hult";',
    'include "a.ult";\ninclude "a.ult";',
    '// include "a.hult";\ninclude "a.hult";',
    'str a = "include \\"a.hult\\";";\ninclude "a.hult";',
    'include "a.hult";\ninclude "a.hult"',
    '\ufeffinclude "a.hult";\ninclude "a.hult";']) assert.deepEqual(repeated_includes(s),[],s);
});
test('cleanup accepts final line without newline and bounds scanning',()=>{
  const s='include "a.hult";\ninclude "a.hult";';
  assert.equal(remove(s,repeated_includes(s)),'include "a.hult";\n');
  assert.deepEqual(repeated_includes(s+' '.repeat(256*1024)),[]);
  const many=Array.from({length:513},(_,i)=>`include "${i===512?0:i}.hult";\n`).join('');
  assert.deepEqual(repeated_includes(many),[]);
});
function fixture(){
  let text='include "x.hult";\ninclude "x.hult";\n', diagnostics=[], actions, changes, closed, configs, warnings=[], confirmation='Remove', during, enabled=true;
  const commands=new Map(), subs=[], uri={toString:()=> 'file:///x.ult'};
  const doc={languageId:'ultima',uri,version:1,getText:()=>text,positionAt:n=>new Lines(text).position(n)};
  class Range{constructor(start,end){Object.assign(this,{start,end});}isEqual(r){return JSON.stringify(this)===JSON.stringify(r);}intersection(){return this;}}
  const editor={document:doc,async edit(fn){const lines=new Lines(text),edits=[];fn({delete:r=>edits.push({start:lines.offset(r.start),end:lines.offset(r.end)})});text=remove(text,edits);doc.version++;return true;}};
  const disposable=()=>({dispose(){}});
  const vscode={Range,Diagnostic:class{constructor(range,message,severity){Object.assign(this,{range,message,severity});}},DiagnosticSeverity:{Hint:3},DiagnosticTag:{Unnecessary:1},CodeActionKind:{QuickFix:'quickfix'},CodeAction:class{constructor(title,kind){Object.assign(this,{title,kind});}},
    languages:{createDiagnosticCollection:()=>({set:(_,v)=>diagnostics=v,delete:()=>diagnostics=[],dispose(){}}),registerCodeActionsProvider:(_,p)=>{actions=p;return disposable();}},
    workspace:{textDocuments:[doc],getConfiguration:()=>({get:()=>enabled}),onDidOpenTextDocument:disposable,onDidChangeTextDocument:fn=>{changes=fn;return disposable();},onDidCloseTextDocument:fn=>{closed=fn;return disposable();},onDidChangeConfiguration:fn=>{configs=fn;return disposable();}},
    commands:{registerCommand:(name,fn)=>{commands.set(name,fn);return disposable();}},window:{activeTextEditor:editor,showInformationMessage(){},async showWarningMessage(msg,opts){warnings.push(msg);if(opts?.modal){during?.();return confirmation;}}}};
  register_include_organization(vscode,{subscriptions:subs});
  return {doc,editor,vscode,commands,read:()=>text,diagnostics:()=>diagnostics,actions:()=>actions.provideCodeActions(doc,diagnostics[0]?.range,{diagnostics}),warnings,
    setConfirmation:a=>confirmation=a,during:fn=>during=fn,change:()=>{doc.version++;changes({document:doc});},disable:()=>{enabled=false;configs({affectsConfiguration:()=>true});},close:()=>closed(doc),dispose:()=>subs.forEach(s=>s.dispose())};
}
const delay=()=>new Promise(r=>setTimeout(r,250));
test('include hints refresh, respect configuration and clear on close',async()=>{
  const f=fixture();try{await delay();assert.equal(f.diagnostics().length,1);assert.deepEqual(f.diagnostics()[0].tags,[1]);f.change();assert.deepEqual(f.diagnostics(),[]);await delay();assert.equal(f.diagnostics().length,1);f.disable();await delay();assert.deepEqual(f.diagnostics(),[]);f.close();assert.deepEqual(f.diagnostics(),[]);}finally{f.dispose();}
});
test('explicit quick fix revalidates version and consumes tickets',async()=>{
  const f=fixture();try{await delay();const a=f.actions()[0];f.change();await f.commands.get(a.command.command)(...a.command.arguments);assert.equal(f.read().split('\n').length,3);await delay();const b=f.actions()[0];await f.commands.get(b.command.command)(...b.command.arguments);assert.equal(f.read(),'include "x.hult";\n');await f.commands.get(b.command.command)(...b.command.arguments);assert.equal(f.warnings.length,2);}finally{f.dispose();}
});
test('organize command requires explicit confirmation and unchanged editor version',async()=>{
  const f=fixture();try{const run=f.commands.get('ultima.organizeIncludes');f.setConfirmation(undefined);await run();assert.equal(f.read().split('\n').length,3);f.setConfirmation('Remove');f.during(f.change);await run();assert.equal(f.read().split('\n').length,3);f.during(undefined);await run();assert.equal(f.read(),'include "x.hult";\n');}finally{f.dispose();}
});
