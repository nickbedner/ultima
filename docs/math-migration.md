# Game mathematics migration audit (Part 133)

This is a removal plan, not a declaration of completion. The canonical
source library is still opt-in. Keep the compiler's legacy functionality
until the remaining compatibility work and native validation are done.

## Compiler dependency map

| Location | Legacy game mathematics to retire | Shared machinery to retain |
| --- | --- | --- |
| `include/type.h`, `include/parser.h`, `src/parser.c` | `type_game_vector_alias`, game-alias fallback/shadow state, matrix-name tracking and synthesized `$matN` records | Transparent aliases, numeric SIMD type IDs, widths (including three lanes), mask types, generated SoA/AoSoA/view definitions |
| `include/ast.h` | `MatrixConstruction`, `struct_is_native_matrix`, matrix flags in index/binary/call/update nodes, geometry-only `VectorReduction` entries | Ordinary aggregate AST, vector constructors, reductions including `dot`, indexing, custom operators |
| `src/semantic.c` | Native constructor/transform/algebra recognition, matrix binary/index/update checking, fallback game-vector constructors and type queries, geometry checking | General call/overload resolution, nominal type checking, SIMD/mask operations and ordinary aggregate checking |
| `src/semantic.c` compile-time evaluator | `ct_matrix_*`, geometry-specific branches in `ct_call_impl`, `ct_surface_math` and its private `ct_geometry_dot` helper | `ct_aggregate`, scalar and SIMD evaluation including core dot reduction, custom operator and ordinary call evaluation |
| `src/main.c` | `codegen_matrix_*`, native-matrix place/index handling, geometry-only branches in reduction lowering and `codegen_surface_math` | Aggregate ABI and addressing, vector reductions including dot, ordinary calls and operators, SIMD memory lowering, shared `codegen_geometry_splat` (also used by general math and tail masks) |
| `include/matrix_*.h` | `matrix_camera.h`, `matrix_determinant.h`, `matrix_inverse.h`, `matrix_perspective.h`, `matrix_rotation.h` | No removals until callers are gone; preserve shared scalar/SIMD primitives |

Do not remove all code containing `matrix` blindly: generated private
layout definitions are currently attached by `parser_matrix_definitions`,
which must keep attaching SoA/AoSoA/view definitions after the matrix part
is removed. Likewise, the geometry and reduction implementation shares
native SIMD dot and floating-point operations. Remove the legacy branches,
not the entire shared functions. Scalar math and general SIMD functions
such as `sqrt`, `sin`, `cos`, `fma`, `select`, `shuffle`, `reduce_add`,
`dot`, masks, and masked/indexed memory operations remain core primitives.

## Source compatibility gaps

| Legacy usage | Source-library migration |
| --- | --- |
| `vec3` without a header | Include `vector_aliases.hult` or the final math header before first use; use `simd f32[3]` in core-only code |
| `mat4(1)`, `mat4(0)`, mixed scalar/vector constructors | Explicit identity/zero/diagonal helpers or braced column initializers; preserve written argument evaluation order |
| `mat4(mat2_value)` or mixed precision/dimension construction | Explicit conversion functions; preserve upper-left overlap and identity fill for expanding dimensions |
| `m.c0` ... `m.c3` | `m[0]` ... `m[3]` or `m.columns[i]`; this is a source API change |
| `v * m` (row-vector multiplication) | Add explicit source-level row multiplication helpers, not `@symmetric` (matrix products are not commutative) |
| `try_inverse(m, &output)` | Dimension/precision-specific checked functions until pointer overload resolution is available |
| `math.hult` | Currently legacy orthographic implementations and native matrix results; migrate only after the canonical header is ready to replace it |
| Matrix ABI | Compare target size, alignment, offsets, array stride, parameter and return ABI; same-looking columns do not prove ABI equality |

Also review overload ambiguity for numeric literals and precision selection,
rounding differences (the legacy matrix products use pairwise summation),
implicit conversions, bounds failures, and checked inverse failure semantics.
No automatic constructors, generic specialization, implicit memory allocation
or implicit operand reversal should be introduced to fill these gaps.

## Test and consumer inventory

