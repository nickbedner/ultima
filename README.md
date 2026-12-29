# Ultima

Ultima is a C-like systems programming language for game engines, graphics, simulation and low-level software, using LLVM for native code generation

Ultima supports explicit-width types, raw pointers, inline arrays, native SIMD, data-oriented storage and compile-time execution. You control memory allocation and resource lifetime

## Download Ultima

Get the prebuilt production compiler from [GitHub Releases](https://github.com/nickbedner/ultima/releases).
Choose a compiler release tagged `v<version>` (not an editor `vscode-v` release),
and download the archive for your platform:

| Platform | Archive suffix |
| --- | --- |
| Windows x64 | `windows-x64.zip` |
| Linux x64 | `linux-x64.tar.gz` |
| macOS (Apple Silicon) | `macos-arm64.tar.gz` |

Extract the entire `ultima/` directory and follow the
[installation and first-program guide](docs/compiler-installation.md).
The distribution includes `Ultima`, `UltimaBuild`, LLVM, Clang, the runtime
and standard library. Native system libraries and SDK/linker tools are still
required. The VS Code extension is optional and is not part of the compiler
archive. Intel macOS is not in the initial release matrix. If no compiler
release is listed yet, build from source using the same guide.

## 👋 Hello, world

```ult
i64 main() {
  print("Hello, world!");
  return 0;
}
```

## Game programming

A player with movement, damage and a small function that checks whether the player is alive

```ult
struct Player alias Player {
  f32 x, y;
  f32 speed;
  i32 health;

  void move(f32 dx, f32 dy, f32 dt) {
    x += dx * speed * dt;
    y += dy * speed * dt;
  }

  void damage(i32 amount) {
    health -= amount;
    if (health < 0)
      health = 0;
  }

  bool alive() @expression @nodiscard {
    health > 0;
  }
};

i64 main() {
  // Omitted fields start at zero
  Player player = {
    .speed = 5,
    .health = 100,
  };

  player.damage(25);
  if (player.alive())
    player.move(1, 0, 0.016);

  print(player.health);
  return 0;
}
```

Functions inside a struct can access its fields directly. `@expression` returns the final expression, and `@nodiscard` requires the caller to use the result

### Vectors and arrays

Use vectors for positions and velocities, and store particles in an ordinary array

```ult
include "lib/vector_aliases.hult";

struct Particle alias Particle {
  vec3 position;
  vec3 velocity;
  f32 lifetime;
};

void update_particle(Particle* particle, f32 dt) {
  particle->velocity.y -= 9.81 * dt;
  particle->position += particle->velocity * dt;
  particle->lifetime -= dt;
}

i64 main() {
  Particle initial = {
    .velocity = vec3(2, 5, 0),
    .lifetime = 3,
  };
  Particle[1024] particles = initial;

  for (*particle : particles) {
    if (particle->lifetime > 0)
      update_particle(particle, 0.016);
  }

  return 0;
}
```

### Data layouts

The same `Particle` type can be stored in different ways. Here, each field gets its own array

```ult
void update_columns(f32 dt) {
  soa Particle[1024] particles;

  particles.velocity[0] = vec3(2, 5, 0);

  for (usize i = 0; i < 1024; i++) {
    particles.position[i] += particles.velocity[i] * dt;
  }
}
```

For blocked storage, use `aosoa(8) Particle[1024]`. To split vectors into separate component arrays, use `aosoa_components(8) Particle[1024]`

### SIMD processing

Process eight floats at a time. A mask handles leftover elements

```ult
void double_values(f32* data, usize count) {
  for (usize i = 0; i < count; i += 8) {
    mask[8] active = tail_mask(8, count - i);
    simd f32[8] v = vector_load_masked(data + i, active);
    vector_store_masked(data + i, v * 2.0, active);
  }
}
```

SIMD types and masks are built into the language. Names like `vec3` are available as library aliases

### 🧮 Mathematics

Move, rotate and scale a point using the mathematics library

```ult
include "lib/math.hult";

vec4 transform_position(vec3 position, f32 angle) {
  mat4 world = translate(vec3(10, 0, 0));
  world *= rotate_y(angle);
  world *= scale(vec3(2));

  return world * vec4(position.x, position.y, position.z, 1);
}
```

`mat4` is a structure alias defined in the library

## Systems programming

### Inline storage and distinct types

Keep a voxel grid inside a structure and use distinct types for resource handles

```ult
typedef u32 TextureID;
typedef u32 MeshID;

struct Chunk alias Chunk {
  @index u16[32][32][32] blocks;
  u32 flags;
};

void chunk_example() {
  Chunk chunk = {0, 0};
  chunk[5][10][15] = 7;
}
```

### Virtual memory and views

Reserve memory, commit a page and give it a typed view. `defer` releases the memory when the function exits

```ult
extern usize memory_page_size();
extern void* memory_reserve(usize bytes);
extern i32 memory_commit(void* base, usize bytes);
extern i32 memory_release(void* base, usize bytes);

i64 main() {
  usize bytes = memory_page_size();
  if (bytes == 0)
    return 1;

  void* base = memory_reserve(bytes);
  if (base == null)
    return 2;
  defer memory_release(base, bytes);

  if (memory_commit(base, bytes) == 0)
    return 3;

  view i32[] values;
  if (!layout_bind(&values, base, bytes, bytes / size(i32)))
    return 4;

  for (usize i = 0; i < values.length; i++) {
    values[i] = 0;
  }

  values[0] = 42;
  print(values[0]);
  return 0;
}
```

Views do not allocate or own memory. You decide where the memory comes from and when to release it

### Compile-time execution

Use ordinary functions to calculate constants during compilation

```ult
u32 mip_size(u32 width, u32 level) {
  for (u32 i = 0; i < level; i++) {
    if (width > 1)
      width /= 2;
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

## Self-hosting compiler

Ultima also has a compiler written in Ultima. Three successive compiler
generations produced matching LLVM IR and passed the bootstrap verification
on Windows with LLVM 23. The C implementation remains the production compiler
and reference for full language coverage. See the [bootstrap guide](bootstrap/README.md)
for build instructions, architecture, verification and current limitations.

## Documentation

- [Types and storage](docs/storage.md), [arrays and pointers](docs/arrays.md), [control flow](docs/control-flow.md), [custom operators](docs/custom-operators.md)
- [SIMD](docs/vectors.md), [data layouts](docs/data-layouts.md), [memory views](docs/memory-views.md), [mathematics library](docs/math-library.md)
- [Compile-time execution](docs/compile-time.md), [headers](docs/headers.md), [C interoperability](docs/external-functions.md)
- [Virtual memory](docs/virtual-memory.md), [threads](docs/threads.md), [atomics](docs/atomics.md)
- [Build tooling](docs/parallel-build.md), [optimization](docs/optimization.md), [VS Code extension](editors/vscode/README.md)
- [Examples](examples/), [tests](tests/)

## Building the compiler from source

See [compiler installation](docs/compiler-installation.md#build-and-stage)
for source builds and [native compiler CI](docs/compiler-installation.md#native-compiler-ci)
for building and validating release archives.

## License

[MIT](LICENSE)
