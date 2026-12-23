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

## Planned native game vectors

The native `simd f32[2]`, `simd f32[3]`, and `simd f32[4]` types already
provide component-wise operators. The next game-math stage will add convenient
`vec2`, `vec3`, and `vec4` spellings. Named components, scalar broadcasting
and further math operations will be specified and tested separately. See
[Native SIMD vectors](vectors.md) for three-lane storage and ABI details.
