# Optimization levels

Ultima accepts one explicit optimization level per compiler invocation:

```
Ultima -O2 game.ult -o game.exe
Ultima -O3 -c math.ult -o math.obj
Ultima -Oz -c small.ult -o small.obj
```

| Option | LLVM IR pipeline | Machine-code optimization |
| --- | --- | --- |
| No option (default) | None, as in previous releases | Default |
| `-Odev` | Always-inline and inexpensive function-local scalar passes | Less |
| `-O0` | None | None |
| `-O1` | `default<O1>` | Less |
| `-O2` | `default<O2>` | Default |
| `-O3` | `default<O3>` | Aggressive |
| `-Os` | `default<Os>` | Default, size-oriented IR |
| `-Oz` | `default<Oz>` | Default, more size-oriented IR |

There is intentionally no implicit change to existing builds. Choose `-O2` for
release builds that benefit from optimization and omit the option when fast
iteration and the previous code generation behavior are preferred, or use `-Odev` for the lightweight development pipeline described below. `-O0` is
not a debug information option; use [`-g`](debug-info.md) independently for
source line tables. Actual time and size
vary by program and LLVM version. Invalid and duplicate levels are rejected.
`--check` accepts the option but never generates or optimizes a function body.

The pipelines run after semantic analysis and compile-time evaluation and before
object emission. They use the native target machine, including `--cpu`,
`--features`, and per-function `@cpu` attributes. CPU-specialized functions
remain non-inlineable across dispatch boundaries. No fast-math, language
wrapping changes, bounds-check suppression, or LTO are enabled by these flags alone. Checks may be
removed only when LLVM proves they cannot fail. Atomic and volatile assembly
semantics still apply. `@pure` assembly may be removed when its results are unused;
LLVM 19 needs a conservative empty register use to keep unused volatile assembly
results live. This may constrain register allocation but has no instruction text
or explicit memory operand. Naked assembly bodies are emitted after the IR
pipeline, so their handwritten returns and ABI are not misinterpreted as
unreachable IR. Unreferenced internal naked bodies are conservatively retained.
As before, literal assembler symbol references are not tracked as Ultima calls;
use ordinary calls or explicit operand bindings for compiler-managed linkage.
Optimized user functions opt out of implicit C-library builtin assumptions.

The option is per compilation unit, so objects built at different levels can be
linked together. It does not change the separately compiled C runtime or external
C inputs passed using `--link` in ordinary native builds. The separate opt-in
[`--lto` and `--lto=thin` modes](lto.md) requires `-O2` or `-O3` and a compatible Clang/LLD toolchain.

## Repeatable benchmark

From the repository root:

```
python tools/benchmark_optimization.py path/to/Ultima
```

The benchmark compiles two ordinary Ultima integer workloads at every level,
checks equal output, and reports median object-compilation and execution time,
object-file size and executable size. It excludes link time from the compilation
metric. It includes compiler process startup and executable startup respectively.
The scalar dependency chain and the array transform intentionally exercise
different optimization opportunities. Results are machine-specific, not general
performance guarantees.

## Definition-local controls

Optimization and inlining attributes may be placed before a definition or after
its parameter list, including on struct methods:

```ult
internal u32 hash(u32 x) @inline @expression { x * (u32)2654435761; }
void transform(u32* p, u32 n) @optimize(3) {
  for (u32 i = 0; i < n; i++) p[i] = hash(p[i]);
}
u32 inspect(u32 x) @noinline @optimize(0) { return x + 1; }
```

* `@inline` requests LLVM `alwaysinline`. Eligible direct calls can be inlined
  even without a global optimization flag; recursion, indirect calls, opaque
  bodies and other LLVM legality restrictions may prevent it. It is not a
  promise that the function's symbol disappears.
* `@noinline` prevents ordinary LLVM inlining. Tail calls and other legal
  interprocedural optimizations are still possible.
* `@optimize(0)` uses LLVM `optnone` and `noinline` to skip optional IR and
  machine optimization passes for that definition. Required lowering still
  occurs; this is not a debugging or exact instruction-layout guarantee.
* `@optimize(1)` enables local scalar replacement, common subexpression
  elimination, instruction combining and control flow simplification.
* `@optimize(2)` adds global value numbering, dead store and aggressive
  dead code elimination within the function.
* `@optimize(3)` adds loop canonicalization and loop/SLP vectorization when legal.

All explicit levels keep a no-inline boundary. Positive levels select curated
function-local IR pass sets, not the full module-wide `-O1` through `-O3`
pipelines. The general pipeline (if requested) runs with explicit-level bodies
shielded by `optnone`; the local passes then run only on selected definitions.
Mandatory LLVM transformations and module-level analyses/transformations may
still affect symbols, call sites and attributes. Positive levels use the global
machine-code optimization level; no extra target machine is created. This means
`-O0` plus `@optimize(3)` enables local IR optimization, not aggressive global
machine optimization. Local levels can be used without a global `-O` flag.

The compiler rejects duplicate/conflicting annotations, levels outside 0..3,
non-literal levels, and attributes on external declarations, prototypes or
callback signatures. `@inline` cannot combine with `@cpu`, `@optimize`, or
`@noinline`; `@noinline` may combine with `@cpu` and `@optimize`. Naked functions
cannot use these attributes. The programmer retains existing CPU dispatch and
assembly responsibilities. All three attributes are runtime code generation
controls and do not alter compile-time evaluation. Header prototypes omit them.


## Loop-local controls

Place loop attributes immediately before a `for` or `while` statement:

