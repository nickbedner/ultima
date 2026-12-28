'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const { registerLazyGroup, trackPanel } = require('../command-groups');
const { groups, registerTooling } = require('../tooling');
const manifest = require('../package.json');

function fixture(trusted=false) {
  const commands=new Map(), errors=[], warnings=[], channels=[], context={subscriptions:[],extensionPath:'/ext',workspaceState:{},globalState:{},globalStorageUri:{scheme:'file',fsPath:'/data'}};
  const vscode={commands:{registerCommand(id,fn){assert(!commands.has(id));commands.set(id,fn);return {dispose(){commands.delete(id);}};}},workspace:{isTrusted:trusted,registerTextDocumentContentProvider(){return {dispose(){}};}},window:{showErrorMessage:m=>errors.push(m),showWarningMessage:m=>warnings.push(m),createOutputChannel(name){const channel={name,closed:false,appendLine(){},dispose(){this.closed=true;}};channels.push(channel);return channel;}}};
  return {commands,errors,warnings,channels,context,vscode};
}

test('command registry is complete, collision-free and lazy',async()=>{
  const f=fixture();const ids=groups.flatMap(g=>g.ids);
  assert.equal(ids.length,34);assert.equal(new Set(ids).size,ids.length);
  for(const id of ids){assert(manifest.contributes.commands.some(c=>c.command===id),id);assert(manifest.activationEvents.includes('onCommand:'+id),id);}
  const before=Object.keys(require.cache);registerTooling(f.vscode,f.context);
  assert.deepEqual(Object.keys(require.cache),before);assert.equal(f.channels.length,0);assert.deepEqual([...f.commands.keys()],ids);
  await f.commands.get('ultima.inspectBinary')();assert.equal(f.channels.length,1);assert.equal(f.channels[0].name,'Ultima Binary Inspection');
  await f.commands.get('ultima.checkObjectInterop')();assert.equal(f.channels.length,1);assert.equal(f.warnings.length,2);
  for(const d of f.context.subscriptions)d.dispose();assert.equal(f.commands.size,0);assert(f.channels[0].closed);
});

test('all actual factories match registered IDs without initializing other groups',async()=>{
  for(const group of groups){const f=fixture();const owner=registerLazyGroup(f.vscode,f.context,group.ids,group.create);for(const id of group.ids)await f.commands.get(id)();assert.deepEqual(f.errors,[],group.ids[0]);assert.equal(f.warnings.length,group.ids.length,group.ids[0]);owner.dispose();assert.equal(f.commands.size,0);assert(f.channels.every(c=>c.closed));}
});

test('lazy groups preserve state, arguments and async results',async()=>{
  const f=fixture();let initialized=0,disposed=0,latest;
  const owner=registerLazyGroup(f.vscode,f.context,['a','b'],(v,c)=>{
    initialized++;assert.equal(c.extensionPath,f.context.extensionPath);assert.equal(c.globalStorageUri,f.context.globalStorageUri);assert.equal(c.workspaceState,f.context.workspaceState);
    c.subscriptions.push({dispose(){disposed++;}});return {a:async n=>{latest=n;return n*2;},b:()=>latest};
  });
  const a=f.commands.get('a');assert.equal(initialized,0);assert.equal(await a(21),42);assert.equal(f.commands.get('b')(),21);assert.equal(initialized,1);
  owner.dispose();owner.dispose();assert.equal(disposed,1);assert.equal(a(1),undefined);assert.equal(f.commands.size,0);
});

test('failed or inconsistent initialization rolls back and can retry',()=>{
  const f=fixture();let attempts=0,disposed=0;
  const owner=registerLazyGroup(f.vscode,f.context,['a'],(v,c)=>{c.subscriptions.push({dispose(){disposed++;}});attempts++;if(attempts===1)throw Error('fixture');if(attempts===2)return {wrong(){}};return {a:()=>42};});
  const a=f.commands.get('a');assert.equal(a(),undefined);assert.equal(a(),undefined);assert.equal(disposed,2);assert.equal(f.errors.length,2);assert.equal(a(),42);owner.dispose();assert.equal(disposed,3);
});

test('partial command registration failure leaves no registered commands',()=>{
  const f=fixture();const register=f.vscode.commands.registerCommand;f.vscode.commands.registerCommand=(id,fn)=>{if(id==='b')throw Error('conflict');return register(id,fn);};
  assert.throws(()=>registerLazyGroup(f.vscode,f.context,['a','b'],()=>({})),/conflict/);assert.equal(f.commands.size,0);assert.equal(f.context.subscriptions.length,1); // Root lifetime only; no group owner or command survives.
  f.context.subscriptions[0].dispose();
});

test('closed panels release ownership and the close listener',()=>{
  const context={subscriptions:[]};let close,listenerDisposed=0;
  const panel={onDidDispose(fn){close=fn;return {dispose(){listenerDisposed++;}};},dispose(){close();}};
  trackPanel(context,panel);assert.deepEqual(context.subscriptions,[panel]);panel.dispose();assert.equal(context.subscriptions.length,0);assert.equal(listenerDisposed,1);
});
