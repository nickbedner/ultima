# Fixed-size arrays

Ultima supports fixed-size arrays of the existing non-void scalar types (`i8` through `u64`, `r32`, `r64`, `bool`, `char`, and `str`).

```c
i64 main() {
  i32[5] numbers = {10, 20, 30, 40, 50};
  for (i32 i = 0; i < 5; i++)
    print(numbers[i]);
  numbers[2] = 100;
  print(numbers[2]);
  return 0;
}
```

- Array dimensions are part of the declared type syntax, preceding the variable name: `i32[5] numbers` rather than `i32 numbers[5]`.
- The length is a **positive decimal integer literal** between 1 and 4096.
- Braced initializers are **required** and must contain exactly as many expressions as the declared length.
- Elements may be read and assigned by index. Index expressions must have an integer type.
- Literal indices outside the array are compile-time errors. Computed indices are checked at runtime; an invalid index terminates the process with an error.
- Arrays are local variables with lexical scope; they may appear inside blocks and loops.
- The type-first notation is reserved for future support for array parameters, returns, and aliases, but those features are **not yet implemented**.
- Arrays are **not yet first-class values**: passing, returning, assigning, comparing, or printing an entire array is not supported. Arrays cannot be function parameters and do not decay to pointers.
- Indexed compound assignments (`items[i] += 1`) and nested/multidimensional arrays are not yet implemented.
- Strings remain immutable. `str` arrays contain references to constant UTF-8 strings.
