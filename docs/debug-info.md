# Native debug information

Use `-g` to opt into native source line tables and scalar, pointer, array, structure, union, enum, callback, SIMD vector, and mask variable information. Without it the compiler
continues to emit ordinary objects. `-g` does not select an optimization
level; use `-O0` for the most straightforward source-level stepping.

```
Ultima -g -O0 -c math.ult -o math.obj
```

The debug metadata uses the parser's retained source spans and records the
compilation directory and original source filenames, including included
`.hult` files. LLVM receives function scopes and statement locations before
IR verification and optimization. Optimized builds may combine, reorder,
inline, or remove instructions and corresponding line-table entries.

## Platform support

| Platform | Object debug information | Executable build with -g |
| --- | --- | --- |
| Linux | DWARF 4 | Ultima and UltimaBuild |
| macOS | DWARF 4 | External linker/debug packaging |
| Windows | CodeView records | Ultima and UltimaBuild (MSVC-target Clang/LLD) |

Linux examples:

```
Ultima -g -O0 game.ult -o game
UltimaBuild -g -O0 -j 8 --object-cache build/objects -o game main.ult math.ult
readelf --debug-dump=decodedline math.obj
```

On Windows, `-g` automatically links a full PDB with the executable:

```powershell
Ultima -g -O0 main.ult -o game.exe
UltimaBuild -g -O0 -j 8 -o game.exe main.ult math.ult
```

Both commands produce `game.exe` and `game.pdb`. For other output suffixes,
`.pdb` is appended (e.g. `game.bin.pdb`). The Windows linker must be a
compatible MSVC-target Clang/LLD installation with the native SDK. Debug
links explicitly select LLD and full PDB output. `-c -g` still emits only
CodeView-containing objects and does not invoke the linker.

Debug builds stage both files in a private directory beside the destination.
The PE's CodeView record embeds the final PDB basename, not a temporary
path, so keep the pair together. After a successful link the PDB is published
first and the executable second. If executable replacement fails, the previous
PDB is restored (or the newly published PDB removed). If rollback itself
fails, the staging directory retains the previous PDB backup and reports its
path. Publication is not an atomic two-file transaction; do not run concurrent
builds targeting the same executable/PDB pair. Close a debugger or process
locking either output before rebuilding. A crash or forced termination during
publication can leave mismatched files; rebuild the pair. Existing unrelated
files, directories and reparse points are refused as PDB destinations; if a
PDB's format signature is destroyed, remove or relocate it explicitly before
rebuilding. Non-debug builds do not remove an old PDB.

On macOS executable debug packaging still requires external linking; preserve
the original object files until packaging is complete. `-g` requires `-c`
on that platform.

## Limits and cache behavior

- Debug metadata describes scalar local variables and parameters: signed and
  unsigned integers, f32/f64 (also spelled r32/r64), bool, and char. Native
  size aliases are described by their underlying scalar types. Raw pointers
  to supported scalars or void retain their indirection depth. Fixed arrays
  of supported scalars carry their element type and extent, including arrays
  returned by value. Borrowed array parameters (bounded or unsized) are
  described as pointers to their elements: the debug slot contains a pointer,
  not inline array storage. The declared bound is not encoded in debug
  metadata; use the source declaration when inspecting the buffer.
  Function signatures with supported types describe return and parameter
  types. Mixed signatures containing unsupported types retain an unspecified
  debug signature, but supported parameters still receive records with their
  original argument positions. Structures and unions use their source tag names
  and original member names, with sizes, ABI alignment and offsets obtained from
  the LLVM target layout. Union members overlap at offset zero; internal LLVM
  union carrier fields are not exposed. Nested aggregate values, recursive
  pointers, arrays of aggregates and borrowed aggregate parameters are supported.
  Types are resolved in two phases, avoiding recursive debug-type construction.
  User and built-in enums carry their original nominal names, exact native
  integer widths, signedness, and named values (including duplicate numeric
  values and the entire unsigned 64-bit range). Debuggers may choose any name
  for duplicate values. Callback types are named typedefs of native function
  pointers with return and parameter types. Callback arrays use the native
  pointer element size; signatures may refer to earlier callbacks and to
  structures containing callbacks. Signatures containing unsupported types
  are omitted, rather than described as incompatible function pointers.
  Numeric SIMD vectors carry LLVM vector debug types with the original lane
  type and count, and native ABI size and alignment. Masks are described as
  arrays of one-byte booleans, matching memory storage rather than packed
  hardware predicate registers. Pointers, arrays, borrowed arrays, aggregate
  fields, parameters, and return values of these types are described too.
  Debugger presentation of vectors and optimized register locations varies
  across platforms; not all debugger engines display SIMD lanes identically.
  Unsupported members (e.g. strings) are omitted,
  not assigned an inaccurate type; their storage and its padding still contribute
  to the containing aggregate's real size and other members' offsets. Struct
  array fields are not introduced by this change; existing union array fields
  are supported. File-scope global and persistent storage, function-local
  persistent variables, and file/function-local thread-local variables carry
  native global-variable metadata. Source names and actual uniquified native
  linkage names are recorded separately; the existing storage linkage and TLS
  model are unchanged. Persistent locals use their enclosing function scope
  (not nested lexical blocks), as LLVM 19 DWARF emission cannot safely lower
  global metadata scoped to a lexical block. Shadowed persistent locals in
  the same function may therefore appear ambiguous in a debugger. Optimized
  storage may be removed or represented as a constant. Debugger TLS inspection
  depends on its target support. Scalar compile-time constants carry const-qualified
  type descriptions and constant values without creating native storage. File-scope
  constants use compile-unit global expressions; local constants use debug-value
  records in their lexical scopes. Integer, boolean, character and enum constants
  are supported in DWARF and CodeView; f32/f64 constants are currently DWARF-only
  because CodeView lowering does not reliably represent floating-point constant
  values. Aggregate constants (including SIMD and masks), associated constants,
  strings and pointers/arrays of strings remain undescribed. Extremely large arrays whose bit size cannot
  be represented in 64 bits omit their type description rather than overflow.
  The debugger language is marked C for basic source compatibility, not a
  claim of C ABI equivalence for every type.
