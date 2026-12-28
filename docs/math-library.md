# Source-level mathematics library

`lib/math.hult` is Ultima's standard mathematics entry point.
It is written in Ultima itself, with ordinary `internal` function
implementations. Use an explicit path relative to your source file:

```ultima
include "lib/math.hult"; // when this file is at the repository root

mat4 ui_projection() {
  return ortho_rh_zo((f32)0, 1920, 0, 1080, 0, 1);
}
```

The normal include-once mechanism prevents repeated declarations in a
unit. Internal linkage permits inclusion in several independently compiled
units without exporting duplicate symbols. No extra native object or C
runtime function is needed for these helpers. This is a header library,
not a module namespace or package resolver. Keep the library headers together or use an appropriate relative path.
Names must not collide with other declarations in the same unit. The
mathematics entry point uses ordinary function overloads.

## Choosing a mathematics header

| Header | Canonical API |
|---|---|
| `vector_aliases.hult` | Vector type names only |
| `vector_math.hult` | Vector geometry, including wide floating SIMD |
| `matrix_math.hult` | Matrix aliases, algebra, transforms and conversions |
| `camera_math.hult` | Matrix API plus camera and projection functions |
| `math.hult` | All of the above |

All paths remain relative to the including source. The narrow headers can
be mixed with the umbrella header in either order. They do not introduce
new namespaces. Existing prefixed implementation headers and the two
compatibility includes remain available. The camera implementation uses
prefixed vector geometry internally, without importing the canonical vector
overloads. No numerical algorithm or allocation policy has changed.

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
`simd T[N]`. No wrapper or allocation is involved. Include the aliases before
using their names; there is no implicit compiler fallback. Do not separately
redeclare names already supplied by the header.

## Source-defined vector geometry

Include `lib/vector_geometry.hult` for concrete overloads on `vec2`,
`vec3`, `vec4`, `dvec2`, `dvec3`, and `dvec4`. The header includes the
transparent vector aliases. It does not define new types or allocate memory.

```ultima
include "lib/vector_geometry.hult";

vec3 bounce(vec3 velocity, vec3 normal) {
  return vector_reflect(velocity, normal);
}
```

- `vector_length_squared(a)`, `vector_length(a)`, `vector_distance(a, b)`
- `vector_normalize(a)`
- `vector_cross(a, b)` (three lanes only)
- `vector_reflect(incident, normal)`, `vector_refract(incident, normal, eta)`
- `vector_lerp(a, b, t)` (scalar or matching vector factor, no clamping)

The implementations use core SIMD arithmetic, `reduce_add` and scalar
`sqrt`. `dot` remains a general-purpose core SIMD operation, including
integer and wide SIMD types. Normalization is unchecked; a zero vector
produces NaN lanes, and extreme magnitudes can overflow or underflow.
Reflection and refraction expect a unit normal, and physical refraction
expects unit incident direction. Refraction returns zero on total internal
reflection. All functions are `@nodiscard` and support compile-time execution.
The explicit prefixed names remain available. The canonical vector overloads
are supplied by `vector_math.hult`; native `dot` and integer SIMD remain core operations.
The camera header uses this geometry library and core `dot`.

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

These are ordinary nominal types. The `matrix_math.hult` header defines
canonical aliases for them; `math.hult` also includes it. The old native
matrix representation has been removed. Target ABI layout is determined by
ordinary SIMD arrays. Ultima-to-Ultima cross-object calls were validated on
Windows after the migration; arbitrary foreign aggregate ABI parity is not
asserted. Prefixed camera/projection helpers are available through
`matrix_camera.hult`.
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

## Source-defined camera and projection matrices

Include `lib/matrix_camera.hult` for `Matrix4` / `DMatrix4` camera and
projection functions, along with the existing matrix algorithms.

```ultima
include "lib/matrix_camera.hult";

Matrix4 view = matrix4_look_at_rh(eye, target, vec3(0, 1, 0));
Matrix4 projection = matrix4_perspective_rh_zo(radians((f32)60), 16.0/9.0, 0.1, 1000.0);
Matrix4 view_projection = projection * view;
```

The statements belong inside a function. Use prefix `matrix4_` for `f32`
parameters and `Matrix4` results, or `dmatrix4_` for `f64` and `DMatrix4`.

- `look_at_rh`, `look_at_lh` accept eye, target and up vectors.
- `perspective_rh_zo`, `perspective_lh_zo`, `perspective_rh_no`,
  `perspective_lh_no`, `perspective_rh_zo_reversed`, and
  `perspective_lh_zo_reversed` accept vertical FOV in radians, aspect,
  near distance and far distance.
- `perspective_rh_zo_reversed_infinite` and
  `perspective_lh_zo_reversed_infinite` omit the far distance.
- `ortho_rh_zo`, `ortho_lh_zo`, `ortho_rh_no`, `ortho_lh_no`,
  `ortho_rh_zo_reversed`, `ortho_lh_zo_reversed` accept left, right,
  bottom, top, near distance and far distance.

These are ordinary functions, with no native matrix or game-geometry intrinsics
and no dynamic allocation. Camera basis vectors use source-defined vector
geometry and the core SIMD dot product. They follow the same handedness
and clip-space conventions as the legacy helpers described below and in
[matrices](matrices.md). All support compile-time evaluation. Arithmetic
rounding need not be bit-identical to the legacy implementation.

