# Floating-point types

`f32` and `f64` are equivalent spellings of `r32` and `r64`.

Ultima supports two IEEE-754 real-number types:

| Type | Representation | Significant decimal digits (approx.) |
| --- | --- | --- |
| `r32` | 32-bit binary floating point | 6–9 |
| `r64` | 64-bit binary floating point | 15–17 |

Decimal literals include `1.25`, `.5`, `3.`, `2e3`, and `1.25e-4`.
Without a destination type, decimal literals have `r64` precision. Within
an `r32` destination, a literal is rounded to `r32` if its magnitude fits.
`print()` uses nine significant digits for `r32` and 17 for `r64`, which
may display decimal rounding details.

Operations: `+`, `-`, `*`, `/`, unary `-`, comparisons, `+=`, `-=`, `*=`,
`/=`, `++`, and `--`. `%` and `%=` remain integer-only. Floats work as
function parameters, returns, variables and loop counters. Boolean conditions
still require `bool` (no numeric truthiness).

## Conversion rules

- `r32` widens implicitly to `r64`.
- Signed or unsigned integers of 8 or 16 bits widen exactly to either real type.
- Signed or unsigned 32-bit integers widen exactly to `r64`, not `r32`.
- 64-bit integer variables do not implicitly convert to real types.
- Integer **literals** can initialize a floating-point value if their
  magnitude is at most 2^24 for `r32`, or 2^53 for `r64`. These conservative
  rules guarantee exact representation, but do not accept every individually
  representable larger integer.
- Decimal literals may initialize `r32` with rounding when they are finite
  and within range; `r64` variables do not implicitly narrow to `r32`.
- Float-to-integer and float-to-bool conversions are never implicit.
- For arithmetic with an explicit numeric destination type, the operands are
  evaluated in the destination's type; outside a destination, the compiler
  selects a common operand type where safe conversion is available.

Comparisons use IEEE-754 behavior: comparisons involving NaN are false, except
`!=`, which is true. Division by zero follows IEEE-754 (infinities and NaNs),
unlike the existing checked integer division semantics. Floating-point overflow
checks for arithmetic operations are not yet implemented.

Explicit numeric casts are available; see [Memory primitives](memory-primitives.md).
`r32`/`r64` suffixes, floating remainder and bitwise floating-point operations
are not implemented yet.

Native scalar and vector `sqrt`, `abs`, `floor`, `ceil`, `trunc`, `round`,
`reciprocal_approx`, and `rsqrt_approx` are documented in
[Vector mathematical intrinsics](vectors.md#mathematical-intrinsics). The
approximate operations require `f32`; precise rounding operations retain the
operand's floating-point type.

The precise mathematical intrinsics and `fma` can also execute during
compilation, using the operand precision. Hardware-dependent reciprocal
estimates remain runtime-only.
