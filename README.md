# Ultima

Ultima is a C-like systems programming language for game engines, graphics, simulation and low-level software, using LLVM for native code generation

Ultima supports explicit-width types, raw pointers, inline arrays, native SIMD, data-oriented storage and compile-time execution. You control memory allocation and resource lifetime

## 👋 Hello, world

```ult
i64 main() {
  print("Hello, world!");
  return 0;
}
```

## Game and systems programming

### Particle integration

Update a collection of particles in place, using memory supplied by the caller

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

Store the same particle type as an array of structures (AoS), a structure of arrays (SoA), or a mix of the two (AoSoA)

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

Using the `Particle` type above, you can choose a memory layout without changing the record definition

### SIMD processing

Process eight floats at a time. The mask handles any leftover elements at the end of the array

```ult
void double_values(f32* data, usize count) {
  for (usize i = 0; i < count; i += 8) {
    mask[8] active = tail_mask(8, count - i);
    simd f32[8] v = vector_load_masked(data + i, active);
    vector_store_masked(data + i, v * 2.0, active);
  }
}
```

SIMD is built into the language, including swizzles, reductions, gather/scatter and compression

### 🧮 Mathematics

Use familiar vector names and matrix operations from the mathematics headers

```ult
include "lib/matrix_algorithms.hult";

vec4 transform_position(vec3 position) {
  Matrix4 world = matrix4_translation(vec3(10, 0, 0));
  world *= matrix4_scale(vec3(2));

  return world * vec4(position.x, position.y, position.z, 1);
}
```

`vec3` is an alias for `simd f32[3]`. The `Matrix4` type is a structure defined in the library

### Virtual memory

Reserve and commit memory pages, then use a view to access them. `defer` releases the memory when the function exits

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

Views do not allocate or own memory. The programmer supplies valid backing storage and controls its lifetime

### Inline storage and distinct types

Store a voxel grid directly inside a structure and use `@index` to access it. Use `typedef` for distinct types that cannot be accidentally mixed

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

Calculate constants during compilation using ordinary functions

```ult
u32 mip_size(u32 width, u32 level) {
  for (u32 i = 0; i < level; i++) {
    if (width > 1) width /= 2;
  }
  return width;
}

const MIP_WIDTH = mip_size(1024, 3); // 128
```

## 🛠️ Build and run

Requires CMake, C23-capable Clang, LLVM with the `LLVM-C` CMake target and a native linker. Advanced link modes use LLD where supported

```sh
cmake -S . -B build -DCMAKE_C_COMPILER=clang -DLLVM_DIR=/path/to/llvm/lib/cmake/llvm -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

With `Ultima` on your PATH, save the hello-world example as `hello.ult` and compile it:

```sh
Ultima -Odev hello.ult -o hello
```

On Windows, use `.exe` filenames where appropriate. Use `--check` to check source or `-c` to produce an object file. For the virtual-memory example, add `--link lib/memory.c` (and `--library kernel32` on Windows)

Header paths are relative to the source file that includes them. Run the examples using `lib/` from the repository root, with the source file there. `UltimaBuild` supports parallel compilation and object caching

## Documentation

- [Types and storage](docs/storage.md), [arrays and pointers](docs/arrays.md), [control flow](docs/control-flow.md), [custom operators](docs/custom-operators.md)
- [SIMD](docs/vectors.md), [data layouts](docs/data-layouts.md), [memory views](docs/memory-views.md), [mathematics library](docs/math-library.md)
- [Compile-time execution](docs/compile-time.md), [headers](docs/headers.md), [C interoperability](docs/external-functions.md)
- [Virtual memory](docs/virtual-memory.md), [threads](docs/threads.md), [atomics](docs/atomics.md)
- [Build tooling](docs/parallel-build.md), [optimization](docs/optimization.md), [VS Code extension](editors/vscode/README.md)
- [Examples](examples/), [tests](tests/)

## License

[MIT](LICENSE)
