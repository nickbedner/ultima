'use strict';
const { spawn } = require('node:child_process');
const path = require('node:path');
const { Decoder, encode, MAX_MESSAGE } = require('../server/transport');

class Cancelled extends Error {}
class Connection {
  constructor({ launch = () => spawn(process.execPath, [path.join(__dirname, '../server/main.js')], {
    stdio: ['pipe', 'pipe', 'pipe'], windowsHide: true, cwd: path.join(__dirname, '..'),
    env: { ...process.env, ELECTRON_RUN_AS_NODE: '1' }
  }), log = () => {}, onFailure = () => {}, timeout = 5000 } = {}) {
    this.log = log; this.onFailure = onFailure; this.timeout = timeout;
    this.pending = new Map(); this.nextId = 1; this.dead = false; this.stopping = false;
    this.child = launch();
    const decoder = new Decoder(m => this.receive(m), () => this.fail(new Error('Invalid server JSON')));
    this.child.stdout.on('data', chunk => {
      if (this.dead) return;
      try { decoder.push(chunk); } catch (e) { this.fail(e); }
    });
    this.child.stderr.on('data', chunk => {if(!this.dead)this.log(String(chunk).trimEnd());});
    for (const stream of [this.child.stdin, this.child.stdout, this.child.stderr]) stream.on('error', e => this.fail(e));
    this.child.on('error', e => this.fail(e));
    this.child.on('close', (code, signal) => this.fail(new Error(`Language server exited (${code ?? signal})`)));
  }
  send(message) {
    if (this.dead) throw new Error('Language server disconnected');
    const data = encode(message);
    if (data.length > MAX_MESSAGE || this.child.stdin.writableLength + data.length > 2 * MAX_MESSAGE) {
      const e = new Error('Language server message or write queue exceeds limit'); this.fail(e); throw e;
    }
    try { this.child.stdin.write(data); } catch (e) { this.fail(e); throw e; }
  }
  notify(method, params) { this.send({ jsonrpc: '2.0', method, params }); }
  request(method, params, token, timeout = this.timeout) {
    if (token?.isCancellationRequested) return Promise.reject(new Cancelled());
    if (this.dead) return Promise.reject(new Error('Language server disconnected'));
    if (this.pending.size >= 48) return Promise.reject(new Error('Language server busy'));
    const id = this.nextId++;
    return new Promise((resolve, reject) => {
      const finish = (error, result) => {
        if (!this.pending.delete(id)) return;
        clearTimeout(timer); subscription?.dispose();
        if (error) reject(error); else resolve(result);
      };
      const timer = setTimeout(() => this.fail(new Error(`Language server timed out: ${method}`)), timeout);
      let subscription;
      this.pending.set(id, finish);
      try {
        this.send({ jsonrpc: '2.0', id, method, params });
        const cancel = () => {
          finish(new Cancelled());
          try { this.notify('$/cancelRequest', { id }); } catch { /* disconnected */ }
        };
        subscription = token?.onCancellationRequested(cancel);
        if (!this.pending.has(id)) subscription?.dispose();
        else if (token?.isCancellationRequested) cancel();
      } catch (e) { finish(e); }
    });
  }
  receive(m) {
    if (this.dead) return;
    if (!m || m.jsonrpc !== '2.0' || !Object.hasOwn(m, 'id') ||
        (Object.hasOwn(m, 'result') === Object.hasOwn(m, 'error'))) {
      this.fail(new Error('Invalid language server response')); return;
    }
    const finish = this.pending.get(m.id);
    if (!finish) return; // response to a cancelled request
    if (m.error) {
      const e = [-32800, -32801].includes(m.error.code) ? new Cancelled() : new Error(m.error.message || 'LSP error');
      finish(e);
    } else finish(null, m.result);
  }
  fail(error) {
    if (this.dead) return;
    this.dead = true;
    for (const finish of this.pending.values()) finish(error);
    this.child.stdin.destroy(); this.child.kill('SIGKILL');
    if (!this.stopping) this.onFailure(error);
  }
  async stop() {
    if (this.dead || this.stopping) return;
    this.stopping = true;
    try {
      await this.request('shutdown', null, null, 500);
      this.notify('exit'); this.child.stdin.end();
      // A non-cooperative process must not survive extension deactivation.
      await new Promise(resolve => {
        if (this.dead) return resolve();
        const done = () => { clearTimeout(timer); this.child.removeListener('close', done); resolve(); };
        const timer = setTimeout(done, 500);
        this.child.once('close', done);
      });
    } catch { /* force termination below */ }
    finally { this.fail(new Error('Language server stopped')); }
  }
}
module.exports = { Connection, Cancelled };
