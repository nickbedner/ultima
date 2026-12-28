'use strict';
const {lifetimeFor}=require('./lifetime');

// Factories return command handlers and explicitly register the resources they
// own. VS Code commands are registered once, before any factory is invoked.
function registerHandlers(vscode, context, handlers) {
  for (const [id, handler] of Object.entries(handlers)) {
    context.subscriptions.push(vscode.commands.registerCommand(id, handler));
  }
}

function disposeAll(items) {
  // Continue cleaning up even if an individual VS Code disposable throws.
  for (const item of items.splice(0).reverse()) {
    try { item.dispose(); } catch (error) { console.error('Ultima tool cleanup:', error); }
  }
}

function registerLazyGroup(vscode, context, ids, create) {
  if (!ids.length || new Set(ids).size !== ids.length) throw Error('Invalid Ultima command group.');
  let handlers, disposed = false;
  const commands = [], resources = [];
  // These are the only extension-context fields used by command-only tools.
  // A separate subscription list gives the group one explicit owner and
  // allows a failed initialization to roll back before a subsequent retry.
  const scope = {
    subscriptions: resources,
    get toolingDisposed() { return disposed; },
    get extensionPath() { return context.extensionPath; },
    get workspaceState() { return context.workspaceState; },
    get globalState() { return context.globalState; },
    get globalStorageUri() { return context.globalStorageUri; }
  };
  const lifetime = lifetimeFor(scope, lifetimeFor(context), false);
  let shutdown;
  const owner = { dispose() {
    if (disposed) return;
    disposed = true; handlers = undefined;
    lifetime.dispose(); shutdown?.dispose();
    disposeAll(commands); disposeAll(resources);
  }};
  shutdown = lifetime.token.onCancellationRequested(() => owner.dispose());
  function invoke(id, args) {
    if (disposed || lifetime.token.isCancellationRequested) return;
    if (!handlers) {
      try {
        const next = create(vscode, scope);
        if (!next || Object.keys(next).length !== ids.length ||
            ids.some(key => !Object.hasOwn(next, key) || typeof next[key] !== 'function')) {
          throw Error('Command group does not match its registry.');
        }
        handlers = next;
      } catch (error) {
        disposeAll(resources);
        vscode.window.showErrorMessage('Ultima tooling initialization failed: ' + error.message);
        return;
      }
    }
    return lifetime.track(handlers[id](...args));
  }
  try {
    if (disposed) return owner;
    for (const id of ids) commands.push(vscode.commands.registerCommand(id, (...args) => invoke(id, args)));
    context.subscriptions.push(owner);
  } catch (error) {
    owner.dispose();
    throw error;
  }
  return owner;
}

// Keep only live panels in the subscription list. Closing a panel releases
// its listener and the owning reference instead of retaining every panel until
// extension deactivation. Older unit-test doubles need not supply an event.
function trackPanel(context, panel) {
  if (context.toolingDisposed) { panel.dispose(); throw Error('Ultima tooling is disposed.'); }
  const items = context.subscriptions;
  items.push(panel);
  if (typeof panel.onDidDispose === 'function') {
    const listener = panel.onDidDispose(() => {
      const index = items.indexOf(panel);
      if (index !== -1) items.splice(index, 1);
      listener.dispose();
    });
  }
  return panel;
}

module.exports = { registerHandlers, registerLazyGroup, trackPanel };