```ult
void transform(u32* data, u32 count) @optimize(3) {
  @unroll(4) @novectorize
  for (u32 i = 0; i < count; i++) data[i] = data[i] * 2;
}
void add(u32* dst, u32* a, u32* b, u32 count) {
  @nounroll @vectorize(8)
  for (u32 i = 0; i < count; i++) dst[i] = a[i] + b[i];
}
```

* `@unroll(N)` requests an unroll count, an integer literal from 2 to 1024.
* `@nounroll` disables LLVM loop unrolling for the annotated loop.
* `@vectorize(N)` requests a fixed vectorization width in iterations (not
  bytes), a literal power of two from 2 to 64.
* `@novectorize` disables LLVM loop vectorization for the annotated loop;
  straight-line SLP vectorization and explicit SIMD are unaffected.

One unroll and one vectorization attribute may be combined in either order.
Duplicate and conflicting attributes are errors, as are attributes on other
statements. Hints are local to the annotated loop, including nested loops;
`break`, `continue`, `return`, bounds checks and arithmetic semantics are
unchanged. The compile-time evaluator ignores these code-generation hints.

These are LLVM loop metadata controls, not source-level transformations or
promises of particular instructions. They do not activate optimization on
their own. Use `-O2`/`-O3` or `@optimize(3)` for loop optimization; level 3
local passes now include loop unrolling. `@optimize(0)` and unoptimized builds
need not apply the hints. LLVM may decline requested transformations for
legality or target reasons, and may generate scalar remainders and alias checks.
No no-alias, alignment, fast-math, or dependency assumptions are introduced.

## Compilation profiling

Use `--profile-compile` for a wall-clock timing report or
`--profile-compile=json` for one version-1 JSON record on stderr, after a
successful compilation. Profiling is opt-in and does not change the optimization
level, diagnostics, object code, or program output. It works with `--check`,
`-c`, executable builds, local optimization attributes, dependency files, and
header caching. JSON diagnostics on stdout remain separate; other messages
(e.g. header-cache statistics or linker messages) can still appear on stderr.
Failed compilations do not emit a success profile. Example:

```sh
Ultima -O2 --profile-compile -c game.ult -o game.obj
Ultima --check --diagnostic-format=json --profile-compile=json game.ult
```

The main stages are source reading, the existing diagnostic token dump,
parsing (including on-demand lexing, headers, and file-scope conditional
selection), final semantic analysis, backend preparation, IR generation,
LLVM optimization (including local passes), verification, object emission,
backend cleanup, dependency-file writing, and linking. Linking includes the
external driver's link work and compilation of any linked C sources (including
the runtime only in `--runtime-source` mode).
The token dump includes printing and is skipped by `--check`; it is not a
measurement of isolated lexer performance. Target setup may be performed lazily
inside parsing or semantic analysis.

`total_ms` measures elapsed wall time from after argument validation to the
report, including uninstrumented gaps, but not process startup/exit or report
printing. Each stage has `ms` and `calls`; a skipped stage has zero calls and
zero milliseconds. The `detail` object contains inclusive compile-time
constant evaluation and lazy target setup. These overlap the main stages and
may overlap each other; do not add them to total. Compile-time evaluation counts
outer bounded evaluations, including validation and materialization, not every
interpreter instruction. `comptime_steps` counts consumed evaluation-budget
units (including charged aggregate slots), not CPU instructions. Repeated
prefix analysis of file-scope conditions can contribute repeated work.
The timer uses QueryPerformanceCounter on Windows and CLOCK_MONOTONIC on POSIX.
No per-token or per-interpreter-step clock calls are made.

The standard-library-only benchmark runner measures four workloads (scalar
loop, array transformation, compile-time checksum, layout/conditional selection)
with repeated fresh compiler processes and reports medians. JSON output includes
all samples. Process time includes startup, shutdown, and profiling-output costs.

```sh
python tools/benchmark_compile.py path/to/Ultima --repeats 7 --levels default O2 O3
python tools/benchmark_compile.py path/to/Ultima --mode check --json
```

The Python-based profiler regression tests are automatically registered when a
Python 3 interpreter is found; Python is not required to use the compiler flag.


## Fast development compilation

```powershell
Ultima -Odev game.ult -o game.exe
Ultima -Odev -c math.ult -o math.obj
Ultima -Odev --profile-compile=json -c game.ult
```

`-Odev` is an exclusive optimization level, not fast-math. It runs always-inline
(for explicit `@inline`), scalar replacement of aggregates (including promotion
of eligible local variables), early common subexpression elimination, instruction
combining, and control flow simplification. Machine code uses LLVM's Less level.
There is no general inliner, loop unroller, automatic loop/SLP vectorizer, or
expensive whole-module IR pipeline by default. Explicit `@optimize(N)` overrides
still run their selected passes, and explicit SIMD and assembly are unchanged.
The ordinary checks and precise arithmetic semantics are unchanged.

Development mode omits the historical diagnostic token dump: the parser still
lexes and validates source normally. `--no-token-dump` suppresses this extra pass
at any optimization level, and `--dump-tokens` restores it in development mode.
The two flags are mutually exclusive; `--check` remains quiet and rejects
`--dump-tokens`. Existing non-development builds retain their previous output.
The profiler reports zero calls for `token_dump` when it is skipped.

Compare development and release using `tools/benchmark_compile.py --levels
default Odev O0 O1 O2` (after the compiler path). The optimization benchmark
also includes `-Odev`. Add `--generated` to the compilation benchmark for a
94 KB generated arithmetic-heavy object workload. Development mode is not guaranteed to compile faster
than the legacy mode on every program; it trades a small IR pass cost for
simpler machine code and omits redundant lexing. The development optimization level itself does not alter the external C
runtime or linker.