The reconstructed Part 132 tree contains 180 example source files mentioning
legacy game-vector spellings and 26 mentioning canonical matrix spellings
(including migrated examples and comments); 16 mention a matrix constructor
spelling. These are lexical counts, not confirmed dependencies. The large
semantic test file also embeds native mathematics programs as C strings.
Review the `examples/vectors` tests, `tests/semantic_test.c`, associated
CMake registrations and expected output, documentation, and editor syntax
and completion definitions. Include the standard library and editor agents
in the final name transition; this audit does not inspect their local edits.

Existing deliberate legacy comparisons in `library_matrix_types.ult` and
`library_vector_geometry.ult` import `math.hult`. Keep those tests during
the transition, then replace them with independent expected-value checks
rather than comparisons against removed intrinsics. The vector-alias
fixture deliberately uses a legacy name before importing the source header;
its backwards-compatibility assertion must be replaced at cutover.

## Regression guard

`ctest -R 'library_.*source_audit' --output-on-failure` runs four frontend
fixtures through an additional AST audit. After verifying their existing
compile-time `VERIFIED` constant, the test checks that no legacy vector
spellings were used as implicit type declarations, no native matrix record
was synthesized, no matrix-specific lowering flag remains in the visited
AST, and no geometric intrinsic was selected. Constructors using game-vector
names must have an explicit source alias; core reductions must still appear.
This covers the lowered function bodies, globals and struct constants, not
all possible future programs. Constant folding can erase an original call;
therefore a separate scratch test disables fallbacks before semantic analysis.

In a scratch copy of the Part 132 frontend, returning `TYPE_INVALID` from
`type_game_vector_alias`, skipping native matrix synthesis (after copying
private layout definitions), and returning `VECTOR_REDUCE_NONE` for geometry
names (after recognizing core reductions) allowed the canonical, algorithms,
rotation and camera fixtures to pass. The two deliberate legacy comparison
fixtures failed at `math.hult`, as expected. These scratch modifications
are not installed by Part 133. No LLVM backend or runtime execution was
verified by that experiment.

## Cutover order

1. Fill remaining source API gaps and add independent expected-value tests.
2. Migrate examples, semantic fixtures, and headers away from implicit names;
   preserve deliberate legacy tests until equivalent source tests exist.
3. Establish native runtime and ABI parity on supported targets, including
   separate compilation with a consistent math header and actual linking.
4. Switch the default math header to source definitions, remove legacy
   fallbacks and lowering in small guarded changes, and rerun core SIMD,
   aggregate, layout, view, compiler and library tests.
5. Confirm the migration is complete with native validation, then pause
   feature development for the requested codebase cleanup/refactor.

Full LLVM/Windows verification remains a blocker. Do not announce the
mathematics migration as finished until the legacy compiler definitions
are removed and their replacements are validated.

## Part 134: explicit matrix compatibility

The diagonal factories (`matrixN_diagonal`, `dmatrixN_diagonal`), all 36
source/destination conversion pairs (`matrixN_from`, `dmatrixN_from`), and
six `row_multiply` overloads are now available in `matrix_compat.hult` and
through `math_canonical.hult`. This closes the source API gaps for scalar
construction, dimension/precision conversion and row-vector multiplication
without adding compiler behavior. Braced column initialization remains the
replacement for flattened component constructors; named columns migrate to
ordinary indexing.

`library_matrix_compat_source_audit` checks every pair using independent
expected column values, diagonal values, row products, and a narrowing
rounding case. The runtime fixture is registered separately. Native ABI
and runtime validation and consumer migration are still required before
removing compiler definitions.

## Part 135: source counterparts for matrix consumers

Fourteen existing matrix fixtures now have source-library counterparts in
`examples/vectors/source_matrix_*.ult`. The originals remain intact as
legacy comparison coverage until native validation is available. These
counterparts import `math_canonical.hult`, use named factories or ordinary
braced initializers in place of legacy constructors, use indexing instead
of named columns, and explicitly call `row_multiply` for row products.
Test-local factories preserve the original column-ordered inputs and their
argument evaluation order without introducing a library constructor syntax.
Single-precision perspective calls use explicit `f32` arguments because
mixed literal precisions can otherwise select the double overload.

The 4x4 matrix-vector and matrix-matrix source operators now use pairwise
summation `(p0 + p1) + (p2 + p3)`, matching the original native reduction
order. Both single and double precision cancellation cases are checked.
This does not claim full floating-point ABI or bitwise parity on all targets.

