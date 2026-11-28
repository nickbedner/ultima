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
  ['i32 q=20/3;', 'i32 q = 20 / 3;'],
  ['i32 rem=20%3;', 'i32 rem = 20 % 3;'],
  ['q*=2;', 'q *= 2;'],
  ['q/=3;', 'q /= 3;'],
  ['q%=4;', 'q %= 4;'],
  ['q = a/-2;', 'q = a / -2;'],
  ['q = a%-2;', 'q = a % -2;'],
  ['q = 20/-2;', 'q = 20 / -2;'],
  ['q/=-2;', 'q /= -2;'],
  ['q%= -2;', 'q %= -2;'],
  ['print("x/=3"); // q/=4', 'print("x/=3"); // q/=4'],
  ['q = 10/2*3;', 'q = 10 / 2 * 3;'],
  ['q = 10/2%3;', 'q = 10 / 2 % 3;'],
  ['q = 10/-2*3;', 'q = 10 / -2 * 3;']
];
for (const [input, expected] of cases) {
  const actual = vm.runInContext(`format_operators(${JSON.stringify(input)})`, context);
  assert.equal(actual, expected, `${input}: ${actual}`);
}
console.log(`Arithmetic formatter tests passed (${cases.length})`);
