# Compiler refactoring: baseline and plan

Snapshot: `ultima(6).zip`, after Part 144. This is an engineering audit, not a change to the language or a new performance claim. The supplied Windows log records 165/165 passing mathematics migration checks after the removal; that is not evidence that every unrelated test passes.

## Baseline inventory

Physical source lines (including blank lines and comments), excluding generated/build output and the editor extension:

| Path | Lines | Responsibility |
| --- | ---: | --- |
| `src/semantic.c` | 8,459 | Names, type checking, AST lowering, compile-time evaluator, prefix cloning |
| `src/main.c` | 6,784 | LLVM code generation, native layout, profiling, driver, linking, worker entry |
| `src/parser.c` | 3,917 | Grammar, type resolution, layout declarations, includes and conditional parsing |
| `src/driver_build.c` | 903 | Parallel build scheduling and compiler workers |
| `src/compiler_object_cache.c` | 864 | Object and link cache keys, validation and publication |
| `src/token.c` | 705 | Lexer and token cache |
| `include/ast.h` | 799 | Shared AST and declaration representations |
| `CMakeLists.txt` | 4,856 | Build and test definitions |
| `tests/semantic_test.c` | 4,934 | Semantic test functions and mode dispatcher |

The 13 C files in `src` contain 22,856 lines, of which the three largest contain 19,160 (83.8%). The 24 headers in `include` contain 2,653 lines. The 10 Ultima library headers contain 2,318 lines. The examples tree contains 2,646 `.ult` files (including generated-style test cases) and 57 `.hult` files. The expected-output tree contains 1,146 `.txt` files. These are counts, not estimates of complexity or runtime cost.

## Findings, in priority order

1. **Test integrity before refactoring.** `ultima_check` did not depend on `ultima_real_math_runtime_test`, or on the conditional Windows `ultima_worker_pipe_fixture`. A clean target build could run CTest before these executables existed. `ultima_compiler_strings_test` and `ultima_parser_storage_test` used `assert` without the Release `-UNDEBUG` policy already used for semantic tests. The semantic test dispatcher silently fell back to the default suite on an unknown mode or missing file argument. Part 145 corrects these specific issues, not every potential test issue.
2. **Build duplication.** Parser sources appear in 27 textual references in the root CMake file, token sources in 30, arena sources in 37 and semantic sources in six. Recompilation across separate targets is likely substantial; measure it before and after. Use explicit source manifests and shared frontend test objects with matching flags. Preserve production vs assertion-enabled test compilation, lexer cache versioning, runtime object generation and driver-specific definitions. Avoid blindly sharing objects with incompatible flags. Replace `GLOB_RECURSE` for production source membership with explicit lists before moving files. Split the test registration by existing feature groups, retaining names, labels, working directories and dependencies.
3. **Driver and backend coupling.** `src/main.c` contains profiling globals, the `Codegen` context, layout/type construction, debug metadata, expression/statement lowering, LLVM optimization and the entire command-line/worker driver. Extract the profiling and dependency-file helpers first; then isolate linking and target options. Next extract backend type/layout, debug, SIMD, aggregate/view and control-flow modules with a private shared context. Do not introduce a generic backend dispatch layer or duplicate LLVM state. Preserve ABI, evaluation order, error handling and emitted instructions.
4. **Semantic analysis and compile-time evaluation.** `struct Semantic` and its local/name indexes, compile-time frames, `sem_check_expr`, `sem_check_stmt` and `prefix_ast` are currently in one translation unit. Establish private declarations and ownership, then extract name lookup and the compile-time evaluator in mechanical stages. Keep type inference and checking contracts explicit; avoid introducing mutually recursive abstraction layers or copying ASTs just to cross a module boundary. Protect the 192-byte AST regression on the supported target.
5. **Parser responsibilities.** `parser.c` handles declarations, expressions, statements, storage layout synthesis, include identity and file-scope conditions. Start with include/source handling; keep token advancement, spans, source lifetimes and lookahead behavior unchanged. Extract data layout declarations only after shared type contracts are stable.
6. **Lifetime and memory.** Existing arenas provide stable addresses, marks, rewind and spare blocks. `Parser` owns nodes, strings and source buffers; `SemanticScratch` owns prefix, comptime and frame arenas, while the persistent lowered AST borrows parser and semantic storage through LLVM generation. The driver owns LLVM module/context and backend scratch. Document and preserve cleanup order across errors and persistent worker requests. The existing direct-heap audit passes for 36 compiler C/header files (excluding runtime); this does not prove LLVM or OS libraries allocate no memory. The compiler maps pages on demand; this is distinct from the allocation-free user-facing mathematics library. Keep explicit virtual-memory primitives and caller-owned library storage; no new heap allocator or implicit memory management.
7. **Compatibility and library cleanup.** `math_canonical.hult` and `math_legacy.hult` are now include-only forwarding headers. Two example files still intentionally use the canonical spelling. Keep shims until consumers and documentation have been audited; do not remove public compatibility indiscriminately. `math.hult` contains concrete overloads, including intentional width/precision variants. Do not replace those with rejected generic specialization. Preserve allocation-free algorithms and native SIMD.
8. **Test and platform organization.** Root CMake currently registers numerous native, frontend, capacity, cache and worker cases. `tests/semantic_test.c` can be split by feature while keeping mode names stable. CMake presets currently encode local Windows tool paths; add portable presets separately without breaking the existing VS Code workflow. The only checked-in workflow is for the VS Code extension, not a full compiler matrix. Establish native compiler CI on Windows and macOS (and Linux where supported) with a compatible LLVM version before claiming parity. Coordinate editor changes with the editor agent.

