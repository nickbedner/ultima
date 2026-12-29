# Structs

Struct tags and aliases are different namespaces. A declaration without an alias
must use `struct S`. An optional alias enables a bare type name. The custom
`vec3` in the following examples is a user-defined structure. Do not import
the standard library aliases into the same scope if you use this name. For
ordinary game math, use the [SIMD vector aliases](vectors.md) instead.

```c
struct vec3 alias vec3 {
  r32 x;
  r32 y;
  r32 z;
};

struct Player alias Player {
  str name;
  vec3 position;
};

Player hero = {"Hero", {1.0, 2.0, 3.0}};
```

## Nested structs

A struct can contain another named struct. Fields use the same tag/alias rules
as variables. Nested values can be initialized with nested ordered braces,
or by copying another value of the exact nominal type. Forward definitions work:

```c
struct Player { struct Position position; };
struct Position { i32 x; i32 y; };
```

Read and write members with chained access, e.g. `player.position.x`.
Structs may not directly or indirectly contain themselves **by value**.
That would require an infinitely large memory layout. A pointer field, however,
can refer to its own type or another type declared later.

## Arrays of structs

Array sizes remain part of the type, not the variable name:

```c
vec3[2] positions = {{1.0, 2.0, 3.0}, {4.0, 5.0, 6.0}};
positions[0].x = 10.0;
vec3 copy = positions[0];
positions[1] = copy;
```

Without an alias, write `struct vec3[2] positions = { ... };`.
Owned arrays are local and fixed-size. Braced initializer lists must contain
exactly the declared number of elements. Bounded arrays check dynamic indices.
Arrays of structs support whole-array copies, scalar fills with a struct value, and borrowed function parameters; see [Arrays and pointers](arrays.md).

## Value semantics

Structs are nominal value types. Copying, passing, and returning a struct copies
all of its fields. Struct members of other structs are copied by value too.
Immutable `str` fields copy references to static UTF-8 text.

Structs cannot be printed directly or used in numeric arithmetic. Print
individual fields instead. Whole-vector fields support compound updates
(`p.position += velocity * dt`); numeric scalar fields support arithmetic,
integer bitwise and shift updates, and postfix `++`/`--` statements. Arbitrary aggregate equality is not implemented yet.

## Temporary aggregate access

```ult
struct Samples alias Samples { vec3 origin; i32[4] values; };
Samples make() { Samples s = {vec3(1,2,3), {1,2,3,4}}; return s; }
f32 y = make().origin.y;
i32 value = make().values[2];
i32[4] copy = make().values;
```

Returned ordinary aggregate values support read-only field selection, nested
record copying, vector swizzles and checked inline-array indexing. The receiver
is evaluated once per selection, before index expressions. Owned array copies
do not borrow the temporary. The backend may materialize a temporary in automatic
stack storage; no heap allocation is introduced. Compile-time access uses the
existing bounded aggregate evaluator.

Temporary fields are not writable places: address-of, pointer decay, mutable
array borrowing and method receivers are rejected. Pointer-valued member reads
and direct indexing of standalone array returns remain unsupported. Split
collection and view temporaries are not part of this feature.

## Inline fixed-size array fields

```ult
struct Chunk alias Chunk {
  u16[4096] blocks;
  u8[4096] lighting;
  u32 flags;
};
Chunk chunk = {0, 0, 0};
chunk.blocks[3] = 7;
chunk.lighting[3]++;
```

Arrays are stored inline, with target ABI element stride and alignment. A field
extent must be a positive integer literal. Scalar, SIMD and named value-struct
arrays are supported. In a struct initializer, a braced array-field list must
have exactly the declared number of elements; an unbraced element expression
fills the array after evaluating once, and a same-type, same-length array copies
its elements. Nested structure element lists use another level of braces.

Indexing checks the declared field extent; individual elements can be addressed
or updated, including through a struct pointer. Bounded array parameters can
borrow inline fields without copying. `chunk.blocks = 0` fills the field and
`chunk.blocks = other.blocks` copies an equal-sized array. Copying the containing
struct copies its inline arrays by value. Compile-time aggregate evaluation and
constant initializers also support these fields subject to existing evaluator
and persistent-storage restrictions.

Whole-field compound assignment, braced assignment outside initializers,
splitting array fields into
native data-oriented layouts remain unsupported. Raw pointers, as before,
are not compile-time evaluator storage.

Inline fields may also contain single-level raw pointers, e.g. `Node*[2] links;`.
These are pointer slots rather than nested value containment, so a record can
refer to its own type this way. Pointer-array fields support exact braced lists,
null or pointer fills and matching field copies; their pointees are never copied.
See [Arrays](arrays.md) for limitations.

## Pointer fields and recursive structs

```c
struct Node alias Node {
  i32 value;
  Node* next;
};

Node tail = {20, null};
Node head = {10, &tail};
Node* current = &head;
while (current != null) {
  print(current->value);
  current = current->next;
}
```

A pointer field can be initialized or assigned from a compatible raw pointer,
array, address, or `null`. Use `.` for a struct value and `->` for a raw
pointer to a struct. Member chains can mix both operators, as in
`head.next->value`. Pointers to primitive types also work as fields.
Only value-containment cycles are invalid; pointer links do not recursively
embed their target. The compiler checks nominal pointee types and the usual
struct tag/alias rules.

