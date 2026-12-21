# Native-sized integers and bitwise operators

`usize` is an unsigned integer with the native pointer width. `isize` is its
signed counterpart. They are aliases of the corresponding fixed-width integer
rather than distinct nominal types: `u64` and `i64` on a 64-bit native target,
`u32` and `i32` on a 32-bit native target. The compiler currently emits native
code only. The existing `size` and `alignment` queries still return `u64`.
Pointer/address casts accept `usize` as well as the existing `u64` form.

## Operators

| Operator | Operation |
| --- | --- |
| `&` | Bitwise AND |
| `\|` | Bitwise OR |
| `^` | Bitwise XOR |
| `~` | Bitwise complement |
| `<<` | Left shift |
| `>>` | Right shift |
| `&=`, `\|=`, `^=`, `<<=`, `>>=` | Statement-only updates of scalar integer variables |

Bitwise operators require integer operands; `bool`, floating-point values,
and raw pointers are not bitwise operands. Use explicit casts when working
with addresses. `&` in a unary position remains the address-of operator.
`&&`, `||`, and `!` remain boolean operators.

AND, OR, and XOR use the safe common integer type, with integer literals
adapted to the other operand when they fit. Complement retains the operand's
width and signedness. A shift retains the left operand's type, and the count
may be any integer type. Left shifts discard bits beyond the operand's width.
Signed right shifts extend the sign; unsigned right shifts insert zero bits.
The result is computed at that width before any permitted integer widening.
For example, `(u64)1 << 63` is valid, whereas `1 << 63` is not: the latter has
an inferred `i32` left operand. Use explicit casts to select a mask's width.

Shift counts must be in the range zero through operand width minus one.
Invalid literal counts are compile-time errors; invalid computed counts cause
a runtime error. This prevents invalid LLVM shift operations. Compound shifts
use the variable's width, and their counts need not match the variable's type.

Precedence follows C. From lowest to highest: `||`, `&&`, `|`, `^`, `&`,
equality, ordered comparisons, shifts, addition/subtraction, multiplication/
division/remainder, unary operators. Parenthesize masks before comparing them.

## Examples

```ultima
usize flags = 0;
flags |= (usize)1 << 5;
flags &= ~((usize)1 << 5);
```

```ultima
usize align_up(usize address, usize alignment) {
  return (address + alignment - 1) & ~(alignment - 1);
}
```

The alignment example assumes a nonzero power-of-two alignment and that the
addition does not overflow. It does not allocate memory. Native virtual-memory
operations are not yet part of the runtime.
