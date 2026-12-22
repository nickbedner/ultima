# Ultima

[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](https://opensource.org/licenses/MIT)

Ultima is a WIP language designed for system/game programming with an emphasis on performance, control flow, simplicity, and fast compile times

## Getting Started

Build with CMake<br/>

For fast development compilation, use `-Odev`. For native code optimization, use `-O0`, `-O1`, `-O2`, `-O3`, `-Os`, or `-Oz`. Existing builds without a flag keep the previous behavior. See [Optimization levels](docs/optimization.md).

Use `UltimaBuild -Odev -j 8 --object-cache build/object-cache -o game.exe main.ult physics.ult` for parallel multi-unit executable builds. See [Native parallel builds](docs/parallel-build.md), including optional [incremental linking](docs/parallel-build.md#incremental-linking). For optional full link-time optimization, use `UltimaBuild -O3 --lto -j 8 -o game.exe main.ult physics.ult`. For scalable release optimization, replace `--lto` with `--lto=thin` and optionally add `--thinlto-cache build/backend-cache`. See [LTO](docs/lto.md) for toolchain requirements and restrictions. For execution-guided release optimization, see [Profile-guided optimization](docs/pgo.md) (`--profile-generate` and `--profile-use`, optionally with full LTO or ThinLTO and incremental object/link caching).

For optional native source line tables and scalar, pointer, array, structure, union, enum, callback, SIMD vector, mask, static-duration variable debugging, and scalar constant descriptions, use `Ultima -g -O0 -c math.ult -o math.obj`. Windows `-g` executable builds automatically emit a companion PDB using Clang/LLD. See [Native debug information](docs/debug-info.md) for platform-specific linking and current limits. For optimized debugging, use `UltimaBuild -g -O3 --lto=thin -o game.exe main.ult physics.ult` (or full `--lto`). The VS Code extension now offers an Ultima native launch configuration (F5); see [VS Code debugging](editors/vscode/README.md#debug-ultima-programs).

### Influences

C - Base of language, many C pragma optimizations core part of Ultima<br>
C++ - Strings, cross platform threading, attirbutes<br>
D - Array slices, variant, attirbutes, alias<br>
GLSL - Vectors, matrices, operators<br>
Go - Defer<br>
Jai - Data-oriented design, reduced friction<br>
Java - String concatenation, text output formatting, annotations, array style<br>
Rust - Types, match, tagged union<br>
HolyC - Types, switch without range check<br>
Python - Style, snake case<br>
Zig - Optimality<br>

### Examples

```
i64 main() {
  print("Hello World!\n");

  // Regular for loop
  for (i32 loop_num = 0; loop_num < 10; loop_num++)
    print("Loop num: " + loop_num + "\n");

  // Same loop but unrolled
  unroll for (i32 loop_num = 0; loop_num < 10; loop_num++)
    print("Loop num: " + loop_num + "\n");

  // Now in parallel similar to openmp
  parallel for (i32 loop_num = 0; loop_num < 10; loop_num++)
    print("Loop num: " + loop_num + "\n");

  // Switches break by default and have many new useful features
  i8 test_value = 2;
  // Assignment, case ranges, case or
  i8 new_value = switch (test_value) {
    case 0..4: 10;
    case 5 || 7: 20;
  }

  // Fallthrough keyword
  fallthrough switch (test_value) {
    case 0: print("Miss\n");
    case 1: print("Miss\n");
    case 2: print("Hit\n");
    case 3: print("Hit\n");
    case 4: print("Hit\n");
  }

  // Use jump similar to switch but does not perform a range check for performance
  jump (test_value) {
    case 0: print("First jump\n");
    case 1: print("Second jump\\n");
    case 2: print("Yadda yadda yadda\n");
  }

  // Safetly get out of nested loops without goto or return with escape
  for (i32 x = 0; x < 4; x++) {
    for (i32 y = 0; y < 4; y++) {
      for (i32 z = 0; z < 4; z++) {
        print("x: %i32 y: %i32 z: %i32\n", x, y, z);
        if (x == 2 && y == 2 && z == 2)
          escape 3; // Go up three loop levels
      }
    }
  }

  // Tagged unions are supported through variant
  struct Menu { void* menu_elements };
  struct Game { void* game_elements };
  variant State { struct Menu, struct Game };

  variant State cur_state = (struct Game){ NULL };
  switch (cur_state) {
    case struct Menu: print("Current state is menu\n");
    case struct Game: print("Current state is game\n");
  }

  // Junk array
  i32[1024] array_stuff = {0};

  return 0;
}

// Expression attribute to automatically return value of final function line
// Nodiscard attribute to provide compiler warning if returned value isn't used
f32 square(f32 x) @expression @nodiscard {
  x * x;
}

// Kinda Java/D style hmm, perhaps make this unique to ultima?
struct vec3 alias vec3 {
  f32 x, y, z;

  const ZERO = { 0.0, 0.0, 0.0};
  const ONE =  { 1.0, 1.0, 1.0};
  // Note: Think about this, allow reference OR value?
  // Define exactly what will be added, can mix types?
  + (vec3* left, vec3* right) @expression
    { left.x + right.x, left.y + right.y, left.z, + right.z };
  + (vec3 left, vec3 right) @expression
    { left.x + right.x, left.y + right.y, left.z, + right.z };
  + (mat3x3 left, vec3 right) @expression
    { left.x + right.x, left.y + right.y, left.z, + right.z };

  f32 total() @expression @nodiscard {
    x + y + z;
  }
}

void another_func()
  vec3 one = vec3.ONE;
  vec3 two = vec3.ONE;

  f32 total = one.total();

  vec3 three = one + two;
  f32 first_value = three[0];

```

### Thoughts

Compile time code execution with optional on release only in specific areas<br>
No int/float must have bits<br>
X64/ARM64 LLVM only<br>
Operator overloading<br>
Struct functions<br>
nullptr?<br>
defer<br>
C++/D/Java style function attributes/annotations<br>
calloc with NULL is malloc but named malloc to handle both and alignment<br>
Brackets optional indents preferred? Maybe restrict to arrays/struct/unions/variants<br>
Access struct members like arrays<br>
No references<br>
Not for golfing remove {}?<br>
C style{} for code blocks?<br>
Enforce semicolon for readability?<br>

* pointer<br>
& address<br>
* dereference? Think up something different?<br>
Contracts?<br>

Native x86-64 inline assembly: [syntax and constraints](docs/inline-assembly.md).

For deterministic engine-kernel performance comparisons, see [Engine benchmarks](docs/engine-benchmarks.md).
