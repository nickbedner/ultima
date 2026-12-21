# Memory primitives

Ultima exposes memory mechanisms rather than imposing an allocation policy.
There is no built-in general-purpose heap allocator, garbage collector,
reference counting, or `new`/`delete` operation. Raw pointers carry neither
ownership nor bounds information. Allocation strategies can be implemented
in ordinary code once the platform memory operations are available.

## Object size and alignment

```c
struct Record alias Record {
  u8 tag;
  i64 value;
};

u64 bytes = sizeof(Record);
u64 alignment = alignof(Record);
u64 array_bytes = sizeof(Record[1000]);
u64 pointer_bytes = sizeof(void*);
```

`sizeof(Type)` returns the allocation size in bytes, including trailing
padding. `alignof(Type)` returns its required ABI alignment in bytes. Both
produce `u64` constants using the native LLVM target data layout. Fixed-size
arrays, primitive types, named structs, and raw pointers of any depth are
supported. A bare `void` or a void array has no object layout and is rejected.
For example, on the current x86-64 target, `Record` occupies 16 bytes and
has 8-byte alignment. Pointer and struct layouts depend on the target.
These operators take a type, not a value expression. Array lengths still
require positive decimal integer literals.

## Explicit casts

```c
i32 count = 300;
u8 low_byte = (u8)count;
r64 distance = (r64)count;
i32 whole = (i32)3.75;
```

Casts are unary expressions and bind before multiplication or addition.
Integer casts truncate to the target width or extend according to the
source signedness. Same-width signed/unsigned casts preserve bits.
Numeric casts may lose precision. Float-to-integer casts truncate toward
zero and cause a runtime error if the truncated result is out of range or
the source is NaN or infinity. Float narrowing uses ordinary LLVM
floating-point conversion semantics. Existing implicit conversion rules
are unchanged; casts to and from `bool`, `char`, and `str` are not provided.

## Untyped pointers

```c
void* identity(void* address) {
  return address;
}

i64 main() {
  i32[4] values = {10, 20, 30, 40};
  void* raw = identity((void*)values);
  i32* typed = (i32*)raw;
  typed[2] = 99;
  print(values[2]);
  return 0;
}
```

`void*` is an opaque address. It may be stored, passed, returned, compared
with a compatible pointer or `null`, or placed in a struct. Direct
indexing, dereferencing and pointer arithmetic on `void*` are rejected:
cast to a complete pointed-to type first. `void**` is a pointer to a
pointer and can be dereferenced or advanced normally.

Pointer conversions between different pointee types or depths require
an explicit cast, including conversions to and from `void*`. For named
struct pointers, `(struct Record*)raw` and `(Record*)raw` are both valid
if the latter name is an alias. Explicit casts can decay a fixed array
or borrowed array parameter to a raw address. Casting never copies or
allocates the pointee. The programmer must ensure correct alignment,
compatible storage, lifetime, and bounds when accessing it.

On the current native 64-bit targets, addresses can also be converted to
and from `u64` explicitly:

```c
u64 address = (u64)typed;
i32* next = (i32*)(address + sizeof(i32));
```

`u64` is not a portable pointer-sized integer on every possible target.
The pointer-sized integer types are planned separately. There is no
implicit integer-to-pointer conversion; use `null` for a null pointer.

## Platform allocation

Virtual address reservation, page commitment/decommitment, memory
protection and release are not implemented yet. Neither are external
function declarations, bitwise operators, and the raw memory library.
These are prerequisites for writing platform-backed arenas and other
custom allocators entirely in Ultima. No heap allocation functions are
introduced by the type-query and cast implementation.
