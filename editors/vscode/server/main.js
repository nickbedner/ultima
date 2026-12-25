'use strict';
const { Decoder, encode } = require('./transport');
const { Service } = require('./service');

// Stdout is reserved exclusively for framed LSP messages. No compiler launch.
let exiting = false;
function stop(code) {
  if (exiting) return;
  exiting = true;
  process.stdin.pause();
  // Drain already queued protocol replies before exit.
  process.stdout.write('', () => process.exit(code));
}
const service = new Service(message => { if (!exiting) process.stdout.write(encode(message)); }, stop);
const decoder = new Decoder(message => {
  if (!exiting) service.receive(message).catch(() => stop(1));
}, () => service.error(null, -32700, 'Parse error'));
process.stdin.on('data', chunk => {
  if (exiting) return;
  try { decoder.push(chunk); }
  catch (e) { process.stderr.write(`Ultima LSP: ${e.message}\n`); stop(1); }
});
process.stdin.on('end', () => stop(service.phase === 'shutdown' ? 0 : 1));
process.stdin.on('error', () => stop(1));
process.stdout.on('error', () => process.exit(1));
