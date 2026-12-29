# Explicit type introspection

Type information queries inspect a type spelling and produce a typed constant during semantic analysis. They do not evaluate a value expression, instantiate a function, create a runtime type object or require a target ABI layout callback. Ordinary functions remain concrete and explicit. No generic function specialization is introduced.

```ult
alias simd f32[3] Position;
struct Particle alias Particle {
  Position position;
  f32 lifetime;
};

const SAME = same_type(Position, simd f32[3]); // true
const LANES = lane_count(Position);             // usize 3
const FIELDS = field_count(Particle);            // usize 2
const INTEGER = is_integer(i32);                 // true
```

## Queries

| Query | Result | Meaning |
| --- | --- | --- |
| `is_integer(T)` | bool | Scalar signed or unsigned integer (including native-sized integers); not bool, char, enum, or distinct integer |
| `is_float(T)` | bool | Scalar floating-point type |
| `is_bool(T)` | bool | Scalar bool |
| `is_simd(T)` | bool | Numeric SIMD vector, excluding masks |
| `is_mask(T)` | bool | Native SIMD mask |
| `is_pointer(T)` | bool | Raw pointer, including a pointer to an array |
| `is_array(T)` | bool | Fixed-size array, including multidimensional and pointer arrays |
| `is_struct(T)` | bool | Unshaped non-union aggregate type |
| `is_union(T)` | bool | Unshaped union type |
| `is_enum(T)` | bool | Unshaped nominal enum type |
| `is_distinct(T)` | bool | Unshaped nominal integer type declared by `typedef` |
| `lane_count(T)` | usize | Number of lanes in a numeric SIMD or mask type; other types are errors |
| `field_count(T)` | usize | Number of declared fields of an ordinary struct or union; constants and methods are not fields |
| `same_type(T, U)` | bool | Exact type identity, including nominal identity and all array/pointer shape information |

Predicates classify the entire type, not its element or pointee. A numeric array is not a scalar integer; a pointer array is an array, not a pointer. Callback types are distinct from raw pointers. `void` is accepted as a type, but not as an array element. `field_count` does not expose generated native matrix, view or split-layout internals. Unknown types and mismatched aggregate tags are errors, even in a predicate that would otherwise return false.

Transparent aliases share identity with their underlying type; distinct integers, records and enums do not become identical merely because their representations match. `usize` and `isize` use the compiler's existing native-width type identity. Shape spellings follow existing alias declaration rules, including literal array extents; computed extents are not accepted in these queries. No arbitrary value expressions, first-class type values, or field-name enumeration are supported. Query names are reserved in function, alias, enum and callback declarations.

```ult
alias i32[16] Row;
const A = same_type(Row, i32[16]); // true
const B = same_type(Row*, i32[16]*); // true
const C = same_type(i32*[16], i32[16]*); // false

@comptime if (same_type(Position, simd f32[3])) {
  const WIDTH = lane_count(Position);
}
```

Queries work in ordinary scalar expressions, named constants, compile-time functions, array extent expressions and explicit compile-time conditions. They are folded before LLVM code generation. Existing [`size`, `alignment`, `offset`](compile-time.md#target-abi-layout-introspection) remain the way to query target-dependent storage layout. Type introspection does not allocate or introduce hidden control flow.
