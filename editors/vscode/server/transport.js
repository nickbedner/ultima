'use strict';

const MAX_HEADER = 8192;
const MAX_MESSAGE = 8 * 1024 * 1024;
const separator = Buffer.from('\r\n\r\n');

function encode(message) {
  const body = Buffer.from(JSON.stringify(message), 'utf8');
  return Buffer.concat([Buffer.from(`Content-Length: ${body.length}\r\n\r\n`, 'ascii'), body]);
}

// Incremental stdio framing: never count JS characters as wire bytes.
// Invalid framing is fatal because there is no safe way to resynchronize.
class Decoder {
  constructor(onMessage, onParseError) {
    this.onMessage = onMessage;
    this.onParseError = onParseError;
    this.header = Buffer.alloc(0);
    this.body = null;
    this.used = 0;
  }
  push(chunk) {
    while (chunk.length) {
      if (this.body === null) {
        const take = Math.min(chunk.length, MAX_HEADER + 4 - this.header.length);
        const combined = Buffer.concat([this.header, chunk.subarray(0, take)]);
        const end = combined.indexOf(separator);
        if (end < 0) {
          if (combined.length >= MAX_HEADER + 4) throw new Error('LSP header too large');
          this.header = combined;
          chunk = chunk.subarray(take);
          continue;
        }
        if (end > MAX_HEADER) throw new Error('LSP header too large');
        const lengths = [];
        for (const line of combined.subarray(0, end).toString('ascii').split('\r\n')) {
          const m = /^([A-Za-z0-9-]+):[ \t]*(.*)$/.exec(line);
          if (!m) throw new Error('Malformed LSP header');
          if (m[1].toLowerCase() === 'content-length') lengths.push(m[2].trim());
        }
        if (lengths.length !== 1 || !/^\d+$/.test(lengths[0])) throw new Error('Invalid Content-Length');
        const size = Number(lengths[0]);
        if (!Number.isSafeInteger(size) || size < 1 || size > MAX_MESSAGE) throw new Error('LSP message size out of bounds');
        chunk = chunk.subarray(end + 4 - this.header.length);
        this.header = Buffer.alloc(0);
        this.body = Buffer.allocUnsafe(size);
        this.used = 0;
      }
      const take = Math.min(chunk.length, this.body.length - this.used);
      chunk.copy(this.body, this.used, 0, take);
      this.used += take;
      chunk = chunk.subarray(take);
      if (this.used === this.body.length) {
        const body = this.body;
        this.body = null;
        let message;
        try { message = JSON.parse(new TextDecoder('utf-8', { fatal: true }).decode(body)); }
        catch { this.onParseError(); continue; }
        this.onMessage(message);
      }
    }
  }
}

module.exports = { Decoder, encode, MAX_MESSAGE };
