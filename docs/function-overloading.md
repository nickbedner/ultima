# Function overloading

Ordinary functions in the same compilation unit may have the same source name
when their parameter counts or canonical parameter types differ:

```ult
alias simd f32[2] Vec2;
f32 dot(Vec2 a, Vec2 b) @expression { a.x*b.x + a.y*b.y; }
f32 dot(simd f32[3] a, simd f32[3] b) @expression { a.x*b.x + a.y*b.y + a.z*b.z; }
```

Resolution is static. Infer the argument types without a return-type context;
require matching arity, exact nominal record identity and existing permitted
numeric implicit conversions. A candidate's cost is the number of non-exact
arguments. The lowest cost wins; a tie is an error, not a declaration-order
choice. Integer literals use their existing default inferred integer type,
and real literals default to f64. A fitting literal conversion is considered
only at lower priority than an exact match. Use explicit casts to disambiguate.
Transparent aliases do not distinguish signatures, and return types alone
cannot distinguish overloads. Context-dependent untyped aggregate literals
require a typed local or other explicitly typed expression before calling an
overloaded function. The selected signature undergoes normal semantic checking,
including its return type and nodiscard contract. Runtime arguments are evaluated
by the usual call lowering; there is no runtime overload dispatch.

This first stage supports value parameters (scalars, SIMD, masks, enums and
nominal records) and ordinary direct calls, including compile-time calls.
Matching prototypes are allowed, but every member of an overload set must
have a definition in the same compilation unit (including included headers).
Overload members have private native symbols; singleton functions keep their
existing ABI names. Exported cross-unit overload sets, overloads of external
C functions or methods, pointer/array/callback signatures, callback references
to overload sets, and special naked/CPU functions are not supported. Return
context never selects an overload. Core SIMD remains native; the source-level
math library may use these overloads without allocating memory.
