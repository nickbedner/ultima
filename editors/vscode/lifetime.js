'use strict';

// Extension-owned cancellation, independent of the UI or VS Code API types.
// A linked token releases its parent listeners as soon as the operation ends.
function linkedToken(...parents) {
  let canceled = false, disposed = false;
  const listeners = new Set(), subscriptions = [];
  function dispose() {
    if (disposed) return;
    disposed = true;
    listeners.clear();
    for (const s of subscriptions.splice(0)) s.dispose();
  }
  function cancel() {
    if (canceled || disposed) return;
    canceled = true;
    for (const fn of [...listeners]) {
      try { fn(); } catch (error) { console.error('Ultima cancellation:', error); }
    }
    dispose();
  }
  const token = {
    get isCancellationRequested() { return canceled; },
    onCancellationRequested(fn) {
      if (canceled) { fn(); return {dispose(){}}; }
      if (disposed) return {dispose(){}};
      listeners.add(fn);
      return {dispose(){listeners.delete(fn);}};
    }
  };
  for (const parent of parents) {
    if (!parent || disposed) continue;
    if (parent.isCancellationRequested) { cancel(); break; }
    const sub = parent.onCancellationRequested?.(cancel);
    // Some cancellation APIs deliver an already-canceled event synchronously.
    if (sub) { if (disposed) sub.dispose(); else subscriptions.push(sub); }
    if (parent.isCancellationRequested) cancel();
  }
  return {token,cancel,dispose};
}

const lifetimes = new WeakMap();
function lifetimeFor(context, parent, register = true) {
  let lifetime = lifetimes.get(context);
  if (lifetime) return lifetime;
  const source = linkedToken(parent?.token);
  const active = parent?.active ?? new Set();
  function track(value) {
    if (!value || typeof value.then !== 'function') return value;
    const pending = Promise.resolve(value);
    active.add(pending);
    const remove=()=>active.delete(pending);
    pending.then(remove,remove);
    return value;
  }
  lifetime = {
    token: source.token,
    dispose: source.cancel,
    active,track,
    run(token, work) {
      const link = linkedToken(source.token, token);
      return track((async()=>{
        try { return await work(link.token); }
        finally { link.dispose(); }
      })());
    },
    async drain(ms=1500) {
      if (!active.size) return;
      let timer;
      try {
        await Promise.race([Promise.allSettled([...active]),new Promise(resolve=>{timer=setTimeout(resolve,ms);})]);
      } finally { clearTimeout(timer); }
    }
  };
  lifetimes.set(context,lifetime);
  if (register) context.subscriptions.push(lifetime);
  return lifetime;
}
function withToolProgress(vscode, context, options, work) {
  const lifetime = lifetimeFor(context);
  if (lifetime.token.isCancellationRequested) return Promise.reject(Error('Ultima tooling is disposed.'));
  return vscode.window.withProgress(options,(progress,token)=>lifetime.run(token,combined=>{
    if (combined.isCancellationRequested) throw Error('Canceled.');
    return work(progress,combined);
  }));
}
module.exports = {linkedToken,lifetimeFor,withToolProgress};