## Refactoring sequence and gates

- 145: capture baseline and fix the test issues above.
- 146: consolidate frontend build inputs and make the full test target reproducible from a fresh build directory. Record actual test inventory using CTest JSON; do not silently drop tests.
- 147 onward: mechanical extractions one responsibility at a time; driver/profiling and dependency helpers first, then parser source handling, semantic evaluator and LLVM backend. Revisit exact module boundaries once dependencies are mapped. No file-count or line-count goal justifies a worse interface.
- Later: remove verified dead compatibility paths, review library organization, normalize style and names, then measure compile time/memory using existing tools. Keep the VS Code extension and standard-library agent changes isolated.

For each patch: check before writing, preserve local changes, run assertion-enabled frontend tests and source-only mathematics audits, compare test names/labels after build refactors, and run the native mathematics target after compiler changes. Run full `ultima_check` at baseline and major boundaries. Compare optimization levels, output, diagnostics, ABI, cache invalidation and memory lifetime; measure performance before claiming improvement. No new language features during this phase. No generic specialization, automatic allocation, or hidden dispatch.

## Local verification scope

The audit is based on the supplied snapshot, not a reconstructed old tree. Direct heap audit and standalone frontend checks were run with the available Linux Clang. The host lacks LLVM development headers/CMake package, so full native compiler builds and Windows/macOS validation must be done on a suitable installation. The pre-existing Windows mathematics result is recorded separately from any new validation.

## Part 146: explicit sources and shared frontend test objects

The production compiler has an explicit C/header manifest. Its lexer, parser and semantic source groups also define three assertion-enabled test object targets. 28 frontend executables use these objects, selecting only the groups they previously compiled. Production and build-driver objects remain separate; the production lexer retains its version hash, and the test lexer remains unversioned. Test-specific Windows CRT warning policy is now consistent across the shared frontend group. Standalone arena, diagnostic, runtime, worker, cache and LLVM fixtures keep their independent compilation settings. Existing CTest names, commands, labels and dependencies are preserved. The full test registration split is deferred until the source extraction stages.

## Part 147: driver profiling and dependency files