- Statement locations and nested lexical scopes are tracked, including bare
  controlled statements and for-loop initializers. Variables are declared
  after their initialization, with storage-backed debug locations. The
  optimizer may move values to registers, represent them as constants, or
  remove their locations altogether. Expression-level stepping,
  compiler-generated checks and implicit returns do not have complete
  independent location descriptions. Naked assembly bodies deliberately have
  no source debug locations; ordinary callers still receive them.
- `--check` cannot be combined with `-g`. Full LTO and ThinLTO support debug
  metadata at `-O2` and `-O3` (see below). The existing LTO restrictions apply.
- Debug and non-debug objects have distinct object-cache keys. Linux and
  Windows executable linking include the debug flag in their incremental-link
  keys. Windows debug link records validate the contents of both the executable
  and its PDB; a missing or changed (still recognizable) PDB forces relinking.
  Existing cache eligibility and toolchain-stamp rules still apply.
- Source paths are recorded without path remapping. Keep the source tree
  available to the debugger and use its source mapping feature if it moves.
- Debug information does not change language safety semantics, native ABI,
  optimization boundaries, or the existing precompiled runtime. The latter
  is not rebuilt with debug metadata unless separately compiled that way.

## Optimized debug builds with LTO

```
Ultima -g -O2 -c --lto math.ult -o math.obj
UltimaBuild -g -O3 --lto=thin -j 8 --thinlto-cache build/backend-cache -o game.exe main.ult math.ult
```

Full LTO (`--lto`) and ThinLTO (`--lto=thin`) retain LLVM debug metadata in
bitcode, then emit native debug sections at the final link. Windows builds
publish the PDB alongside the executable. All three cache layers distinguish
optimized debug output from non-debug output. A missing or invalid (but still
recognizable) PDB causes an incremental link miss. The usual toolchain stamp
and cache eligibility rules apply. LTO can inline or eliminate functions across
translation units, and local values may be optimized out. This is not a
substitute for `-g -O0` when straightforward stepping is required. On macOS
compile debug bitcode with `-c` and link externally; automatic debug packaging
is not implemented. Assembly and explicit `@optimize(N)` remain excluded from
LTO units. See [LTO](lto.md).

## VS Code launch integration

The Ultima VS Code extension supplies the `ultima` launch type and enables
breakpoints for `.ult` and `.hult`. It uses the native `cppvsdbg` adapter on
Windows and CodeLLDB on Linux; macOS supports externally built debug executables.
F5 with the active-file or explicit-source configuration builds through
`UltimaBuild -g -O0` by default, after saving open documents. Failed builds
abort launch. On Windows, both executable and PDB must exist before handoff.
See [the extension documentation](../editors/vscode/README.md#debug-ultima-programs)
for installation, project launch configurations and supported options.
