# Custom operators

Ordinary structs may define a binary arithmetic or comparison operator as a member:

```ult
struct Pair alias Pair {
  i32 x, y;
  Pair operator +(Pair rhs) {
    Pair result = {x + rhs.x, y + rhs.y};
    return result;
  }
  Pair operator *(i32 rhs) {
    Pair result = {x * rhs, y * rhs};
    return result;
  }
};
```

Operators `+`, `-`, `*` and `/` dispatch on the nominal type of the left
operand. Multiple declarations of the same operator may differ in their right-operand type.
The right operand is an ordinary value parameter checked with the normal
function argument conversion rules. Return types may differ from the receiver
(e.g. matrix times SIMD vector). The implicit receiver is a by-value copy,
not the pointer receiver used by ordinary methods. Unqualified fields refer
to that copy, and lexical locals shadow them. A body may modify its copy,
but this does not change the original record. Explicit pointer fields can
still alias external memory.

The semantic pass rewrites the expression to a direct call with the left
and right operands, evaluated once in that order. The generated function
has private linkage. The existing aggregate ABI and compile-time evaluator
are reused, with the usual compile-time value restrictions. Operators do not
allocate backing storage, implicitly change the operand, or require runtime
lookup. Temporary result fields and nested expressions work with ordinary
value rules. Built-in scalar, SIMD and matrix operators are unchanged.

## Comparisons

```ult
struct Key alias Key {
  u64 value;
  bool operator ==(Key rhs) @expression { value == rhs.value; }
  bool operator <(Key rhs) @expression { value < rhs.value; }
};
```

All six comparison operators (`==`, `!=`, `<`, `<=`, `>` and `>=`) are
supported. They require a scalar `bool` return type (transparent aliases of
`bool` are equivalent), and the same one-value-parameter rule as arithmetic.
Each operator must be declared independently; the compiler does not synthesize
`!=` from `==`, reverse comparisons, or impose ordering laws. Ordinary builtin
comparisons keep their existing semantics, including SIMD mask results.

## Multiple signatures

```ult
alias simd f32[2] V2;
struct Matrix2 alias Matrix2 {
  V2[2] columns;
  simd f32[2] operator *(simd f32[2] rhs) @expression {
    columns[0]*rhs.x + columns[1]*rhs.y;
  }
  Matrix2 operator *(f32 rhs) {
    Matrix2 result = {{columns[0]*rhs, columns[1]*rhs}};
    return result;
  }
};
```

A set is resolved using ordinary function overload rules: exact parameter
matches outrank permitted implicit conversions; equally ranked candidates are
ambiguous. Transparent aliases do not distinguish signatures, and return types
alone cannot distinguish them. Each overloaded definition receives a unique
private LLVM symbol. The left operand selects the owning structure; the right
operand selects the signature. Both operands are evaluated once in source order.
Ordinary methods remain non-overloadable in this stage.

## Unary operators

```ult
struct Pair alias Pair {
  i32 x, y;
  Pair operator -() { Pair result = {-x, -y}; return result; }
  bool operator !() @expression { x == 0 && y == 0; }
  Pair operator ~() { Pair result = {~x, ~y}; return result; }
  Pair operator -(Pair rhs) { Pair result = {x-rhs.x, y-rhs.y}; return result; }
};
```

Negation `-`, logical not `!` and bitwise complement `~` can be defined
with zero explicit parameters. The operand is evaluated once and passed by
value, and the result is an ordinary value. `!` must return scalar `bool`;
`-` and `~` may return other supported value types. Unary minus and binary
subtraction have separate signatures and private symbols. There is no
implicit derivation between operators. Unary plus is not a language operator;
address-of and dereference retain their existing semantics. Compile-time
execution uses the same ordinary function evaluator as binary operators.

## Read indexing

```ult
alias simd f32[2] V2;
struct Matrix2 alias Matrix2 {
  V2[2] columns;
  V2 operator [](usize index) { return columns[index]; }
};
```

`matrix[i]` selects a value overload with one integer index parameter. The
receiver and index are evaluated once in source order. Overloads may differ
in index type under the same ordinary overload ranking rules. The operator
can return a scalar, SIMD value or nominal record; chained reads such as
`matrix[i][j]` and `make_matrix()[i].x` use normal value-selection semantics.
The compiler does not impose an extent on a user-defined operator: the body
is responsible for its index policy, and any built-in array access inside it
retains its ordinary bounds checks. Index results cannot be assigned to,
borrowed or addressed, including nested result fields. Compile-time execution
reuses the ordinary function evaluator. Native array, pointer, SIMD and split
layout indexing retain their existing meanings.