`compiler_profile.c` owns timing, reporting, and one explicitly reset per-request profile state. `compiler_dependencies.c` owns arena-backed dependency collection, file identity checks, Make depfile escaping and atomic publication. Neither module depends on LLVM. `compiler_storage.h` shares the existing checked, fatal-on-failure arena allocation policy with the backend. The request dispatcher retains ownership of the arenas and the compilation pipeline retains its existing order. Profile output schema and depfile behavior are unchanged. Independent utility tests cover request reset, report modes, dependency growth and deduplication, escaping, collision rejection and publication.

## Part 148: linker and synchronous process extraction

`compiler_link.c` owns single-unit native link argument construction, diagnostic logging, staged executable/PDB publication, and the existing fatal failure policy. `compiler_process.c` owns synchronous direct child execution and Windows CRT quoting. It does not invoke a shell. Driver-owned arena scratch is rewound after use; the existing PDB publication implementation stays in `compiler_pdb.c`. The parallel build driver, ThinLTO-specific execution and LLVM object emission retain their original paths. Tests exercise arguments with spaces, quotes and backslashes, child exit status, library-name validation, successful normal and debug linking, and failed link cleanup using a controlled fixture instead of requiring LLVM.

## Part 149: driver/native backend boundary

`main.c` contains only executable and worker dispatch. `compiler_driver.c` owns arguments, source reading, parser and semantic orchestration, cache policy, profiling, and output/link policy. `compiler_native.c` owns LLVM target selection, lazy ABI layout, IR generation, verification and object/bitcode emission. Its interface exposes no LLVM handles. `NativeCompilation` borrows the request's backend arena, allocates its private layout only when required, and rewinds it on disposal. File-scope conditional prefixes retain separate temporary native contexts. The object cache still fingerprints the compiler and LLVM images; the compiler anchor now resides in the native module. The optimization pipeline, emitted instructions and existing diagnostics are not intentionally changed. The larger LLVM module will be split by responsibility in subsequent stages.

## Part 150: parser source traversal

`parser_sources.c` owns include path resolution, root identity registration, cycle and duplicate detection, source reading, dependency/snapshot notifications, and nested lexer/cache frames. The grammar still consumes the include keyword, quoted name and semicolon and checks conditional boundaries before returning from a header. Traversal state is local to `parse_program`; frames and source bytes remain in the parser-owned arena, while the decoded path scratch mark is consumed as before. No LLVM or new allocation dependency is introduced. The shared parser object group includes the new source. A traversal regression checks nested paths, duplicate and cyclic inclusion, conditional selection, callback order, source spans, and reuse across parser instances.

## Part 151: parser type declarations and storage synthesis

`parser_types.c` owns nominal type lookup, type and shape syntax, cast/type-query lookahead, aliases and distinct types, enum and callback declarations, and aggregate field/constant declarations. `parser_layouts.c` owns contextual SoA/AoSoA/view declarations and private physical record synthesis, including the copies attached to conditional prefixes. `parser.c` retains expression/statement/function grammar and program orchestration. A private `src/parser_internal.h` exposes shared token and arena helpers and cross-module grammar entry points; the public `parser.h`, AST layout, allocation policy and diagnostic strings remain unchanged. Both modules belong to the existing shared parser object group, with no additional LLVM dependency.

## Part 152: expression, statement and function grammar

`parser.c` now owns parser initialization/disposal, file-scope conditional traversal and compilation-unit assembly. `parser_expressions.c` owns literals, calls, postfix/unary/binary expressions, operator precedence, aggregate initializer syntax and inline assembly syntax. `parser_statements.c` owns local declarations, assignment/update syntax, control flow, switch arms, iteration and function-body parsing. `parser_functions.c` owns function signatures, parameter declarations, operator signatures and function attributes. The single switch parser handles statement and expression forms, using the existing expression grammar and statement bodies. Shared grammar entry points remain private to `parser_internal.h`; the public interface, AST representation, diagnostic strings and arena ownership are unchanged. All three modules use the existing shared parser object group. This is a mechanical extraction, not a grammar redesign or a measured performance improvement.