The camera helpers require finite distinct eye/target positions and an up
vector not parallel to the viewing direction. Normalization uses ordinary
squared magnitude, without robust rescaling. Perspective requires finite
FOV in (0, pi), positive finite aspect and near distance, and far > near
for finite variants. Orthographic requires right > left, top > bottom,
and far > near >= 0, all finite. These functions are unchecked: degenerate
or extreme inputs can produce inaccurate or non-finite results. No implicit
Y flip or graphics depth-state configuration is performed.

## Orthographic projection

The six functions below return `mat4` and accept six `f32` parameters:
left, right, bottom, top, near distance, far distance. Append `_f64` to any
name to get the corresponding `dmat4` function with six `f64` parameters.
Both precision families use ordinary argument conversion rules. Use an
explicit `f32` argument when necessary to select single precision.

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
const mat4 SHADOW_PROJECTION = ortho_rh_zo((f32)-10, 10, -10, 10, 0, 100);
const dmat4 PRECISE = ortho_lh_zo_f64(-10, 10, -10, 10, 0, 100);
```

## Language versus library

Keep general SIMD types, masks, lane operations and explicit SIMD memory
operations in the core language. Game-vector names are now declared in a
source header; native aliases remain temporarily for compatibility.
Source-defined square matrix types are exposed by `math.hult`.
Native matrix types and matrix function fallbacks have been retired from
source-level resolution. Matrices are ordinary Ultima structures and
algorithms built on core SIMD, without implicit allocation, ownership, or
generic specialization.

See [headers](headers.md) and [matrices](matrices.md).

## Canonical source mathematics

Include `lib/math.hult` at the start of a compilation unit to use canonical
names for the source-defined mathematical types and functions. The former
`lib/math_canonical.hult` spelling forwards to this same header; including
both is safe. `lib/math_legacy.hult` also forwards to the source library
now; it no longer provides the old native representation or constructors.
Include the library before using its matrix names.
Core SIMD still requires no include.

```ultima
include "lib/math.hult";

mat4 world = translate(vec3(10, 0, 0));
world *= rotate_y(radians((f32)90));
vec4 position = world * vec4(1, 2, 3, 1);
```

The six `mat2`, `mat3`, `mat4`, `dmat2`, `dmat3`, `dmat4` aliases now refer
to the ordinary `Matrix2` through `DMatrix4` structures in this header's
compilation unit. The canonical `translate`, `scale`, `rotate*`, `look_at_*`,
`perspective_*`, `ortho_*`, `transpose`, `adjugate`, `determinant` and
`inverse` functions call source-defined algorithms. Floating-point geometry
names (`length_squared`, `length`, `distance`, `normalize`, `cross`,
`reflect`, `refract`, `lerp`) also resolve to explicit source functions.
All supported floating SIMD widths are covered; `cross` remains three-lane
only. Native `dot`, reductions, masks and SIMD memory operations are unchanged.

Use explicitly typed angles and other scalar arguments to select precision
where needed. Orthographic double-precision helpers keep the `_f64` suffix.
Use existing `matrix4_identity()` / `dmatrix4_identity()` and braced column
initializers instead of legacy `mat4(...)` constructor syntax. Checked
inversion retains the explicit dimension/precision-specific names, such as
`matrix4_try_inverse(m, &output)`, because pointer overload sets are not
supported. Prefixed transitional functions remain available. Arithmetic
rounding may differ from legacy intrinsics; the existing documented
preconditions apply.

This header is allocation-free and adds no compiler primitives. Native matrix
declarations, matrix and geometry intrinsics, and implicit game-vector spellings
no longer exist. Include this header to use the source-defined geometry functions.

## Explicit matrix construction and conversion

`lib/math.hult` includes `lib/matrix_compat.hult`, which is also
available directly alongside the transitional `Matrix2` through `DMatrix4`
types. Use ordinary factory functions and braced initializers, not special
constructors:

```ultima
include "lib/math.hult";

mat2 basis = {{vec2(1, 2), vec2(3, 4)}};
mat4 expanded = matrix4_from(basis);
dmat3 precise = dmatrix3_from(expanded);
mat2 diagonal = matrix2_diagonal((f32)2);
vec2 row = row_multiply(vec2(2, 3), basis); // (8, 18)
vec2 column = basis * vec2(2, 3); // (11, 16)
```

Each of `matrix2`, `matrix3`, `matrix4`, `dmatrix2`, `dmatrix3`, and
`dmatrix4` has a `_diagonal` factory and a `_from` overload for each of
these six matrix types. Conversions copy the upper-left overlap, truncate
extra rows and columns, and fill newly introduced entries from the
identity matrix. Explicit scalar casts handle precision changes using the
ordinary floating-point conversion rules. Diagonal factories initialize
all off-diagonal entries to zero. For other component construction, use
braced column initializers.

`row_multiply(row, matrix)` requires a matching SIMD width and precision;
each result lane is the core dot product of the row and the corresponding
matrix column. This is not a symmetric operator and does not change
`matrix * column`. Rounding follows core SIMD dot and scalar conversions;
bit-for-bit parity with every legacy matrix routine is not asserted.

All 48 functions are concrete, allocation-free source functions. They are
covered by `library_matrix_compat_source_audit` and the corresponding native
runtime fixture. Use these explicit functions rather than the retired native
constructor and vector-left matrix operator syntax. Rebuild all cooperating
translation units when upgrading from the old matrix representation.