## Precompiled executable runtime

CMake builds `ultima-runtime.obj` in its build directory using the same native C
compiler and default flags previously used to compile `src/runtime.c` on each
executable link. The `Ultima` build target depends on it; changes to the runtime,
its two project headers, the compiler executable, or the build definition cause
it to be rebuilt. Rebuild Ultima after runtime or toolchain changes (use a clean
build after SDK/system-header changes). It is not specialized for a program's
`--cpu`, `--features` or optimization level. This keeps CPU detection baseline.

Executable compilation links that read-only object by default; independent
compiler processes can reuse it concurrently. Object-only and check-only modes
never need the runtime. `--link` inputs and `--library` behave as before; external
C inputs are still compiled by the driver. The runtime object is tied to the
native build/toolchain, not a portable cache or distributable cross-target object.
Keep it at the configured build path. A missing object is an error with a rebuild
hint; a manual non-CMake compiler build still uses the old source path.

Use `--runtime-source` to explicitly compile the C runtime during each executable
link (for comparison or runtime development without rebuilding the compiler):

```powershell
Ultima -Odev game.ult -o game.exe
Ultima -Odev --runtime-source game.ult -o game.exe
python tools/benchmark_runtime_link.py path/to/Ultima.exe --repeats 7
```

The benchmark reports link-stage and whole-process medians for both modes. The
link driver and system linker are unchanged. Concurrent executable compilations
must still use separate working directories because `main.obj` is shared within
a working directory. The runtime object is not a content-addressed cache; its
freshness is the responsibility of the CMake build, not the compiler invocation.

## Compiler-owned page arenas

The compiler allocates parsed AST nodes, temporary copies of the declaration
prefix used for file-scope compile-time conditions, compile-time aggregate
scratch values, and persistent semantic lowering in separate arenas. Each arena requests native
read/write virtual-memory blocks (VirtualAlloc on Windows, mmap on POSIX).
Blocks are at least 64 KiB and rounded up to the native page size; a larger
allocation receives a sufficiently large block. Addresses are stable and
aligned to `max_align_t`. No mappings are made for an unused arena. Parser
and semantic nodes are released after native backend cleanup. Conditional copies and scratch
slots use markers and rewind after each selection or outer bounded evaluation;
nested evaluations share the outer scratch storage without rewinding it.
Each scratch arena retains up to 1 MiB of spare blocks for reuse, choosing the
smallest suitable block for a new allocation. Active allocations are not capped
by this cache limit. Oversized or excess spare blocks are released immediately.
The caller owns all scratch arenas for one compilation and releases them after
semantic analysis, including on semantic rejection. Existing compile-time
budgets still apply. Rewinding invalidates later pointers; marks must be used
in stack order and must not outlive disposal. Zeroed allocation requests clear
recycled payloads as well as fresh ones.

The profile's additive `arenas` object contains `parser_nodes`,
`conditional_prefix`, `comptime_scratch`, `semantic_nodes`, and `semantic_frames`. Each reports logical
`allocations`, `requested_bytes` (excluding alignment and headers), `blocks`
(successful native mappings), `mapped_bytes` (cumulative block capacities),
`peak_bytes` (maximum simultaneously mapped capacity for that category), and
`live_bytes` (remaining mapped capacity, zero at successful compilation end),
`reused_blocks` (spare blocks reused without mapping), and `rewinds` (number of
rewind operations). Mapped capacity includes retained spare blocks.
These counters cover only these compiler-owned arenas, not total allocations
or resident memory. A block may include untouched pages. With recycling, cumulative requested payload bytes may exceed cumulative
mapped capacity. Mapped capacity may still exceed peak capacity when large or
excess blocks are released and later remapped. Statistics are collected only when
profiling. There is no change to the generated program's runtime or allocator.

Semantic lowering allocates resolved intrinsic signatures, implicit field and
callback nodes, assembly constraints/types, and materialized constant ASTs and
payloads in a compilation-lifetime arena. Temporary prefix analysis uses the
rewindable prefix arena for these same allocations instead. The semantic API
requires a caller-owned `CompilerArena* storage` that must outlive consumers
of the lowered AST, even after the separate scratch arenas have been disposed.
The driver releases semantic storage on check-only success, normal backend
cleanup, and semantic/dependency validation failure. A rejected program may
be partially lowered; discard it before disposing the arena. Materialization
uses a stack root copied into its final AST node, rather than retaining a
throwaway arena allocation for each folded aggregate.

Interpreter call frames and temporary signature-resolution scopes now share
an independent, reusable `semantic_frames` arena. Each entry allocates a
`Semantic` context and each exit rewinds to its marker, on success or error.
The caller's lexical context remains isolated. Aggregate payloads are owned
by the outer evaluation scratch arena, not the frame arena; materialized
constants still use semantic storage. The frame arena uses the same bounded
1 MiB spare-block policy as other scratch arenas and is disposed with them.
The existing 64-frame interpreter depth and evaluation budget are unchanged.
Child contexts share the root function table and the visible file-scope
bindings. The global prefix is read-only to compile-time execution; mutable
runtime globals remain inaccessible. Each frame has eight private inline local
slots, with additional eight-slot chunks allocated on demand from the frame
arena. Slot addresses stay stable until the frame is rewound, and inactive
lexical slots are reused. The directory of chunk pointers grows as needed.
Only the small control prefix is copied on entry, not
caller-local or function tables. Frame profiler allocation counts may now exceed
rewind counts because several chunks can belong to one frame.