## Part 153: semantic symbol and scope extraction

`semantic_symbols.c` owns name-index hashing and insertion, lookup across function/global/type namespaces, stable lexical binding chunks, binding cache invalidation, shadow restoration and isolated child-frame initialization. The main analyzer retains declaration collection and validation, including when to build the root indexes. A private `src/semantic_internal.h` holds the existing semantic state layout and the cross-module interface; direct slot access, name equality and arena allocation remain inline. The public `semantic.h`, AST and allocation ownership are unchanged. The new source joins both the production and assertion-enabled frontend object groups. The existing binding-cache, member ordinal, compile-time call and source-library tests exercise the extracted paths. No new language behavior or performance guarantee is intended.

## Part 154: semantic object type and layout validation

`semantic_types.c` owns nominal and shaped value compatibility, pointer and callback compatibility, casts and bitcasts, aggregate initializers (including designated paths), recursive record layout validation, conservative object sizing, type/layout queries, compile-time signature bounds and alignment, and persistent storage initializer restrictions. Exact target layout evaluation remains in the existing backend callback. The main analyzer retains expression dispatch and member/index access resolution. Cross-module entry points are declared in the private `semantic_internal.h`; element identity stays inline, and the public `semantic.h`, AST, diagnostic messages and arena ownership are unchanged. The source is included in the shared production and assertion-enabled semantic source group. Existing regression registrations are unchanged. No compile-time performance claim is made for this extraction.

## Part 155: expression, access, call and intrinsic validation

`semantic_access.c` owns member and index resolution, constant/target lowering and addressable place checks. `semantic_calls.c` owns overload selection, custom operator/index lowering, argument validation and call dispatch. `semantic_intrinsics.c` owns atomic, SIMD, math, view, CPU and inline assembly validation. `semantic_expressions.c` owns expression inference and expected-type checking, including pointer and callback comparisons. The evaluator and statement validation remain in `semantic.c` for subsequent extraction. All modules share the private semantic state and original arena ownership, and use the existing production and test source group. The public semantic interface and AST layout are unchanged.

## Part 156: statement and control-flow validation

`semantic_statements.c` owns declaration and assignment validation, scoped bodies, iteration lowering, switch labels and exhaustiveness, labeled escapes, defer, return checking and explicit compile-time branch selection. Switch expressions share the existing label validation with statements. Constant declaration evaluation and execution of compile-time statements remain in `semantic.c`; the shared private interface connects these paths without changing arena ownership. Both production and assertion-enabled semantic builds use the new source. The public semantic API, AST representation, validation rules and diagnostic strings are unchanged. This is a mechanical extraction, not a control-flow redesign or a measured performance improvement.

## Part 157: compile-time evaluation extraction

`semantic_comptime.c` owns compile-time scalar and SIMD arithmetic, aggregate storage and materialization, compile-time function frames, statement execution, constant declarations, execution budgets and profiling notifications. The evaluator retains its existing private helpers and shared semantic entry points. `semantic.c` retains compilation-unit declaration registration and analysis, diagnostic reporting, scratch disposal and file-scope conditional prefix copying. The observer moves with its only consumers; its public setter remains unchanged. Existing arena ownership, scratch marks, execution limits, AST representation and public semantic API are unchanged. Both production and assertion-enabled test builds use the new source. This is a mechanical extraction, not a change to compile-time execution rules.

## Part 158: native type layout and debug metadata extraction

`compiler_native_types.c` owns LLVM scalar and SIMD representation, shaped arrays, named aggregate registration and ABI layout (including alignment anchors and union storage), and native layout queries. `compiler_native_debug.c` owns source-level enum, callback and aggregate debug descriptions. The existing `compiler_debug.c` remains the low-level metadata interface. `compiler_native_internal.h` shares the original backend state and inline symbol-index and field-ordinal helpers without exposing LLVM to the driver. No AST, target selection, arena ownership, debug metadata construction order or native output behavior is intentionally changed. Existing production and native regression targets use both extracted sources.

