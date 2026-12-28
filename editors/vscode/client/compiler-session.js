'use strict';
const { spawn } = require('node:child_process');
const path = require('node:path');
const { TextDecoder } = require('node:util');
const {ByteBuffer}=require('../process-runner');
const MAX_INPUT = 2 * 1024 * 1024;
const MAX_OUTPUT = 256 * 1024;

// Optional v1 NDJSON transport. Requests are independent full snapshots;
// only the compiler's validated frontend caches survive between requests.
class CompilerSession {
  constructor(compiler, { launch = () => spawn(compiler, ['--ide-session=json'], {
    cwd: path.dirname(compiler), windowsHide: true, stdio: ['pipe', 'pipe', 'pipe']
  }), timeout = 1200, idle = 30000, onFailure = () => {} } = {}) {
    Object.assign(this, { timeout, idle, onFailure });
    this.pending = new Map(); this.dead = false; this.buffer = new ByteBuffer(MAX_OUTPUT);
    this.child = launch();
    this.child.stdout.on('data', data => this.receive(data));
    // Drain stderr, but do not retain unbounded compiler logs.
    this.child.stderr.resume();
    for (const stream of [this.child.stdin, this.child.stdout, this.child.stderr]) stream.on('error', e => this.fail(e));
    this.child.on('error', e => this.fail(e));
    this.child.on('close', () => this.fail(new Error('Compiler session exited')));
    this.armIdle();
  }
  armIdle() {
    clearTimeout(this.idleTimer);
    if (!this.dead && !this.pending.size) {
      this.idleTimer = setTimeout(() => this.stop(), this.idle);
      this.idleTimer.unref?.();
    }
  }
  request(id, input, signal) {
    if (this.dead || signal.aborted) return Promise.reject(new Error('Compiler session unavailable'));
    if (!Number.isSafeInteger(id) || this.pending.has(id) || this.pending.size >= 2 ||
        Buffer.byteLength(input) > MAX_INPUT || /[\r\n]/.test(input)) return Promise.reject(new Error('Invalid compiler session request'));
    clearTimeout(this.idleTimer);
    return new Promise((resolve, reject) => {
      const finish = (error, value) => {
        if (!this.pending.delete(id)) return;
        clearTimeout(timer); signal.removeEventListener('abort', abort);
        if (error) reject(error); else resolve(value);
        this.armIdle();
      };
      // Termination is the cancellation mechanism: no unbounded queue of
      // obsolete queries, and no need for compiler-side concurrent cancellation.
      const abort = () => this.stop(new Error('Compiler query cancelled'));
      const timer = setTimeout(() => this.fail(new Error('Compiler session timed out')), this.timeout);
      this.pending.set(id, finish);
      signal.addEventListener('abort', abort, { once: true });
      if (signal.aborted) return abort();
      try {
        const data = Buffer.from(input + '\n');
        if (this.child.stdin.writableLength + data.length > 2 * (MAX_INPUT + 1)) throw new Error('Compiler session write queue exceeded');
        this.child.stdin.write(data);
      } catch (error) { this.fail(error); }
    });
  }
  receive(chunk) {
    if (this.dead) return;
    // Cap each record before concatenation; handle multiple frames per chunk.
    try {
      let start = 0;
      while (start < chunk.length) {
        const newline = chunk.indexOf(10, start), end = newline < 0 ? chunk.length : newline;
        if (this.buffer.length + end - start > MAX_OUTPUT) throw new Error('Compiler session response exceeded limit');
        this.buffer.append(chunk.subarray(start,end));
        if (newline < 0) break;
        const value = JSON.parse(new TextDecoder('utf-8', { fatal: true }).decode(this.buffer.buffer.subarray(0,this.buffer.length)));
        this.buffer.length=0; start = newline + 1;
        const finish = this.pending.get(value?.id);
        if (!finish || value.protocol !== 'ultima.ide' || value.version !== 1 ||
            !['ok', 'unavailable'].includes(value.status) || !Object.hasOwn(value, 'result')) throw new Error('Invalid compiler session response');
        finish(null, value);
      }
    } catch (error) { this.fail(error); }
  }
  fail(error) { if (!this.dead) { this.stop(error); this.onFailure(error); } }
  stop(error = new Error('Compiler session stopped')) {
    if (this.dead) return;
    this.dead = true; clearTimeout(this.idleTimer); this.buffer = new ByteBuffer(MAX_OUTPUT);
    for (const finish of this.pending.values()) finish(error);
    this.child.stdin.destroy(); this.child.kill('SIGKILL');
  }
}
module.exports = { CompilerSession, MAX_INPUT, MAX_OUTPUT };
