# Named compile-time constants

Use `const NAME = expression;` to infer a scalar type, or
`const type NAME = expression;` to declare the type explicitly.

```c
const PI = 3.141592653589793;
const BUFFER_SIZE = 1024 * 1024;
const f32 HALF = 0.5;

f32 square(f32 x) @expression {
  x * x;
}

const f32 SQUARED = square(8.0);
```

A constant initializer is evaluated by the compile-time interpreter, including
in `--check` mode. An explicit `comptime(...)` wrapper is allowed but not
required. An inferred constant uses the ordinary inferred expression type;
a typed declaration uses the ordinary destination type and conversion rules.
For example, `const u8 N = 255;` is valid, but `const u8 N = 256;` is not.
Later uses have the constant's declared or inferred type, not the flexible
conversion rules for an untyped literal.

Scalar integer, floating-point, boolean and character constants are supported.
Ordinary function calls are permitted under the existing compile-time function
restrictions and evaluation limits. Initializers may use previously declared
visible constants, but cannot capture runtime locals, parameters, mutable
global data or persistent data. This rule applies even if the enclosing
function is itself executing at compile time. A function evaluated from a
file-scope initializer can see file-scope constants already declared at that
point; forward references and constant dependency cycles are not supported.

File-scope constants are available to ordinary function bodies in the same
compilation unit. Block-scope constants follow the existing lexical scope
and shadowing rules. Within methods, lexical locals and constants take
precedence over instance fields, which take precedence over file-scope
constants. Duplicate names in the same scope are errors.

```c
const START = 10;
global i32 count = START;

i64 main() {
  const STEP = 2;
  count += STEP;
  print(comptime(START * STEP));
  return 0;
}
```

A constant is a typed value rather than an addressable object. It emits no
variable storage, linker symbol, or runtime initialization. Assignment,
compound updates, and taking its address are errors. Constants can be used
as scalar array fills, array elements, struct fields, function arguments,
return values, and global or persistent initializers. `size(NAME)` and
`alignment(NAME)` query the constant's type. A header may declare constants
without introducing external storage or duplicate linker symbols.

Constants can also determine owned array bounds and explicit alignment
arguments. See [Arrays and pointers](arrays.md) and
[Memory primitives](memory-primitives.md). General aggregate or string
constants, layout queries inside constant initializers, and conditional
compilation remain unsupported. Existing struct-level
aggregate constants retain their previous syntax and semantics. The current
parser also restricts `for` initializers to ordinary declarations and
assignments. No macro preprocessor or runtime memory policy is introduced.
