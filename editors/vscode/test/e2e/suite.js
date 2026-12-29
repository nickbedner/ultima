'use strict';
// This module runs inside a real VS Code Extension Development Host.
const vscode = require('vscode');
const assert = require('node:assert/strict');
const path = require('node:path');
const {documentationText} = require('./documentation');
const delay = ms => new Promise(resolve=>setTimeout(resolve,ms));
const command = (name,...args) => vscode.commands.executeCommand(name,...args);
const label = item => typeof item.label === 'string' ? item.label : item.label.label;
function position(doc, needle, shift=0) {
  const at = doc.getText().indexOf(needle);
  assert.ok(at>=0,needle+' missing from fixture');
  return doc.positionAt(at+shift);
}
async function eventually(name, fn, predicate, timeout=12000) {
  const deadline = Date.now()+timeout;
  let last;
  do {
    last = await fn();
    if (predicate(last)) return last;
    await delay(100);
  } while(Date.now()<deadline);
  throw Error(name+' did not produce the expected result: '+JSON.stringify(last)?.slice(0,1000));
}
async function replace(doc, text) {
  const edit = new vscode.WorkspaceEdit();
  edit.replace(doc.uri,new vscode.Range(doc.positionAt(0),doc.positionAt(doc.getText().length)),text);
  assert.ok(await vscode.workspace.applyEdit(edit));
}
async function run() {
  const folder = vscode.workspace.workspaceFolders?.[0];
  assert.ok(folder && vscode.workspace.isTrusted,'Expected isolated trusted fixture workspace');
  const open = name => vscode.workspace.openTextDocument(vscode.Uri.joinPath(folder.uri,name));
  const main = await open('main.ult');
  const header = await open('math.hult');
  const ext = vscode.extensions.getExtension(process.env.ULTIMA_E2E_ID);
  assert.ok(ext,'Packaged extension not found');
  await ext.activate();
  await vscode.window.showTextDocument(main);
  assert.equal(main.languageId,'ultima'); assert.equal(header.languageId,'ultima');
  const commands = await vscode.commands.getCommands(true);
  for (const id of ['ultima.restartLanguageServer','ultima.build','ultima.run','ultima.debugCurrentFile','ultima.debugCMake','ultima.checkCurrentFile','ultima.newProject','ultima.openCompilerSettings','ultima.generateDocumentation']) assert.ok(commands.includes(id),id);
  assert.ok(ext.packageJSON.contributes.debuggers.some(d=>d.type==='ultima'));
  console.log('PASS activation, language associations, build and debugger command registration');

  const uri = main.uri;
  const symbols = await eventually('Outline',()=>command('vscode.executeDocumentSymbolProvider',uri),r=>r?.some(s=>s.name==='main'));
  assert.ok(symbols.some(s=>s.name==='main'));
  const links = await command('vscode.executeLinkProvider',uri);
  assert.ok(links?.some(l=>l.target?.toString()===header.uri.toString()));
  const add = position(main,'add(x');
  const completion = await command('vscode.executeCompletionItemProvider',uri,position(main,'add(x',2));
  assert.ok(completion?.items.some(s=>label(s)==='add'));
  const addItem = completion.items.find(s=>label(s)==='add');
  assert.match(documentationText(addItem.documentation),/Adds values/);
  const hints = await command('vscode.executeSignatureHelpProvider',uri,position(main,'add(x,',6));
  assert.equal(hints?.activeParameter,1);
  assert.ok(hints?.signatures.some(s=>s.label.includes('add')));
  const paramDoc = hints.signatures.find(s=>s.label.includes('add')).parameters[1].documentation;
  assert.match(documentationText(paramDoc),/Second value/);
  const hover = await command('vscode.executeHoverProvider',uri,add);
  assert.ok(hover?.some(h=>h.contents.some(c=>String(c.value??c).includes('add'))));
  assert.ok(hover?.some(h=>h.contents.some(c=>documentationText(c).includes('Adds values'))));
  const defs = await command('vscode.executeDefinitionProvider',uri,add);
  assert.ok(defs?.some(d=>(d.uri??d.targetUri).toString()===header.uri.toString()));
  console.log('PASS Outline, includes, completion, signature help, hover and definition');

  // These providers have no local fallback (workspace fallback only indexes
  // open files), so this proves Electron launched the bundled server.
  const tokens = await eventually('semantic tokens',()=>command('vscode.provideDocumentSemanticTokens',uri),r=>r?.data?.length>0);
  assert.equal(tokens.data.length%5,0);
  const references = await command('vscode.executeReferenceProvider',uri,add);
  assert.ok(references?.some(r=>r.uri.toString()===header.uri.toString()));
  assert.ok(references?.some(r=>r.uri.toString()===uri.toString()));
  const ws = await eventually('unopened workspace symbol',()=>command('vscode.executeWorkspaceSymbolProvider','unique_workspace_probe'),r=>r?.some(s=>s.name==='unique_workspace_probe'));
  assert.ok(ws.some(s=>path.basename(s.location.uri.fsPath)==='unopened.ult'));
  console.log('PASS server-only semantic tokens, cross-file references and unopened workspace search');

  await replace(header,'i32 add(i32 a, i32 b);\ni32 fresh_header_probe();\n');
  await replace(main,'include "math.hult";\ni32 main(){ return fresh_header_probe(); }\n');
  const fresh = position(main,'fresh_header_probe');
  const freshDefs = await eventually('unsaved header definition',()=>command('vscode.executeDefinitionProvider',uri,fresh),r=>r?.some(d=>(d.uri??d.targetUri).toString()===header.uri.toString()));
  assert.ok(freshDefs.length); assert.ok(header.isDirty && main.isDirty);
  await command('ultima.restartLanguageServer');
  await eventually('server after restart',()=>command('vscode.provideDocumentSemanticTokens',uri),r=>r?.data?.length>0);
  assert.ok((await command('vscode.executeDefinitionProvider',uri,fresh))?.some(d=>(d.uri??d.targetUri).toString()===header.uri.toString()));
  console.log('PASS unsaved edits, incremental synchronization and language server restart');
  const headerEditor = await vscode.window.showTextDocument(header);
  const freshPosition = position(header,'fresh_header_probe');
  headerEditor.selection = new vscode.Selection(freshPosition,freshPosition);
  await command('ultima.generateDocumentation');
  assert.match(header.getText(),/Describe fresh_header_probe/);
  const documented = header.getText();
  const newPosition = position(header,'fresh_header_probe();');
  headerEditor.selection = new vscode.Selection(newPosition,newPosition);
  await command('ultima.generateDocumentation');
  assert.equal(header.getText(),documented);
  console.log('PASS documentation generation and duplicate protection');

  const rename = await open('rename.ult');
  const edit = await command('vscode.executeDocumentRenameProvider',rename.uri,position(rename,'x=1'),'value');
  assert.ok(edit && await vscode.workspace.applyEdit(edit));
  assert.match(rename.getText(),/i32 value=1; return value\+2;/);
  assert.match(rename.getText(),/^\/\/ x /);
  const format = await command('vscode.executeFormatDocumentProvider',rename.uri,{tabSize:2,insertSpaces:true});
  assert.ok(format?.length); const workspaceEdit = new vscode.WorkspaceEdit();
  workspaceEdit.set(rename.uri,format); assert.ok(await vscode.workspace.applyEdit(workspaceEdit));
  assert.match(rename.getText(),/value = 1; return value \+ 2;/);
  const rangeDoc = await vscode.workspace.openTextDocument({language:'ultima',content:'i32 f(){\ni32 x=1;\nreturn x+2;\n}'});
  const rangeEdits = await command('vscode.executeFormatRangeProvider',rangeDoc.uri,new vscode.Range(1,0,2,0),{tabSize:4,insertSpaces:true});
  assert.ok(rangeEdits?.length && rangeEdits.every(e=>e.range.start.line===1 && e.range.end.line===1));
  const rangeEdit = new vscode.WorkspaceEdit(); rangeEdit.set(rangeDoc.uri,rangeEdits);
  assert.ok(await vscode.workspace.applyEdit(rangeEdit));
  assert.equal(rangeDoc.lineAt(1).text,'    i32 x = 1;');
  assert.equal(rangeDoc.lineAt(2).text,'return x+2;');
  console.log('PASS safe rename, Unicode positions and document/range formatter');

  const mode = process.env.ULTIMA_E2E_DIAGNOSTICS;
  if (mode !== 'skip') {
    const doc = await open('diagnostic.ult');
    const config = vscode.workspace.getConfiguration('ultima.diagnostics',doc.uri);
    await config.update('enabled',true,vscode.ConfigurationTarget.Workspace);
    try {
      const issues = ()=>vscode.languages.getDiagnostics(doc.uri).filter(d=>d.source==='Ultima');
      const ds = await eventually('compiler diagnostics',issues,r=>r.some(d=>d.severity===vscode.DiagnosticSeverity.Error),20000);
      if (mode==='fixture') {
        assert.equal(ds[0].message,'E2E fixture diagnostic');
        assert.equal(doc.getText(ds[0].range),'E2E_ERROR');
      }
      await replace(doc,'i32 diagnostic(){ return 0; }\n');
      await eventually('cleared diagnostics',issues,r=>r.length===0,20000);
      console.log('PASS diagnostic publication and clearing ('+mode+')');
    } finally { await config.update('enabled',false,vscode.ConfigurationTarget.Workspace); }
  } else console.log('SKIP compiler diagnostics (Windows requires ULTIMA_E2E_COMPILER)');
  // Save only disposable fixture files to avoid dirty-editor shutdown prompts.
  assert.ok(await vscode.workspace.saveAll(false));
  console.log('Ultima VS Code integration suite passed');
}
module.exports = { run };
