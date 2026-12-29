# Matrix types

Matrices are ordinary source-defined structures built on native SIMD. Include
`lib/math.hult` (relative to your source file) before using the mathematical
aliases and functions. See [math library](math-library.md) for the complete
API and [native SIMD](vectors.md) for the underlying column types.

| Type | Columns | Column type |
| --- | ---: | --- |
| `mat2` | 2 | `vec2` |
| `mat3` | 3 | `vec3` |
| `mat4` | 4 | `vec4` |
| `dmat2` | 2 | `dvec2` |
| `dmat3` | 3 | `dvec3` |
| `dmat4` | 4 | `dvec4` |

The types contain a single inline `columns` array with `@index`. Columns
use native SIMD size and alignment, including any three-lane vector padding.
There is no additional ownership or allocation mechanism.

## Construction and access

```ultima
include "lib/math.hult";

mat3 basis = {{
  vec3(1, 0, 0),
  vec3(0, 1, 0),
  vec3(0, 0, 1),
}};

basis[1] = vec3(0, 2, 0);
basis[2].z += 3.0;
vec3 second_column = basis[1];
mat4 identity = matrix4_identity();
mat3 diagonal = matrix3_diagonal(2.0);
mat4 expanded = matrix4_from(basis);
```

The outer initializer initializes the structure's array field; the inner
initializer supplies its columns. Use `m[column][row]` or `m.columns[column]`.
Array and SIMD lane bounds are checked by the ordinary language rules. A
column in addressable mutable storage can be updated or borrowed with `&`;
a temporary matrix can be read but cannot be modified or borrowed.

Each precision and dimension has corresponding `_identity`, `_diagonal`
and `_from` functions (`matrix2`, `matrix3`, `matrix4`, `dmatrix2`,
`dmatrix3`, `dmatrix4` prefixes). Conversion copies the upper-left overlap,
truncates excess rows and columns, fills newly introduced entries from the
identity, and explicitly converts precision.

## Arithmetic and algebra

Addition, subtraction, negation, multiplication and scalar division are
ordinary custom operators. Matrix multiplication requires matching dimensions
and precision. Scalar multiplication supports either operand order; a matrix
product is not symmetric. Compound assignments use the corresponding binary
operator when it returns the destination type. Use `matrix * column` for
column-vector multiplication and `row_multiply(row, matrix)` for row-vector
multiplication. Four-column products use pairwise addition.

```ultima
mat4 world = translate(vec3(10, 0, 0));
world *= rotate_y(radians((f32)90));
world *= scale(vec3(2));
vec4 position = world * vec4(1, 2, 3, 1);

mat4 inverse_world = matrix4_identity();
if (!matrix4_try_inverse(world, &inverse_world))
  return 1;
```

`transpose`, `determinant`, `adjugate` and unchecked `inverse` are overloaded
for all six matrix types. Unchecked inversion requires a finite, nonzero
computed determinant. The dimension-specific `_try_inverse` functions reject
null destinations, non-finite inputs/results and singular determinants;
failure leaves the output unchanged. Checked inversion is runtime-only.

## Transforms and cameras

Matrices use column-major storage and column-vector multiplication. In
`projection * view * world * position`, the rightmost transform applies
first. `translate`, `scale`, `rotate_x`, `rotate_y`, `rotate_z` and `rotate`
return 4x4 matrices. Angles are radians; rotations follow the right-hand
rule. Arbitrary-axis rotation requires a normalized axis.

`look_at_rh` looks along negative camera Z and `look_at_lh` along positive
camera Z. Eye and target must differ and the up vector must not be parallel
to the view direction. Camera and projection functions are unchecked.

| Projection suffix | Near depth | Far depth |
| --- | ---: | ---: |
| `zo` | 0 | 1 |
| `no` | -1 | 1 |
| `zo_reversed` | 1 | 0 |
| `zo_reversed_infinite` (perspective only) | 1 | approaches 0 |

Perspective and orthographic helpers provide RH and LH variants. Perspective
uses a finite vertical FOV in (0, pi), a positive finite aspect and near
plane, and a finite far plane greater than near for finite variants.
Infinite-far perspective takes only FOV, aspect and near. Orthographic
requires nonzero horizontal/vertical extents and positive depth span. Depth
values are after perspective division. No API-specific Y flip, viewport
adjustment, depth clear or comparison is performed. Reversed-Z typically
requires clearing to 0 and a greater-depth comparison.

Single-precision overload selection may require explicit `f32` arguments.
Double-precision orthographic helpers have `_f64` suffixes. See
[math library](math-library.md) for the exact API.

## Migration from native matrices

Implicit matrix declarations and native matrix call resolution have been removed. Old constructor syntax such as `mat4(1)`, named columns such as
`m.c0`, and vector-left `v * m` are replaced by explicit factories, indexed
columns and `row_multiply`. The old `math_legacy.hult` header now includes
`math.hult`; it does not preserve the old matrix ABI. Rebuild all object
files that pass matrices across translation units. Core SIMD remains native.