Strings, resizable arrays, LLVM and the remaining compiler allocations are
not migrated by this change. The parser's internal `parser_dispose` invalidates its AST nodes;
keep the parser alive until consumers finish with its AST. It does not release
unmigrated heap allocations. The driver disposes its arena on normal success
and semantic rejection; fatal diagnostics still exit the process.

The optional benchmark compares check-only frontend timings on generated
AST-heavy, conditional-prefix, single/repeated compile-time vector, and
semantic materialization-heavy workloads, including call-heavy and recursive
compile-time functions:

```sh
python tools/benchmark_arenas.py path/to/Ultima --baseline path/to/previous/Ultima --repeats 7
```

No timing thresholds are enforced by tests. Native page mappings have a fixed
cost, so fewer individual allocations do not guarantee a faster compilation,
particularly for small source files or repeated tiny evaluations.

### Compilation-lifetime identifier and string storage

The parser owns a sixth arena, `parser_strings`. Identifier token slices are
interned by length and exact byte contents, using an open-addressed hash table
that grows geometrically. All names with the same spelling within the parser
(including included files and cached tokens) share one stable NUL-terminated
string. Interned names are immutable. This does not change identifier lookup
or scoping: semantic name comparisons remain content-based because static and
generated names need not come from the same intern table.

Decoded string literals, CPU feature lists, qualified method names and finalized
assembly templates/constraints also use this arena, but are not deduplicated.
Literal contents and runtime string identity semantics remain unchanged. Assembly text builders and resizable AST arrays still use their existing
allocation mechanisms.