Copying a struct copies each pointer address, not the pointed-to object. The
copies can therefore refer to the same object. Reassigning a pointer field in
one copy does not reassign the field in the other copy. Pointer fields support
`+=`, `-=`, `++` and `--` with offsets scaled by the pointed-to type; arithmetic
on a `void*` is rejected.

Raw pointers can compare for equality or inequality with a compatible raw
pointer or `null`. Dereferences and pointer arithmetic are unchecked. Null,
dangling, and out-of-range accesses are not valid. Do not use a pointer after
its target's lifetime ends. There is no automatic allocation or lifetime
tracking. Pointer fields can have multiple levels of indirection, and
functions can return pointers. The language introduces no heap allocation. See [Arrays and pointers](arrays.md).

## Grouped fields, constants and methods

```ult
struct vec3 alias vec3 {
  f32 x, y, z;

  const ZERO = {0.0, 0.0, 0.0};
  const ONE = {1.0, 1.0, 1.0};

  f32 total() @expression @nodiscard {
    x + y + z;
  }
};

i64 main() {
  vec3 v = vec3.ONE;
  print(v.total());
  return 0;
}
```

Fields in a comma-separated declaration have the same complete type, including
pointer depth. A struct definition must end with a semicolon (`};`).
`f32` and `f64` are aliases of the existing `r32` and `r64` types.

A struct constant is an immutable, nominally typed aggregate value of the
containing struct. Its initializer is an ordered brace list of literals
(including nested brace lists); arbitrary constant expressions are not yet
supported. Access it through the struct alias, for example `vec3.ONE`. It can
be copied into a variable, passed by value or returned; it is not addressable.
Constants are checked even when unused, and do not occupy instance storage.
Direct field access or method calls on constant aggregate values require
copying the value to an addressable object first.

Instance methods are native functions with an implicit pointer to the receiver.
They are selected statically using the nominal struct type, and no receiver
copy, vtable, heap allocation or runtime dispatch is introduced. Dot calls
require an addressable struct value; arrow calls use a raw pointer to a struct.
A receiver expression is evaluated once. Parameters and local declarations
shadow unqualified field names. Plain field assignment writes through the
receiver; scalar, pointer and whole-vector field compound assignments also work through it. A method can
accept arguments or return any currently supported function result type.
Methods can overload by the number and types of explicit value parameters:

```ult
struct Player alias Player {
  vec3 position;

  void move(vec3 offset) {
    position += offset;
  }

  void move(f32 x, f32 y, f32 z) {
    position += vec3(x, y, z);
  }
};
```

`player.move(vec3(1))` and `player.move(1.0, 2.0, 3.0)` select different
functions during compilation. Exact matches outrank permitted implicit
conversions; equally ranked candidates are errors. Aliases do not distinguish
signatures, and return types alone cannot distinguish overloads. The receiver
is an implicit pointer in every signature, is evaluated once before explicit
arguments, and is not used to rank candidates. Overloaded methods use private
native symbols and must be defined in the same compilation unit. Explicit
pointer, array and callback parameters and pointer-shaped returns are not yet
supported in overload sets.

Bare calls to other instance methods are not yet resolved implicitly. Methods
on temporary struct values, external methods and type-level functions are not
supported. Instance methods remain runtime-only. Ordinary functions and explicit
by-value struct arguments retain their existing semantics.

## Data-oriented storage

A fixed-size local `soa` collection derives contiguous columns from an earlier
logical struct definition with supported scalar or SIMD fields. See
[Native data-oriented layouts](data-layouts.md) for the current subset and
planned AoSoA. Ordinary struct and array layouts remain unchanged.

### Multidimensional inline fields

```ult
struct Grid alias Grid {
  i32[2][3] cells;
  vec3[2][2] points;
};

Grid g = {{{1,2,3},{4,5,6}}, vec3(0)};
g.cells[1][2] += 5;
```

Each dimension is inline, contiguous, and independently bounds checked. See
[arrays](arrays.md) for literal extent limits, initializer and row-copy rules.

## Designated initializers

An ordinary struct can be initialized by field name rather than field position:

```ult
struct Player alias Player {
  f32 x, y;
  f32 speed;
  i32 health;
};

Player player = {
  .health = 100,
  .speed = 5,
};
```

Fields may be written in any order. Initializer expressions execute once, in written order. Omitted fields are zero-initialized, including numeric SIMD lanes, inline arrays, nested records and null pointer fields. Nested braces may themselves contain designated fields. A trailing comma is allowed. Unknown and duplicate field names are errors. Positional initializers retain their existing exact-count rule.

This stage supports ordinary struct literals, including array elements and compile-time evaluation for the existing supported aggregate types. Chained designators select inline subobjects directly, for example `.transform.position`, `.inventory[3]`, or `.children[1].health`. They may be interleaved with other named fields. Equal paths and parent/child overlaps are errors; omitted subobjects remain zero. Paths cannot traverse pointers, SIMD lanes, unions or compiler-generated layout descriptors. A list can mix positional and designated entries, for example `{25, .cooldown = 0.5}`. A positional entry following a designator continues at the next declared field or array element; following a chained selector it continues at the next sibling, ascending when that level is exhausted. No implicit brace elision is introduced. Any overlapping initialization remains an error. Union designators are described in [Untagged unions](unions.md). Native view descriptor literals cannot use field designators.
