# External functions

An `extern` declaration describes a function implemented outside the Ultima
translation unit. Its name is the native linker symbol. It has a signature and
ends with a semicolon, not a function body. Declarations may appear before or
after calls, but each name may be declared only once.

```c
extern i32 abs(i32 value);
extern usize strlen(str text);

i64 main() {
  print(abs(-42));
  print(strlen("hello"));
  return 0;
}
```

The native linker resolves the symbols. Standard C runtime functions supplied
by the host toolchain need no extra arguments. For additional code or libraries,
pass explicit linker inputs when compiling:

```text
Ultima program.ult --link helper.c -o program.exe
Ultima program.ult --link helper.lib -o program.exe
Ultima program.ult --library kernel32 -o program.exe
```

On Unix-like systems, object files, archives, and shared libraries can be
supplied similarly; for example, `--library m` requests the platform math
library. The platform Clang driver controls library lookup. `--link` and
`--library` may be repeated; quote paths containing spaces in the invoking
shell. Native shared libraries must also be discoverable when the program runs.
`--check` validates declarations and calls without resolving native symbols.

## Calling convention and type mappings

This first implementation uses LLVM's default native C calling convention.
It supports non-variadic functions with the following by-value types:

| Ultima | Matching C type |
| --- | --- |
| i32 / u32 | int32_t / uint32_t |
| i64 / u64 | int64_t / uint64_t |
| isize / usize | intptr_t / uintptr_t (size_t where the ABI matches) |
| r32 / r64 | float / double |
| T* | matching typed pointer |
| void* | void* |
| str (input only) | const char* |
| void (return only) | void |

Array parameters, including bounded arrays, are passed as pointers to their
first elements. Ultima's normal argument type and known-bound checks apply;
the external function receives no additional length argument. Struct pointers
can be passed when the programmer ensures matching C and Ultima memory layouts.
`str` inputs refer to immutable, NUL-terminated UTF-8 data; external functions
must not modify that storage. Use explicit pointer types for mutable buffers.

Small integer, char, bool, and aggregate arguments and returns by value are
not yet supported. Neither are `str` returns, variadic functions, function
pointers, C++ mangled symbols, nor non-default calling conventions (including
32-bit Windows stdcall). Use an appropriate C wrapper when needed. The Windows
64-bit ABI uses the same convention for ordinary C and typical Win32 API calls.

The compiler cannot verify that a native symbol actually has the declared
signature, layout, lifetime requirements, or behavior. Incorrect declarations
can cause memory corruption or crashes. `main` must be defined in Ultima, and
names beginning with `rt_` are reserved for the Ultima runtime.

External calls neither implicitly allocate nor release memory. Any native
memory operations are explicitly selected by the programmer. There is no
new built-in general-purpose heap allocator.