The parser owns this storage until `parser_dispose`, after the last use of the
AST by semantic analysis or native code generation. Intern table growth never
moves existing strings; old tables remain in the arena until disposal (their
combined capacity is less than the current table's capacity). No runtime
allocation or intern table is included in generated programs.

JSON compilation profiles add an `identifiers` object containing `requests`,
`unique`, `input_bytes`, and `unique_bytes`. Byte counts include each identifier's
NUL terminator; the difference is duplicate payload bytes avoided, not an
estimate of total heap usage or the intern table's memory cost. The
`parser_strings` arena counters include the hash tables and non-interned string
storage. The arena benchmark runner reports both sets of metrics and includes
an identifier-heavy source workload.


### Source and token-cache arenas

Four profiled arenas separate source lifetimes from transient parser and lexer
work. `parser_sources` owns the root source (when supplied by the command-line
driver), included source bytes and saved paths.
These allocations survive semantic analysis and code generation so diagnostics
can still refer to the original text after an include ends. C callers of
`parser_init` may continue to supply borrowed root source text.

`header_tokens` holds cache metadata, paths, and token arrays. Each active
header saves a marker; nested includes rewind in stack order, allowing later
headers to reuse released blocks. Geometrically grown cold-cache arrays retain
old copies until their header finishes. The existing 1 MiB spare-block limit
applies to this arena. Corrupt cache entries fall back to lexing; the on-disk
format is unchanged, but the usual lexer-version hash invalidates old files
when the compiler is rebuilt. The root source is not token-cached.

`parser_temporary` supplies rewindable storage for include path construction,
character decoding and unusually long floating-point tokens. Decimal integer
literals are converted directly from their bounded token slices, with explicit
`u64` overflow checks; shorter floating-point literals use a 128-byte stack
buffer and the existing `strtod` conversion. Numeric syntax, rounding, and
range diagnostics remain unchanged. Token and temporary arenas are released
at the end of parsing; source bytes and filenames survive until `parser_dispose`.
The `parser_metadata` arena holds include identities and lexer frames, nominal
type indexes (including superseded tables), and conditional traversal frames.
It is released at the end of parsing. The profiler reports all arena counts.

The source-storage benchmark compares numeric-heavy parsing, uncached header
processing, and warm token-cache processing with separate cache directories for
each compiler:

```sh
python tools/benchmark_source_storage.py path/to/Ultima --baseline path/to/previous/Ultima --repeats 11
```

### Compact parser arrays

The `parser_arrays` arena owns exact-sized argument, parameter, statement,
initializer, field, constant and enum-member arrays, plus surviving type
declarations. Conditional traversal frames are parsing-only metadata. Empty lists have no allocation. The
`parser_builders` scratch arena holds geometrically grown lists and assembly
text while parsing. Nested marks preserve the enclosing builder; after the
final list or string is copied into persistent storage, the builder rewinds.
Spare blocks use the existing bounded recycling policy. Earlier growth
allocations are retained only until the enclosing builder finishes.

Method lowering allocates a new argument array in semantic storage when
inserting the implicit receiver, including for zero-argument methods and
copied conditional prefixes. Parser lookahead restores only the lexer and
current token, not snapshots of arena ownership. Existing syntactic list
limits remain unchanged for practical inputs. Builders are released at the end
of parsing; final arrays survive until `parser_dispose`. Both are reported
by `--profile-compile=json`. The remaining
frontend parser, lexer and semantic code no longer directly calls the C
heap allocation API; backend and LLVM allocations are separate.

Compare check-only timings and arena capacity using:

```sh
python tools/benchmark_parser_arrays.py path/to/Ultima --baseline path/to/previous/Ultima --repeats 11
```

### Compact AST layout

AST nodes retain a fixed-size tagged union because semantic lowering can replace
one node kind with another in place. The common header and frequently used
function/call fields are grouped by alignment. Compilation-unit declaration
lists (`AstProgram`) are stored once in parser array storage; only the root
function or empty-unit sentinel references them. Resolved inline assembly
metadata (`AstAssembly`) is allocated only for assembly calls, in semantic
storage. Parser-only and naked assembly blocks do not need that metadata.
Conditional prefix copying independently clones mutable list and assembly
records into prefix storage. Both metadata records follow their owning
arena's existing lifetime. The C AST representation is internal and has
changed; Ultima syntax, type layout, calling conventions and code generation
semantics have not changed.

On 64-bit builds with the tested C ABI, `sizeof(struct Ast)` is 192 bytes
(previously 264). This excludes the 32-byte program record and 40-byte
resolved assembly record, which are allocated only when needed. Existing
`parser_nodes`, `semantic_nodes`, and `conditional_prefix` profile counters
reflect the smaller nodes. Use `tools/benchmark_arenas.py` with `--baseline`
to compare requested storage, peak mapped capacity and frontend timings.

### Backend and driver arenas

`backend_scratch` is a caller-owned rewindable arena shared by native target
preparation (including temporary conditional-prefix layout queries) and IR
construction. LLVM consumes constant member/element arrays, target feature
strings, and optimization guard records synchronously; nested constant
construction marks and rewinds independently. LLVM objects themselves are
still allocated and disposed by LLVM. Fixed-capacity code generation tables
remain embedded in the code generation context. No arena storage is copied
when that context is copied: it carries a pointer to the scratch arena.

`driver_storage` owns command-line linker input lists, dependency paths and
arrays, and temporary linker arguments and depfile names. Dependency paths
must outlive the parser; temporary driver operations use markers so earlier
paths remain valid. Windows argument quoting uses the same CRT escaping rules
as before. Driver lists grow geometrically and old arrays are reclaimed at
bulk disposal. Neither arena maps memory for an ordinary check-only command.
Both are reclaimed before the successful compilation profile is emitted;
normal error returns also dispose them. Fatal diagnostics still terminate the
process. All direct C heap calls in `main.c` have been migrated, and diagnostic
message formatting now uses the stack and a local arena for long messages.
Library internals and LLVM allocations remain outside this migration. A minimum 64 KiB mapping can be more expensive than a single
small heap allocation, so timing gains are not guaranteed.

Use the versioned compilation profile to inspect `backend_scratch` and
`driver_storage`. Compare backend workloads with a previous compiler:

```sh
python tools/benchmark_backend_arenas.py path/to/Ultima --baseline path/to/previous/Ultima --repeats 11
```


### Diagnostic storage and heap API audit

Text diagnostics are streamed directly. JSON diagnostics format into a 512-byte
stack buffer first; messages of 512 bytes or more use an independently owned
page-backed arena for the exact message length plus terminator. The temporary
arena is disposed after JSON escaping and output. No parser or semantic context
is needed, and no successful-compilation profile arena is added for diagnostics.

The `compiler_no_direct_heap` CTest (when Python 3 is available) scans compiler
C sources and headers for direct references to C heap allocation and release
APIs and common platform heap APIs, ignoring comments and literals. The
compiled-program runtime (`src/runtime.c`) is deliberately excluded. This is a
source-level regression guard, not a proof that libc, LLVM, operating-system
services, or external libraries never allocate. Compiler arenas continue to
obtain pages via the operating system.

### Shared semantic name indexes

Semantic analysis uses independent name indexes for functions, visible
file-scope variables and constants, aggregate tags, aggregate aliases, enum
names, and callback names. A namespace with fewer than eight names retains
linear lookup; at eight names it uses an arena-backed, open-addressed hash
index with geometric growth and a maximum 75% load before growth. Index keys
borrow immutable compilation strings, using pointer equality as a shortcut
and content equality for names that are not interned. Function prototypes
update the stable canonical function record, not the index key. Types retain
first-declaration lookup and existing duplicate-declaration diagnostics.

Each compile-time call and signature-resolution scope shares these indexes,
but searches its own lexical locals first. The file-scope index is populated
in declaration order only after each initializer succeeds. It cannot expose
later declarations or the caller's locals. File-scope conditional analysis
builds indexes for its copied prefix and discards them with the prefix.
Indexes for ordinary analysis use `semantic_nodes` storage and are reclaimed
with that arena after compilation. Small namespaces allocate no index.

Hash lookup is expected constant time, not guaranteed in the
presence of collisions. Geometric growth retains earlier tables until arena
cleanup. Use `tools/benchmark_symbols.py` with `--baseline` and `--repeats`
to compare frontend timings on workloads dominated by shared-name lookup.

### Scope-aware local name indexes

Lexical lookup uses linear searches for fewer than eight visible non-global
bindings. At eight, the compiler allocates a 16-slot index with one-based
32-bit ordinals. It grows geometrically to keep load at or below 50% of
capacity; shadow links live in the binding records. Each frame owns its index;
ordinary semantic analysis reuses one index across function bodies. Local
indices never contain file-scope declarations or caller locals.

Inserting a shadow records its previous binding. On scope exit, bindings are
removed in reverse declaration order, restoring shadowed entries and using
backward-shift deletion to preserve probe chains without tombstones. This
allows arbitrary sequential scopes without growing the index. Aggregate
initializer evaluation temporarily removes and then re-adds its binding so
its initializer continues to see outer names. Small frames allocate no index.
Recursion limits and name visibility rules are unchanged. Hash collisions
are resolved using full name equality.

The benchmark `tools/benchmark_symbols.py` now includes small and large local
scopes, as well as compile-time execution with repeated local-name lookups.


### Aggregate member indexes and resolved field ordinals

Struct and union fields, associated constants, and user enum members use
immutable, parser-owned indexes for lists with at least eight entries. The
index stores one-based 32-bit ordinals, uses FNV-1a with linear probing, and
has power-of-two capacity at least twice the declaration count. The original
ordered arrays remain authoritative for layout, initializers, and diagnostics.
A 64-member list needs 512 bytes of slots; a 256-member list needs 2,048 bytes.
Small lists use pointer equality with a content-comparison fallback. Built-in
static enum definitions retain their linear search. Field duplicate checks
use a temporary incremental index during parsing; enum duplicate checks remain linear.

Ordinal indexes can be shared by copied conditional-prefix records because
entries contain no pointers into the original arrays. Method lookup uses
analysis-owned, per-struct name indexes when the compilation unit has at
least eight canonical functions. These are rebuilt after prototype merging
and independently for each conditional-prefix analysis. Method names and
callback-valued field precedence retain their existing semantics.

Resolved field reads and assignments record their one-based ordinal in the
AST, including nested fields, implicit method receivers, pointer access,
and union fields. Native code generation uses the resolved index directly,
with member-index lookup for unresolved synthesized places. The fixed AST
node size remains unchanged. Compile-time aggregate lookup uses the member
index but still traverses preceding fields to compute scalar-slot offsets.
No language syntax, struct/union layout, enum values, or capacity limits
change. Use `tools/benchmark_member_symbols.py` to compare parsing and semantic
analysis times with an earlier compiler.

### Native backend symbol indexes

LLVM code generation now indexes canonical functions, structure/union tags,
structure aliases, and the combined global/local storage table using 32-bit
one-based record ordinals. Each index activates at eight records, with linear
lookup for smaller tables. Function and type tables are sized from the source
program; the storage table grows as needed, and shadow links reside in stable
binding records. The storage table is initialized after copying the native
layout context. Null aliases
are skipped, and tag and alias namespaces remain independent. FNV-1a hashing
and linear probing retain exact spelling comparisons on collisions.

Local insertion records the previous binding. Scope exit (including function
changes, for-loop exits and terminated blocks) restores that binding and
backward-shifts probe clusters when removing a name. Global storage remains
visible when a shadow expires; persistent declarations retain their existing
storage lifetimes. No LLVM object is moved or destroyed by symbol-index cleanup.
Language behavior is unchanged. Direct AST references for
other name categories are still future work. Compare native IR generation with
`tools/benchmark_backend_symbols.py` using `--baseline` and `--repeats`.

### Compilation-wide declaration capacity

The former 128-function and 128-structure/union limits no longer apply.
The parser keeps declaration lists, and semantic analysis counts function
records before registering their names. Small semantic function tables use
eight stack slots; larger ones use arena-backed arrays with stable addresses.
Prototypes count toward that preallocation but are merged as before. Structure
cycle detection records its visitation state on each definition rather than
searching a fixed-size state array. State is reset for each analysis, including
copied conditional prefixes. Duplicate tag/alias detection uses the existing
name indexes.

The native backend sizes its function and type arrays from the declaration
lists, using one-based 32-bit ordinal hash indexes with power-of-two capacities
and at most 50% occupancy. Small namespaces retain linear searches. These
arrays live in the backend arena through native module disposal, including
lazy type-layout preparation; temporary conditional modules rewind their own
storage. The local optimization pipeline also sizes its selection array from
the function count rather than assuming 128 entries. Allocation overflow and
native record counts exceeding `INT_MAX` are diagnosed. Actual capacities are
limited by available memory, native indexing ranges, and LLVM/OS resources.

This change does not lift the separate limits on enum types, callback types,
parameters, block statements, fields, or enum
members. Compile-time evaluation and recursion limits are unchanged.


### Dynamic variable bindings

The historical 256-visible-binding limit no longer applies to semantic
analysis, compile-time calls, or LLVM code generation. File-scope semantic
bindings are counted before analysis and stored in stable, exact-sized
records (eight stack slots for small programs). Global lookup only publishes
each binding after successful initialization, preserving declaration order.
Child contexts see the published prefix and never borrow caller locals.

Semantic lexical records start with eight inline slots and grow in eight-slot
chunks. The directory starts with four inline chunk pointers and grows
geometrically. The backend similarly starts with eight inline bindings and
uses 64-record chunks, with an expandable directory. Individual records never
move, including during hash index growth. Inactive records are reused across
sibling scopes and ordinary function bodies.

Both local indexes use one-based 32-bit ordinals with zero as the empty
sentinel. They activate at eight live bindings (excluding globals for
semantic lexical lookup, including globals in the backend). At more than
50% load they rebuild in declaration order into a larger zeroed index,
reconstructing shadow links. Scope exit restores previous bindings and
backward-shifts deleted probe clusters. Previous directories and indexes
remain in their owning arena until frame rewind or compilation cleanup.

Binding counts exceeding `INT_MAX` or addressable storage are rejected. The
separate limits on block statements, parameters, fields, enum members, callback
and enum types remain. Compile-time recursion and evaluation budgets remain
unchanged. All storage is compiler-side; there is no new native runtime
allocator requirement.


### Dynamic block statement capacity

The former 256-statement limit per lexical block no longer applies. The
parser grows its existing arena-backed statement builder geometrically,
then retains an exact-sized array in compilation-lifetime storage. Nested
blocks retain their independent scratch marks. All existing block consumers
(semantic analysis, compile-time evaluation, conditional prefix copying and
native code generation) already iterate the actual signed integer count.
The parser rejects a count beyond `INT32_MAX` or unaddressable allocation
size rather than imposing a separate small limit. Compile-time evaluation
and recursion limits, lexical scope rules, and all other declaration-list
limits remain unchanged.


### Dynamic structure field and constant capacity

The former 64-entry limits on struct/union fields, associated constants and
braced struct initializers no longer apply. Parser builders grow geometrically
up to the signed count range and retain exact-sized arrays. A temporary
incremental field index detects duplicates during parsing without quadratic
name comparisons; the persistent member index is rebuilt from the final
ordered arrays. Immutable member indexes now use 32-bit one-based ordinals
and address-sized, overflow-checked hash capacities. This also removes the
16-bit ordinal restriction in preparation for dynamic enum members, but the
parser's existing enum member limit is unchanged. Small lists below eight
entries still use linear search.

Native layout generation uses a small stack buffer for up to 64 fields and
rewindable backend storage for wider lists, preserving nested layout buffers.
Existing aggregate initialization, union first-member restrictions, member
ordering, alignment, compile-time scalar-slot budgets and SIMD lane limits
remain unchanged. Counts are bounded by the signed 32-bit range, addressable
storage and LLVM resources. No direct heap allocation is introduced.


### Dynamic enumeration member capacity

The former 256-member limit per enum no longer applies. Enum member builders
grow geometrically, using the same incremental arena-backed ordinal index as
structure fields for duplicate detection. The final ordered array and compact
32-bit ordinal index survive until compilation cleanup. Small lists below
eight entries retain linear lookup. This removes quadratic duplicate-name
checking for large ordinary lists without changing declaration order, explicit
values, implicit numbering, alias values or integer overflow diagnostics.
The enum type-count limit remains unchanged.


### Dynamic function parameters and arguments

The former 32-parameter and ordinary-call argument limits no longer apply.
Function, method and callback signatures retain exact-sized parameter arrays
from arena-backed builders. Ordinary function parameter duplicate checks use
a temporary ordinal hash index for larger lists. The hidden method receiver
is included in the signature count and inserted into a separately allocated
semantic argument array. Native LLVM signature and call construction use
32-entry stack buffers for small lists and nested rewindable backend storage
for larger ones. LLVM owns the resulting signatures and call operands after
construction. User functions that shadow intrinsic names have the same dynamic
capacity as other functions. Assembly operand limits, intrinsic arities,
callback type-count limits, ABI type restrictions and compile-time evaluation
budgets remain unchanged. Counts are bounded by addressable storage and the
signed count range, not an arbitrary small parameter limit.

### Dynamic nominal type IDs

Callback and enum declarations no longer have the former 128-type limits.
Type IDs use disjoint signed-32-bit ranges, and enum IDs preserve the low
five representation bits. The two built-in enums reserve their own IDs.
Parser type names are indexed by token text in a compilation-lifetime hash
table; large semantic callback tables also index signatures by ID ordinal.
These IDs are internal to a compilation unit and do not change native ABI
representations.

### Remaining capacity audit

Compilation-wide declaration tables, lexical bindings, block statements,
aggregate members and initializers, and ordinary function/callback parameters
and arguments are now sized from the program. Counts and ordinals still have
finite representation ranges (generally signed 32-bit counts), and nominal
type IDs retain the ranges described above. Memory and LLVM/OS resources are
practical limits; the removal of small fixed tables is not a promise that all
representable programs can compile.

Source reading now shares a single checked path for root files and includes.
A source file may contain at most `INT_MAX - 2` bytes (2,147,483,645 bytes on
supported hosts), leaving space for one-based EOF and diagnostic end columns
in the existing signed-int lexer coordinates. Oversized files are rejected
before allocating the source buffer; embedded NUL bytes are rejected rather
than interpreted as premature end of source. This is a representational guard,
not a new recommended source file size. Windows queries size using the 64-bit
CRT file-position APIs. General file I/O failures retain their existing behavior.

Include and file-scope conditional frames are arena-backed linked records;
there is no explicit small nesting limit. Include identity is still checked
against a linear list of prior files. Include paths are dynamically allocated.
The working-directory diagnostic grows its buffer if the stack fast path is
insufficient, and prints an unavailable marker if the OS query fails. Native
filesystem, Windows CRT path/encoding, and process command-line limits still
apply. This is not a Windows long-path or Unicode-path overhaul.

The following limits are intentional and remain unchanged:

- Compile-time evaluation: 100,000 shared budget units, a maximum of 64 call
  frames, and at most 100,000 scalar slots per aggregate (the shared budget
  can impose a lower practical bound).
- Numeric SIMD: three lanes or power-of-two lane counts, at least two lanes, at most 512
  total bits; masks have at most 64 lanes. Intrinsics have specific arities.
- Inline assembly: at most eight outputs, at most 30 combined output
  destinations and inputs in the multiple-output form (and 30 inputs in the
  expression form), 30 native block bindings and 64 native block clobbers.
  Register classes, tied constraints, feature/ABI restrictions, and backend
  operand bit masks are intentionally kept bounded.
- Optimization hints: unroll counts 2 through 1024, vectorization widths
  power-of-two 2 through 64, local optimization levels 0 through 3.
- Explicit alignment: positive powers of two up to 2^29 bytes.
- Header token caching: source size at most 16 MiB and token count at most
  2 Mi tokens. Larger headers still lex normally; these are cache budgets,
  not source-language limits. Scratch spare-block retention is also a memory
  policy, not an active allocation cap.

Array shapes are positive signed 64-bit counts, with native addressability
checks on byte size. Pointer indirection depth is encoded in signed 64-bit
shapes. Existing single-dimension syntax, borrowed array rules, runtime
stack capacity, and ABI restrictions remain unchanged. A layout query does
not allocate the queried object: the tests query the size of a 4 GiB array
and separately exercise a 300-indirection pointer type.

Recursive parsing, expression/AST traversal, semantic type-layout validation
and LLVM type preparation still use the compiler's native stack. There is no
uniform compiler-wide recursion budget for those operations; extremely deep
syntax/type nesting may exhaust the host stack. Replacing recursive walks or
adding carefully designed diagnostics is separate hardening work. The new
regression tests cover deep *iterative* include/conditional paths, not an
unbounded guarantee for recursive syntax. This audit does not change the
compiler's native-target-only model or the generated program's runtime limits.

## Incremental object-file caching

Use `--object-cache directory` with `-c` to reuse a validated native object and skip
frontend and backend compilation entirely on a hit. See [object-cache.md](object-cache.md)
for usage, dependency invalidation, safety boundaries, and benchmarking.

## Lexer-only benchmark

With `BUILD_TESTING` enabled, build `ultima_lexer_test` in Release mode.
It also accepts an optional standalone scanner benchmark:

```
ultima_lexer_test --benchmark examples/engine_benchmarks/physics.ult 10000
```

Pass a NUL-free Ultima source file and a positive repeat count. The benchmark
loads the file once, repeatedly scans through EOF without a token cache, and
prints bytes, token count, an aggregate token/span checksum, elapsed seconds
(from C `clock()`), and MiB/s. Compare the same input and repeat count with the
same host compiler and optimization level, using several runs. For a baseline,
build the updated test harness against the previous `src/frontend/token.c` in a separate
build tree. Matching counts and checksum are a smoke check, not a proof of
identical streams. The measurement excludes parsing, semantic analysis, LLVM,
and file loading; it is not an end-to-end compilation benchmark.

The scanner dispatches keywords by length and first byte, uses ASCII fast
paths for identifier and decimal classification, and commits source positions
once per run of whitespace, comment, identifier or digit bytes. Non-ASCII
identifier classification retains the C library fallback with unsigned input.
No padded source buffer, token ABI change or new allocation is required. The
existing CMake lexer fingerprint automatically invalidates old header-token
caches when this scanner changes.

## Parser storage fast paths

AST construction reserves zero-initialized batches of 16 nodes from the
parser's non-rewound node arena. Individual nodes retain stable addresses,
normal alignment, the existing AST layout, and default-zero metadata. Unused
slots are freed with the parser; the logical node allocation and requested
byte profile counters still count only constructed nodes, while mapped and
peak bytes include reserved space. The batch size is a storage policy, not a
language limit.

Calls, blocks and aggregate initializers use eight inline pointer slots.
Parameters, callback signatures, fields, member constants and enum members
use four inline record slots. Larger lists spill to the existing geometric
scratch builders. Nested marks still isolate scratch lifetimes, and completed
arrays are copied into stable arena storage, without an unnecessary initial
zero fill. Unnamed callback parameters retain zero-initialized optional
fields. Short-list builds can now report zero mapped builder blocks even
when the builder rewind counter is nonzero.

`ultima_parser_storage_test` exercises inline and spilled lists, nested
scratch lifetimes, zero fields, node accounting and stable addresses across
many arena blocks. Run `ultima_parser_storage_test --benchmark 50` for a
small-list-heavy generated corpus, or append `large` for a corpus with
larger lists. It measures lexing, parsing, allocation and disposal together,
not semantic analysis or code generation. Compare builds with identical
compiler flags and lexer versions.

## Semantic binding fast paths

An eight-entry per-frame direct-mapped cache uses immutable identifier
addresses to accelerate repeated local and global binding lookups. A pointer
miss always falls back to the existing content-based lookup; no language
identity depends on interning. Positive and negative entries are discarded
when a binding is added or lexical scope is restored. Child frames start
empty, and caching is bypassed while the root collects globals. Cached
values are binding addresses, not inferred types or compile-time values,
so updates to a live binding remain visible. Target constant spelling is
checked before symbol lookup, avoiding irrelevant lookups for ordinary names
while preserving local and instance-field shadowing.

Run `ultima_semantic_test bindings` for regression checks, or
`ultima_semantic_test --benchmark-bindings 20` (append `wide` for 99
locals) for generated semantic-only throughput. Parsing and disposal are
excluded from timing; compare identical parser and optimization settings.


## Arena zero-fill fast path

Fresh anonymous mappings from `mmap` or `VirtualAlloc` are guaranteed zeroed.
The compiler arena skips redundant clearing of storage that has never been
allocated. Each block retains a conservative dirty-prefix high-water mark,
updated on rewind (including blocks moved to the spare list). A cleared
allocation only explicitly zeros the intersection with that prefix; uncleared
allocations still contribute to it when rewound. It never decreases until a
block is unmapped. Alignment, stable addresses, allocation statistics and the
1 MiB spare cap are unchanged. Exact minimum-sized spare matches terminate
best-fit search early.

Run `ultima_compiler_arena_test zero_ranges` to check mixed cleared and uncleared
allocations across nested rewinds and block reuse. Run
`ultima_compiler_arena_test --benchmark 200` for a fresh-mapping workload, or
`ultima_compiler_arena_test --benchmark 2000 reuse` for repeated scratch use.
Both benchmarks write to each cache line and report logical allocated MiB per
CPU second, not total compiler throughput or actual memory bandwidth.
