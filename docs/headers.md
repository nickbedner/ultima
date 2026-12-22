# Native headers and separate compilation

Use `include "math.hult";` at file scope. `.hult` is the header extension; the same directive can include `.ult` source files for unity builds. Paths are resolved relative to the including file, not the compiler's working directory. Use forward slashes for portable paths. The directive is parsed natively at declaration boundaries; there is no textual preprocessor or macro expansion.

Each file is included at most once per compilation unit (the root is already included). File identity uses the operating system's file identifiers, so alternate paths, hard links and symlinks to the same file do not create duplicate declarations. Cycles terminate automatically. The compiler processes declarations in include order; callback names must still be declared before use. Header tokenization may be cached between compiler processes with the optional header cache described below.

A prototype such as `f32 square(f32 x) @nodiscard;` declares an Ultima function with external linkage and no body. Its definition must have the same signature and `@nodiscard` contract. `@expression` belongs on the definition only. `extern` remains the distinct C-ABI declaration syntax. Matching repeated prototypes are allowed; duplicate definitions and incompatible signatures are rejected in the same compilation unit.

```c
// math.hult
f32 square(f32 x) @nodiscard;
```

```c
// math.ult
include "math.hult";
f32 square(f32 x) @expression @nodiscard { x * x; }
```

```c
// main.ult
include "math.hult";
i64 main() { print(square(5.0)); return 0; }
```

Compile independent translation units, then link:

```powershell
Ultima.exe -c math.ult -o math.obj
Ultima.exe main.ult --link math.obj -o app.exe
```

`-c` emits a native object without linking, and does not require `main`. `--check -c file.hult` checks an interface or library source without requiring an entry point. The linker resolves references from other objects; the compiler cannot check signature compatibility across independently compiled objects unless their declarations share the same header. Rebuild objects when their included interfaces change. Keep explicit output object names distinct from the compiler's temporary `main.obj` used when linking.

For now, headers shared by several separately compiled units should contain types, constants, callback declarations and prototypes, not externally linked function or method bodies. Definitions in a unity build may be included once; definitions in different object files are subject to ordinary linker rules. `global` and file-scope `persist` in included files remain private to each resulting compilation unit. Struct method declarations separated from implementations are not yet supported. Use `--depfile` with `-c` to export the selected source dependencies for a build tool. There is no compiler-owned build graph. Optional header token caching and [object-file caching](object-cache.md) can reduce repeated compilation work.

Compiler errors retain the file and source span of the originating header. The editor uses the real source path when checking an unsaved root document, but reads included files from disk; included-file diagnostics appear in the Ultima output channel rather than at a misleading location in the root document.

Conditional includes are supported through [`@comptime if`](conditional-compilation.md). Only selected header paths are opened. There is no textual preprocessor.

## Dependency files

```powershell
Ultima.exe -c math.ult -o math.obj --depfile math.d
```

The optional `--depfile` flag writes a Make-style rule after successful object emission:

```makefile
math.obj: math.ult math.hult
```

It lists the root source and every successfully opened transitive include, in discovery order. Identical path spellings are deduplicated; alternate spellings of the same file are retained so build tools can observe the paths actually used. Inclusion itself still uses file identity and parses each file once. Conditional compilation records only the selected paths, including headers that determine the condition. If a subsequent build changes its selected branch, the rule is replaced, not appended. Paths are interpreted relative to the compilation working directory unless absolute. Windows path separators are written as `/`. Spaces, `#` and `$` are escaped; ambiguous Make metacharacters, control characters, POSIX backslashes and POSIX colons are rejected when dependency generation is requested.

For Ninja, use the normal GCC-style dependency mechanism:

```ninja
rule ultima_object
  command = Ultima.exe -c $in -o $out --depfile $out.d
  depfile = $out.d
  deps = gcc

build math.obj: ultima_object math.ult
```

This simple rule assumes source and output paths without spaces. Quote or otherwise escape arguments according to your build tool and shell when paths contain spaces. Make the compiler executable an explicit build dependency in a real project, and account for compiler flags, native target and external link inputs in the build configuration. Ninja may consume/remove the `.d` file after importing the dependencies.

`--depfile` is currently restricted to `-c` without `--check` or linking. Parent directories must exist. The dependency file is written to an exclusive temporary sibling and replaced only after a complete write. Parse or semantic errors do not replace a previous dependency file; a dependency write failure returns a nonzero status even if the object was already emitted. The compiler rejects existing source/output aliases as dependency destinations, and rejects object/source aliases when dependency generation is enabled. Concurrent builds should use distinct output paths. As with ordinary compiler depfiles, files must remain stable while compiling, and build-tool handling of timestamps, path aliases and symlinks determines rebuild behavior. The external build tool decides which units to invoke; optional [object-file caching](object-cache.md) can reuse a validated unchanged object when invoked.

## Experimental persistent header token cache

A compilation normally reads and lexes each included file once. To reuse its
lexical tokens across compiler processes, opt in using a dedicated, existing
cache directory:

```sh
mkdir -p build/header-cache
Ultima -c main.ult -o main.obj --depfile main.d --header-cache build/header-cache --header-cache-stats
```

On Windows, create the directory with PowerShell's `New-Item -ItemType Directory
-Force build/header-cache` (or create it in your build system). The option also
works with `--check`. Statistics go to stderr, preserving JSON diagnostics on
stdout. A cache miss, corrupt entry, unavailable directory, or failed cache
write falls back to lexing without affecting compilation success.

Cache entries contain the source bytes, token kinds, byte offsets, lengths and
source positions, but no AST, resolved symbols, evaluated constants or machine
code. Source bytes must match exactly; a lexer version derived at CMake
configuration from the lexer source and token definitions invalidates old
formats/rules. Entries also have structural checks and a noncryptographic
checksum for accidental corruption. The included file is always opened and
read; file identity guards and dependency tracking are unchanged. Conditional
branches, including their transitive includes, are selected afresh in every
compilation. Identical files may share a token entry, but their diagnostics
retain the actual source path.

Use only a trusted, disposable local build-cache directory. The cache is not a
security boundary, contains copies of header source, and is not designed for
untrusted or shared remote artifacts. Files are installed via temporary files
and atomic replacement to support concurrent compiler processes. Entries are
bounded to 16 MiB of source and 2,097,152 tokens; oversized entries fall back to
normal lexing. Old versions and changed contents are not automatically pruned;
remove the cache directory when desired. Root source files are not cached.

The option defaults off. Token streams are larger than their source, and disk
I/O and validation cost can outweigh lexing on small or I/O-bound projects.
Measure using your workload. A deliberately lexer-heavy benchmark is available
as `python tests/benchmark_header_cache.py path/to/Ultima` (Python 3.8+). It
compares cold cache, warm cache, and uncached `--check` times, not complete
compile/link throughput. The synthetic workload uses inactive conditional
branches to isolate lexing from semantic analysis. No AST or semantic-result
cache is implemented.
