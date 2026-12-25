'use strict';
// Deliberately fake diagnostic producer, not an Ultima compiler. POSIX only.
const fs = require('node:fs');
const args = process.argv.slice(2);
if (args[0] !== '--check' || args[1] !== '-c' || args[2] !== '--diagnostic-format=json' || args[4] !== '--source-path' || !args[5]) process.exit(2);
const input = fs.readFileSync(args[3],'utf8');
const lines = input.split(/\r?\n/);
const row = lines.findIndex(s=>s.includes('E2E_ERROR'));
const diagnostics = [];
if (row !== -1) {
  const column = Buffer.byteLength(lines[row].split('E2E_ERROR')[0])+1;
  diagnostics.push({file:args[5],severity:'error',message:'E2E fixture diagnostic',range:{start:{line:row+1,column},end:{line:row+1,column:column+9}}});
}
console.log(JSON.stringify({version:1,diagnostics}));
process.exitCode = diagnostics.length ? 1 : 0;
