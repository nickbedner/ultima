# Mathematics library compatibility

Game mathematics lives in the allocation-free Ultima source library. Include
`lib/math.hult` (or the appropriate narrower header) for its public API.
Core SIMD types and operations remain built into the language.

| Legacy usage | Current source API |
| --- | --- |
| Implicit `vec3` and other game vector names | Include `vector_aliases.hult` or `math.hult`; core-only code may use `simd f32[3]` |
| `mat4(1)` or `mat4(0)` | Use named identity, diagonal or zero factories |
| Matrix dimension/precision constructors | Use explicit conversion helpers such as `matrix4_from` / `dmatrix4_from` |
| `m.c0` ... `m.c3` | Use `m[0]` ... `m[3]` or `m.columns[i]` |
| Vector-left multiplication | Use `row_multiply(v, m)` |
| Native geometry intrinsics | Use the corresponding source-library operations |

`math_canonical.hult` and `math_legacy.hult` are compatibility forwarding
headers; they do not restore the old compiler-defined matrix ABI. Rebuild
all translation units that exchange matrix types. Use explicit `f32` arguments
where needed to select single-precision overloads.

See [mathematics library](math-library.md), [matrices](matrices.md) and
[vectors](vectors.md) for the complete API and examples. The mathematics
migration tests validate source definitions, storage, layout, and native
execution; use the existing CMake gate when changing library or SIMD code:

```sh
cmake -S . -B build -DBUILD_TESTING=ON -DULTIMA_MATH_MIGRATION_TESTS=ON
cmake --build build --target ultima_math_migration_check --config Debug
ctest --test-dir build -C Debug -L "^math_migration_native$" --output-on-failure
```

Source-only checks are not a substitute for native ABI and runtime tests.
