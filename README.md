# Ultima

[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](https://opensource.org/licenses/MIT)

Ultima is a work-in-progress systems programming language for game engines, graphics, physics, and other performance-sensitive software. It emphasizes explicit memory control, expressive control flow, data-oriented programming, simplicity, and fast compilation.

Ultima combines C-style systems programming with native SIMD, compile-time execution, and an LLVM backend targeting native x86-64 and ARM64 code. The language is under active development; the examples in **Language today** describe implemented features, while **Planned language features** describes the design direction, not yet-supported syntax.

## Getting started

Build with CMake, a C23-capable Clang toolchain, and an LLVM installation exposing the `LLVM-C` CMake target. Install the native linker and use LLD for the supported LTO and incremental linker-dependency paths. Set `LLVM_DIR` to the directory containing `LLVMConfig.cmake`. The supplied Windows presets contain local toolchain paths; adjust them for your installation.

```sh
cmake -S . -B build -DCMAKE_C_COMPILER=clang -DLLVM_DIR=/path/to/llvm/lib/cmake/llvm -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

On Windows, replace the LLVM path with your installation path and use the corresponding `.exe` names. The commands below assume the built executables are on your PATH or invoked by their full paths.

Save this as `hello.ult`:

```ult
i64 main() {
  print("Hello, world!");
  return 0;
}
```

```sh
Ultima -Odev hello.ult -o hello
```

Use `--check` to validate a program without emitting native code, or `-c` to emit a native object file. `print()` adds a newline automatically.

## Language today

### Types, memory and aggregates

Numeric types have explicit widths: `i8`, `i16`, `i32`, `i64`, their unsigned counterparts, `f32` and `f64` (also `r32` and `r64`). Native-sized integers, `bool`, ASCII `char`, immutable UTF-8 `str`, raw pointers, arrays, structs, unions, enums and callbacks are available.

```ult
struct Point alias Point {
  f32 x, y;
  const ZERO = {0.0, 0.0};

  f32 total() @expression @nodiscard {
    x + y;
  }
}

i64 main() {
  Point p = {3.0, 4.0};
  f32 total = p.total();
  i32[4] values = {1, 2, 3, 4};
  i32* ptr = &values[0];
  print(total);
  print(*ptr);
  return 0;
}
```

Arrays use type-first syntax. Raw pointers expose explicit addressing and dereferencing; they do not carry ownership or bounds. Use `size`, `alignment`, `offset`, and `align(N)` for layout control. Storage duration uses `global`, `persist`, and `thread_local`; private function linkage uses `internal`. There is no overloaded C-style `static` keyword. There is no garbage collector or built-in general-purpose heap allocator.

Ordinary structs support inline fixed-size arrays (`u16[4096] blocks;`), including numeric SIMD and named record elements. Field initialization supports exact braced lists, element fills and matching array copies; field indexing and bounded borrowing use the existing array rules. No backing allocation is introduced.
Fixed pointer arrays (`Entity*[256] table = null;`) also work in storage declarations and struct fields, with checked slot indexing and explicit `&table[i]` pointer-to-pointer access.
Two- and three-dimensional fixed arrays (`f32[64][64] heightmap = 0;`, `u16[32][32][32] voxels = 0;`) use contiguous row-major storage with checked indexing per dimension. Inline fields, nested initializers, exact-shape copies and selection of bounded one-dimensional rows are supported.
Pointers to fixed one-dimensional arrays (`i32[16]* row = &grid[0];`) preserve the pointee extent, use array-sized pointer arithmetic, and check indices inside a selected row. Ordinary pointer lifetime and outer bounds remain the programmer's responsibility.

File-scope transparent type aliases (`alias simd f32[3] Position;`, `alias u32 EntityID;`, `alias i32[16] Row;`) preserve the underlying type identity, layout and operations. Numeric SIMD aliases can be used as constructors (`Position(1, 2, 3)`). See [type aliases](docs/type-aliases.md).

Returned ordinary records support read-only member chains, including nested values, vector components and checked inline-array indexing (`make().field`, `make().nested.position.y`, `make().samples[i]`). Temporary array fields can be copied but cannot be borrowed or addressed. See [temporary aggregate access](docs/structs.md#temporary-aggregate-access).

Ordinary struct definitions and individual fields support literal `align(N)` minimum ABI alignment, including array strides and nested field offsets. Aligned records are currently restricted to ordinary contiguous storage, not native split layouts; explicit union alignment is not yet supported. See [aggregate alignment](docs/storage.md#explicit-aggregate-alignment).

Automatic locals can explicitly skip initialization with `= uninitialized;` (including fixed arrays and split storage). The programmer must write values before reading them; constants, persistent storage, views and compile-time execution do not support this marker. See [storage duration and initialization](docs/storage.md).

See [integer types](docs/integer-types.md), [floating-point types](docs/floating-point.md), [arrays and pointers](docs/arrays.md), [structs](docs/structs.md), [unions](docs/unions.md), [enums](docs/enumerations.md), [storage](docs/storage.md), and [memory primitives](docs/memory-primitives.md).

### Native game mathematics and SIMD

Built-in mathematical vectors are aliases of native SIMD types, not user-defined structs or wrappers.

**Function overloading:** ordinary functions with distinct value-parameter signatures can share a source name in one compilation unit. Exact matches win over implicit conversions; ambiguous calls are rejected. See [function overloading](docs/function-overloading.md).

**Custom operators:** ordinary structs may define value-based `operator +`, `-`, `*`, `/`, `==`, `!=`, `<`, `<=`, `>` and `>=` methods, resolved statically on the left operand. Multiple right-operand signatures use ordinary overload resolution. Comparisons must return `bool`. Unary `-`, `!` and `~` use a value receiver with no explicit parameters; `!` must return `bool`. `operator []` accepts one integer index and returns either a value or a raw element pointer; the latter gives writable indexing on an addressable receiver. Derived `+=`, `-=`, `*=` and `/=` use matching binary operators returning the exact destination type and select contiguous destinations once. Explicit `@symmetric` scalar `+` and `*` signatures also support scalar-left syntax. A custom `void operator []=(index, value)` can handle direct indexed writes without exposing an element pointer. A single inline array field may be marked `@index` to forward bracket selection directly to that field, with normal array semantics. See [custom operators](docs/custom-operators.md).

**Planned library transition:** core `simd T[N]`, masks, lane operations and SIMD memory primitives remain native and always available. Game-vector aliases and matrix types and algorithms should move to the allocation-free source-level math library once overloads are extended as needed and custom operators complement the new transparent aliases and provide equivalent syntax and performance. Existing built-ins remain available during that transition. No standard allocator or hidden backing-memory allocation is introduced.

| Elements | Two lanes | Three lanes | Four lanes |
| --- | --- | --- | --- |
| `f32` | `vec2` | `vec3` | `vec4` |
| `f64` | `dvec2` | `dvec3` | `dvec4` |
| `i32` | `ivec2` | `ivec3` | `ivec4` |
| `u32` | `uvec2` | `uvec3` | `uvec4` |

```ult
vec3 advance(vec3 position, vec3 velocity, f32 dt) {
  return position + velocity * dt;
}

i64 main() {
  vec3 position = {0.0, 10.0, 0.0};
  vec3 velocity = {1.0, 2.0, 3.0};
  position += velocity * 0.5;
  simd f32[3] same_type = position;
  print(same_type[1]);
  print(dot(position, velocity));
  return 0;
}
```

General-purpose SIMD uses `simd T[N]`, such as `simd f32[8]` or `simd u8[32]`. The compiler supports lane-wise arithmetic, masks, comparisons, selection, shuffles, reductions, scalar broadcasts in binary expressions, whole-vector compound assignments and memory operations. LLVM selects instructions for the target CPU; a SIMD value need not fit into one hardware register.

`vec3` is identical to `simd f32[3]`: three computational lanes with 16-byte native size and alignment. Packed scalar storage uses three floats (12 bytes); explicit vector load/store intrinsics bridge the layouts. The `simd` keyword replaces `vector`; existing `vector_load_*` and `vector_store_*` names remain unchanged.

`tail_mask(W, remaining)` builds a native prefix mask with a compile-time width and runtime `usize` count, saturating at the width. It performs no memory access and does not make ordinary SIMD loads or stores masked. Use `vector_load_masked(address, mask)` and `vector_store_masked(address, value, mask)` for inactive-lane memory suppression; masked loads zero inactive lanes.
`vector_gather(address, indices)` and `vector_scatter(address, indices, values)` access noncontiguous scalar elements using integer SIMD indices. All indices are checked against known array bounds before access; scatter stores in lane order, so the last lane wins for repeated indices.
`vector_gather_masked(address, indices, mask)` and `vector_scatter_masked(address, indices, values, mask)` check and access only active lanes; inactive gather lanes return zero, and the last active scatter lane wins.
`vector_compress(values, mask)` packs active lanes in order and zeroes the suffix; `vector_expand(values, mask)` distributes a packed prefix to active lanes and zeroes inactive lanes. Both are pure SIMD operations available at compile time.
`vector_compress_store(address, values, mask)` writes selected lanes to a dense prefix and returns the number written; `vector_expand_load(address, mask)` reads a dense prefix into selected lanes, zeroing inactive lanes. Both are runtime-only, allocation-free operations.

See [native SIMD vectors](docs/vectors.md) for supported lane counts, conversions, intrinsics, layout and ABI rules. Single named components (`.x`, `.y`, `.z`, `.w` and `.r`, `.g`, `.b`, `.a`) support reads and writes on stored two- to four-lane numeric vectors. Multi-component swizzles support reads, assignment and compound updates on stored vectors. Temporary expressions and chained swizzles support read-only component and indexed selection. GLSL-style vector constructors support scalar splats, mixed scalar/vector arguments, and explicit numeric conversions. Native `length`, `length_squared`, `distance`, `normalize` and `cross` support runtime and compile-time floating-point SIMD mathematics. Native `reflect`, `refract` and `lerp` provide reflection, refraction and interpolation. Native `min`, `max`, `clamp` and `saturate` support scalar and component-wise numeric operations. Native trigonometric, angle-conversion, exponential and logarithmic operations accept floating-point scalars and SIMD vectors. Built-in [matrix types](docs/matrices.md) (`mat2`–`mat4`, `dmat2`–`dmat4`) provide column-major SIMD storage, braced initialization and named column access; GLSL-style matrix constructors support diagonal initialization, column-major components and matrix size/precision conversions. Stored matrices support checked column and element indexing (`m[c][r]`), including writes and compound updates. Temporary matrix expressions support read-only column indexing and subsequent vector selection. Matching matrix types support addition and subtraction, scalar multiplication and division, and compound updates. Matrix-vector multiplication in either operand order supports matching dimensions and precision, including compile-time evaluation. Matching matrices also support linear-algebra multiplication and matrix `*=` composition. Native `transpose(m)` exchanges matrix rows and columns at runtime and compile time. Native `determinant(m)` returns the scalar determinant for all six square matrix types; `inverse(m)` computes an unchecked matrix inverse; `try_inverse(m, &out)` returns success and leaves the destination unchanged on failure. Native `translate(v)` and `scale(v)` construct homogeneous 4×4 affine matrices from `vec3` or `dvec3`. `rotate_x(angle)`, `rotate_y(angle)`, `rotate_z(angle)` and `rotate(unit_axis, angle)` construct right-handed rotations in radians. `look_at_rh(eye, target, up)` and `look_at_lh(eye, target, up)` construct world-to-camera view matrices with explicit handedness. Native perspective helpers support RH/LH, 0-to-1 and -1-to-1 NDC depth, plus finite and infinite-far reversed-Z (0-to-1).

### Standard math library

High-level graphics algorithms need not be compiler intrinsics. The
[source-level math library](docs/math-library.md) (`lib/math.hult`) supplies
orthographic projection in ordinary Ultima code, with both precisions,
handedness and explicit depth conventions. Include it using a path relative
to the source file. Native matrix and SIMD primitives remain built in;
existing native helpers remain compatible while the library grows.

```ultima
// For a source file at the repository root:
include "lib/math.hult";

mat4 ui_projection() {
  return ortho_rh_zo(0, 1920, 0, 1080, 0, 1);
}
```

### Control flow

Ordinary C-style `if`, `while`, `for`, `break`, `continue` and `return` are supported, as well as braced post-test `do { ... } while (condition);` loops. Switch statements evaluate their integer or enum selector once and break implicitly at the end of each case.

```ult
enum State : u8 { MENU, GAME, PAUSED }

void update(State state) {
  switch (state) {
    case State.MENU: print("Menu");
    case State.GAME, State.PAUSED: print("In game");
    default: print("Unknown state");
  }
}

i64 main() {
  update(State.GAME);
  return 0;
}
```

Comma-separated constant values and inclusive ranges (`case 1, 10..20:`) may share one case body. Duplicate values and overlapping intervals are rejected across the entire switch, including within a single case. Cases have independent lexical scopes. `break` exits the innermost loop or switch; `continue` targets the innermost loop. Loop-local `@unroll(N)` and `@vectorize(N)` attributes request LLVM optimizations rather than changing execution semantics.

Named fixed-size arrays, inline array fields and `@index` structures support `for (value, index : array)` with an optional index, and explicit pointer iteration `for (*value : array)` for mutation. Multidimensional arrays iterate along their outer dimension. Native views and fixed split layouts support logical value iteration; contiguous views also support pointer iteration. Native SIMD and masks support lane value iteration. See [array iteration](docs/control-flow.md#fixed-array-iteration).

See [switch statements](docs/switch.md) and [optimization controls](docs/optimization.md#loop-local-controls).

### Compile-time execution and headers

Ultima uses ordinary language expressions and functions at compile time instead of a textual preprocessor. `const`, `@comptime` expressions, and `@comptime if` conditional compilation provide compile-time computation and selection. `.hult` headers are included once per compilation unit without manual include guards.

```ult
f32 square(f32 x) @expression @nodiscard {
  x * x;
}

const AREA = square(4.0);

i64 main() {
  f32 value = @comptime square(5.0);
  print(AREA);
  print(value);
  return 0;
}
```

`@expression` returns the final expression; ignoring a direct `@nodiscard` call's result is a semantic error. Separate compilation uses native function prototypes and `include "math.hult";`. C interoperability is available through `extern` declarations and native linking.

See [compile-time execution](docs/compile-time.md), [conditional compilation](docs/conditional-compilation.md), [constants](docs/constants.md), [headers](docs/headers.md), [function attributes](docs/function-attributes.md), and [external functions](docs/external-functions.md).

## Advanced language features and remaining roadmap

The following sections distinguish implemented features from proposed additions.

### 1. Labeled escapes (implemented)

Exit a named enclosing loop directly without counting nesting levels or using unrestricted `goto`.

```ult
outer: for (i32 x = 0; x < 4; x++) {
  for (i32 y = 0; y < 4; y++) {
    for (i32 z = 0; z < 4; z++) {
      if (x == 2 && y == 2 && z == 2)
        escape outer;
    }
  }
}
```

`escape outer;` exits the labeled loop and resumes immediately after it. Inserting or removing an intermediate loop does not change the target. The label must name an enclosing loop in the same function. Numeric nesting-level escapes are no longer part of the design. See [labeled escapes](docs/control-flow.md#labeled-escapes).

### 2. Native structure-of-arrays support

A central data-oriented programming goal is to make memory layout a deliberate language choice rather than require manual duplication of data structures.

```ult
struct Particle alias Particle {
  vec3 position;
  vec3 velocity;
  f32 lifetime;
}
```

| Layout | Conceptual storage order |
| --- | --- |
| Array of structures (AoS) | `[P0 V0 L0] [P1 V1 L1] ...` |
| Structure of arrays (SoA) | `[P0 P1 ...] [V0 V1 ...] [L0 L1 ...]` |
| Array of structures of arrays (AoSoA) | Blocks of `[P0 ... P7] [V0 ... V7] [L0 ... L7]` |

Here `P`, `V`, and `L` represent position, velocity, and lifetime. The diagram omits padding and alignment.

Fixed-size local SoA syntax:

```ult
soa Particle[1024] particles;

for (i32 i = 0; i < 1024; i++) {
  particles.position[i] += particles.velocity[i] * dt;
}
```

The goal is to keep one logical `Particle` definition while allowing the compiler to lay out fields in contiguous columns or fixed-size blocks. This supports field-wise traversal and portable SIMD, as used in data-oriented rendering and simulation. A column of `vec3` values is not itself three scalar coordinate arrays; component-level splitting and SIMD across particles need explicit design.

Ordinary `Particle[N]` remains AoS. A local `soa Particle[N]` owns naturally aligned field columns (zero-initialized by default), supports record fills and exact-size bidirectional AoS/SoA initialization and assignment, checked indexing, same-layout copying, zero-copy borrowing of field columns through bounded array parameters, whole-record gather/scatter (`p[i]`, `p[i] = record`), direct field access (`p[i].field`), and `size`/`alignment` queries. The count is a positive integer literal; supported record fields are numeric scalars, bool, char and numeric SIMD types. Split records have no contiguous address. Fixed-size local `aosoa(8) Particle[N]` storage is also implemented, with explicit block access `p.blocks[b].position[lane]`. The last block has full physical width and may contain padding lanes; the caller must limit logical record processing to `N`. Checked logical field indexing (`p.position[i]`) is supported, excluding padded lanes; only physical block fields are contiguous arrays. Whole-record AoSoA gather/scatter and direct record-field access are also supported, with logical bounds and no contiguous record address. AoSoA record and braced initialization broadcast one record across logical lanes, leaving unused lanes zeroed. Exact-size declaration conversions and whole-collection assignments between AoS, SoA and AoSoA (including different block widths) are supported. Cross-layout conversions ignore unused source lanes and zero unused destination lanes; same-layout assignments copy physical slots. Explicit local `aosoa_components(8) Particle[N]` storage splits two- to four-lane numeric SIMD fields into scalar component columns inside each block, accessed as `p.blocks[b].position.x[lane]`. Ordinary AoSoA is unchanged. Checked logical component indexing (`p.position.x[i]`) and scalar field indexing (`p.lifetime[i]`) also work; logical columns are not contiguous array values. Whole-vector logical gather/scatter (`p.position[i]`), compound updates, direct named component access and swizzles are supported; split vectors have no contiguous address. Whole-record logical gather/scatter (`p[i]`, `p[i] = record`) and direct record-field access are supported, without contiguous record addresses. Record and braced initialization broadcast one evaluated record into logical lanes and leave unused lanes zeroed; same-layout copies preserve physical lanes. Exact-size declaration conversions between all four layouts and between component block widths preserve logical records and clear unused destination lanes. Cross-layout assignments between all four layouts and different block widths reuse existing storage and clear unused destination lanes; identical layout assignments preserve physical slots. Component-split AoSoA also supports nested value structs through explicit physical block paths such as `p.blocks[b].transform.position.x[lane]`, default initialization and identical-layout copies. Checked nested scalar and whole-vector leaf indexing (`p.transform.position.x[i]`, `p.transform.position[i]`) supports gather/scatter, compound updates and swizzles. Recursive whole-record and nested-record gather/scatter (`p[i]`, `p[i].transform`) and direct nested field access are supported. Recursive record and nested braced initialization broadcast once into logical records, leaving unused lanes zeroed. Recursive declaration conversions between AoS and component-split layouts, including block-width changes, preserve logical records and clear unused destination lanes. Recursive cross-layout assignments reuse existing storage with the same logical transfer and padding rules. Dynamic or externally visible layout storage remains planned. See [native data layouts](docs/data-layouts.md) for the current contract and proposals.

### 3. Remaining control flow and aggregate features

- Switch expressions produce scalar, SIMD or context-typed record values. Unchecked `jump` dispatch with a documented selector contract remains planned. Exhaustive enum switches recognize all declared numeric values without requiring `default`; unmatched representations report a checked error. Explicit `fallthrough;` is supported as the final direct statement of a non-final case; case cleanup runs before entering the next body.
- `defer` is implemented for scope cleanup on normal exits, returns, breaks, continues and labeled escapes. See [defer](docs/control-flow.md#defer).
- Tagged unions (`variant`) and variant matching, runtime-length slices, struct indexing, and custom operator overloading (including mixed types).
- More ergonomic game math: orthographic projection helpers.
- Parallel `for` loops, scheduling and reductions; deterministic source-level unrolling where LLVM hints are insufficient.
- String concatenation, length, equality, slicing, explicit allocation/ownership and formatted output.
- A unified aligned allocation interface with explicit initialization control.

Contracts/assertions and release-only compile-time execution remain open design questions. See the [control-flow design](docs/control-flow.md) and [text types](docs/text-types.md) for current boundaries.

## Building larger projects

| Capability | Example or reference |
| --- | --- |
| Fast development builds | `-Odev` |
| Native optimization | `-O0`, `-O1`, `-O2`, `-O3`, `-Os`, `-Oz` |
| Parallel compilation and object caching | `UltimaBuild -Odev -j 8 --object-cache build/object-cache -o game.exe main.ult physics.ult` |
| Incremental linking | `--link-cache`, `--link-cache-stamp`, optional `--link-cache-dependencies` |
| Persistent compiler workers | `--persistent-workers` or the optional daemon client |
| Release LTO | `--lto` or `--lto=thin`, optional `--thinlto-cache` |
| Profile-guided optimization | `--profile-generate`, `--profile-use` |
| Debug information | `-g` (Windows executable builds produce a PDB with the supported linker) |

The automatic daemon client can reuse workers across compatible builds:

```sh
python tools/ultima_build.py path/to/UltimaBuild -j 8 -Odev -o game main.ult physics.ult
```

Use the Windows executable path and output extension on Windows. The daemon is opt-in; stop it before replacing the compiler or build driver. See [parallel builds](docs/parallel-build.md), [object caching](docs/object-cache.md), [LTO](docs/lto.md), [PGO](docs/pgo.md), [native debug information](docs/debug-info.md), and [VS Code integration](editors/vscode/README.md).

## Native systems programming

Numeric scalar fields, array elements, and raw-pointer dereferences support arithmetic compound assignment, integer bitwise/shift updates and statement-form postfix increment/decrement. Pointer-valued fields and dereferenced pointer slots support element-scaled `+=`, `-=`, `++` and `--`. No new allocation or ownership policy is involved.

Native [non-owning memory views](docs/memory-views.md) (`view T[]`) describe programmer-supplied contiguous storage with runtime bounds. They allocate no backing memory; the programmer controls reservation, commitment, object lifetime and release. `layout_size(view, extent)` and `layout_alignment(view)` query the required backing bytes and element alignment without accessing memory. Size returns zero for empty or unrepresentable extents. `layout_bind(&view, memory, available_bytes, extent)` validates the supplied span and updates the descriptor only on success, without touching backing memory. Ultima does not provide a heap allocator, owning dynamic container or automatic growth policy. Native `view soa Record[]` uses a fixed physical column extent established by checked binding and a separately adjustable accessible `.length`. Field and whole-record indexing use the target ABI-aligned columns without allocation or relocation; rebinding to another extent is explicit and does not migrate data. Whole-record reads gather independent values; writes scatter fields after evaluating the complete source. Split records have no contiguous address. Native `view aosoa(W) Record[]` uses power-of-two fixed-width blocks: binding rounds storage up to full blocks, logical indexing excludes unused lanes, and existing block offsets remain stable when rebinding to a larger valid span. Explicit `p.blocks[b].field[lane]` access exposes full physical blocks intersecting the accessible length, with bounded contiguous field arrays suitable for SIMD loads/stores; logical indexing still excludes unused lanes. Native `view aosoa_components(W) Record[]` exposes physical component arrays (`p.blocks[b].position.x`) with the same block ABI as fixed component AoSoA; layout queries and binding require no backing allocation. Logical scalar and component indexing (`p.position.x[i]`) uses checked runtime bounds and the same physical block addresses; whole-vector reads, writes, compound updates and swizzles gather/scatter the component columns without allocation. Whole-record reads and writes gather/scatter nominal records; direct record-field access uses the same logical component selection. Recursive component views share the fixed-size nested physical block ABI and support explicit nested component access (`p.blocks[b].transform.position.x[lane]`), binding and layout queries; recursive logical scalar and component indexing (`p.transform.position.x[i]`) uses runtime bounds and the same physical addresses. Whole nested vector indexing (`p.transform.position[i]`) supports gather/scatter, arithmetic and swizzles with direct named-component addressing. Recursive whole-record and nested-record reads and writes (`p[i]`, `p[i].transform`, `p.transform[i]`) gather/scatter the selected nominal record, with direct nested field access and runtime bounds. All four view layouts can be passed by value to Ultima functions: only the descriptor is copied, and writes to backing records remain visible to the caller. Changing a parameter descriptor or rebinding it is local to the callee. Ordinary Ultima functions can also return matching view descriptors by value, including recursive component views; returning a view never copies backing records or extends their lifetime. Functions may also accept `view T[]*` and corresponding split-layout pointer parameters to update the caller’s descriptor; checked `layout_bind(p, ...)` validates the destination pointer numerically before storing, without allocating or touching backing storage. `layout_copy(destination, source)` transfers equal-length, matching-element views across layouts without allocation; it rejects invalid ranges and overlapping backing spans (except identical-view no-ops), and preserves inaccessible records and unused lanes. Ordinary structs can embed any of the four view descriptors as inline fields, including nested structs and arrays of such structs. Embedded descriptors support explicit binding, type-only layout queries, checked logical/physical access and layout copying. See [embedded views](docs/memory-views.md#embedded-views).

The optional native libraries expose [virtual memory](docs/virtual-memory.md), [raw memory](docs/raw-memory.md), [threads](docs/threads.md) and [atomics](docs/atomics.md). The compiler also supports [function pointers](docs/function-pointers.md), [inline assembly](docs/inline-assembly.md) and CPU-specific optimization controls. Use [engine benchmarks](docs/engine-benchmarks.md) and the compiler's profiling tools to measure performance rather than assume a particular speedup.

## Influences

C for systems programming and explicit control; C++ for attributes and threading; D for slices, aliases and tagged unions; GLSL for vectors and matrices; Go for `defer`; Jai for data-oriented design and reduced friction; Java for text ergonomics and type-first arrays; Rust for explicit-width types and matching; HolyC for unchecked dispatch; Python for readable naming; and Zig for compile-time programming and explicit systems control.

## Project status

The compiler and build tools are evolving alongside the language. Source implementations and regression tests are available, but feature support does not imply complete validation on every OS, target, ABI or LLVM version. Consult the linked documentation for restrictions, and run the test suite with your own toolchain.

Ultima is released under the [MIT license](LICENSE).