## Part 159: native symbol and local storage extraction

`compiler_native_symbols.c` owns backend binding lookup, stable local chunks, hash-index growth and scope restoration, function-symbol lookup, and entry-block stack allocation. `locals_at` remains inline in the private backend header. Function declaration and LLVM initializer generation remain with the native backend; the extracted module does not own LLVM objects or arena lifetimes. Three dedicated native unit tests cover binding growth and shadow restoration (including defer visibility), function indexes, and entry-block allocation/alignment without moving the active builder. No calling convention or allocation policy is intentionally changed.

## Part 160: SIMD and intrinsic lowering extraction

`compiler_native_simd.c` owns SIMD arithmetic, swizzles, reductions, constructors, scalar/vector math, masked and indexed memory, compaction and selection. `compiler_native_intrinsics.c` owns atomics, inline assembly and CPU feature queries. The ordinary call dispatcher retains its original priority and delegates to these modules; view operations and ordinary calls remain in the native backend. The private backend header declares the existing expression, address and guard helpers needed by the moved implementations. No change to instruction selection, evaluation order, ABI, or allocation policy is intended.

## Part 161: Aggregate and data-oriented storage lowering

`compiler_native_access.c` owns place/type resolution, addresses and bounds checks, split-record gather/scatter, physical block selection and view binding/copying. `compiler_native_aggregate.c` owns aggregate values, designated initializers, persistent and constant storage, array initialization and fixed split-layout conversion. The same private backend state, LLVM builder, target data and scratch arena are used throughout. Existing runtime checks, operand evaluation order, padding rules and storage ownership are preserved.

## Part 162: Native expression lowering

`compiler_native_expressions.c` owns scalar expression inference and lowering, guarded division and shifts, numeric and pointer conversions, scalar compound updates, function signatures and calls. The original evaluation order, scratch arena marks, LLVM instruction construction and guard behavior are preserved. Statement and function lowering share only the existing helpers needed for updates and native signatures through the private backend header. Switch control flow stays in the main backend until the statement extraction.

## Part 163: Native statement lowering

`compiler_native_statements.c` owns statement dispatch, local declarations and assignments, lexical scopes, deferred cleanup, loops and loop metadata, switch expressions and statements, labeled escapes and returns. The original lowering bodies, cleanup visibility, block construction and evaluation order are preserved. Function emission uses the existing statement and defer entry points through the private backend interface; switch expressions continue to share the statement implementation.

## Part 164: Native optimization and object emission

`compiler_native_optimize.c` owns verifier calls, optimization policy mapping, module pipelines and per-function optimization guards. `compiler_native_emit.c` owns native object emission and the existing full LTO, ThinLTO and PGO output branches. The native orchestration module retains target and module lifetime, function generation order, profiling boundaries, and delayed naked-body generation. The driver-facing API and LLVM pass sequences are unchanged.
Successful verifier calls now dispose a returned diagnostic string as well; an isolated LLVM 19 sanitizer run exposed this pre-existing leak.

## Part 165 — Phase-local memory ownership

The parser now releases its builders, temporary literal/path storage and token-cache arena at the end of `parse_program`, after source traversal is complete. These arenas contain no surviving AST payloads; final arrays, decoded strings and source spans have separate owners. Full parser disposal remains idempotent. Conditional-prefix clones are rewound after each selection, and the driver now disposes their spare blocks immediately after parsing rather than retaining them through full semantic analysis. The evaluator and frame scratch arenas remain available for reuse. Zero-only prefix copies request cleared arena storage instead of unconditionally clearing fresh OS pages. Profile counters and schema are unchanged; live mappings disappear earlier, while cumulative allocations and peak counters remain reportable.

Request-level driver/backend arenas are already disposed at the dispatcher boundary, including normal early error returns. This patch does not introduce cross-request retention or change fatal-exit behavior. Source text, interned strings, AST arrays, semantic lowering and LLVM state remain live until their existing last uses. The nominal type index and include identity/frame records still share persistent parser storage; reviewing those separately avoids changing profile accounting or alias lifetimes in this patch. LLVM's own memory allocation is outside the compiler arena counters. The reduction concerns retained compiler arena mappings, not a measured process RSS or wall-clock improvement.

