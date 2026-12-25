# Source-level mathematics library

`lib/math.hult` is the start of Ultima's optional standard math library.
It is written in Ultima itself, with ordinary `internal` function
implementations. Use an explicit path relative to your source file:

```ultima
include "lib/math.hult"; // when this file is at the repository root

mat4 ui_projection() {
  return ortho_rh_zo(0, 1920, 0, 1080, 0, 1);
}
```

The normal include-once mechanism prevents repeated declarations in a
unit. Internal linkage permits inclusion in several independently compiled
units without exporting duplicate symbols. No extra native object or C
runtime function is needed for these helpers. This is a header library,
not a module namespace or package resolver. Copy the header into your
project or use an appropriate relative path. Names must not collide with
other declarations in the same unit. No function overloading is required.

## Vector names

`lib/vector_aliases.hult` contains all twelve ordinary transparent aliases:
`vec2`/`vec3`/`vec4`, `dvec2`/`dvec3`/`dvec4`, `ivec2`/`ivec3`/`ivec4`,
and `uvec2`/`uvec3`/`uvec4`. Include that header for the names alone, or
`math.hult` for the names and math functions. For example:

```ultima
include "lib/vector_aliases.hult";
vec3 advance(vec3 position, simd f32[3] velocity, f32 dt) {
  return position + velocity * dt;
}
```

The aliases have exactly the type identity, operators, ABI, and storage of
`simd T[N]`. No wrapper or allocation is involved. The compiler's old
built-in names still work without a header during the migration. Including
these exact aliases after an earlier use of a built-in vector type is safe;
a declaration of a different type cannot retroactively replace that type.
Do not separately redeclare names already supplied by the header.

## Source-defined matrices

The optional `lib/matrix_types.hult` header defines `Matrix2`, `Matrix3`,
`Matrix4` and `DMatrix2`, `DMatrix3`, `DMatrix4` as ordinary structures.
The respective scalar types are `f32` and `f64`. Each contains one inline
array of SIMD columns, designated with `@index`. `m[c][r]` selects column
`c`, row `r`. Multiplication uses column vectors: `a * b` applies `b` first.

```ultima
include "lib/matrix_types.hult";

Matrix4 world = matrix4_identity();
world[3] = vec4(10, 0, 0, 1);
vec4 position = world * vec4(1, 2, 3, 1);
```

The example statements belong inside a function. Identity functions are
named `matrix2_identity`, `matrix3_identity`, `matrix4_identity`, and
`dmatrix2_identity`, `dmatrix3_identity`, `dmatrix4_identity`. Matrix addition,
subtraction, negation, matrix/vector and matrix/matrix multiplication,
symmetric scalar multiplication and scalar division are defined in source.
Compound assignments derive from these operators. Indexing uses the ordinary
inline array bounds and addressability rules. Negation scales by -1 because
core floating-point SIMD unary negation is not currently supported.

These are transitional nominal types, not aliases of the legacy native
`matN` / `dmatN` types. Include this header explicitly; `math.hult` continues
returning legacy types and does not include the new matrix header. No implicit
conversion between the two matrix families is supplied. Target ABI layout
is determined by ordinary SIMD arrays; native ABI parity has not been
established. Camera/projection helpers for the new matrix family remain future work.
No dynamic storage is allocated.

## Source-defined matrix algorithms

Include `lib/matrix_algorithms.hult` for the matrix types and their
transpose, determinant, adjugate and unchecked inverse functions.
For each of `matrix2`, `matrix3`, `matrix4`, `dmatrix2`, `dmatrix3` and
`dmatrix4`, append `_transpose`, `_determinant`, `_adjugate` or `_inverse`.
The algorithms use explicit fixed-size cofactor formulas and ordinary
scalar and SIMD arithmetic. The inverse uses adjugate divided by the
computed determinant. It requires a finite nonzero determinant and
finite intermediate results; it is not a robust linear solver. No epsilon threshold or automatic allocation is provided.

```ultima
include "lib/matrix_algorithms.hult";
Matrix4 model = matrix4_translation(vec3(10, 0, 0)) * matrix4_scale(vec3(2));
Matrix4 inverse_model = matrix4_inverse(model);
```

The example statements belong inside a function. Translation and scale
are supplied for `Matrix4` and `DMatrix4` (`dmatrix4_translation` and
`dmatrix4_scale`). Translation affects homogeneous positions (w=1),
not directions (w=0); scale is diagonal. Negative and zero scale
factors are allowed, but zero scale produces a singular matrix.
These algorithms can be evaluated at compile time. Legacy native
matrix functions and their names are unchanged.

### Checked inversion and rotation

For all six source-defined matrix types, append `_try_inverse(m, &out)`
to the corresponding function prefix (for example `matrix4_try_inverse`).
It rejects null output pointers, non-finite input, zero or non-finite
computed determinants and non-finite inverse elements, leaving output
unchanged on failure. The pointer must otherwise be valid and writable.
Input and output may alias. No epsilon or conditioning test is used.
Checked inversion is runtime-only; unchecked inversion remains available
at compile time. The finite test assumes ordinary IEEE floating-point
semantics (no fast-math assumptions).

`matrix4_rotate_x`, `matrix4_rotate_y`, `matrix4_rotate_z` and
`matrix4_rotate(axis, angle)` construct right-handed homogeneous rotations
in radians; `dmatrix4_` provides the double-precision equivalents. The
axis-angle form requires a unit axis, without implicit normalization.
Both precisions support compile-time execution. These use ordinary SIMD
columns and scalar `sin`/`cos`, not native matrix intrinsics.

## Orthographic projection

The six functions below return `mat4` and accept six `f32` parameters:
left, right, bottom, top, near distance, far distance. Append `_f64` to any
name to get the corresponding `dmat4` function with six `f64` parameters.
Both precision families use ordinary argument conversion rules.

| Function | Near NDC Z | Far NDC Z |
| --- | ---: | ---: |
| `ortho_rh_zo`, `ortho_lh_zo` | 0 | 1 |
| `ortho_rh_no`, `ortho_lh_no` | -1 | 1 |
| `ortho_rh_zo_reversed`, `ortho_lh_zo_reversed` | 1 | 0 |

`rh` maps forward to negative camera Z, `lh` to positive camera Z.
X and Y bounds map to -1 and 1. Clip W is 1 for positions with W=1.
The distance interval is finite, with far > near >= 0; right > left and
top > bottom. Inputs and intermediate arithmetic must be finite for a
valid matrix. Invalid or extreme inputs are unchecked; no hidden epsilon,
Y flip, viewport adjustment or depth-state configuration is performed.
Reversed Z requires the matching depth comparison and clear value.
There is no infinite-far orthographic variant: a finite depth interval
is required for meaningful linear depth mapping.

These functions can be evaluated at compile time:

```ultima
const mat4 SHADOW_PROJECTION = ortho_rh_zo(-10, 10, -10, 10, 0, 100);
const dmat4 PRECISE = ortho_lh_zo_f64(-10, 10, -10, 10, 0, 100);
```

## Language versus library

Keep general SIMD types, masks, lane operations and explicit SIMD memory
operations in the core language. Game-vector names are now declared in a
source header; native aliases remain temporarily for compatibility. Source-defined square matrix types are available through a separate header.
Legacy matrix types, constructors and native math algorithms remain available
until their replacements have been implemented and tested. The goal is
ordinary Ultima structures and algorithms built on core SIMD, without
implicit allocation, ownership, or generic specialization.

See [headers](headers.md) and [native matrices](matrices.md).
