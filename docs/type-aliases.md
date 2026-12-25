# Transparent type aliases

A file-scope declaration `alias T Name;` introduces an alternative spelling of an
existing type, not a distinct nominal type or a wrapper. Alias declarations can
appear in `.hult` headers, including selected file-scope `@comptime if` branches.
Declare aliases before using them in type declarations. Header identity guards
continue to prevent duplicate inclusion.

```ult
alias u32 EntityID;
alias EntityID ResourceIndex;
alias simd f32[3] Position;
alias simd f32[8] Batch;
alias mask[8] Active;
alias i32[16] Row;
alias Row* RowPointer;

Position twice(Position p) { return p * 2.0; }
void clear(Row row) { row = 0; }
```

`Position` and `simd f32[3]` have the same type ID, native ABI, size, alignment,
assignment rules, swizzles and arithmetic. A numeric SIMD alias can also be used
with the existing vector-constructor rules, e.g. `Position(1, 2, 3)` or
`Batch(0.0)`. This works for native SIMD widths beyond game-vector widths and
requires no separately maintained compiler list of constructor names. Mask aliases
support the underlying mask operations and initialization syntax.

Aliases can name scalars, enums, callbacks, earlier declared nominal structs and
unions, raw pointers, fixed arrays, pointer arrays, multidimensional arrays and
supported pointers to arrays. A nominal alias preserves its original record or
enum identity. It does not make otherwise distinct records interchangeable.
`alias struct Node Node;` provides a bare name for an earlier tagged record.
Enum members can be qualified by an unshaped enum alias. Use of an alias in a
function declaration and of its underlying type in the definition is compatible.

Alias declarations do not allocate storage or introduce a new runtime type, ABI,
or debug representation. Layout queries and code generation use the canonical
underlying type and shape. Type aliases are not overload discriminators: signatures
that differ only by alias spelling have the same parameter types.

## Current limits

- File scope only; alias targets must already be known. Aggregate aliases refer to
  previously declared source records, not the legacy synthesized matrix aliases.
- Alias array extents must be positive integer literals. Existing shape and type
  restrictions still apply at each use site. A suffix on an unshaped alias works
  like the equivalent ordinary type; pointer suffixes on raw-pointer aliases and
  supported one-dimensional fixed-array aliases also work. Additional array
  suffixes on an already-shaped alias and unsupported pointer composition are
  rejected rather than silently changing layout.
- Explicit aliases of the legacy game-vector names must appear before their first
  built-in type use. Built-in game-vector and matrix names remain available during
  the transition to a source-level mathematics library. Generic SIMD operations
  remain part of the core language.
- Alias names must not collide with existing type aliases, enum or callback names,
  file-scope function names, or file-scope value names. Local names should avoid
  colliding with alias spellings to keep declaration and cast syntax unambiguous.
- `typedef` and distinct scalar newtypes are not introduced by this feature.
  Transparent aliases neither allocate nor provide separate nominal type identity.
