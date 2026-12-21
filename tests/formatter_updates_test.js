// Optional local smoke tests for the VS Code formatter. Run with `node tests/formatter_updates_test.js`.
// No extension host is required; only the pure formatting helpers are loaded.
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
  ['i32 a=10-3*2;', 'i32 a = 10 - 3 * 2;'],
  ['i32 a=-5;', 'i32 a = -5;'],
  ['i32 b=-(a+1);', 'i32 b = -(a + 1);'],
  ['i32 b=a*-2;', 'i32 b = a * -2;'],
  ['i32 a=3- -4;', 'i32 a = 3 - -4;'],
  ['i+=2;', 'i += 2;'],
  ['i-=3;', 'i -= 3;'],
  ['i++;', 'i++;'],
  ['i--;', 'i--;'],
  ['for(i32 i=0;i<5;i++)', 'for(i32 i = 0;i < 5;i++)'],
  ['print("x+=2"); // i--', 'print("x+=2"); // i--'],
  ['return -a;', 'return -a;'],
  ['a==b', 'a == b'],
  ['i = i+1;', 'i = i + 1;'],
  ['bool ready=true&& !false;', 'bool ready = true && !false;'],
  ['bool done=false||true;', 'bool done = false || true;'],
  ['bool b=!true;', 'bool b = !true;'],
  ['bool b=!!ready;', 'bool b = !!ready;'],
  ['a!=b', 'a != b'],
  ['usize n=1<<3;', 'usize n = 1 << 3;'],
  ['n>>=2;', 'n >>= 2;'],
  ['n|=4;', 'n |= 4;'],
  ['n^=1;', 'n ^= 1;'],
  ['n&=3;', 'n &= 3;'],
  ['if(!ready||done)', 'if(!ready || done)']
];
for (const [input, expected] of cases) {
  const actual = vm.runInContext(`format_operators(${JSON.stringify(input)})`, context);
  assert.equal(actual, expected, `${input} expected ${expected}, got ${actual}`);
}
console.log(`Formatter operator tests passed (${cases.length})`);
