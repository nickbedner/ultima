# Storage duration and visibility

Ultima distinguishes storage duration from function visibility. There is no
`static` storage keyword.

```c
global u64 frame_count = 0;
persist i32 file_counter = 0;

internal u64 next_id() {
  persist u64 id = 0;
  id++;
  return id;
}
```

- `global` declares mutable file-scope data with program-long storage duration
  and internal linkage. It is visible to functions in the source unit, including
  functions defined before the declaration.
- `persist` declares mutable data with program-long storage duration. At file
  scope it has the same visibility as `global`. Inside a function or nested
  block the name is visible only in that lexical scope. Each declaration has
  separate storage; recursive calls and repeated loop iterations share the
  storage of that declaration.
- `thread_local` declares one independent mutable instance per native thread.
  At file scope it has internal linkage; at block scope its name is lexical
  and repeated calls in one thread share that declaration's instance.
  Use `thread_local` instead of combining it with `global` or `persist`.
- `internal` applies to a file-scope function definition. Its native symbol
  has internal linkage. It cannot modify `main` or an `extern` declaration.
- Ordinary local declarations retain automatic storage duration. `extern`
  continues to declare external functions; external data declarations are not
  yet implemented.

Local names and parameters take precedence over implicit instance fields,
which in turn take precedence over file-scope variables. Global variables
cannot collide with function names or struct aliases in the source unit.

## Initializers

Ordinary automatic scalar, pointer, array and record declarations require an explicit initializer or the `uninitialized` marker. Global, persistent, and thread-local objects are
initialized as native constant data; no function is executed to initialize
one, and no first-call guard or dynamic allocation is generated.

The current constant initializer forms are scalar literals (including negative
numeric literals), null pointers, aggregate literals, type-level struct
constants, layout queries (`size`, `alignment`, `offset`), and the address of a
previously declared non-thread-local global or persistent scalar, struct, or pointer variable.
Array initializers support literal lists or constant element fills. Initializing
from mutable variable values, calls, ordinary arithmetic expressions, pointer
arithmetic, or addresses of automatic locals is not supported. A layout query
can mention runtime expressions because it does not execute its operand.

```c
struct Point alias Point { f32 x, y; const ZERO = {0.0, 0.0}; };
global Point origin = Point.ZERO;
global i32 counter = 0;
global i32* counter_pointer = &counter;
global align(64) u8[4096] buffer = 0;
global u64 point_size = size(Point);
```

Explicit object alignment is supported for `global`, `persist`, and `thread_local`.
Large zero-filled arrays use LLVM zero-initialized aggregate storage, while
nonzero array fills may require compiler memory proportional to their length.

Persistent data is shared, not thread-local. Ultima does not implicitly
synchronize accesses; concurrent mutation requires programmer-managed
synchronization. It does not allocate objects on a general-purpose heap or
introduce an allocator interface. Modules and cross-unit data declarations are outside the current implementation.

## Explicitly uninitialized automatic storage

```c
align(64) u8[4096] scratch = uninitialized;
i32 value = uninitialized;
value = 42;
```

`= uninitialized;` requests ordinary automatic storage without initializer
stores, zeroing, or heap allocation. It works for scalar and SIMD values,
raw pointers, fixed arrays (including multidimensional and pointer arrays),
structs, unions, and fixed-size SoA/AoSoA/component-split storage. Type aliases
and explicit object alignment retain their normal meanings. Fixed-size split
storage without an initializer still defaults to zero; using the marker also
leaves its unused physical lanes uninitialized.

Every value must be written before it is read, including before compound
updates, copying whole records or accessing physical SIMD lanes. This is a
programmer obligation, not a definite-assignment analysis. Reads of unwritten
storage have undefined behavior; the contents are not guaranteed to be zero
or to retain a previous value. Bounds and type checking still apply.

The marker is contextual only when it is the complete declaration initializer
followed by a semicolon. If an identifier with that spelling is intended as a
value, parenthesize it (`i32 copy = (uninitialized);`). It is not a value or
an expression that can be assigned later. Uninitialized declarations cannot be
used for constants, globals, persistent or thread-local storage, view
descriptors, or executed during compile-time evaluation. Default view
initialization remains an empty descriptor, and binding still never initializes
backing memory.

## Explicit aggregate alignment

```c
align(64) struct Body alias Body { u8 kind; i32 id; };
struct WorkerState alias WorkerState {
  align(64) u64 completed;
  align(64) u64 pending;
};
```

`align(N)` on a struct sets its minimum ABI alignment, while `align(N)` on
fields sets their minimum alignment within the record. The compiler preserves
source field order and field types, inserting ABI padding as needed. Weaker
requests do not reduce natural alignment. Tail padding is included in `size`
and in array and pointer strides. `alignment`, `offset`, debug metadata and
contiguous view layout queries use the actual target ABI. Multiple fields in
one declaration each receive the requested alignment.

Aggregate alignment currently accepts literal powers of two from 1 through
4096. The backend diagnoses requests it cannot represent on the selected
LLVM target. Explicit union alignment and split layouts of explicitly aligned
records are not yet supported. This differs from object-only `align(N)`, which
can overalign a particular storage declaration without changing its type.
No runtime allocation or extra logical fields are introduced. Foreign ABI
compatibility for over-aligned by-value records is not promised.

## Native thread-local storage

```c
thread_local u32 worker_index = 0;
thread_local align(64) u8[4096] scratch = 0;

u32 next_id() {
  thread_local u32 id = 0;
  id++;
  return id;
}
```

LLVM emits native TLS objects; no optional threading library is required.
Each native thread starts with its own constant initial values, and storage
lasts for that thread. Arrays, structures, pointers and layout queries use
the normal storage rules. Taking an address during runtime is allowed; a TLS
address is not a constant initializer, even for another TLS object. Do not
use an address after its owning thread exits. Sharing a TLS address with
another thread requires appropriate synchronization and platform support.
The compile-time interpreter cannot read or modify TLS values. Header-defined
TLS objects follow the existing internal-linkage rules: separately compiled
units have separate declarations. No dynamic initializers or destructors are
generated. See `threads.md` for dynamically allocated OS TLS keys.
