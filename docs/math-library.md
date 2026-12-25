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

Keep vector and matrix types, operators, masks, explicit memory access,
layout rules and operations requiring compiler semantics as language
primitives. Prefer ordinary source code for composable application-level
algorithms (camera, projection, transforms, animation, collision helpers).
The current native rotation, camera and perspective functions are retained
for compatibility; moving them out of the compiler is a separate planned
migration, ideally after namespace/overload design is settled. No existing
intrinsic is removed by this library addition. The compiler already supports
compile-time ordinary function evaluation, so library algorithms can use it
without dedicated interpreter or LLVM lowering paths.

See [headers](headers.md) and [native matrices](matrices.md).
