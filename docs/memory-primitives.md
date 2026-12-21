# Memory primitives

Ultima exposes memory mechanisms rather than imposing an allocation policy.
There is no built-in general-purpose heap allocator, garbage collector,
reference counting, or `new`/`delete` operation. Raw pointers carry neither
ownership nor bounds information. Allocation strategies can be implemented
in ordinary code once the platform memory operations are available.

## Layout names

`size` and `alignment` replace the previous `sizeof` and `alignof` names.
`size`, `alignment`, `offset` and `align` are contextual names: variables
and fields can use them, but functions cannot be declared with these names.

## Explicit storage alignment and field offsets

```c
align(64) u8[256] buffer = 0;
align(16) r32[4] vector = 0.0;
u64 member_offset = offset(Record, value);
```

`align(N)` requests a minimum storage alignment for a local, global or
persistent scalar, pointer variable, struct object or fixed array. N may be
a compile-time integer expression, including named constants or eligible
scalar function calls. Its value must be a positive power of two, at most
536870912 (current compiler limit). The natural ABI
alignment is never weakened. Large stack alignments may exhaust stack space.
The modifier does not alter the type layout, pointer pointee alignment,
array element stride, or the result of `alignment(expression)`.
Struct type, field and parameter alignment are not yet supported. `offset(Type, field)` returns the byte offset of a direct field,
including ABI padding, as a compile-time `u64`. Explicit struct tags and
aliases are both accepted. Add offsets to traverse nested fields.

## Object size and alignment

```c
struct Record alias Record {
  u8 tag;
  i64 value;
};

u64 bytes = size(Record);
u64 alignment = alignment(Record);
u64 array_bytes = size(Record[1000]);
u64 pointer_bytes = size(void*);
```

`size(Type)` returns the allocation size in bytes, including trailing
padding. `alignment(Type)` returns its required ABI alignment in bytes. Both
produce `u64` constants using the native LLVM target data layout. Fixed-size
arrays, primitive types, named structs, and raw pointers of any depth are
supported. A bare `void` or a void array has no object layout and is rejected.
For example, on the current x86-64 target, `Record` occupies 16 bytes and
has 8-byte alignment. Pointer and struct layouts depend on the target.
Both operators also accept expressions:

```c
i32[128] values = 0;
i32* pointer = values;
u64 array_size = size(values);       // 512
u64 pointer_size = size(pointer);     // native pointer size
u64 element_size = size(*pointer);    // 4
u64 element_alignment = alignment(values[0]);
```

The operand is type-checked but never evaluated. Calls, memory loads,
index calculations and runtime checks inside it are not emitted. Normal
compile-time diagnostics still apply (including a literal out-of-bounds
index). Numeric expressions use their inferred type without a destination
context. A `str` query measures the reference, not the string contents.
`alignment` reports the ABI requirement, not the observed address alignment.
An owned array retains its full extent; borrowed bounded and unbounded
array parameters report the size and alignment of a native pointer, not
the referenced storage. A bare name or `name[integer]` resolves to a local
variable first, then to a struct alias; use `struct Tag` to disambiguate.
Array type lengths accept positive compile-time integer expressions. Bare
`null` and calls returning `void` have no complete object type.

All three layout queries (`size`, `alignment`, `offset`) may be evaluated
inside `const` declarations, `@comptime` expressions and compile-time functions.
They use the same native target ABI information as normal code generation.
See [Compile-time expressions](compile-time.md) for details.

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
i32* next = (i32*)(address + size(i32));
```

`u64` is not a portable pointer-sized integer on every possible target.
Use `usize` for a native-width unsigned address instead. There is no
implicit integer-to-pointer conversion; use `null` for a null pointer.

## Platform allocation

Virtual address reservation, page commitment/decommitment, memory
protection and release are provided by the optional memory library, as
are raw byte operations. External function declarations and bitwise
operators let programmers build their own allocation strategies. No
heap allocation functions are introduced by layout queries or casts.
