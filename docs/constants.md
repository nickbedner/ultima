# Named compile-time constants

Use `const NAME = expression;` to infer a supported value type, or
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
in `--check` mode. An explicit `@comptime` modifier is allowed but not
required. An inferred constant uses the ordinary inferred expression type;
a typed declaration uses the ordinary destination type and conversion rules.
For example, `const u8 N = 255;` is valid, but `const u8 N = 256;` is not.
Later uses have the constant's declared or inferred type, not the flexible
conversion rules for an untyped literal.

Scalar integer, floating-point, boolean and character constants are supported, as are fixed-size arrays and structures composed of those scalar types.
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
  print(@comptime (START * STEP));
  return 0;
}
```

A constant is a typed value rather than a programmer-addressable object. Scalar constants emit no variable storage, and aggregate constants may use private read-only backing data for runtime reads. No constant requires runtime initialization. Assignment,
compound updates, and taking its address are errors. Constants can be used
as scalar array fills, array elements, struct fields, function arguments,
return values, and global or persistent initializers. `size(NAME)` and
`alignment(NAME)` query the constant's type. A header may declare constants
without introducing externally visible storage or duplicate linker symbols.

Constants can also determine owned array bounds and explicit alignment
arguments. See [Arrays and pointers](arrays.md) and
[Memory primitives](memory-primitives.md). String and pointer constants, and conditional compilation, remain unsupported. Layout queries are supported in constant initializers. Existing struct-level
aggregate constants retain their previous syntax and semantics. The current
parser also restricts `for` initializers to ordinary declarations and
assignments. No macro preprocessor or runtime memory policy is introduced.

## Aggregate constants

```c
const N = 4;
const u32[N] VALUES = {1, 4, 9, 16};
struct vec3 alias vec3 { f32 x, y, z; };
const vec3 UP = {0.0, 1.0, 0.0};
const COPY = VALUES;
const Y = UP.y;

u32[N] generate() {
  u32[N] values = 0;
  for (u32 i = 0; i < (u32)N; i++) values[i] = i * i;
  return values;
}
const TABLE = generate();
```

A braced literal requires an explicit aggregate type. Array lengths can be computed; array literals must contain exactly the declared number of elements. An explicitly typed array can also be filled with one scalar or struct value. Inference works for aggregate-returning function calls, copies of earlier constants and struct- or vector-valued field or element reads. Vector and mask constants also support inferred expressions; see [Compile-time vectors and masks](vectors.md#compile-time-vectors-and-masks). The type and bounds are retained, including nominal struct identity. Existing struct-level constants are unchanged.

Fields and elements can be read during compilation, including from another compile-time function. Runtime indexing uses the usual bounds checks. Direct aggregate copies into ordinary variables, returns and by-value struct or vector arguments are permitted and independent of the original. Global and persistent initializers can copy constants and read their fields or elements with compile-time indices. `size` and `alignment` query the aggregate's type. A runtime index is allowed for a runtime read, but not in a constant initializer.

The compiler lowers aggregate initializers to typed literals and may materialize private LLVM constant storage for runtime reads. This storage can be duplicated across separately compiled units; it has no external linkage and cannot be addressed by Ultima code. Neither heap allocation nor initialization code is introduced by the declaration. Mutation of the whole value, fields or indexed elements, address-taking, array decay/casts to pointers or integers, mutable borrowed array arguments, and method receivers are rejected. Copy to an ordinary variable before using a method or borrowed parameter. There are no read-only pointer or borrowed parameter types yet.

Aggregate constants use the existing scalar-slot and step limits and may not contain pointers, strings or callbacks. The compiler retains evaluated aggregate values for the lifetime of the compilation so repeat reads and repeated visits to a declaration do not re-evaluate it. Constants cannot capture mutable runtime or compile-time frame locals. Array bounds and layout queries remain available in constant contexts.
