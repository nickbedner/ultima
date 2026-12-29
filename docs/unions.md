# Untagged unions

A union is a nominal aggregate whose members overlap at offset zero. The syntax follows struct declarations, including an optional alias and a required semicolon after the closing brace.

```c
union value alias value {
  u32 integer;
  f32 real;
  u8[4] bytes;
};

global value data = {1065353216};
```

Without an alias, use `union value` as the type. Union and struct tags share the aggregate name namespace but explicit tag spellings must match the kind of the declaration.

An initializer must contain exactly one value. A positional initializer selects the first member; a designated initializer selects a named member. Storage outside the selected member is initialized to zero (padding within a selected aggregate is not specified).

```c
value data = {.real = 1.0};
value bytes = {.bytes = {[2] = 42}};
```

Automatic storage and returned values support all existing member types. Static storage (`global`, `persist`, and thread-local storage) supports a non-first numeric scalar when the first member also has numeric scalar storage, or a raw pointer when the first member is a raw pointer. Other non-first static selections are rejected rather than silently changing the ABI. The selected expression is evaluated once. The existing positional initializer behavior is unchanged.

For now the first member must be a scalar or pointer; subsequent members may also be structs, unions, and fixed-length arrays. Array member bounds must be positive integer literals. Array members can be indexed, queried for layout, and borrowed by functions; whole-array field assignments and copies are not yet supported. Union methods and member constants are not supported yet.

Member access and assignment use the ordinary dot and arrow operators. All members share storage, so writing one can change the representation read through another. The compiler does not track an active member, add a discriminant, or perform runtime membership checks. The programmer is responsible for valid interpretations of bits (especially pointers and booleans), and byte order is target-dependent.

`size` and `alignment` use the native target ABI. The union has the maximum member alignment and enough storage for the largest member rounded up to that alignment. `offset` is zero for every member. The native representation uses a zero-length alignment carrier, first-member scalar storage (integer bits for real/bool values), and explicit byte storage for the remainder. This preserves the complete storage when copying a union or passing/returning a union by value in Ultima. Pointers can be passed to C code with a matching native layout; by-value C FFI remains unsupported.

Unions can be local, global, persistent, nested in structs or other unions, and array elements. Aggregate copies, native Ultima parameters and returns, and separate compilation are supported. Use an enum alongside a union when an explicit tagged representation is needed.

Layout queries on union types and members are available during compile time. Union values themselves (including const declarations and compile-time functions manipulating them) are not yet supported by the scalar-slot compile-time evaluator.
