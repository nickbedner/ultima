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

An explicit initializer is required. Global, persistent, and thread-local objects are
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
struct Point alias Point { f32 x, y; const ZERO = {0.0, 0.0}; }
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
