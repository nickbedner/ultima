# Structs

Struct tags and aliases are different namespaces. A declaration without an alias
must use `struct S`. An optional alias enables a bare type name:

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
individual fields instead. Field compound assignments (`p.health += 1`),
array fields inside structs, arbitrary aggregate equality, and member-access
chaining on function call results are not implemented yet.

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
one copy does not reassign the field in the other copy.

Raw pointers can compare for equality or inequality with a compatible raw
pointer or `null`. Dereferences and pointer arithmetic are unchecked. Null,
dangling, and out-of-range accesses are not valid. Do not use a pointer after
its target's lifetime ends. There is no automatic allocation or lifetime
tracking. Pointer fields can have multiple levels of indirection, and
functions can return pointers. Compound field updates and heap allocation
remain unsupported. See [Arrays and pointers](arrays.md).
