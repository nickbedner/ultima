# Compile-time expressions

`@comptime expression` requires the compiler to evaluate an expression during semantic analysis, including in `--check` mode. It is not an optimization hint. Its result is a typed constant and does not emit runtime evaluation instructions.

```c
global i32 count = @comptime (6 * 7);
global usize mask = @comptime ((usize)1 << 12);

i64 main() {
  print(@comptime (3 * (4 + 5)));
  return 0;
}
```

`@comptime` is a prefix expression modifier at unary precedence, not a function call. For example, `@comptime square(5) + x` evaluates only `square(5)` during compilation; `@comptime (square(5) + x)` requires the whole sum to be a compile-time expression. Parentheses group an expression in the usual way. The old bare `comptime(...)` spelling is rejected with a migration diagnostic. This is not a function-level attribute or a statement/block modifier yet. `const` initializers and compile-time layout expressions still require no explicit modifier.

A scalar operand is inferred without destination context and checked with ordinary Ultima type rules. The result retains its inferred type; normal safe widening applies in the surrounding expression. Use an explicit cast to choose a width or signedness. Integer arithmetic wraps at the operation's width, as at runtime. Division or remainder by zero, signed minimum divided by negative one (including remainder), and invalid shift counts are compile errors when evaluated. Logical operators short-circuit, but both branches must be valid constant expressions and type-check. A nested explicit `@comptime` is evaluated independently during semantic analysis.

Supported scalar values: integers, floating-point values, booleans and characters. Numeric casts, arithmetic, bitwise operations, shifts, comparisons, logical operators and nested `@comptime` are supported. r32/f32 calculations round at r32 precision; r64/f64 calculations use r64 precision. Floating division and comparisons follow native IEEE-754 behavior (including infinity and NaN); out-of-range or NaN float-to-integer casts are compilation errors. Results can initialize local variables, globals, persistent variables and ordinary array/struct initializers.

## Function execution

```c
f32 square(f32 x) @expression {
  x * x;
}

global f32 result = @comptime square(5.0);

i64 main() {
  print(result);
  print(square(6.0));
  return 0;
}
```

The same function can run at either stage. No function annotation is required. The definition must be available in the compilation unit (including included files); a declaration or external C symbol is not sufficient. The evaluator supports scalar parameters and results, initialized scalar locals, assignments and updates, blocks, if/else, for and while loops, break, continue, returns and direct calls, including recursion. It executes only the selected statement branches; the ordinary semantic pass still checks the entire function for valid runtime code. Functions can also use owned aggregates as described below. An explicit nested `@comptime` expression cannot capture function parameters or locals.

## Assignments and loops

```c
u64 factorial(u64 n) {
  u64 result = 1;
  for (u64 i = 2; i <= n; i++)
    result *= i;
  return result;
}

const u64 RESULT = factorial(10);
```

Scalar automatic locals and parameters can be changed during function execution. Plain assignments, arithmetic compound assignments, integer bitwise and shift updates, and increment/decrement follow the same type and width rules as runtime code. This does not make named `const` declarations mutable, and it does not allow a `const` or an explicit `@comptime` expression to capture mutable frame locals. A function called by the evaluator can mutate its own frame or an explicitly borrowed bounded array in an enclosing evaluation frame. Calls receive scalar, supported struct, vector and mask arguments by value; bounded numeric scalar, bool, char and numeric SIMD arrays are borrowed by reference. Whole-vector compound assignments also work on mutable vector locals, owned array elements and struct fields, subject to the same operator and conversion rules as runtime code.

`for` initializers introduce a lexical scope that persists until the loop exits; the loop body receives a fresh scope each iteration. `continue` executes a `for` loop's increment before rechecking its condition; `break` exits the nearest loop or switch; `return` unwinds all enclosing control-flow scopes. Integer and enum [switch statements](switch.md) are supported. [Labeled escapes](control-flow.md) are planned, not yet implemented. Conditions are re-evaluated each iteration. Optional `for` clauses behave as at runtime. Integer division and shift checks also apply to compound updates; floating-point operations use the existing host precision rules.

