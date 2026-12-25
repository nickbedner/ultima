'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const { create_checker } = require('../checker');

test('checker never resolves or starts a compiler in restricted or virtual workspaces', async () => {
  let reads = 0, warnings = [], command, granted, trusted = false;
  const doc = {languageId:'ultima', uri:{scheme:'file', fsPath:'/test.ult', toString:()=> 'file:/test.ult'}, getText(){reads++; return '';}};
  const disposable = () => ({dispose(){}});
  const context = {extensionPath:__dirname, subscriptions:[]};
  const vscode = {
    languages:{createDiagnosticCollection:()=>({delete(){}, dispose(){}})},
    window:{activeTextEditor:{document:doc}, createOutputChannel:()=>({dispose(){}}), showWarningMessage:m=>warnings.push(m)},
    commands:{registerCommand:(_, fn)=>{command=fn;return disposable();}},
    workspace:{get isTrusted(){return trusted;}, textDocuments:[doc],
      onDidOpenTextDocument:disposable, onDidChangeTextDocument:disposable, onDidSaveTextDocument:disposable,
      onDidCloseTextDocument:disposable, onDidChangeConfiguration:disposable,
      onDidGrantWorkspaceTrust:fn=>{granted=fn;return disposable();},
      getConfiguration(){throw new Error('must not resolve configuration');}}
  };
  try {
    create_checker(vscode, context);
    command();
    assert.equal(warnings.length,1);
    trusted = true; doc.uri.scheme='virtual'; granted(); command();
    await new Promise(r=>setTimeout(r,20));
    assert.equal(warnings.length,2); assert.equal(reads,0);
  } finally { for(const d of context.subscriptions) d.dispose(); }
});