## Writable indexing

```ult
struct WritableMatrix alias WritableMatrix {
  V2[2] columns;
  V2* operator [](usize index) { return &columns[index]; }
};
```

A single-level non-void pointer return changes indexing into an addressable
place: `matrix[i]` implicitly dereferences the pointer returned by the operator.
The receiver is passed by address, like a mutable method, not copied. This
allows `matrix[i] = value`, `matrix[i][j] = scalar`, component updates,
ordinary supported compound assignments and `&matrix[i]`. The receiver and
index are evaluated once per selection, in that order. Constants, temporary
receivers and noncontiguous split records cannot be used. Pointer lifetime,
validity and the index policy belong to the operator's author; built-in array
access in the body is still bounds checked. Writable indexing is runtime-only.
A structure may declare one pointer-returning indexing signature, or a set of
value-returning signatures, but cannot mix the two in this stage.

## Compound assignment

`a += b`, `a -= b`, `a *= b`, and `a /= b` resolve the corresponding binary
operator using ordinary overload rules. Its return type must be identical to
the destination's nominal type (transparent aliases remain identical). The
compiler selects the destination once, reads its old value, evaluates the
right operand, calls the selected operator with the old value and the right
operand, then stores the result back to the original destination. This works
with variables, contiguous nested fields, array elements, raw dereferences
and writable custom indexing. Constants and temporary values are not writable.
Contiguous compile-time places also support these updates; raw-pointer places
remain runtime-only. Whole noncontiguous split records are not yet supported
for custom compound updates. Built-in matrix and SIMD updates are unchanged.

## Explicit symmetric scalar operators

```ult
struct Scale alias Scale {
  f32 value;
  Scale operator *(f32 rhs) @symmetric {
    Scale result = {value * rhs}; return result;
  }
};
```

`scale * 2.0` and `2.0 * scale` select the same implementation. Only
binary `+` and `*` signatures with a numeric scalar parameter may carry
`@symmetric`. The attribute is per signature: unmarked overloads do not
participate in scalar-left dispatch. The existing overload ranking applies
among marked signatures; ambiguity is an error. The compiler evaluates the
scalar-left expression before the struct-right expression, then passes the
values in the declared receiver/parameter order. The receiver remains a
value copy. The attribute is a programmer assertion of symmetric behavior,
not a proof or a license to reorder evaluation. Compile-time evaluation
supports the same operation. Native scalar, SIMD and matrix rules remain
unchanged. Reverse vector/record operators and noncommutative reversal are
not provided.

## Designated inline array indexing

```ult
alias simd f32[4] Column;
struct Matrix alias Matrix {
  @index Column[4] columns;
};
```

`matrix[i]` is lowered to `matrix.columns[i]` before ordinary array checking.
The designated field may appear anywhere in an ordinary struct. Exactly one
fixed-size inline array field may be designated, and a custom `operator []`
cannot coexist with it. The attribute cannot apply to a union, scalar, raw
pointer, method, constant, or comma-separated group of fields. The ordinary
array shape determines the result and bounds; multidimensional rows, pointer
array slots and SIMD columns retain their existing semantics. Writes, address
operations, compound assignments and compile-time reads/updates follow the
same rules as explicit field indexing. Temporaries may be read, but their
storage cannot be borrowed or modified. There is no new runtime layout,
function call, implicit allocation, or ownership policy.

## Custom indexing setters

```ult
struct Table alias Table {
  i32[4] items;
  i32 operator [](usize i) { return items[i]; }
  void operator []=(usize i, i32 value) { items[i] = value; }
};
```

`table[i] = value` calls the setter with the address of the receiver, the
index, and the value. Each is evaluated once in source order. The setter
must return void, take an integer index and a scalar, SIMD or ordinary
record value, and use a mutable contiguous receiver. Bounds and validation
inside the setter are the author's responsibility. An optional value getter
can coexist; a pointer-returning getter or `@index` cannot. A setter-only
structure is write-only through bracket syntax. One setter signature per
structure is currently supported. This is a runtime-only direct assignment;
compound updates, nested member writes through a getter and taking an element
address are not provided. No implicit allocation or ownership is introduced.

Not yet supported: separately declared
compound assignment operators, general pointer/array operator parameters or
returns (other than the writable index result). Native game mathematics
remains available pending source-level library replacements.
