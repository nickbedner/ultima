# Enumerations

Declare an enum at file scope, before using its type or members:

```c
enum entity_type : u8 {
  NONE,
  PLAYER,
  ENEMY = 10,
  PROJECTILE,
}

entity_type choose(bool enemy) {
  if (enemy) return entity_type.ENEMY;
  return entity_type.PLAYER;
}

const DEFAULT = choose(false);
global entity_type current = DEFAULT;
```

An enum requires an integer underlying type. Its native size, alignment and
value representation are exactly those of that type. It does not add a tag,
metadata or runtime allocation. The name is a nominal type, distinct from the
underlying integer and every other enum. No `struct` keyword or `alias` is
needed at use sites. Enum names cannot also be variable, function, struct,
struct-alias or callback type names.

The first implicit member is zero; subsequent implicit members are the previous
member's value plus one. Explicit values must be integer literals (optionally
negative). Both explicit and implicit values must fit the underlying integer
type. Member names must be unique within their enum; repeated numeric values
are allowed. A trailing comma and trailing semicolon are optional. Members are
qualified, e.g. `entity_type.PLAYER`, and are immutable values without addresses.

## Type rules

Same-type assignment, passing and returning enum values, `==` and `!=` are
supported. There is no implicit conversion between enums and integers or
between distinct enums, even if their underlying types match. Ordered
comparisons, arithmetic and bitwise operations require explicit integer casts.
`print` displays the underlying numeric value (not a member name).

```c
u8 raw = (u8)entity_type.PLAYER;
entity_type parsed = (entity_type)raw;
```

Explicit integer conversions use the normal integer cast rules, including
truncation and sign extension. Casting to an enum does not validate membership;
unnamed values are permitted. To convert between distinct enum types, first
convert to an integer. Direct enum/float casts are not supported. For bit masks,
operate on the underlying integer explicitly, then cast the result back if
needed. No dedicated flag-enum operations are introduced.

## Integration

Enums can appear in local, global and persistent variables, fixed arrays,
structs, raw pointers and ordinary native function signatures. They work in
scalar and aggregate `const` declarations, compile-time functions,
`@comptime if`, and layout queries (`size`, `alignment`, `offset` on fields).
They can be declared in `.hult` files and used across compilation units.
Include the same shared declaration in every unit for ABI consistency. Token
cache entries are automatically invalidated when lexer definitions change.

A file-scope `enum` declaration generates no native data or code by itself.
Explicit runtime integer-to-enum casts in persistent initializers should be
folded with `@comptime` or via a `const` declaration, following existing
storage-initializer rules.

Enum type declarations are dynamic. Their compilation-local IDs reserve five
bits for the underlying integer representation and do not overlap callbacks,
vectors or the two built-in enum types. The ID space supports 33,554,430 user
enum types, subject to available memory and backend resources.
The number of members per enum is dynamic, bounded by available compiler
memory and the signed 32-bit count range. This does not relax the underlying
integer value range: repeated numeric values are allowed, but implicit
increment beyond the maximum representable value is still rejected.
Enum definitions and explicit member initializers
are processed in declaration order, not evaluated as arbitrary compile-time
expressions. By-value enum types are not currently accepted in `extern`
functions or callback signatures; the existing fixed-width integer FFI or
pointer interface can be used instead. Switch coverage of all declared numeric
values is recognized without a default; unmatched representations are checked
errors in such switches. Enum reflection remains unimplemented.
