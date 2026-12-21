# Raw memory operations

The optional library `lib/memory.c` provides byte-level operations in addition to
[virtual memory](virtual-memory.md). These functions do not allocate, release,
commit, or decommit memory. They work on valid memory from any source, including
stack arrays, existing native buffers, and committed virtual memory.

```c
extern void memory_copy(void* destination, void* source, usize size);
extern void memory_move(void* destination, void* source, usize size);
extern void memory_set(void* destination, u32 value, usize size);
extern void memory_zero(void* destination, usize size);
extern i32 memory_compare(void* a, void* b, usize size);
```

All sizes are in bytes, not elements. The fill value uses its low eight bits;
`memory_set(p, 256, n)` fills with zero, not the integer 256. The `u32` parameter
uses an existing supported external ABI type. `memory_zero` writes zero bytes
and is not a guaranteed secure erase. `memory_compare` compares unsigned bytes
lexicographically and returns exactly -1, 0, or 1, not a byte offset or a numeric
comparison of typed objects.

`memory_copy` requires non-overlapping ranges; use `memory_move` if they might
alias. `memory_move` supports overlap in either direction, including identical
addresses. For zero size all operations do nothing (comparison returns zero),
and null pointers are permitted. Otherwise the caller must supply valid readable
source ranges and valid writable destination ranges, with sufficient capacity and
suitable lifetimes. No bounds, page-access, or ownership checks are performed.
Byte operations do not require page alignment. Do not assume raw struct padding
is initialized or use byte comparison as general struct equality. Synchronize
concurrent access yourself.

The C implementation uses `memcpy`, `memmove`, `memset`, and `memcmp` for efficient
native byte operations, not a heap allocator. These are ordinary C runtime
memory routines; the library is not intended to be freestanding or CRT-free.

## Example

```c
extern void memory_copy(void* destination, void* source, usize size);
extern void memory_zero(void* destination, usize size);

i64 main() {
  i32[4] source = {10, 20, 30, 40};
  i32[4] destination = 0;
  memory_copy((void*)destination, (void*)source, size(i32[4]));
  print(destination[2]);
  memory_zero((void*)destination, size(i32[4]));
  print(destination[2]);
  return 0;
}
```

Link the same optional native library on Windows (substitute your compiler path):

```powershell
.\build-release\Ultima.exe examples/raw_memory_copy.ult --link lib/memory.c --library kernel32 -o raw_memory.exe
.\raw_memory.exe
```

On Linux omit `--library kernel32`. The compiler and default runtime are
unchanged. Until imports are available, declare external signatures explicitly.
