# Switch statements (README parity, initial stage)

A switch evaluates its selector once. The selector must have an integer or
nominal enum type. Every `case` has one constant value compatible with that
selector: an integer literal (including negative values), a named scalar
constant, an enum member, or an explicitly materialized `@comptime` value.
Use `const` or `@comptime` for computed labels. Duplicate values, narrowing,
and incompatible enum types are rejected. There may be at most one `default`,
which can appear anywhere. No match and no default is a no-op.

```ult
switch (state) {
  case 0: print(10);
  case 1: print(20);
  default: print(30);
}
```

Cases have separate lexical scopes and never fall through, even if empty.
`break` exits the innermost loop or switch; `continue` targets the innermost
loop. Return and nested switches work normally. The compiler validates all
case bodies, including unreachable ones. The compile-time interpreter also
supports switch. LLVM receives a native switch instruction so it can choose
the appropriate dispatch strategy for the target and optimization level.

Range labels, multiple values per case, switch expressions, explicit
fallthrough, variant cases and unchecked `jump` are subsequent parity stages.

For the planned labeled `escape` syntax and its interaction with nested
loops and switches, see [Control flow](control-flow.md).
