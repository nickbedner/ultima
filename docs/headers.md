# Native headers and separate compilation

Use `include "math.hult";` at file scope. `.hult` is the header extension; the same directive can include `.ult` source files for unity builds. Paths are resolved relative to the including file, not the compiler's working directory. Use forward slashes for portable paths. The directive is parsed natively at declaration boundaries; there is no textual preprocessor or macro expansion.

Each file is included at most once per compilation unit (the root is already included). File identity uses the operating system's file identifiers, so alternate paths, hard links and symlinks to the same file do not create duplicate declarations. Cycles terminate automatically. The compiler processes declarations in include order; callback names must still be declared before use. Header contents are not cached between compiler processes in this version.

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

For now, headers shared by several separately compiled units should contain types, constants, callback declarations and prototypes, not externally linked function or method bodies. Definitions in a unity build may be included once; definitions in different object files are subject to ordinary linker rules. `global` and file-scope `persist` in included files remain private to each resulting compilation unit. Struct method declarations separated from implementations are not yet supported. There is no automatic dependency-file generation, build graph, or persistent header cache yet.

Compiler errors retain the file and source span of the originating header. The editor uses the real source path when checking an unsaved root document, but reads included files from disk; included-file diagnostics appear in the Ultima output channel rather than at a misleading location in the root document.

Compile-time execution of Ultima functions is a separate planned feature; no preprocessor is introduced by this implementation.