## Part 166 — Parser metadata lifetimes

Nominal lookup tables, superseded hash tables, include identities, saved lexer frames and file-scope conditional traversal frames now use a dedicated parsing-only `metadata` arena. Type declarations and AST payloads remain in `arrays`; retained paths and source bytes remain in `sources`. The nominal index is cleared before metadata disposal at the end of parsing. Temporary path and token-cache marks cannot rewind metadata allocations. The profiler adds `parser_metadata` in both formats; older arena keys remain, but their counts exclude the relocated allocations. A separate minimum-size mapping can increase parse-phase peak memory on small inputs; the intended saving is reduced retained mappings after parsing on metadata-heavy inputs. The new growth and source-traversal tests exercise lifetime and lookup preservation.

## Part 167 — Persistent worker request ownership

The batch, mailbox and IPC protocols already limit a compiler process to eight compilation requests; the scheduler recycles processes rather than allowing unlimited process-local LLVM state. Driver and backend arenas are disposed on returning from each request; parser, semantic and native resources have explicit cleanup on normal success and recoverable rejection paths. Fatal errors still terminate the process. The request-path arena in mailbox and IPC workers now clears the transient argument slots and trims idle spare mappings to 64 KiB after each callback. The generic arena spare limit remains unchanged for intra-request scratch reuse. Batch manifests retain their paths until the complete batch ends because the protocol validates all paths before compiling.

Object-cache read/restore and write/store scratch arenas now contribute to `object_cache_temporary` in the compilation profile. The eight-request cache regression alternates distinct misses and repeated hits, requires every instrumented arena to return to zero live bytes, and compares restored object bytes. This is compiler-owned mapping accounting, not process RSS or a proof of LLVM allocator cleanup. An independent worker-idle regression exercises 2,000 scratch reuse cycles without extending the protocol request limit.

## Part 168 — Dead private code and compatibility review

The unused private batch manifest writer is removed: the active driver sends mailbox or IPC requests, and the batch reader still accepts the existing `ULTWORK1` protocol. The byte/path helpers remain live in the mailbox writer. The persistent worker regression now tests a valid batch before its existing invalid manifest cases. Native integer type lowering already returns through the width-based path, including enum and distinct representations; the unreachable signed i32/i64 switch cases are removed. A direct LLVM type test protects scalar, nominal, vector, mask and callback mappings. The reduction helper is private to its SIMD translation unit; stale platform and execution-engine includes from the pre-extraction backend are removed.

Both public math forwarding headers, worker batch decoding, platform fallbacks and runtime symbols remain. A repository reference audit alone cannot prove that public interfaces or platform-dependent code are unused; do not delete them on that evidence. This is a small confirmed cleanup, not a broad dead-code deletion or performance claim.

## Part 169: shared compiler utilities

Identifier and token-slice FNV-1a hashing and name equality now share `compiler_hash.h`. The word-at-a-time lexer cache hash, table probing, scope storage and load factors are unchanged. Windows CRT argument encoding now has one arena-backed implementation used by synchronous linking, the build driver (including named pipes), and ThinLTO/PGO serialization. Each caller retains its original clearing, allocation failure and process-execution policy. File identity comparison is shared by dependency validation and the build driver; same-spelling and existing-file alias checks retain their previous behavior. These small inline helpers require no new runtime dispatch or ownership. Regression tests exercise known hashes, embedded NUL bytes, quote encoding and file aliases.

## Part 170 — Internal header boundaries