Run `ctest -R 'library_matrix_.*migrated' --output-on-failure` for both the
source-only AST audits and the corresponding native run tests. The new
fixtures retain the existing expected output files. The checked-inverse
fixture, remaining vector and geometry consumers, separate compilation,
negative fixtures and embedded semantic-test programs still need migration
or explicit retirement at cutover. Native ABI validation remains outstanding.

## Part 136: geometry, checked inverse and separate compilation

The source-library counterparts for `geometry.ult`, `surface_math.ult`,
`matrix_try_inverse.ult` and the two `math_library_*.ult` units retain the
legacy runtime checks and expected output. Single-precision surface math
uses explicit `f32` factors when necessary to disambiguate overloads.
The checked inverse counterpart uses named dimension-specific functions;
its pointer output makes the check runtime-only, so no compile-time
`VERIFIED` assertion is claimed for it. The audit harness now has explicit
runtime and object-unit modes. The object unit still checks its own
compile-time projection result, but does not require a `main` function.
The source link test uses a distinct exported name and tests a matrix
returned across compilation units. Native execution and the actual
link/ABI behavior must be verified in a full compiler build.

Run `ctest -R 'library_.*migrated' --output-on-failure`. Existing legacy
fixtures remain unchanged. The positive geometry, surface and checked
inverse counterpart fixtures cover the original side-effect order, wide
SIMD, NaNs, singular/overflowing inverses, aliasing and destination
preservation cases. Negative fixtures, remaining examples and embedded
semantic tests still require review before the default header cutover.

## Part 137: storage, aliases and rejection coverage

The source counterparts of `matrices.ult` and `game_aliases.ult` cover
ordinary indexed columns, aggregate copies, pointer-based column writes,
explicit source aliases, and the existing runtime layout queries. The
source matrix has one inline `columns` field at offset zero instead of
separate `c0` through `c3` fields. The original ABI-size and alignment
checks remain in the native fixture. Four dynamic bounds-error fixtures
now exercise ordinary library column and SIMD lane indexing, including
returned matrix temporaries. Their native runtime diagnostics are still
subject to verification.

Ten new rejection fixtures cover invalid constant indices, wrong index
and column types, constant writes, temporary addresses, incompatible
products and conversions, invalid compound updates and compile-time
bounds violations. The frontend audit checks type origins before semantic
analysis and requires rejection; the native compiler error tests also
require the corresponding diagnostic. No existing legacy test is removed.

Run `ctest -R 'library_.*migrated' --output-on-failure`. The remaining
embedded legacy semantic cases and implicit vector names in non-math
consumers still require review. The canonical header is opt-in, and
full native runtime and ABI validation remain prerequisites for removal
of legacy compiler mathematics.

## Part 138: explicit vector aliases in non-math consumers

135 existing example and regression programs now explicitly include
`lib/vector_aliases.hult` using a path relative to each source file. The
in-memory semantic fixtures declare the required transparent aliases in
source text instead of relying on their former built-in names. The test
macros are C harness conveniences only, not Ultima language features.
The file fixture harness now supplies the input path to the parser so
relative includes work regardless of the build directory.

The existing legacy matrix, vector geometry and alias-shadowing tests
remain available. This is a consumer migration, not a change to core
SIMD, its ABI, or the compiler's legacy fallback behavior. Nine
representative `vector_source_*_audit` tests check parser type origins
and frontend correctness; constructor independence was also checked
with the legacy name lookup disabled in a scratch compiler build.
The canonical math header remains opt-in until native execution and ABI
validation are complete. Run `ctest -R 'vector_source_.*_audit|library_.*migrated'
--output-on-failure` from the build directory.

## Part 139: unified mathematics entry point

`math.hult` now supplies the source-defined canonical API. The former
`math_canonical.hult` is an include-only compatibility shim; both spellings
share the same declarations and native symbols within a compilation unit.
Migrated fixtures now use `math.hult`. The old orthographic header is retained
as `math_legacy.hult` for the original native matrix comparison and link tests.
Do not mix the legacy header with the source-defined header in one unit.

This changes the meaning of matrix names in units that include `math.hult`.
Include it before using matrix types, use braced columns or named factories
instead of native matrix constructors, and rebuild all cooperating units
with the same header family. No cross-family ABI compatibility is assumed.
Use explicit precision for overloads where needed. Native matrix code and
implicit vector aliases remain available outside the source library until
the native regression and dependency checks are complete.

