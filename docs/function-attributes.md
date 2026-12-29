# Function attributes

Attributes may follow the parameter list of a function declaration, including
an `extern` declaration. Prefix attributes remain accepted for compatibility.
Attribute names are identifiers after `@`. Unknown or duplicate attributes
(including across both positions) are errors. `@nodiscard`, `@expression`, `@cpu("+feature,-feature")`, `@naked`, `@inline`, `@noinline`, and `@optimize(0..3)` are supported.

```ult
i32 initialize() @nodiscard {
  return 1;
}

i64 main() {
  i32 status = initialize();
  print(status);
  return 0;
}
```

A direct call to a `@nodiscard` function cannot be used as a standalone
statement. Its result must occur in a value
context, such as an initializer, assignment, argument, return, or condition.
Violations are semantic errors in both normal compilation and `--check`.
This applies to forward calls, external declarations, pointer results, and
struct results. A function returning plain `void` cannot be annotated;
`void*` is a value type and is allowed.

The rule is syntactic use of the returned value, not data-flow tracking:
it does not require the caller to subsequently read a variable or handle an
error code. Unevaluated `size` and `alignment` operands remain unevaluated.
Ordinary functions retain their existing behavior. There is no implicit
allocation, runtime check, or change in calling convention. No explicit discard
syntax is introduced by this attribute.

## Expression functions

`@expression` returns the final expression of a value-returning function:

```ult
r32 square(r32 x) @expression {
  x * x;
}

i32 twice(i32 x) @nodiscard @expression {
  i32 result = x + x;
  result;
}
```

The outer body must end in a value expression. Its terminating semicolon is
optional, including with postfix attributes. Earlier
statements retain their usual syntax, including explicit early returns.
Nested blocks and ordinary functions retain normal statement syntax.
The final expression is checked against the declared return type and lowered
to an ordinary return; it is evaluated once whenever execution reaches it.
This is not a purity, inlining, or compile-time evaluation guarantee.
Plain `void` functions and external declarations cannot use `@expression`.
The attribute can be combined with `@nodiscard` in either order.

A struct or SIMD value can also be returned directly using a braced
initializer. In an expression body, the initializer is the final expression
and must end with a semicolon to distinguish it from a nested statement block:

```ult
struct Point alias Point {
  f32 x, y;

  Point operator +(Point rhs) @expression {
    {x + rhs.x, y + rhs.y};
  }
};

Point origin() {
  return {.x = 0, .y = 0};
}
```

The declared result type supplies the initializer context. Normal field and
lane checks apply, including written-order designated field initialization.
There is no new receiver convention or operator dispatch mechanism.

## CPU specialization

`@cpu` applies to function definitions only and overrides inherited native
target features for that function. See [per-function CPU specialization](vectors.md#per-function-cpu-specialization) for the ABI restrictions and explicit dispatch contract.

## Naked assembly functions

`@naked` applies to file-scope definitions containing exactly one unbound native
assembly block. It suppresses compiler-generated parameter storage, prologues,
epilogues and returns. It is runtime-only and currently limited to the native
x86-64 scalar/pointer ABI subset. See [standalone assembly functions](inline-assembly.md#standalone-assembly-functions-naked)
for the programmer's ABI and control-flow responsibilities.

## Optimization and inlining

`@inline`, `@noinline`, and `@optimize(0..3)` control runtime optimization
of function definitions. See [definition-local controls](optimization.md#definition-local-controls)
for the exact pass sets, restrictions, and interaction with global optimization.