Each evaluation has a shared budget of 100,000 evaluation steps (statement/expression nodes and aggregate slot allocation and copying) and at most 64 nested function frames. Exhausting either produces a compile error. The bounds cover evaluation work, not all parsing or semantic checking time. Each loop condition check, including an omitted condition, consumes a step; even an empty infinite loop exhausts the budget. Nested loops and calls share the same budget.

Named `const` declarations use this evaluator implicitly. Vector and mask evaluation is described in [Native vectors](vectors.md#compile-time-vectors-and-masks). See [Named compile-time constants](constants.md) for their type and scope rules.

This stage does not read or modify runtime globals, persistent variables or pointers, run external functions, call methods or callbacks, execute standalone call statements, or perform conditional inclusion. Unexecuted statement branches may contain ordinary runtime-only operations. Struct-level `const` initializers still use their existing literal-only rules. Floating-point evaluation uses the native host C floating-point environment; native IEEE-754 targets are assumed, and exact NaN payloads are not specified.

## Storage dimensions

Owned array declarations and explicit `align(...)` modifiers evaluate integer
expressions during semantic analysis. No `@comptime` modifier is required.

```c
const PAGE_SIZE = 4096;
const CACHE_LINE = 64;
global u8[PAGE_SIZE * 16] memory = 0;
global align(CACHE_LINE) u64[1024 * 64] entities = 0;
```

The expressions use the ordinary inferred type and existing compile-time
execution budget. Only positive integer results are accepted. Runtime-sized
arrays are not introduced. Computed dimensions also work in array type
queries, such as `size(u8[PAGE_SIZE * 16])`. Bounded function parameters and fixed-array return signatures also accept
compile-time integer expressions. Signature bounds are evaluated in file scope,
not in the caller or parameter scope. Function declarations match by evaluated
bound, not expression spelling. Ordinary function calls can compute a bound;
cyclic signature dependencies are diagnosed. All file-scope constants are
available for signatures resolved after global initialization. If a file-scope
initializer needs a function signature earlier, its dependencies must already
be declared and evaluated. Borrowed array parameters remain runtime-only.

## Target ABI layout introspection

`size`, `alignment`, and `offset` return `u64` values and can be used in
constant initializers, `@comptime` expressions, compile-time function bodies,
array lengths, alignments and signature bounds.

```c
struct entity alias entity {
  u8 tag;
  u64 id;
  f32 x, y;
  const ZERO = {0, 0, 0.0, 0.0};
};
const PAGE_SIZE = 4096;
const ENTITY_SIZE = size(entity);
const CAPACITY = (u64)PAGE_SIZE / ENTITY_SIZE;
const X_OFFSET = offset(entity, x);
global align(alignment(entity)) entity[CAPACITY] entities = entity.ZERO;
```

These are native LLVM ABI queries, not a host-side approximation of padding
or field offsets. Semantic analysis requests layout through a driver callback;
code generation reuses the same target data, LLVM context and struct types.
`--check` initializes target metadata only when needed, without generating
instructions, objects or executables. The standalone semantic API without a
layout callback can still type-check ordinary layout queries, but cannot
execute them in constant evaluation.

Expression operands remain unevaluated: `const N = size(runtime_variable);`
queries its statically known type, not its value. An array bound inside a type
query is still a compile-time expression and must be evaluated. Borrowed array
parameters measure the pointer representation; `alignment` reports natural ABI
alignment, not an object's explicitly requested alignment. `offset` measures
a direct field, including any preceding padding. Layout depends on the native
target; cross-compilation is not introduced by this feature.

## Aggregate generation

```c
const N = 256;
u32[N] generate_table() {
  u32[N] table = 0;
  for (u32 i = 0; i < (u32)N; i++) table[i] = i * i;
  return table;
}
global u32[N] table = @comptime generate_table();
```

The compiler supports owned fixed-size array locals, nested structs with scalar fields, arrays of such structs, field and element reads/writes, aggregate copies, by-value struct parameters and struct or fixed-array results. A scalar-returning function may use aggregate locals too. Bounded numeric scalar, bool, char and numeric SIMD array parameters are borrowed at runtime and also supported by the compile-time evaluator in value-returning functions. The caller must provide mutable automatic storage from the same evaluation, including SoA field columns; a callee sees its declared prefix and can forward the borrow to nested calls. Aliased arguments share storage. Raw pointers, unsized array parameters, constant arrays and runtime or persistent storage cannot be borrowed in the evaluator. Compile-time void calls remain unsupported. Aggregate values cannot contain pointers, strings or callbacks during evaluation. Whole-aggregate assignment copies values; array assignment and returns may also broadcast a scalar or struct element as before for array assignment. Whole-vector fields and indexed vector elements support compound updates; named and indexed numeric vector components support scalar compound updates as well. Stored matrices support column and row indexing, including compile-time writes. Stored two- to four-lane numeric vectors also support swizzle reads and distinct-lane swizzle assignments and compound updates. Bounded numeric scalar array elements and ordinary numeric scalar struct fields support compound updates and postfix increment/decrement in automatic evaluator storage. Unsized array and raw-pointer access remains runtime-only.

An explicit `@comptime` in an array destination supports a direct call returning an array of the same length and element type. Struct destinations accept compile-time struct results with matching nominal type. Materialization produces a typed initializer tree; global and persistent objects are emitted as native constant data, while local objects use ordinary native storage initialization. No runtime interpreter or heap allocation is required. Named aggregate `const` declarations are supported; see [Named compile-time constants](constants.md). A function definition must be available in the compilation unit to execute it at compile time.

Fixed-array returns are also available at runtime (`u32[256]` is a by-value result, not a pointer to a local array). The compiler uses LLVM aggregate return types for Ultima-to-Ultima calls. Return dimensions must evaluate to positive compile-time integers; external C functions and callback signatures do not support array returns. A returned array can initialize or assign a matching array, be returned from a matching function, or be inspected by existing layout queries. Index a named array after receiving the result rather than indexing a temporary array return directly. Do not assume this is a C-compatible ABI or that large runtime by-value returns are free of copies.

The evaluator stores scalar slots in compiler-owned buffers and releases them at the end of each top-level evaluation. The existing shared step budget includes slot allocations and copies; a single aggregate may not exceed 100,000 scalar slots (other evaluation costs can impose a smaller practical limit). Every evaluated array index is checked, including nonliteral and negative indices. No raw memory access or mutable runtime storage is exposed to the evaluator.

## Conditional compilation

Use [`@comptime if`](conditional-compilation.md) to select declarations and includes at file scope or runtime statements inside a function. `target.os` exposes native OS information.

There is no textual preprocessor, runtime interpreter, or new allocation policy.

## Precise mathematical intrinsics

Scalar and vector `sqrt`, `abs`, `floor`, `ceil`, `trunc`, `round`, and `fma`
execute in constant expressions and ordinary compile-time functions. FMA
uses precision-specific host math functions for single-rounding semantics.
Hardware-specific reciprocal estimates remain runtime-only.
See [Vectors](vectors.md#mathematical-intrinsics) for details.

## Exact numeric bit reinterpretation

`bitcast(type, value)` works in constant declarations, `@comptime` expressions,
and ordinary functions executed during compilation. Source and destination
may be numeric scalars or vectors with equal total bit widths. Lane reshaping
follows native target byte order. For example:

```
const u32 BITS = 1065353216;
const ONE = bitcast(f32, BITS);
const ROUNDTRIP = bitcast(u32, ONE);
global f32 value = @comptime bitcast(f32, BITS);
```

The evaluator stores exact 32-bit and 64-bit floating representations and
materializes folded floating constants through integer-to-float LLVM bitcasts.
Copies and reinterpretation preserve all bits, including signed zero, subnormals,
and quiet/signaling NaN payloads. Arithmetic and numeric conversions may
change NaN representations; their payloads and exception flags are unspecified.
The implementation assumes native compilation on an IEEE binary32/binary64 host.
Masks, pointers, enums and aggregate types remain excluded as bitcast operands.
Raw memory accesses remain runtime-only. Existing execution limits still apply.