Run `ctest -R 'library_math|library_matrix|library_geometry|library_surface_math|math_library'
--output-on-failure` to exercise source and retained compatibility tests.
The mathematics migration is not yet complete.

## Part 140: native removal gate

The source mathematics API must pass native execution before deleting the
legacy implementation. Enable the opt-in migration suite in a configured
native build with LLVM development support:

```powershell
cmake -S . -B build -DBUILD_TESTING=ON -DULTIMA_MATH_MIGRATION_TESTS=ON
cmake --build build --target ultima_math_migration_check --config Debug
```

Use your existing build directory and configuration in place of `build`
and `Debug`. The dedicated target builds Ultima and the semantic harness,
then runs only the `math_migration_native` CTest label. It is not part of
ordinary builds unless explicitly enabled. To rerun after building:

```powershell
ctest --test-dir build -C Debug -L "^math_migration_native$" --output-on-failure
```

The Part 140 baseline registers 159 checks: 51 source-only frontend audits,
86 successful native program runs at O0/O2, eight expected runtime bounds
failures, ten expected compilation rejections, and four cross-object ABI
runs (O0/O0, O0/O2, O2/O0, O2/O2). The ABI fixture passes and returns all six
matrix types by value, copies through a pointer output, and compares layout
queries and all individual matrix elements across units. This checks Ultima's
own cross-unit ABI; it is not a claim of compatibility with arbitrary C
aggregate calling conventions. Core SIMD/masks/masked-memory tests run in
the same suite. Test scripts remove stale output artifacts before compiling.

The suite is opt-in to avoid doubling the normal runtime test workload.
A passing frontend audit alone is not a passing native gate. Record the
compiler version, host architecture, configuration and actual CTest results
for each tested platform. Do not remove compiler-native game mathematics
on the basis of a generated test registration, mock harness run, or an
untested target. After native validation, remove legacy dependencies in
separate guarded changes and repeat the gate and full regression suite.

## Part 141: source matrix cutover

Part 140's Windows run passed all 159 registered checks. The parser no
longer synthesizes private matrix types and semantic call resolution no
longer recognizes native matrix constructors or transform/algebra names.
The original matrix regression paths now use the previously validated
source counterparts. `math_legacy.hult` is an include-only compatibility
shim for `math.hult`, not a native ABI compatibility layer. Rebuild all
translation units; use explicit matrix factories and ordinary indexing.

The unreachable native matrix evaluator/backend routines and AST flags
remain temporarily so their deletion can be reviewed separately. Native
SIMD and generated storage/view definitions remain unchanged. Run the
Mathematics Migration Tests build preset again before deleting dead code.

## Part 142: physical removal of native matrix code

The obsolete native matrix AST fields, compile-time evaluator and LLVM
lowering have been deleted, together with the five private matrix algorithm
headers. General value inference and custom operator dispatch still serve
ordinary structs and SIMD values. Native SIMD reductions and geometry have
not been changed in this step. The source-math audit still checks for private
matrix tags, implicit game-vector aliases and native geometry calls.

Repeat the Mathematics Migration Tests preset (160 tests) after rebuilding.
Part 140's successful Windows run predates the deletion; post-removal native
results are required before declaring the migration complete.

## Part 143: Explicit vector names

The compiler no longer recognizes `vecN`, `dvecN`, `ivecN`, or `uvecN`
as implicit types, constructors, or layout-query operands. These names
are ordinary declarations from `vector_aliases.hult`, which must be in scope
before use. The parser no longer tracks game-name shadowing or prior uses.
Numeric SIMD aliases retain their existing constructor and cast behavior,
including arbitrary supported widths. The source audit now validates every
resolved named SIMD constructor against an ordinary alias declaration.
The native geometry fallbacks remain until the next cutover.

## Part 144: geometry cutover

The compiler no longer recognizes the eight game-geometry names as intrinsics.
Their AST tags, semantic checks, evaluator and LLVM lowering are removed.
Core dot, reductions, numeric math, masks and memory operations remain native.
`math.hult` provides explicit concrete overloads for floating SIMD widths
2, 3, 4, 8 and 16 for f32, and 2, 3, 4 and 8 for f64 (512-bit limit);
cross product is three-lane only. The original
geometry fixtures now import the library, and the native gate checks the
wide overloads and rejects calls without a declaration. Final post-cutover
native validation remains required before declaring migration complete.
