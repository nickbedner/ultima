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

See [integer types](docs/integer-types.md), [floating-point types](docs/floating-point.md), [arrays and pointers](docs/arrays.md), [structs](docs/structs.md), [unions](docs/unions.md), [enums](docs/enumerations.md), [storage](docs/storage.md), and [memory primitives](docs/memory-primitives.md).

### Native game mathematics and SIMD

Built-in mathematical vectors are aliases of native SIMD types, not user-defined structs or wrappers.

| Elements | Two lanes | Three lanes | Four lanes |
| --- | --- | --- | --- |
| `f32` | `vec2` | `vec3` | `vec4` |
| `f64` | `dvec2` | `dvec3` | `dvec4` |
| `i32` | `ivec2` | `ivec3` | `ivec4` |
| `u32` | `uvec2` | `uvec3` | `uvec4` |

```ult
vec3 advance(vec3 position, vec3 velocity, f32 dt) {
  return position + velocity * (vec3)dt;
}

i64 main() {
  vec3 position = {0.0, 10.0, 0.0};
  vec3 velocity = {1.0, 2.0, 3.0};
  vec3 result = advance(position, velocity, 0.5);
  simd f32[3] same_type = result;
  print(same_type[1]);
  print(dot(result, velocity));
  return 0;
}
```

General-purpose SIMD uses `simd T[N]`, such as `simd f32[8]` or `simd u8[32]`. The compiler supports lane-wise arithmetic, masks, comparisons, selection, shuffles, reductions, explicit broadcasts and memory operations. LLVM selects instructions for the target CPU; a SIMD value need not fit into one hardware register.

`vec3` is identical to `simd f32[3]`: three computational lanes with 16-byte native size and alignment. Packed scalar storage uses three floats (12 bytes); explicit vector load/store intrinsics bridge the layouts. The `simd` keyword replaces `vector`; existing `vector_load_*` and `vector_store_*` names remain unchanged.

See [native SIMD vectors](docs/vectors.md) for supported lane counts, conversions, intrinsics, layout and ABI rules. Implicit scalar broadcasting, named components, swizzling, additional game-math operations and native matrices are planned.

### Control flow

Ordinary C-style `if`, `while`, `for`, `break`, `continue` and `return` are supported. Switch statements evaluate their integer or enum selector once and break implicitly at the end of each case.

```ult
enum State : u8 { MENU, GAME, PAUSED }

void update(State state) {
  switch (state) {
    case State.MENU: print("Menu");
    case State.GAME: print("Game");
    case State.PAUSED: print("Paused");
    default: print("Unknown state");
  }
}

i64 main() {
  update(State.GAME);
  return 0;
}
```

Cases have independent lexical scopes. `break` exits the innermost loop or switch; `continue` targets the innermost loop. Loop-local `@unroll(N)` and `@vectorize(N)` attributes request LLVM optimizations rather than changing execution semantics.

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

## Planned language features

The following examples describe proposed syntax and semantics. They are not yet accepted by the compiler.

### 1. Labeled escapes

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

`escape outer;` exits the labeled loop and resumes immediately after it. Inserting or removing an intermediate loop does not change the target. The label must name an enclosing loop in the same function. Numeric nesting-level escapes are no longer part of the design. See [labeled escapes](docs/control-flow.md#labeled-escapes-planned).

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

Proposed SoA syntax:

```ult
soa Particle[1024] particles;

for (i32 i = 0; i < 1024; i++) {
  particles.position[i] += particles.velocity[i] * dt;
}
```

The goal is to keep one logical `Particle` definition while allowing the compiler to lay out fields in contiguous columns or fixed-size blocks. This supports field-wise traversal and portable SIMD, as used in data-oriented rendering and simulation. A column of `vec3` values is not itself three scalar coordinate arrays; component-level splitting and SIMD across particles need explicit design.

Ordinary `Particle[N]` remains AoS. AoSoA block syntax, ABI, padding, initialization, and field views are design work, not implemented behavior. See [native data layouts](docs/data-layouts.md) for the proposed contract.

### 3. Remaining control flow and aggregate features

- Switch ranges, multiple case values, switch expressions and exhaustiveness rules; explicit fallthrough and unchecked `jump` dispatch with a documented selector contract.
- `defer` and its interaction with all structured scope exits, including labeled escapes.
- Tagged unions (`variant`) and variant matching, runtime-length slices, struct indexing, and custom operator overloading (including mixed types).
- More ergonomic game math: scalar broadcasting, compound updates, named vector components, swizzles, constructors, math intrinsics, and native matrices.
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

The optional native libraries expose [virtual memory](docs/virtual-memory.md), [raw memory](docs/raw-memory.md), [threads](docs/threads.md) and [atomics](docs/atomics.md). The compiler also supports [function pointers](docs/function-pointers.md), [inline assembly](docs/inline-assembly.md) and CPU-specific optimization controls. Use [engine benchmarks](docs/engine-benchmarks.md) and the compiler's profiling tools to measure performance rather than assume a particular speedup.

## Influences

C for systems programming and explicit control; C++ for attributes and threading; D for slices, aliases and tagged unions; GLSL for vectors and matrices; Go for `defer`; Jai for data-oriented design and reduced friction; Java for text ergonomics and type-first arrays; Rust for explicit-width types and matching; HolyC for unchecked dispatch; Python for readable naming; and Zig for compile-time programming and explicit systems control.

## Project status

The compiler and build tools are evolving alongside the language. Source implementations and regression tests are available, but feature support does not imply complete validation on every OS, target, ABI or LLVM version. Consult the linked documentation for restrictions, and run the test suite with your own toolchain.

Ultima is released under the [MIT license](LICENSE).
