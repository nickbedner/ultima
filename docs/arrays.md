# Arrays and pointers

Fixed-size arrays use type-first syntax and own contiguous local storage.

```c
i32[37] values = 0;
i32[3] a = {10, 20, 30};
i32[3] b = a;
b = a;
b = 50;
```

Array bounds are positive decimal integer literals. There is no arbitrary
4096-element maximum: object sizes must fit the native addressable range,
and available stack memory remains a practical limit. An initializer is
required. Braced lists contain exactly the declared number of elements;
scalar fills evaluate the expression once, then store it in every element.
Array copies require matching element types and known, equal lengths.
Struct elements are copied by value; immutable `str` elements copy references.
Copying uses overlap-safe memory movement.

## Parameters

```c
void clear(i32[37] values) { values = 0; }
void set(i32[] values) { values[0] = 10; }
void iterate(i32* values, u64 count) {
  for (u64 i = 0; i < count; i++) {
    print(*values);
    values++;
  }
}
```

All three receive an address, not an array copy. A bounded parameter
exposes the specified number of elements. The caller must have a statically
known bound at least as large as the parameter bound. Indexing a bounded
array checks its bounds, including when the actual argument is larger.
Unsized parameters do not carry a length and cannot be filled or copied as a
whole. They and raw pointers have unchecked indexing. Raw pointer parameters
can be reassigned or advanced without changing the caller's pointer variable.
Changes to pointee elements do change the caller's storage.

## Raw pointers

```c
i32[4] data = 0;
i32* p = data;
p++;
*p = 12;
i32* q = p + 1;
q = &data[0];
q += 2;
```

`T*` accepts an array, compatible pointer, or the address of a scalar or
indexed element. `*p` dereferences; `p[n]` indexes relative to the pointer.
`p + n`, `p - n`, `p++`, `p--`, `p += n`, and `p -= n` move by elements, not
bytes. Raw pointers do not track lifetime or bounds: the
programmer must ensure accesses refer to live storage. Pointer arithmetic is
restricted to raw pointers; convert an array to a raw pointer first.

Arrays can contain primitive or named struct elements. Struct tag and alias
rules apply to both arrays and pointers. Array returns, multidimensional
arrays, ordered pointer
comparisons/subtraction between pointers, indexed compound updates, and heap
allocation are not implemented yet. The compiler currently does not perform
lifetime analysis for raw pointers.

Raw pointers support `null` and equality/inequality with compatible raw
pointers. They may be stored as struct fields; see [Structs](structs.md).

## Multiple levels of indirection and pointer returns

```c
void rebind(i32** target, i32* source) {
  *target = source;
}

i32* get_element(i32[] values, i32 index) {
  return &values[index];
}

i64 main() {
  i32[4] values = {10, 20, 30, 40};
  i32* p = values;
  i32** pp = &p;
  rebind(pp, get_element(values, 2));
  **pp = 99;
  print(values[2]);
  return 0;
}
```

Each `*` adds one level of indirection. Taking the address of a pointer
variable or field adds a level, while dereferencing or indexing a raw
pointer removes a level. Pointer depth and nominal pointee type must match
for assignment, calls, returns, and equality. `null` can initialize any raw
pointer type. Array-to-pointer decay remains a conversion to a single-level
pointer; pointer-to-array and arrays of pointers are not implemented.

Pointer arithmetic scales by the pointed-to storage type, including
pointer-sized slots when the pointee is itself a pointer. Functions can
return raw pointers of any supported depth. A returned pointer carries no
bounds or ownership information. Never return a pointer to a local variable
or local array whose lifetime ends when the function returns. The compiler
currently does not detect dangling pointers. `void*` and explicit pointer
casts are described in [Memory primitives](memory-primitives.md).
