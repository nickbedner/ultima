# Arrays and pointers

Fixed-size arrays use type-first syntax and own contiguous local storage.

```c
i32[37] values = 0;
i32[3] a = {10, 20, 30};
i32[3] b = a;
b = a;
b = 50;
```

Owned array bounds are positive compile-time integer expressions. There is no arbitrary
4096-element maximum: object sizes must fit the native addressable range,
and available stack memory remains a practical limit. An initializer is
required. Braced lists contain exactly the declared number of elements;
scalar fills evaluate the expression once, then store it in every element.
Array copies require matching element types and known, equal lengths.
Struct elements are copied by value; immutable `str` elements copy references.
Copying uses overlap-safe memory movement.

```c
const COUNT = 4;
i32[COUNT * 2] values = 0;
```

Bounds are evaluated by the same interpreter as `const` and `@comptime`,
without runtime variables or parameters. Previously declared visible constants
and eligible scalar function calls are allowed. The inferred expression type
must be an integer (not `bool`, `char` or a floating-point type), and its
result must be positive and representable as `i64`. Native object-size checks
still apply. Local, global and persistent arrays support computed bounds,
including arrays of struct values and callbacks. Type queries can also use
computed bounds, for example `size(i32[COUNT * 2])`.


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

Bounded parameter declarations accept positive compile-time integer expressions.
All three receive an address, not an array copy. A bounded parameter
exposes the specified number of elements. The caller must have a statically
known bound at least as large as the parameter bound. Indexing a bounded
array checks its bounds, including when the actual argument is larger.
Unsized parameters do not carry a length and cannot be filled or copied as a
whole. They and raw pointers have unchecked indexing. Raw pointer parameters
can be reassigned or advanced without changing the caller's pointer variable.
Changes to pointee elements do change the caller's storage.

A native SoA field column can satisfy the same bounded signature without a
copy (for example `update(p.position)`). Numeric scalar elements of fixed
arrays and bounded borrowed parameters support compound assignments such as
`values[i] += dt`. A bounded parameter can be forwarded to another function
with the same or a smaller bound. The declared prefix is the only accessible
range through that parameter. Bounded scalar and numeric SIMD array borrows
also work in the compile-time evaluator under its automatic-storage rules.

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
rules apply to both arrays and pointers. Multidimensional arrays and built-in
heap allocation are not implemented yet. Fixed-array returns are supported
(see [Compile-time execution](compile-time.md)). Whole-vector indexed compound
updates (`positions[i] += velocity * dt`) and bounded numeric scalar element
compound updates are supported, including scalar updates through unsized array
parameters and raw-pointer indices or dereferences. Numeric scalar places and
pointer-valued places support postfix `++`/`--` statements. Parenthesize an
explicit dereference for postfix updates (`(*p)++`); `*p++` is rejected to avoid
C-style precedence ambiguity. Pointer-valued places
also support element-scaled `+=` and `-=`. Raw pointers and unsized array parameters
have no known element bound; the programmer controls memory validity. The compiler
currently does not perform lifetime analysis for raw pointers.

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
pointer; pointer-to-array types are not implemented. Pointer arrays require
explicit address-of an element to obtain a pointer-to-pointer.

Pointer arithmetic scales by the pointed-to storage type, including
pointer-sized slots when the pointee is itself a pointer. Functions can
return raw pointers of any supported depth. A returned pointer carries no
bounds or ownership information. Never return a pointer to a local variable
or local array whose lifetime ends when the function returns. The compiler
currently does not detect dangling pointers. `void*` and explicit pointer
casts are described in [Memory primitives](memory-primitives.md).

## Pointer differences and ordering

```c
i32[8] values = 0;
i32* begin = values;
i32* end = begin + 8;
isize count = end - begin;
while (begin < end) {
  *begin = 42;
  begin++;
}
```

Subtracting two raw pointers with identical pointee types and pointer depth
returns an `isize` element count, not a byte count. Negative and zero
results are valid. The stride includes struct padding and is the size of
an address for pointers to pointers. Both pointers must refer to the same
live array/storage sequence (including its one-past-end address), and the
result must be representable as `isize`. These are programmer obligations,
not runtime checks. `void*` has no element stride, so subtraction requires
an explicit cast (for example to `u8*` for byte distances).

The relational operators `<`, `<=`, `>` and `>=` compare unsigned virtual
addresses of compatible raw pointers. Compatible `void*` values can also
be ordered. A bare `null` literal is only supported for equality/inequality,
not ordering or subtraction. Neither operation dereferences the pointers.
No implicit array decay occurs in these operations; first assign the array
to a raw pointer or explicitly cast it. No allocator or lifetime tracking
is introduced.

## Data layouts

Ordinary arrays of structs use AoS storage. Fixed-size local `soa` declarations
provide separate contiguous field columns; AoSoA remains planned. See
[Native data-oriented layouts](data-layouts.md) for the initial restrictions.

## Runtime-bounded non-owning views

