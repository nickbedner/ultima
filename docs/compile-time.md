# Compile-time expressions

`comptime(expression)` requires the compiler to evaluate an expression during semantic analysis, including in `--check` mode. It is not an optimization hint. Its result is a typed constant and does not emit runtime evaluation instructions.

```c
global i32 count = comptime(6 * 7);
global usize mask = comptime((usize)1 << 12);

i64 main() {
  print(comptime(3 * (4 + 5)));
  return 0;
}
```

The operand is inferred without destination context and checked with ordinary Ultima type rules. The result retains its inferred type; normal safe widening applies in the surrounding expression. Use an explicit cast to choose a width or signedness. Integer arithmetic wraps at the operation's width, as at runtime. Division or remainder by zero, signed minimum divided by negative one (including remainder), and invalid shift counts are compile errors when evaluated. Logical operators short-circuit, but both branches must be valid constant expressions and type-check. A nested explicit `comptime` is evaluated independently during semantic analysis.

Supported scalar values: integers, floating-point values, booleans and characters. Numeric casts, arithmetic, bitwise operations, shifts, comparisons, logical operators and nested `comptime` are supported. r32/f32 calculations round at r32 precision; r64/f64 calculations use r64 precision. Floating division and comparisons follow native IEEE-754 behavior (including infinity and NaN); out-of-range or NaN float-to-integer casts are compilation errors. Results can initialize local variables, globals, persistent variables and ordinary array/struct initializers.

## Function execution

```c
f32 square(f32 x) @expression {
  x * x;
}

global f32 result = comptime(square(5.0));

i64 main() {
  print(result);
  print(square(6.0));
  return 0;
}
```

The same function can run at either stage. No function annotation is required. The definition must be available in the compilation unit (including included files); a declaration or external C symbol is not sufficient. The evaluator supports scalar parameters and results, initialized scalar locals, assignments and updates, blocks, if/else, for and while loops, break, continue, returns and direct calls, including recursion. It executes only the selected statement branches; the ordinary semantic pass still checks the entire function for valid runtime code. A scalar function may call another scalar function. An explicit nested `comptime` expression cannot capture function parameters or locals.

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

Scalar automatic locals and parameters can be changed during function execution. Plain assignments, arithmetic compound assignments, integer bitwise and shift updates, and increment/decrement follow the same type and width rules as runtime code. This does not make named `const` declarations mutable, and it does not allow a `const` or an explicit `comptime` expression to capture mutable frame locals. A function called by the evaluator can mutate only its own frame. Calls receive scalar arguments by value.

`for` initializers introduce a lexical scope that persists until the loop exits; the loop body receives a fresh scope each iteration. `continue` executes a `for` loop's increment before rechecking its condition; `break` exits the nearest loop; `return` unwinds all enclosing loops. Conditions are re-evaluated each iteration. Optional `for` clauses behave as at runtime. Integer division and shift checks also apply to compound updates; floating-point operations use the existing host precision rules.

Each evaluation has a shared budget of 100,000 evaluated statement/expression nodes and at most 64 nested function frames. Exhausting either produces a compile error. The bounds cover evaluation work, not all parsing or semantic checking time. Each loop condition check, including an omitted condition, consumes a step; even an empty infinite loop exhausts the budget. Nested loops and calls share the same budget.

Named scalar `const` declarations use this evaluator implicitly. See [Named compile-time constants](constants.md) for their type and scope rules.

This stage does not read or modify runtime globals, persistent variables, pointers or aggregates, run external functions, call methods or callbacks, execute standalone call statements, evaluate layout queries inside `comptime`, or perform conditional inclusion. Unexecuted statement branches may contain ordinary runtime-only operations. Struct-level `const` initializers still use their existing literal-only rules. `size`, `alignment`, and `offset` remain independent compile-time layout queries. Floating-point evaluation uses the native host C floating-point environment; native IEEE-754 targets are assumed, and exact NaN payloads are not specified.

## Storage dimensions

Owned array declarations and explicit `align(...)` modifiers evaluate integer
expressions during semantic analysis. No `comptime` wrapper is required.

```c
const PAGE_SIZE = 4096;
const CACHE_LINE = 64;
global u8[PAGE_SIZE * 16] memory = 0;
global align(CACHE_LINE) u64[1024 * 64] entities = 0;
```

The expressions use the ordinary inferred type and existing compile-time
execution budget. Only positive integer results are accepted. Runtime-sized
arrays are not introduced. Computed dimensions also work in array type
queries, such as `size(u8[PAGE_SIZE * 16])`; layout queries themselves cannot
yet be executed inside the compile-time evaluator. Bounded function
parameters still require literal lengths. Aggregate values inside the
compile-time interpreter remain unsupported.

There is no textual preprocessor, runtime interpreter, or new allocation policy.
