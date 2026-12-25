# Control flow

## Implemented today

Ultima supports `if`/`else`, `while`, `for`, `break`, `continue`, `return`, and
integer/enum [switch statements](switch.md). A switch case breaks implicitly.
`break` exits the innermost loop or switch; `continue` targets the innermost
loop. Loop attributes are [optimization hints](optimization.md#loop-local-controls).

## Labeled escapes (planned)

The previous numeric escape-depth proposal is replaced by lexical labels:

```ult
outer: for (i32 x = 0; x < 4; x++) {
  for (i32 y = 0; y < 4; y++) {
    for (i32 z = 0; z < 4; z++) {
      if (x == 2 && y == 2 && z == 2)
        escape outer;
    }
  }
}
```

Proposed initial contract:

- `label: for (...)` and `label: while (...)` name a structured loop.
- `escape label;` exits that enclosing loop, including every intervening loop,
  switch and block, and resumes after the labeled statement. It does not execute
  the escaped loop's increment or condition again.
- Labels are lexically resolved within the current function. Unknown labels,
  non-enclosing targets, and ambiguous duplicate active labels are errors.
- No arbitrary `goto`, backward jump, entry into another scope, cross-function
  transfer, or numeric escape depth is introduced by this feature.
- Ordinary `break`, `continue`, and `return` retain their current meanings.
- When `defer` is implemented, all exited scopes must run their deferred actions
  in the defined unwind order. The compile-time interpreter should match runtime
  control flow wherever those constructs are supported.

The initial proposal deliberately limits targets to loops. Whether labels should
also name standalone blocks or switches, and whether a named `continue` is
useful, remain open questions. Label names and the `escape` syntax are not yet
implemented or reserved by this document change.

Implementation acceptance criteria include nested loops/switches, multiple
labels, ordinary break/continue behavior, invalid targets, label lifetime,
compile-time execution, and LLVM lowering to the correct loop-exit block.

## Other planned control flow

Switch expressions, range and multiple-value cases, explicit fallthrough,
unchecked `jump`, variant matching, and `defer` remain separate features.
Unchecked dispatch must specify its valid input domain and out-of-domain
behavior before use. See [switch statements](switch.md).
