const assert = require('node:assert/strict');
const fs = require('node:fs');
const vm = require('node:vm');
const path = require('node:path');

const source = fs.readFileSync(path.join(__dirname, '../editors/vscode/extension.js'), 'utf8');
const code = source.slice(0, source.indexOf('function activate(context)'))
  .replace("const vscode = require('vscode');", '');
const context = vm.createContext({});
vm.runInContext(code, context);

const cases = [
  ['r32 x=1.25;', 'r32 x = 1.25;'],
  ['r64 x=1.25e-3;', 'r64 x = 1.25e-3;'],
  ['r32 x=.5e+2;', 'r32 x = .5e+2;'],
  ['r64 x=1e-3+3.5;', 'r64 x = 1e-3 + 3.5;'],
  ['r64 x=-2.25e-2;', 'r64 x = -2.25e-2;'],
  ['r64 x=3.-.5;', 'r64 x = 3. - .5;'],
  ['x/=2.5;', 'x /= 2.5;'],
  ['if(x>=.5)', 'if(x >= .5)'],
  ['r64 x=1e+5*2e-2;', 'r64 x = 1e+5 * 2e-2;'],
];
for (const [input, expected] of cases) {
  const actual = vm.runInContext(`format_operators(${JSON.stringify(input)})`, context);
  assert.equal(actual, expected, `${input}: ${actual}`);
}
console.log(`Floating-point formatter tests passed (${cases.length})`);
