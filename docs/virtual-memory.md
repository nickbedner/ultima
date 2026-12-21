# Virtual memory

The optional native library in `lib/memory.c` exposes operating-system virtual
memory operations. It is not a heap allocator. It never calls `malloc`, `free`,
`new`, or `delete`, and does not track individual objects or maintain allocation
metadata. Ultima programs explicitly link it when needed. The compiler's own
implementation and its other runtime services are unchanged.

Supported platforms: Windows and Linux, using the host native C ABI.

## Interface

Declare these external functions in the Ultima source file:

```c
extern usize memory_page_size();
extern void* memory_reserve(usize size);
extern i32 memory_commit(void* address, usize size);
extern i32 memory_decommit(void* address, usize size);
extern i32 memory_release(void* address, usize size);
extern i32 memory_protect(void* address, usize size, u32 protection);
```

`memory_page_size` returns the OS page size in bytes, or zero on failure.
`memory_reserve` returns a page-aligned base address or `null` on failure.
Commit, decommit, release and protect return 1 on success and 0 on failure.

- Reserve: creates inaccessible virtual address space without eagerly allocating
  physical memory for every page. The OS chooses the base address.
- Commit: makes the selected pages readable and writable. Newly committed pages
  are zero-filled. Recommitting already committed pages preserves their contents.
- Decommit: makes the selected pages inaccessible and discards their contents.
  After a successful decommit, committing those pages again gives zero-filled
  memory at the same virtual address.
- Release: returns the complete reservation to the OS. All pointers into it are
  invalid afterward, even if a later reservation happens to reuse that address.

All sizes must be positive multiples of the page size. Addresses must be
non-null and page-aligned, with no address-range overflow. For commit and
decommit, the complete range must be within a live reservation owned by the
caller. For release, pass the exact original base and complete reservation size.
The library validates alignment, zero and arithmetic overflow, but does not track
reservation ownership or extents; passing an unrelated address or incorrect
range can affect unrelated memory. On Windows the OS releases the entire
reservation at the given base (the supplied size is not checked against the
original reservation); on Linux the supplied size is used by `munmap`.
Synchronize access and mapping changes yourself. Unchecked pointer dereferences
into uncommitted or released memory are invalid.

Windows uses `VirtualAlloc`, `VirtualFree` and `GetSystemInfo`. Linux uses
anonymous private `mmap`, `mprotect`, `madvise(MADV_DONTNEED)` and `munmap`.
Linux commit means making pages accessible; it is not a promise of physical
backing or immunity from overcommit/OOM. If Linux decommit fails during discard
(after changing protection), the range may already be inaccessible; check every
return value. No executable permissions are supplied by this API.

## Example

```c
extern usize memory_page_size();
extern void* memory_reserve(usize size);
extern i32 memory_commit(void* address, usize size);
extern i32 memory_decommit(void* address, usize size);
extern i32 memory_release(void* address, usize size);

i64 main() {
  usize page = memory_page_size();
  if (page == 0) return 1;
  usize capacity = page * 256;
  void* base = memory_reserve(capacity);
  if (base == null) return 2;
  if (memory_commit(base, page) == 0) {
    memory_release(base, capacity);
    return 3;
  }
  i32* values = (i32*)base;
  values[0] = 42;
  print(values[0]);
  if (memory_decommit(base, page) == 0) {
    memory_release(base, capacity);
    return 4;
  }
  if (memory_release(base, capacity) == 0) return 5;
  return 0;
}
```

From the project root, use the compiler's existing native-link option. For example
on Windows (substitute the path to your built compiler):

```powershell
.\build-release\Ultima.exe examples/vm_reserve_commit.ult --link lib/memory.c --library kernel32 -o vm.exe
.\vm.exe
```

On Linux use `./build-release/Ultima` and omit `--library kernel32`.
Until Ultima has imports, source files declare the external signatures explicitly.
Byte-level operations are available in the same optional library; see
[Raw memory operations](raw-memory.md).

## Page protection and guard pages

`memory_protect` changes access permissions without discarding data. Its portable
mode values are:

| Value | C header name | Meaning |
|---|---|---|
| 0 | `MEMORY_NO_ACCESS` | No reads or writes |
| 1 | `MEMORY_READ_ONLY` | Reads permitted, writes prohibited |
| 2 | `MEMORY_READ_WRITE` | Reads and writes permitted |

Use these numeric values (or your own named variables) in Ultima declarations.
The caller must supply a page-aligned, positive page-multiple range of committed
pages in a live reservation it owns. Invalid mode values and invalid alignment
or range arithmetic return 0. Ownership and committed state are not tracked.
Windows uses `VirtualProtect`; Linux uses `mprotect`. In particular, Linux
cannot distinguish a reserved inaccessible page from a committed page protected
with mode 0, so the caller must enforce the committed-range precondition.
Do not use protection as a substitute for commit or decommit. Change protection
back to mode 2 to make protected data writable again, preserving contents.

An inaccessible page can be placed before or after a buffer to catch accesses
that cross its boundary. Leave an adjacent reserved page uncommitted, or protect
an already committed page with mode 0. These are persistent inaccessible pages,
not Windows one-shot `PAGE_GUARD` pages. They detect page-crossing accesses, not
all out-of-bounds accesses. No exception handler, executable permissions,
allocator, or automatic guard-page placement is provided. Synchronize permission
changes with other threads and check every result.

See `examples/vm_protect.ult` for read-only and no-access transitions and
`examples/vm_guard_pages.ult` for manually placing a buffer next to an inaccessible
page. Both link the same optional `lib/memory.c` library.
