# Ultima

Ultima is a C-like systems programming language for game engines, graphics, simulation and low-level software. It is implemented in C and uses LLVM for native code generation.

The language provides explicit-width types, raw pointers, inline arrays, compile-time execution, native SIMD and data-oriented storage layouts. Memory allocation and resource lifetime are controlled by the programmer.

**Status:** experimental. The compiler and standard library are under development; native execution and platform ABI coverage are not yet complete.

## Hello, world

```ult
i64 main() {
  print("Hello, world!");
  return 0;
}
```

## Game and systems programming

### Particle integration

Non-owning views describe existing storage. A view parameter copies the descriptor, not the backing collection. Pointer iteration accesses the original records.

```ult
include "lib/vector_aliases.hult";

struct Particle alias Particle {
  vec3 position;
  vec3 velocity;
  f32 lifetime;
}

void update(view Particle[] particles, f32 dt) {
  for (*p : particles) {
    p->position += p->velocity * dt;
    p->lifetime -= dt;
  }
}
```

### Data layouts

The same `Particle` record can use contiguous records (AoS), contiguous field arrays (SoA), or blocked field arrays (AoSoA). Component splitting also separates SIMD fields into scalar columns across records.

```ult
void example_layouts() {
  Particle[1024] records = uninitialized;
  soa Particle[1024] columns;
  aosoa(8) Particle[1024] blocks;
  aosoa_components(8) Particle[1024] components;

  columns.position[10] = vec3(1, 2, 3);
  blocks[10].velocity = vec3(0, 1, 0);
  components.blocks[1].position.x[2] = 1.0;
}
```

This example uses the preceding `Particle` definition. Split layouts support logical record access and explicit physical field access. Runtime-sized versions use caller-supplied backing memory.

### SIMD processing

SIMD vectors and masks are core language types. Masked memory operations process partial batches without accessing inactive lanes.

```ult
void double_values(f32* data, usize count) {
  for (usize i = 0; i < count; i += 8) {
    mask[8] active = tail_mask(8, count - i);
    simd f32[8] v = vector_load_masked(data + i, active);
    vector_store_masked(data + i, v * 2.0, active);
  }
}
```

The caller supplies a valid range of `count` elements. The compiler also supports indexed gather/scatter, compression, swizzles and reductions. LLVM handles target-specific lowering.

### Mathematics

The optional vector header defines names such as `vec3` as transparent aliases for native SIMD types. The source-defined matrix header provides ordinary structures with inline SIMD columns, arithmetic operators and direct array indexing.

```ult
include "lib/matrix_types.hult";

vec4 transform_position(Matrix4 world, vec3 position) {
  vec4 homogeneous = vec4(position.x, position.y, position.z, 1);
  return world * homogeneous;
}

Matrix4 translation(vec3 offset) {
  Matrix4 world = matrix4_identity();
  world[3] = vec4(offset.x, offset.y, offset.z, 1);
  return world;
}
```

The new matrix types coexist with legacy compiler-native `mat2`–`mat4` and `dmat2`–`dmat4` during the library migration.

### Virtual memory

The optional native memory library exposes page reservation, commitment and release. A non-owning view can bind a caller-provided range. `defer` executes explicit cleanup when leaving its scope, including on early returns.

```ult
extern usize memory_page_size();
extern void* memory_reserve(usize bytes);
extern i32 memory_commit(void* base, usize bytes);
extern i32 memory_release(void* base, usize bytes);

i64 main() {
  usize bytes = memory_page_size();
  if (bytes == 0) return 1;

  void* base = memory_reserve(bytes);
  if (base == null) return 2;
  defer memory_release(base, bytes);

  if (memory_commit(base, bytes) == 0) return 3;

  view i32[] values;
  if (!layout_bind(&values, base, bytes, bytes / size(i32))) return 4;

  values[0] = 42;
  print(values[0]);
  return 0;
}
```

Binding checks the supplied range and layout requirements; it does not allocate, commit or initialize pages. The caller remains responsible for memory lifetime and accessibility.

### Inline storage and distinct types

Fixed-size arrays can be embedded directly in structures. `@index` forwards indexing to a designated array field. `typedef` creates a distinct integer type; `alias` preserves type identity.

```ult
typedef u32 TextureID;
typedef u32 MeshID;

struct Chunk alias Chunk {
  @index u16[32][32][32] blocks;
  u32 flags;
}

void chunk_example() {
  Chunk chunk = {0, 0};
  chunk[5][10][15] = 7;
}
```

### Compile-time execution

Ordinary functions can evaluate constants during compilation. `.hult` headers are included once per compilation unit, without a textual preprocessor.

```ult
u32 mip_size(u32 width, u32 level) {
  for (u32 i = 0; i < level; i++) {
    if (width > 1) width /= 2;
  }
  return width;
}

const MIP_WIDTH = mip_size(1024, 3); // 128
```

## Build and run

Requirements: CMake, a C23-capable Clang toolchain, LLVM with the `LLVM-C` CMake target, and a native linker. Advanced link modes use LLD where supported.

```sh
cmake -S . -B build -DCMAKE_C_COMPILER=clang -DLLVM_DIR=/path/to/llvm/lib/cmake/llvm -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

With `Ultima` on your PATH, save the hello-world example as `hello.ult` and compile it:

```sh
Ultima -Odev hello.ult -o hello
```

Use `.exe` filenames where appropriate on Windows. `--check` validates source without emitting code; `-c` produces an object file. To build the virtual-memory example, also pass `--link lib/memory.c` (and `--library kernel32` on Windows).

Header paths are relative to the including source. Examples using `lib/` assume the source is at the repository root. `UltimaBuild` supports parallel compilation and object caching.

## Documentation

- [Types and storage](docs/storage.md), [arrays and pointers](docs/arrays.md), [control flow](docs/control-flow.md), [custom operators](docs/custom-operators.md)
- [SIMD](docs/vectors.md), [data layouts](docs/data-layouts.md), [memory views](docs/memory-views.md), [mathematics library](docs/math-library.md)
- [Compile-time execution](docs/compile-time.md), [headers](docs/headers.md), [C interoperability](docs/external-functions.md)
- [Virtual memory](docs/virtual-memory.md), [threads](docs/threads.md), [atomics](docs/atomics.md)
- [Build tooling](docs/parallel-build.md), [optimization](docs/optimization.md), [VS Code extension](editors/vscode/README.md)
- [Examples](examples/), [tests](tests/)

## License

[MIT](LICENSE).
