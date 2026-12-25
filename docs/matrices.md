# Native matrix types

Ultima predeclares six square floating-point matrix types. A matrix is a
nominal aggregate of native SIMD columns, distinct from both a flat SIMD
vector and a user-defined struct with an identical layout. No import is
required. The compiler reuses its ordinary aggregate representation and ABI
machinery for matrix storage.

| Type | Columns | Column type |
| --- | ---: | --- |
| `mat2` | 2 | `vec2` |
| `mat3` | 3 | `vec3` |
| `mat4` | 4 | `vec4` |
| `dmat2` | 2 | `dvec2` |
| `dmat3` | 3 | `dvec3` |
| `dmat4` | 4 | `dvec4` |

## Initialization and access (implemented)

Braced initializers supply exactly N columns, in column order. Each column
may be a vector expression or a braced vector initializer. The existing
implicit conversion rules apply to each column.

```ultima
mat3 basis = {
  vec3(1, 0, 0),
  vec3(0, 1, 0),
  vec3(0, 0, 1)
};

basis.c1 = vec3(0, 2, 0);
basis.c2.z += 3.0;
vec3 second_column = basis.c1;
```

The columns are named `c0` through `cN-1`. These fields have the same value
and addressability rules as existing stored vector fields. Matrix copies,
function parameters and results, pointers, arrays, nested struct fields and
compile-time aggregate evaluation use the ordinary aggregate rules.

```ultima
mat2 copy_basis(mat2 m) { return m; }
const mat2 IDENTITY = {{1.0, 0.0}, {0.0, 1.0}};
```

Matrix names are contextual, not reserved keywords. An explicit nominal
alias, enum or callback type takes precedence in its translation unit under
the existing nominal name-resolution rules. A bare struct tag does not
shadow the built-in alias. As with other nominal types, avoid declaring a
conflicting alias after a file-scope compile-time condition that depends on
the earlier name resolution.

## Constructors (implemented)

All six matrix names can be called as native constructors. A single numeric
scalar initializes the diagonal, with positive zero in all other elements.
A scalar argument is evaluated once, not once per diagonal entry.

```ultima
mat4 identity = mat4(1.0);
mat3 scale = mat3(2.0);
mat2 zero = mat2(0);
mat3 basis = mat3(vec3(1, 0, 0), vec3(0, 1, 0), vec3(0, 0, 1));
mat2 values = mat2(1, 2, 3, 4); // c0 = (1, 2), c1 = (3, 4)
```

Other numeric scalar and SIMD arguments supply exactly N*N components,
flattened in column-major order. Mixed widths and numeric precisions are
accepted using the same explicit numeric conversions as vector constructors.
There is no implicit truncation of excess scalar/vector arguments. Booleans,
masks, arrays, pointers and user-defined aggregates are not valid components.
Arguments are evaluated once in source order.

A single native matrix argument converts precision and/or dimension. The
upper-left overlapping submatrix is copied; new entries are initialized
from the identity matrix (one on the diagonal and zero elsewhere).
Shrinking drops the extra rows and columns.

```ultima
mat2 small = mat2(1, 2, 3, 4);
mat4 expanded = mat4(small);
dmat3 precise = dmat3(expanded);
mat2 restored = mat2(precise);
const mat4 IDENTITY4 = mat4(1.0);
```

Constructors return ordinary matrix values and do not change the column
layout. They work in compile-time aggregate contexts and preserve the
existing contextual alias and nominal shadowing rules. Global or persistent
storage still follows existing constant-initializer rules (use `@comptime`
when an explicit compile-time initializer is required).

## Column and element indexing (implemented)

Stored matrices support zero-based column indexing. A second index selects
an element of that column, so `m[c][r]` means column c, row r. Both indices
may be integer expressions evaluated at runtime. Out-of-range literal
indices are rejected during semantic analysis; dynamic out-of-range indices
trigger the ordinary array bounds error. Compile-time evaluation checks both
indices as well.

```ultima
mat3 basis = mat3(1.0);
i32 c = 1;
i32 r = 2;
vec3 column = basis[c];
basis[c] = vec3(1, 2, 3);
basis[c] *= 2.0;
basis[c][r] += 1.0;
basis[c].xy = basis[c].yx;
```

Columns are mutable native SIMD places, with ordinary lane, component and
swizzle access. The destination indices and original value of a compound
assignment are evaluated once before the right-hand operand. A mutable
column or element may also be addressed. Constants are read-only.
For a `mat3* p`, `p[i]` selects a matrix and `p[i][c]` selects its column;
raw pointer indexing itself retains its existing unchecked semantics.
Array-of-matrix indexing similarly selects the matrix first. No change to
matrix layout or padding is introduced. Temporary native matrix expressions
can also be indexed, with read-only results:

```ultima
vec4 column = (projection * view)[2];
f32 diagonal = mat4(1.0)[0][0];
vec3 translation = calculate_transform()[3].xyz;
```

A temporary matrix is evaluated once before its column index. Dynamic indices
are checked, and the selected column is a SIMD value, not an addressable
place. Chained lane indexing and swizzling work on that value. No temporary
matrix address is exposed. User-defined aggregates that shadow the built-in
matrix names do not acquire matrix indexing.

## Matrix arithmetic and scalar scaling (implemented)

`+` and `-` operate element by element on matrices with identical dimensions
and precision. `m * s`, `s * m` and `m / s` scale every element by a scalar
implicitly convertible to the column's element type. Scalar scaling is distinct from linear-algebra multiplication.

```ultima
mat3 a = mat3(1.0);
mat3 b = mat3(2.0);
mat3 c = (a + b) * 2.0;
a += b;
a -= b;
a *= 0.5;
a /= 2.0;
const mat3 SUM = mat3(1) + mat3(2);
```

Compound updates support mutable matrix variables, struct fields and indexed
matrix elements (including raw pointer indexing). The destination address
and old value are captured before the right operand, and each scalar is
evaluated once. Binary expressions evaluate left before right. Both runtime
lowering and compile-time evaluation operate on native columns, without
changing storage or introducing heap allocations. Floating-point behavior
follows the existing element operations, without implicit fast-math flags.
Use an explicit matrix type for constants containing binary matrix arithmetic;
untyped constant inference for these expressions is not yet supported.
Unary matrix negation and matrix comparison are not implemented.

## Matrix-vector multiplication (implemented)

For `m * v`, the vector is a column vector. The result is the weighted
sum of the matrix columns: `m.c0 * v.x + m.c1 * v.y + ...`. For `v * m`,
the vector is treated as a row vector; each result component is the dot
product of `v` and the corresponding column of `m`. The result is an
ordinary native vector in either case. There is no implicit transpose.

```ultima
mat3 m = mat3(1, 2, 3, 4, 5, 6, 7, 8, 9);
vec3 v = vec3(2, 3, 4);
vec3 column_result = m * v; // {42, 51, 60}
vec3 row_result = v * m;    // {20, 47, 74}
const vec3 SCALED = mat3(2) * vec3(1, 2, 3);
```

The dimensions and precision must match exactly (`mat3` with `vec3`,
`dmat3` with `dvec3`, and so forth). The equivalent explicit SIMD types
also work. No integer or mask operands, implicit dimension changes, or
precision conversions are supported. Matrix expressions and vector
expressions are evaluated once in source order. The products are summed
in adjacent pairs, carrying the odd lane forward, in both runtime lowering
and compile-time evaluation. No extra fast-math flags or fused operations
are introduced. `vector *= matrix` remains unsupported; use `v = v * m`
for row-vector updates.

## Matrix-matrix multiplication (implemented)

`a * b` is the linear-algebra product, not element-wise multiplication.
Each result column is `a` multiplied by the corresponding column of `b`.
Both operands must have identical native matrix types. The result preserves
dimensions, precision and native column layout.

```ultima
mat4 model = mat4(1.0);
mat4 view = mat4(1.0);
mat4 projection = mat4(1.0);
mat4 mvp = projection * view * model;
vec4 clip = mvp * vec4(1, 2, 3, 1);
model *= view; // Equivalent to model = model * view, with one destination evaluation.
const mat3 COMPOSED = mat3(2) * mat3(3);
```

For column vectors the rightmost transform acts first. Products are generally
not commutative; `a *= b` post-multiplies the old value by `b`, not the reverse.
The destination address and old matrix are captured before evaluating the RHS,
including self-multiplication and aliased operands. Matrix products use the
same adjacent-pair summation order as matrix-vector multiplication at runtime
and compile time, without implicit fused operations or fast-math. Scalar
`*=` still scales each element. Matrix division is unsupported. Explicit
matrix types remain required for constants containing binary matrix products.

## Layout and interoperability

Columns are contiguous in column-major order, each with its native SIMD
allocation size and alignment. In particular, three-lane columns retain the
four-lane allocation footprint. The padding is not a computational lane.

| Type | Typical x86-64 / AArch64 native size |
| --- | ---: |
| `mat2` | 16 bytes |
| `mat3` | 48 bytes |
| `mat4` | 64 bytes |
| `dmat2` | 32 bytes |
| `dmat3` | 96 bytes |
| `dmat4` | 128 bytes |

