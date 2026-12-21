# Integer types

Ultima provides eight fixed-width integer types:

| Signed | Range | Unsigned | Range |
| --- | --- | --- | --- |
| `i8` | -128 to 127 | `u8` | 0 to 255 |
| `i16` | -32768 to 32767 | `u16` | 0 to 65535 |
| `i32` | -2147483648 to 2147483647 | `u32` | 0 to 4294967295 |
| `i64` | -9223372036854775808 to 9223372036854775807 | `u64` | 0 to 18446744073709551615 |

## Literals and implicit conversions

Integer literals use decimal notation and may have a leading minus sign.
The literal parser accepts the complete `u64` range, and negative literals
must fit in `i64`. A literal assigned or passed to a typed destination must
fit that destination's range. Positive literal values beyond `i64` can be
stored in `u64` without a suffix.

Implicit widening is allowed only when every source value fits the destination:

- Signed to signed: wider or equal widths.
- Unsigned to unsigned: wider or equal widths.
- Unsigned to signed: only if the signed destination is **strictly wider**.
- Signed to unsigned: never implicitly (even if the runtime value is positive).

An integer literal is checked against its destination separately, so `u8 x = 255;`
is valid. Implicit narrowing, even for constant variables, is rejected.
Explicit numeric casts are available; see [Memory primitives](memory-primitives.md).

## Expressions

Arithmetic follows Ultima's existing destination-width rule: the assigned
or returned type determines the arithmetic width. Without a destination,
the compiler infers a safe common type; a literal can use the other operand's
type if its value fits. Mixed signed/unsigned expressions with no safe common
integer type (such as `i64` combined with `u64`) are rejected.

Unsigned relational comparisons and `/`/`%` use unsigned LLVM instructions;
signed comparisons and division use signed LLVM instructions. All integer
sizes are supported by `print`, including signed and unsigned 64-bit values.

Division/remainder by zero are guarded at runtime when the divisor is dynamic,
and rejected at compile time for literal zero. Signed MIN / -1 also causes a
runtime error instead of undefined LLVM division behavior.

Arithmetic uses fixed-width LLVM integers; this iteration does not add checked
addition/subtraction/multiplication overflow or literal suffixes.

## Example

```c
u64 identity(u64 value) {
  return value;
}

i64 main() {
  u8 count = 255;
  i16 wider = count;
  u64 maximum = 18446744073709551615;

  print(wider);
  print(identity(maximum));
  return 0;
}
```