See [non-owning memory views](memory-views.md) for `view T[]` descriptors.
Unlike existing unsized array parameters, indexing checks a runtime length.
Views allocate no backing storage and have no ownership or growth policy.

## Fixed arrays of raw pointers

```ult
i32 a = 10;
i32 b = 20;
i32*[3] slots = {&a, &b, null};
slots[0][0] += 1;
i32** first = &slots[0];
*first = &b;
i32*[3] copy = slots;
```

Pointer arrays store pointer slots inline, not their pointees. The outer index
is checked against the declared literal extent (up to `INT32_MAX`, subject to
native object-size limits). Pointee indexing is ordinary unchecked raw-pointer
access. Braced declarations require exactly the declared count; a pointer or
`null` broadcasts to all slots. Equal-length arrays with identical nominal
pointee types can be copied. Copies preserve the pointer values, not the
pointed-to objects. Fields and persistent declarations follow the same storage
rules; persistent initializers must satisfy existing constant restrictions.

This stage supports single-level pointer elements, including `void*`. Explicit
`&slots[i]` can be passed to a compatible `T**` parameter. Pointer-array parameter
and return declarations, automatic pointer-array decay, multidimensional pointer arrays,
compile-time pointer storage, and pointer-array element depths greater than one
are not yet supported. No allocation or lifetime management occurs.

## Fixed multidimensional arrays

```ult
f32[64][64] heightmap = 0;
u16[32][32][32] voxels = 0;
i32[2][3] grid = {{1, 2, 3}, {4, 5, 6}};

heightmap[3][7] = 10.0;
voxels[1][2][3] = 7;
grid[0] = grid[1];
i32[3] row = grid[0];
```

Two or three dimensions are supported, each a positive literal from 1 through
65535, subject to native object-size limits. The last dimension varies fastest:
for `T[A][B][C]`, the offset of `[a][b][c]` in elements is `(a*B+b)*C+c`.
Storage contains nested inline arrays, with normal ABI element size and alignment.
Each index is checked against its own dimension (not just the total size).

Scalar or record fill expressions are evaluated once for the entire array.
Nested braced lists must match each dimension; matching array shapes copy
independent storage. Row and plane selection supports copying and fills; a
one-dimensional row can be passed to a compatible bounded array parameter.
Individual element pointers require explicit `&grid[i][j]`. Full multidimensional
arrays cannot decay into scalar pointers or be passed as one-dimensional arrays.
`size(grid)`, `size(grid[0])`, and `size(i32[2][3])` query the corresponding object.

Local and persistent declarations and ordinary struct fields support scalar,
numeric SIMD and record elements under their existing initialization rules.
The compile-time evaluator supports eligible numeric and aggregate values subject
to its existing budget. Explicit multidimensional parameter/return types, arrays
of pointers with multiple dimensions, pointers to multidimensional arrays, explicit standalone
multidimensional `const` declarations and split-layout array fields remain outside
this stage. There is no allocation or hidden pointer per row.

## Pointers to fixed arrays

```ult
i32[8][16] grid = 0;
i32[16]* row = &grid[0];
(*row)[5] = 42;
row++;
row[0][2] = 7;
```

`T[N]*` is a single raw pointer to an inline one-dimensional array of N
elements. It is distinct from `T*` and `T*[N]`. The literal extent must be
positive and no greater than INT32_MAX, subject to native object-size limits.
`&array` or `&grid[i]` selects the full contiguous array; there is no implicit
conversion from an array or scalar pointer to this type. `p[i]` selects a
whole array and `(*p)[j]` or `p[i][j]` selects an element with the known inner
bound. The outer pointer index is unchecked, as with ordinary raw pointers.
Pointer addition, subtraction, increments and differences use the ABI size
of the whole array. Matching arrays can be copied or passed to existing
bounded array parameters after dereferencing.

Automatic local declarations and ordinary function parameter and return
types are supported. Array-pointer fields, persistent pointer-to-array
declarations, additional pointer indirection, pointers to multidimensional
arrays and compile-time pointer storage are not supported in this stage.
No allocation, lifetime tracking or ownership is introduced.

## Designated array initializers

```c
i32[256] lookup = {
  [10] = 100,
  [20] = 200,
  [50] = 500,
};
```

A designated list initializes selected elements; all other elements start at zero (null for pointer elements). Indices must be compile-time nonnegative integer or enum expressions within the declared extent. Duplicate indices are errors, and each explicit value is evaluated once in written order. Nested array fields and multidimensional arrays can use nested braces or chained selectors such as `[2][3] = 42` and `[1].health = 100`. Chained paths cannot overlap. Positional and designated entries may share a brace list: `{10, 20, [5] = 50, 60}` initializes indices 0, 1, 5 and 6. After a chained designator, the next positional entry selects the next sibling, ascending to the next enclosing sibling when necessary. Braces are still required for nested element lists (no implicit brace elision). Pure positional lists retain their exact-count rules. Direct SIMD lane designators and traversal through union members are not supported.