Use `size`, `alignment` and `offset` to query exact target layout. For
example, `offset(mat3, c1) == size(vec3)`. Matrix alignment follows the
native column alignment. These types are not a promise of packed disk,
C or GPU buffer compatibility: `mat3` is not a tightly packed array of nine
floats. Use explicit packed scalar storage and vector load/store operations
where necessary. External C by-value aggregate ABI support remains subject
to the compiler's existing restrictions.

## Transpose (implemented)

```ultima
mat3 a = mat3(1,2,3,4,5,6,7,8,9);
mat3 b = transpose(a); // Columns: (1,4,7), (2,5,8), (3,6,9).
vec3 first = transpose(a)[0];
const mat4 IDENTITY_T = transpose(mat4(1));
```

`transpose` accepts exactly one native matrix of any of the six types and
returns the same type, exchanging row and column indices. It works with
stored matrices and expressions, evaluates its operand once, preserves
floating-point lane bits (including signed zero), and performs no arithmetic.
The intrinsic is a fallback name; an ordinary function may shadow it.

## Determinant (implemented)

```ultima
f32 det = determinant(mat3(1,2,3,4,5,6,7,8,10)); // -3
const f64 VOLUME_SCALE = determinant(dmat4(2)); // 16
```

`determinant(m)` accepts one native matrix, returns its scalar element type
(`f32` or `f64`), and evaluates its operand once. It supports compile-time
and runtime evaluation with the same fixed arithmetic schedule: a 2x2 minor,
first-row cofactor expansion for 3x3, and paired 2x2 minors for 4x4. It
requires no runtime allocation, division, or pivoting. No implicit fast-math
or fused operations are used. Ordinary floating-point rounding, overflow,
underflow and cancellation apply; this is not a robust singularity test for
ill-conditioned matrices. A custom function may shadow the intrinsic.

## Inverse (implemented)

```ultima
mat4 inverse_model = inverse(model);
vec4 local_position = inverse_model * world_position;
mat3 normal_matrix = transpose(inverse(mat3(model)));
```

`inverse(m)` returns the same native matrix type and evaluates its input once.
It uses fixed-size adjugate calculations with shared minors, divided by the
same determinant schedule used by `determinant`. The evaluator and LLVM
backend share the adjugate arithmetic schedule; no implicit fast-math or
heap allocation is required. It is an unchecked operation: a zero computed
determinant yields IEEE infinities and/or NaNs. Overflow, underflow and
cancellation may also produce inaccurate or non-finite results for extreme
or ill-conditioned inputs. This is not a robust linear-system solver.
A custom function may shadow the intrinsic.

## Checked inverse (implemented)

```ultima
mat4 result = mat4(1);
if (try_inverse(model, &result)) {
  vec4 local = result * world_position;
}
```

`try_inverse(matrix, output)` returns a `bool` (nodiscard). The output must
be a raw pointer to the identical native matrix type, or null. It returns
false without storing anything if the pointer is null, any input element
is non-finite, the computed determinant is zero or non-finite, or any
computed inverse element is non-finite. Otherwise it stores the complete
inverse and returns true. Arguments evaluate once in source order; input
and output may alias. Non-null pointers must refer to valid writable storage.
There is no epsilon threshold or guarantee of numerical accuracy for
ill-conditioned matrices. Overflow/underflow in the determinant may reject
mathematically invertible matrices. This is not a condition-number test.

At compile time, the output must be null or the explicit address of owned,
mutable automatic matrix storage (including fields or array elements) in
the current evaluation frame. General runtime pointers remain unavailable.

## Translation and scaling (implemented)

```ultima
mat4 model = translate(position) * scale(vec3(2, 1, 2));
vec4 world = model * vec4(local_position, 1);
dmat4 precise = translate(dvec3(1, 2, 3));
```

`translate(v)` and `scale(v)` each accept one `vec3` or `dvec3` (including
its identical explicit SIMD type) and return `mat4` or `dmat4` respectively.
Translation is the identity with column 3 set to `(v.x, v.y, v.z, 1)`.
Scaling has diagonal `(v.x, v.y, v.z, 1)` and zero off-diagonal entries.
Use `scale(vec3(s))` for uniform single-precision scaling. Negative and zero
scale factors are allowed. Components are copied without arithmetic. The
argument is evaluated once; both helpers support compile-time evaluation.
Ordinary functions and local callable names can shadow the helpers. If a
custom type shadows the required native matrix alias, the corresponding
helper cannot construct that native result.

With column vectors, `translate(t) * scale(s)` scales first, then translates.
For affine matrices, homogeneous directions (`w=0`) ignore translation;
positions (`w=1`) include it. Neither helper imposes a handedness or a
clip-space convention.

## Rotation (implemented)

