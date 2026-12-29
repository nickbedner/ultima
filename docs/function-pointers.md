# Function pointers

A `callback` declaration names a native function-pointer type. Declare the type before using it. Parameter names in the declaration are optional; the type does not store them at runtime.

```c
callback i32 binary_op(i32, i32);

internal i32 add(i32 a, i32 b) @expression {
  a + b;
}

internal i32 subtract(i32 a, i32 b) @expression {
  a - b;
}

i32 apply(binary_op op, i32 a, i32 b) @expression {
  op(a, b);
}

i64 main() {
  binary_op op = add;
  print(apply(op, 10, 3));
  op = &subtract;
  print(op(10, 3));
  return 0;
}
```

The callback type represents one native function address. The `*` is not needed in the variable declaration; `binary_op*` instead means a pointer to a stored callback value. A compatible function name or its address can be assigned in a context that specifies the callback type. No closure, captured variables, allocation, or dispatch metadata is generated.

Callback values can be stored in variables, arrays, struct fields, and global or persistent storage, passed to functions and returned from functions. Callback values can be compared for equality or inequality to values of the same type, compatible function names, and `null`. A null callback is not callable: the programmer must check it where necessary. The compiler does not insert an automatic null check.

```c
struct dispatch alias dispatch {
  binary_op calculate;
};

global dispatch api = {add};

// api.calculate(5, 3) passes exactly two arguments.
```

Calling a callback field does not pass an implicit instance pointer. Ordinary struct methods continue to have their existing receiver semantics. To supply state to a callback, declare and pass an explicit pointer parameter.

## Type checking and attributes

Function assignment checks the exact return type, parameter count, parameter types and raw pointer depth (including nominal struct identities). Callback types are nominal: separately declared callback types are distinct, even if their signatures are identical. Function references require a contextual callback type; arbitrary function-address casts are not supported.

```c
callback i32 checked_op(i32, i32) @nodiscard;
```

Calling a `@nodiscard` callback without consuming its result is an error. A `@nodiscard` function cannot be assigned to a callback type that lacks the attribute. An ordinary compatible function can be assigned to a `@nodiscard` callback type, in which case calls through that type must use the result. `@expression` is an implementation-body modifier, not a callback type attribute.

## Native interoperability and limitations

Callback signatures use the platform's default native calling convention. The supported by-value signature types are `i32`, `u32`, `i64`, `u64`, native-sized integer aliases, `r32`/`f32`, `r64`/`f64`, previously declared callback types, and `str` parameters. `void` is allowed as a return type. Raw data pointers (including pointers to structs) are supported. Small integers, booleans and structs by value, array-view parameters, variadic callbacks and custom calling conventions are not yet supported. An external declaration can accept or return a callback value; its ABI must match the actual C signature. Direct conversion between data pointers or integers and callback addresses, bound method pointers, and closures are not implemented. Callback parameter arrays and callback type declarations are dynamic. Callback type IDs occupy their own compilation-local range (up to 536,870,912 IDs, subject to available memory and backend resources). Parameter counts are bounded by addressable compiler storage, the signed count range and native backend resources.

`size` and `alignment` use the native pointer layout. The programmer is responsible for the lifetime of code addresses, especially when external libraries can be unloaded. There is no allocation strategy or runtime ownership system associated with callbacks.
