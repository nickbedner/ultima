# Distinct integer types

Unlike C's `typedef`, Ultima's `typedef` declares a new nominal type. `alias` is the transparent spelling. Both declarations are file-scope and can appear in headers.

```ult
alias u32 RawID;
typedef u32 TextureID;
typedef u32 MeshID;
alias TextureID TextureAlias;

TextureID texture = (TextureID)42;
TextureAlias copy = texture;
MeshID mesh = (MeshID)42;
u32 raw = (u32)texture;
```

A distinct type has the integer's size, alignment and representation. Its identity is separate from its representation and from every other `typedef` declaration. Aliases of a distinct type preserve its identity. No additional runtime storage, conversion functions, hidden dispatch or allocation is introduced.

- The first implementation accepts unshaped signed and unsigned integer types, including native-sized integers and transparent integer aliases. Distinct, floating-point, enum, SIMD, pointer and aggregate representations are not permitted as the base of a `typedef`.
- Integer literals and integer variables require explicit casts into a distinct type. Casts back to ordinary integer types use the existing integer cast semantics, including narrowing. Direct casts between unrelated distinct types are rejected; an explicit ordinary integer intermediate is required.
- Copying, parameter passing, returning, array elements, struct fields, raw pointers, exact same-type equality and inequality, compile-time evaluation, and function overload resolution preserve the nominal type.
- Arithmetic, ordered comparisons, bitwise operations, increment, switch selectors and implicit conversions are not supported on distinct values. Cast to an ordinary integer to request those operations.
- `is_distinct(T)` identifies an unshaped distinct type. `is_integer(T)` and `is_enum(T)` are false for it. `same_type` observes its nominal identity and shape. Layout queries use its integer representation.
- Global initializers use the existing explicit `@comptime` form, e.g. `global TextureID default_id = @comptime ((TextureID)0);`.
- Direct foreign scalar signatures and callback signatures are not enabled for these types. Use ordinary integer boundary types and explicit casts. Debug information currently uses the underlying integer type; nominal debugger names and cross-unit ABI validation remain future work.

There is no automatic type specialization or implicit code generation.