```ultima
f32 angle = radians((f32)90);
mat4 model = translate(position) * rotate_y(angle) * scale(vec3(2));
mat4 arbitrary = rotate(normalize(vec3(1, 1, 0)), angle);
dmat4 precise = rotate_z(radians(90.0));
```

`rotate_x(angle)`, `rotate_y(angle)` and `rotate_z(angle)` construct
homogeneous right-handed rotations about the positive coordinate axes.
Angles are in radians; a positive quarter turn around +Z maps +X to +Y.
The scalar floating-point angle determines the result precision (`f32`
returns `mat4`, `f64` returns `dmat4`; untyped real literals default to `f64`).

`rotate(axis, angle)` uses Rodrigues' formula with a **unit** `vec3` or
`dvec3` axis. The axis determines result precision; the angle must be a
floating-point scalar implicitly convertible to that precision. Normalize
non-unit axes explicitly. Zero, non-unit or non-finite axes are not checked
and do not promise a valid rotation. No implicit normalization or epsilon
is applied. The input arguments are evaluated once in source order.
Both precisions support compile-time evaluation. Sine and cosine use the
existing precision-specific math runtime; no implicit fast-math is applied.
The axis-angle arithmetic uses the same operation schedule at compile time
and runtime. Normal platform math-library rounding differences may occur.

## Camera view matrices (implemented)

```ultima
mat4 view = look_at_rh(camera_position, target, up);
mat4 view_lh = look_at_lh(camera_position, target, up);
```

`look_at_rh(eye, target, up)` and `look_at_lh(eye, target, up)` transform
world-space positions into camera space. All three arguments must have
matching `vec3` or `dvec3` types (including equivalent explicit SIMD
spellings), returning `mat4` or `dmat4` respectively. Arguments are evaluated
once in source order. Both support compile-time evaluation.

The right-handed helper maps the forward direction to negative camera Z;
the left-handed helper maps forward to positive camera Z. Both map the eye
to the origin. The supplied up vector need not be normalized or exactly
perpendicular to the viewing direction. The helpers normalize the viewing
axis and its cross product with up, then construct the corrected up axis.
The upper-left 3x3 contains the camera basis as rows; the last column
contains negative dot products with eye. The final row is `(0,0,0,1)`.

The input must be finite, with distinct eye and target and a nonzero up
vector not parallel to the viewing direction. These are unchecked helpers:
degenerate or extreme inputs may produce non-finite or inaccurate values.
Normalization uses ordinary squared magnitude and square root; there is no
implicit fast-math or robust rescaling. Compile-time and LLVM lowering
share a rounded arithmetic schedule. No projection or clip-space depth
convention is implied by either view matrix.

## Perspective projection (implemented)

```ultima
mat4 p = perspective_rh_zo(radians((f32)60), 16.0/9.0, 0.1, 1000.0);
mat4 reversed = perspective_rh_zo_reversed_infinite(radians((f32)60), 1.5, 0.1);
```

All helpers accept vertical FOV in radians, width/height aspect ratio,
positive near distance and (except infinite variants) positive far distance.
The first argument must be a floating-point scalar and determines result
precision (`mat4` or `dmat4`). Other arguments must be implicitly convertible
numeric scalars. Arguments evaluate once in source order; compile-time
execution is supported.

| Helper | Near NDC Z | Far NDC Z |
|---|---:|---:|
| `perspective_rh_zo`, `perspective_lh_zo` | 0 | 1 |
| `perspective_rh_no`, `perspective_lh_no` | -1 | 1 |
| `perspective_rh_zo_reversed`, `perspective_lh_zo_reversed` | 1 | 0 |
| `perspective_rh_zo_reversed_infinite`, `perspective_lh_zo_reversed_infinite` | 1 | approaches 0 |

RH looks toward negative camera Z, LH toward positive Z. The matrices use
column vectors, positive X/Y scales, and clip W equal to positive forward
distance. Depth values above are after perspective division. Infinite-far
variants take exactly three arguments and map depth to near/distance.
No API-specific Y flip, viewport adjustment, depth clear or comparison is
performed; reversed-Z typically requires depth clear 0 and a greater-depth
comparison. These are unchecked helpers: finite FOV in (0, pi), positive
finite aspect and near, and finite far > near are required for valid
finite projections. Invalid/extreme input can produce non-finite or
inaccurate results. No fast-math or arbitrary epsilon is applied.

## Orthographic projection (standard library)

Orthographic projection is implemented in ordinary Ultima code rather than
as another compiler intrinsic. Include [the math library](math-library.md)
from `lib/math.hult` using a path relative to your source file. The library
provides RH/LH, zero-to-one and negative-one-to-one, and reversed-Z variants
in both precisions. Existing native camera and perspective helpers remain
available for compatibility.

See [native SIMD vectors](vectors.md) for column operations and their memory
representation.
