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
  ['char c=\'!\';', "char c = '!';"],
  ['char c=\'\\\'\';', "char c = '\\'';"],
  ['char c=\'\\\\\';', "char c = '\\\\';"],
  ['str s="a+b+=2";', 'str s = "a+b+=2";'],
  ['str s="// & + =";', 'str s = "// & + =";'],
  ['print("foo=bar");', 'print("foo=bar");'],
  ['print(\'=\');', "print('=');"],
];
for (const [input, expected] of cases) {
  const actual = vm.runInContext(`format_operators(${JSON.stringify(input)})`, context);
  assert.equal(actual, expected, `${input}: ${actual}`);
}
const braces = vm.runInContext('count_braces("print(\\\"{\\\");")', context);
assert.equal(braces.opening, 0);
console.log(`Text formatter tests passed (${cases.length})`);