The semantic interface now forward-declares its borrowed AST types, and the source traversal interface forward-declares the parser. Native compilation requests no longer transitively include the AST or grammar. The AST embeds the member-index representation from `compiler_member_index_types.h`; only modules performing member lookup or construction include `compiler_member_index.h`. Link, process, PDB and ThinLTO interfaces forward-declare their borrowed arena, while implementations and callers that allocate storage include its definition directly. The native orchestration module drops unused parser, token and numeric headers. No data layout, function signature or algorithm changes are intended; member lookup remains inline. A compile-only fixture in the driver utility target guards the AST and member-index dependency boundaries. These are compiler-internal C headers, not changes to the Ultima language or standard library. A complete native rebuild and measured incremental compilation baseline remain necessary before claiming a speedup.

## Part 172 — Source directory organization

Compiler implementation files now live under `src/common` (arena, strings, diagnostics), `src/driver` (requests, linking, process execution, caching and build scheduling), `src/frontend` (lexer, parser and source handling), `src/semantic` (semantic analysis and compile-time evaluation), and `src/backend` (LLVM lowering, debug metadata and emission). Private stage headers move with their implementation. `src/main.c`, `src/hello.ult`, and `src/runtime.c` keep their paths: the runtime source is a documented external CMake integration input, and existing editor launch configurations refer to the example. Public C headers under `include/` and all Ultima library headers under `lib/` retain their paths. Earlier audit entries describe historical locations.

CMake's explicit production/test manifests, native test private-header search path and lexer fingerprint inputs use the new locations. The lexer fingerprint remains content-based. The source files are moved unchanged; no compiler algorithm, ABI, library API or test registration is intentionally altered. Existing recursive VS Code source browsing and recursive compiler heap auditing already cover the new directories. Fresh builds and reconfiguration are recommended after applying the patch; source paths in compiler debugging and external manual build scripts may need updating.

## Part 174 — Test registration organization

The root CMake build includes ordered test registration modules under `cmake/tests/` only when `BUILD_TESTING` is enabled. `TestSetup.cmake` defines shared frontend objects and registration helpers; the language, layout, interop, compile-time, SIMD, assembly, optimization, compiler utility and build/debug modules register existing tests. `TestTargets.cmake` retains backend fixture registration, the existing `tests/math_migration_native.cmake` include, and the full `ultima_check` target.

These are root-scope CMake includes, not subdirectories: relative paths, target visibility, test working directories, shared helper functions and variable scope are unchanged. Keep the module include order unless dependencies and test registration equivalence are verified. Existing test runner scripts, presets and test names are unchanged. Test-only edits no longer require editing the production root build file. No production compiler implementation or semantic test C source is changed in this step.

## Part 175: Compilation performance baseline

Added an opt-in pipeline benchmark with fixed workloads, explicit cache states,
raw compilation profiles, sample dispersion and compiler/input fingerprints.
See [compilation benchmarks](compilation-benchmarks.md) for the VS Code target
and comparison procedure. No compiler algorithms or timing thresholds changed.

## Part 182: Refactoring handoff and native validation

The structural refactoring is ready for native regression testing. The full
regression target retains explicit prerequisites and now checks that every
configured executable and static-library fixture is included. The new source
ownership test verifies that every production C source belongs to a configured
target, that runtime compilation remains separate, and that the common, driver,
frontend and semantic include closure does not depend on LLVM or private backend
headers. These are source-level checks, not proof of native compatibility.

In VS Code, select the `Ultima - Release + Tests` configure preset, reconfigure,
select `Ultima - Full Regression Tests` as the build preset, and press F7.
This runs the entire configured CTest suite, including mathematics validation.
It writes `build-release-tests/validation/Release/ctest.log` and, with CMake
3.21 or newer, `ctest.xml` in the same directory. A build failure before CTest
starts does not update those reports; check the current VS Code build output.
Review failed and skipped tests rather than treating a successful exit code as
proof that every platform-specific test ran. Python and optional native tools
can affect the configured test inventory. Run the full gate on Windows first,
then on macOS with a compatible LLVM installation. Save the benchmark report
separately; the isolated performance measurements do not establish an overall
compiler speedup. Keep new language features on hold until native failures are
resolved.
