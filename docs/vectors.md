# Native SIMD vectors

The language keyword is `simd`, replacing the former `vector` spelling.
For example, `simd f32[8]` is an eight-lane floating-point SIMD value.
The old keyword is no longer reserved. Existing `vector_load_*` and
`vector_store_*` intrinsics retain their names, as do masks and `@vectorize`.
Built-in `vec2`, `vec3`, and `vec4` game-math aliases remain planned, not yet
available. Native three-lane values are now supported directly.

A vector is a fixed-width numeric value, distinct from a fixed-size array and
from a structure. Its element type and lane count are part of its type.

```ultima
simd f32[4] add(simd f32[4] a, simd f32[4] b) {
  return a + b;
}

i64 main() {
  simd f32[4] a = {1.0, 2.0, 3.0, 4.0};
  simd f32[4] b = {2.0, 3.0, 4.0, 5.0};
  simd f32[4] c = add(a, b);
  print(c[2]);
  c[0] = 10.0;
  return 0;
}
```

## Types and operations

Elements may be signed or unsigned integer types (including native-sized
integers), or `f32`/`f64` (`r32`/`r64`). Lane counts are integer literals,
either three or powers of two from 2 to 64; total vector width may not exceed 512 bits.
Boolean, character, pointer, enum, structure and vector elements are excluded.
A braced initializer must provide exactly one scalar expression per lane.
Each expression follows ordinary implicit scalar conversion rules.

Except for shift counts, binary operands must have identical vector types. Addition, subtraction and
multiplication operate independently on all lanes. Floating-point vectors
also support division. Integer vectors support bitwise AND, OR and XOR.
Integer arithmetic wraps independently per lane at the element width.
There is no implicit broadcasting or vector conversion except for uniform shift counts.

## Explicit broadcasts and conversions

```ultima
simd f32[4] factor = (simd f32[4])2.0;
simd i16[4] counts = {1, 2, 3, 4};
simd f32[4] values = (simd f32[4])counts;
simd f32[4] scaled = factor * values;
simd i32[4] truncated = (simd i32[4])scaled;
```

A cast from a numeric scalar converts the scalar to the vector element type
and replicates it into every lane. The scalar expression executes only once.
A cast between numeric vectors converts corresponding lanes independently;
the lane counts must match, but element widths and signedness may differ.
These are numeric conversions, not bit reinterpretations. Integer casts
truncate or extend exactly like scalar casts. Float-to-integer conversions
truncate toward zero and check every lane before conversion; NaN, infinity,
and out-of-range results cause the existing arithmetic runtime error.
To convert a vector to a scalar, select a lane explicitly. Casts cannot
change the number of lanes or broadcast pointers, booleans or enums.
Global, persistent and thread-local vectors accept braced constant initializers,
named vector constants, or explicit `@comptime` vector expressions.


Assigning one vector to another copies the value. Native Ultima functions
can accept and return vectors by value, including across separately compiled
units. By-value vector types in external C functions or callback signatures
are not currently supported.

## Storage and layout

Vectors may be local, global, persistent, thread-local, structure members,
non-first union members, array elements, or pointer targets. For example:

```ultima
global align(64) simd f32[4] origin = {0.0, 0.0, 0.0, 0.0};
simd f32[4][2] values = {{1.0, 2.0, 3.0, 4.0}, {5.0, 6.0, 7.0, 8.0}};
```

A vector stored in an addressable place supports scalar lane reads and
assignments using zero-based indexing. Lane indices are checked like array
indices. Literal out-of-range indices are compilation errors; dynamic
out-of-range indices cause a runtime bounds error. A lane address may be
obtained with `&`; the ordinary pointer lifetime and alignment rules apply.
A vector returned as a temporary must first be stored before indexing it.

`size` and `alignment` use the native LLVM target layout. For example,
`size(simd f32[4])` is 16 bytes. Alignment may depend on the target.
On the supported x86-64/ARM64 native layouts, `simd f32[3]` has three
logical lanes but occupies 16 bytes with 16-byte ABI alignment; `mask[3]`
has three byte lanes and four bytes of ABI storage. Padding is not an
addressable lane and does not participate in arithmetic, bitcasts or
reductions. An array of `simd f32[3]` therefore has a 16-byte stride.
Use explicit vector loads/stores on a scalar array for tightly packed
three-float data (12-byte payload, no fourth scalar access).
Vectors are lowered to LLVM fixed-vector types; the target may use one
SIMD instruction, several instructions, or scalar instructions. Vector width
does not request a particular processor feature (such as AVX or AVX-512).

## Comparison masks and selection

```ultima
simd f32[4] a = {1.0, 5.0, 3.0, 8.0};
simd f32[4] b = {2.0, 4.0, 6.0, 7.0};
mask[4] greater = a > b;
simd f32[4] maximum = select(greater, a, b);
```

Numeric vectors of identical types support `==`, `!=`, `<`, `<=`, `>` and
`>=`. Each comparison produces one boolean lane per input lane. Signed
and unsigned integers compare according to their element type. Floating
comparisons follow scalar IEEE behavior: comparisons with NaN are false
except for `!=`, which is true. Positive and negative zero compare equal.

Masks are distinct from numeric vectors and scalar booleans. Lane counts
are three or literal powers of two from 2 to 64. Each lane occupies one byte (0 or
1), and layout queries use the native LLVM target layout. A mask can be
initialized with a braced list of booleans, copied, stored in aggregates,
and passed to and returned from native functions. Lanes can be read and
assigned using checked indexing. A mask lane cannot be addressed as a
`bool*`, but a whole mask can be addressed. Use `&`, `|`, `^` and `!` for
lane-wise AND, OR, XOR and negation. Scalar `&&`, `||` and conditions do
not accept a mask; select a lane explicitly for a scalar boolean.

`select(m, a, b)` chooses a lane from `a` when the mask lane is true and
from `b` otherwise. Both value operands must have identical numeric vector
or mask types, with the same lane count as `m`. All three arguments are
evaluated once, left to right, including both value operands. It is not
short-circuit control flow. The result must be used. A user-defined function
or local with the name `select` shadows the intrinsic. The word `mask` is
now reserved as a type keyword; rename old identifiers with that spelling.
LLVM receives vector comparisons and vector selection; actual machine
instructions depend on the target. Mask arithmetic and numeric casts to
or from masks are not supported; `select` can explicitly map true and
false lanes to numeric values.

## Shuffling and swizzling

```ultima
simd f32[4] a = {1.0, 2.0, 3.0, 4.0};
simd f32[4] b = {5.0, 6.0, 7.0, 8.0};
simd f32[4] reversed = shuffle(a, 3, 2, 1, 0);
simd f32[4] mixed = shuffle(a, b, 0, 4, 1, 5);
simd f32[2] pair = shuffle(a, 2, 3);
```

`shuffle(a, indices...)` selects lanes from one vector. `shuffle(a, b,
indices...)` selects lanes from the conceptual concatenation of two identical
vector or mask types: indices `0..N-1` select the first source and `N..2*N-1`
select the second. Indices must be nonnegative compile-time integers and may
repeat. The count determines the result width, subject to existing vector
and mask limits. Source expressions execute once, left to right. Indices
never execute at runtime. The result must be used. A user-defined function
or local named `shuffle` shadows the intrinsic. Shuffles lower to LLVM's
native shuffle-vector operation; the compile-time evaluator also supports shuffles.

## Horizontal reductions and dot products

```ultima
simd f32[4] a = {1.0, 2.0, 3.0, 4.0};
simd f32[4] b = {2.0, 3.0, 4.0, 5.0};
f32 sum = reduce_add(a);        // 10
f32 minimum = reduce_min(a);    // 1
f32 maximum = reduce_max(a);    // 4
f32 product = dot(a, b);       // 40
bool any_large = any(a > (simd f32[4])3.0);
bool all_positive = all(a > (simd f32[4])0.0);
```

`reduce_add`, `reduce_min`, and `reduce_max` accept a numeric vector and
return its element type. `dot` accepts two identical numeric vectors,
multiplies corresponding lanes, and reduces the products by addition.
Integer addition and multiplication wrap at the element width; no implicit
widening occurs within a reduction. Signed and unsigned min/max compare
according to the element type. Use an explicit wider vector cast first
when a wider integer accumulator is required.

Addition uses an adjacent-pair tree: four lanes reduce as
`(a[0] + a[1]) + (a[2] + a[3])`, with the same recursive grouping for
larger widths. Three lanes reduce as `(a[0] + a[1]) + a[2]`; the unpaired lane is carried forward unchanged. Floating-point operations retain the element precision and
are not reassociated or fused into multiply-add. Min/max propagate NaN
(NaN payload and signaling behavior are not specified); of equal zeroes,
min chooses negative zero if present and max chooses positive zero if
present. Infinities compare normally.

`any` and `all` accept a mask and return a scalar bool. `any` is true if
at least one lane is true; `all` is true only if every lane is true.
Arguments are evaluated once, left to right. Results must be used.
User-defined functions or locals with these names shadow the intrinsics.
Reductions use native LLVM shuffle and vector operations, with no required
runtime library. The same operations and numerical rules apply in the compile-time interpreter.

## Current scope

Vector and mask values, selection, shuffling, reductions, saturation, rotations
integer bit manipulation, precise mathematical intrinsics and FMA can execute during compilation (see below).
Bitcasts, hardware-dependent estimates and raw vector memory operations
are still runtime-only.
Layout queries on vector types and static literal initializers remain available. Vector integer division,
numeric unary operators and compound assignments are not yet implemented. Existing arrays retain their original
semantics; ordinary user-defined `vec3` and `vec4` structures are not vector types.

## Explicit vector memory access

```c
align(16) f32[4] source = {1.0, 2.0, 3.0, 4.0};
f32[4] destination = 0.0;
simd f32[4] a = vector_load_aligned(source, 4, 16);
vector_store_unaligned(destination, a);
```

- `vector_load_unaligned(address, lanes)`
- `vector_load_aligned(address, lanes, alignment)`
- `vector_store_unaligned(address, value)`
- `vector_store_aligned(address, value, alignment)`

The load result's numeric element type comes from the scalar pointer or
array, and its width from the compile-time lane count. A store requires
an exactly matching numeric vector, and infers the lane count from it.
Known array bounds are checked against the full vector width. For raw
pointers or unsized borrowed arrays the caller must guarantee accessible
storage for all lanes; taking the address of one array element does not
carry the remaining array bounds. Constant arrays cannot be borrowed.
Masks and arrays of vectors are not accepted by these intrinsics.

Unaligned operations use LLVM alignment 1 and permit any byte alignment.
Aligned operations require a compile-time positive power-of-two alignment
in bytes, at most 2^29. The specified alignment is a caller guarantee,
not a runtime check: violating it is undefined behavior. The pointer must
refer to valid readable or writable memory covering all lanes. These are
ordinary, non-atomic accesses. Address and store value expressions execute
once, in that order. No heap allocation or intermediate array is required.
A user declaration with the same name shadows the intrinsic. Vector memory
operations cannot execute at compile time.

## Bit reinterpretation

```c
simd f32[4] a = {1.0, 2.0, 3.0, 4.0};
simd u32[4] bits = bitcast(simd u32[4], a);
simd u8[16] bytes = bitcast(simd u8[16], a);
simd f32[4] roundtrip = bitcast(simd f32[4], bytes);
u32 scalar_bits = bitcast(u32, (f32)1.0);
```

`bitcast(type, value)` reinterprets the bits of a numeric scalar or vector
as another numeric scalar or vector of exactly the same total bit width.
Unlike numeric casts, it performs no arithmetic conversion, rounding,
range checks or broadcasting. Lane counts may differ. The operand is
inferred using ordinary expression rules and evaluated once. A bare
floating-point literal has type f64; explicitly cast it to f32 first
when a 32-bit representation is required. Reshaping lanes follows the
native target's endianness. The compiler uses LLVM bitcast directly.

Masks, enums, pointers, arrays, structs, unions and callbacks are not
valid bitcast operands or targets. The call spelling `bitcast(...)` is
contextual syntax like `size(...)`, not an overloadable function call.
Bitcasts work during runtime and compile-time evaluation. Use `const` or
`@comptime` to fold a bitcast for static storage initialization. Pure bitcasts
and copies preserve all bits, including floating-point NaN payloads. Arithmetic
and numeric conversions do not guarantee payload preservation. Unevaluated
layout queries can inspect their result type.

## CPU and instruction-set selection

The default target machine is unchanged: LLVM chooses the generic baseline
for the compiler's native architecture and operating system. Wider vectors
can be lowered to several smaller instructions when necessary. Explicit CPU
options let the programmer select a higher instruction-set baseline:

```powershell
Ultima.exe main.ult --cpu generic
Ultima.exe main.ult --cpu native
Ultima.exe main.ult --cpu x86-64
Ultima.exe main.ult --cpu x86-64-v3
Ultima.exe main.ult --cpu x86-64 --features +avx2,+fma
Ultima.exe main.ult --cpu native --features -avx512f
```

`generic` is equivalent to omitting `--cpu`. `native` asks LLVM for the host
CPU name and detected feature set. The explicitly named x86-64 profiles are
available only on x86-64 targets: `x86-64` (baseline SSE2), `x86-64-v2`
(SSE4.2-class baseline), `x86-64-v3` (AVX2/FMA-class baseline), and
`x86-64-v4` (core AVX-512 baseline). These profiles also require the other
features of their respective x86-64 ISA levels, not just the examples shown.
Arbitrary CPU model names are deliberately not accepted.

`--features` accepts a comma-separated list without spaces; each name must
start with `+` (enable) or `-` (disable). It can be used without `--cpu`.
Explicit flags are passed after the host feature set for `native`. LLVM
resolves feature dependencies in list order; disabling a prerequisite may
also disable dependent features. The supported explicit feature names are:

- x86-64: `sse`, `sse2`, `sse3`, `ssse3`, `sse4.1`, `sse4.2`, `avx`,
  `avx2`, `fma`, `f16c`, `avx512f`, `avx512cd`, `avx512bw`, `avx512dq`,
  `avx512vl`, `avx512ifma`, `avx512vbmi`, `avx512vbmi2`, `avx512vnni`,
  `avx512bitalg`, `avx512vpopcntdq`, `avx512bf16`, `avx512fp16`.
- AArch64: `neon`, `dotprod`, `fullfp16`, `fp16fml`, `bf16`, `i8mm`,
  `sve`, `sve2` (fixed-width Ultima vectors; no scalable vector types).

Disabling baseline SSE/SSE2 on x86-64 or NEON on AArch64 is rejected.
Other native architectures currently support only `generic` and `native`.
Unknown profiles, unknown feature names, malformed lists and duplicate
options fail with a command-line diagnostic. These are deliberately limited
lists, not all LLVM target-specific tuning switches.

The selected options apply to the same target machine used for compile-time
layout queries, file-scope conditional evaluation, and object emission.
`--check` accepts them without emitting code. `-c`, `--depfile`, and
`--header-cache` continue to work. Token caching remains independent of CPU
selection. The target triple and operating system are not changed. No
cross-compilation or runtime dispatch is introduced.

**Compatibility:** Explicit CPU profiles and feature flags are promises about
the deployment CPU and OS, not runtime hardware checks. A generated program
can fail with an illegal instruction on an incompatible machine. Use the
same CPU/feature options for all separately compiled Ultima objects that
share functions or data, particularly vector-valued arguments and returns;
vector calling conventions may differ between ISA levels. Rebuild objects
when the options change. The C runtime and external C sources are still
compiled using the existing linker-driver options. Enabling FMA permits
its instruction set but does not introduce implicit fused operations or
fast-math semantics. No automatic per-function target selection is included.

## Explicit fused multiply-add

`fma(a, b, c)` computes `a*b+c` with one rounding, independently for each
lane of a floating-point vector. It also accepts scalar `f32` and `f64`:

```c
f32 fused(f32 a, f32 b, f32 c) @expression {
  fma(a, b, c);
}

simd f32[4] fused_vector(simd f32[4] a, simd f32[4] b,
                          simd f32[4] c) @expression {
  fma(a, b, c);
}
```

Typed operands must have identical floating-point types. Decimal literals
in a scalar call adopt the precision of its typed operands; a call with
only decimal literals has type `f64`. No implicit scalar broadcasting or
mixed-precision conversion occurs. Explicit casts can be used to match
operands. The arguments execute once each, left to right. The result must
be used. A user-defined function or callable named `fma` shadows the
intrinsic, just as with the existing vector intrinsics.

The compiler emits `llvm.fma`, not `llvm.fmuladd`, so fusion is required
rather than optional. Ordinary `a*b+c` and dot products retain their
existing non-fused semantics, even when the target supports FMA. NaN,
infinity, and signed-zero behavior follow the floating-point operation;
NaN payload selection is not guaranteed. This intrinsic does not enable
fast math, reassociation, or runtime CPU dispatch.

On compatible targets, LLVM can emit native fused instructions. On a
baseline CPU without hardware FMA, LLVM can lower the operation to scalar
math-library calls instead. Ultima's executable linker includes `-lm` on
POSIX; when linking compile-only Ultima objects with an external driver,
include `-lm` where required. Windows relies on the platform C runtime.
Hardware-specific object files must only run on compatible CPUs.

FMA is also supported during compile-time evaluation, using the host C math
libraries at the operand precision (`fmaf` for `f32`, `fma` for `f64`).
Use a `const` declaration or `@comptime` to evaluate it for static initialization.
Unevaluated layout queries may inspect its result type.

## Mathematical intrinsics

The following operations preserve their operand type and apply independently to
all lanes. They also accept scalar operands:

| Intrinsic | Operation | Types |
| --- | --- | --- |
| `sqrt(x)` | Square root | `f32`, `f64` |
| `abs(x)` | Absolute value | All numeric types |
| `floor(x)` | Round toward negative infinity | `f32`, `f64` |
| `ceil(x)` | Round toward positive infinity | `f32`, `f64` |
| `trunc(x)` | Round toward zero | `f32`, `f64` |
| `round(x)` | Round to nearest, ties away from zero | `f32`, `f64` |
| `reciprocal_approx(x)` | Estimate `1/x` | `f32` only |
| `rsqrt_approx(x)` | Estimate `1/sqrt(x)` | `f32` only |

```c
simd f32[4] a = {1.0, 4.0, 9.0, 16.0};
simd f32[4] roots = sqrt(a);
simd f32[4] inverse_roots = rsqrt_approx(a);
f32 length = sqrt(dot(a, a));
```

The precise operations lower to the corresponding LLVM math intrinsics (integer
absolute value uses compare/select with wrapping negation). Rounding functions
return floating-point values, not integers. Floating-point `abs` clears the sign
bit; signed integer `abs` wraps at the original width, so the minimum signed
integer remains unchanged. Unsigned integer `abs` returns its operand. No
fast-math flags are introduced. Decimal literals have their normal inferred
precision (`f64`); use `sqrt((f32)4.0)` or a typed variable for `f32`.

The approximate operations deliberately have a different contract. On x86-64,
SSE reciprocal and reciprocal-square-root estimate instructions are used, in
128-bit chunks for wider vectors. For normal finite inputs with normal results
(the reciprocal square root also requires a positive input), the SSE estimates
have a relative error of at most 1.5 * 2^-12. Subnormal inputs and outputs may
be treated as zero by the hardware. Do not rely on matching exact division or
square-root results, particular NaN payloads, or bitwise-identical results on
different targets. On other native architectures the current fallback uses
ordinary floating-point division, preceded by square root for `rsqrt_approx`.
This fallback is not a hardware estimate and has not been tested on AArch64.
Use ordinary division and `sqrt` for portable, non-approximate arithmetic.

All intrinsics evaluate their operand exactly once and are `@nodiscard`.
User-defined callables of the same names take precedence. The six precise
intrinsics also execute during compilation; hardware-dependent approximation
intrinsics remain runtime-only. The existing system math-library fallback
linking applies where LLVM needs scalar math calls.

## Runtime CPU feature detection

`cpu_supports(feature)` returns `bool` for a `cpu_feature` value. The enum
is built in, with an underlying `u8` representation. No header is needed.
It is a runtime query, not a compile-time query and not a query of `--cpu`
or `--features`. An ordinary function with the same name shadows the
intrinsic. Unknown enum values return false. The argument is evaluated once.

```c
if (cpu_supports(cpu_feature.AVX2) && cpu_supports(cpu_feature.FMA)) {
  // Choose a compatible implementation.
} else {
  // Choose a baseline implementation.
}
```

The x86-64 implementation checks CPUID leaf availability and XGETBV only
when XSAVE and OSXSAVE are advertised. AVX, AVX2, FMA and F16C require OS
support for XMM and YMM state; AVX-512 additionally requires opmask and
ZMM state and AVX512F. The feature names are `SSE`, `SSE2`, `SSE3`, `SSSE3`,
`SSE41`, `SSE42`, `AVX`, `AVX2`, `FMA`, `F16C`, `AVX512F`, `AVX512CD`,
`AVX512BW`, `AVX512DQ`, `AVX512VL`, `AVX512IFMA`, `AVX512VBMI`,
`AVX512VBMI2`, `AVX512VNNI`, `AVX512BITALG`, `AVX512VPOPCNTDQ`,
`AVX512BF16`, and `AVX512FP16`.

AArch64 Linux checks OS-provided HWCAP/HWCAP2 for `NEON`, `DOTPROD`,
`FULLFP16`, `FP16FML`, `BF16`, `I8MM`, `SVE`, and `SVE2`, when the
platform headers expose those flags. AArch64 Windows and macOS report
baseline NEON only; other features conservatively return false. Other
architectures return false. x86 and ARM features are not interchangeable.

The query uses the existing runtime C source; it needs no additional
library. External hosts linking object files which use the intrinsic must
provide `rt_cpu_supports` from the runtime. There is no mutable cache or
initialization requirement. Because CPUID is expensive, query once during
initialization or outside hot loops, rather than once per SIMD operation.
On heterogeneous x86 systems, results describe the executing logical CPU;
callers must ensure their chosen features are available on every CPU where
specialized code may execute (or control affinity).

A positive query for one feature is not a guarantee of an entire compiler
CPU profile or its other features. Check every required feature, and keep
the dispatch code and baseline implementation compiled for the baseline ISA.
Compiling the whole executable with `--cpu native` or `+avx2` may introduce
unsupported instructions before the query runs. Cross-profile objects must
not exchange vector values by value if their ABIs differ.

## Per-function CPU specialization

Use `@cpu("+avx2,+fma")` on a function definition to override the compilation
unit's feature flags for that function only. The CPU profile and global feature
flags are inherited; the attribute's flags are appended as overrides. The
same native feature allowlist and baseline restrictions as `--features`
apply. For a portable executable, keep the unit at its portable default.

```ult
void add_baseline(f32* a, f32* b, f32* out) {
  vector_store_unaligned(out, vector_load_unaligned(a, 8) +
                             vector_load_unaligned(b, 8));
}

void add_avx2(f32* a, f32* b, f32* out) @cpu("+avx2") {
  vector_store_unaligned(out, vector_load_unaligned(a, 8) +
                             vector_load_unaligned(b, 8));
}

void add(f32* a, f32* b, f32* out) {
  if (cpu_supports(cpu_feature.AVX2)) add_avx2(a, b, out);
  else add_baseline(a, b, out);
}
```

There is no implicit runtime feature check or automatic dispatch. The caller
must ensure all effective feature requirements (including inherited features)
are available. The attribute is not a CPU affinity guarantee. LLVM receives
function-level target attributes and `noinline` to preserve dispatch boundaries.

Specialized functions accept and return scalar or pointer values only; borrowed
array parameters are pointers. Calls from a specialized function likewise cannot
pass or return vectors, masks, or aggregates by value. This conservative rule
avoids CPU-dependent calling conventions. Local vector values, intrinsics, and
pointer-based access are allowed. Header prototypes omit `@cpu`; only definitions
carry the attribute. `main`, extern declarations and callback type declarations
cannot be annotated. Specialized functions cannot execute at compile time.

Disabling a feature with `@cpu("-avx2,-avx")` can narrow a function's ISA, but
cannot make a globally specialized executable portable: other functions still
inherit the global profile. Feature dependencies are resolved by LLVM.

## Integer vector shifts

```ultima
simd u32[4] values = {1, 2, 3, 4};
simd u32[4] uniform = values << 3;
simd u8[4] counts = {0, 1, 2, 3};
simd u32[4] individual = values << counts;
```

`<<` and `>>` require an integer vector on the left. The right operand is
an integer scalar (one count for every lane) or an integer vector with
the same lane count; its element width and signedness may differ.
The result has the left operand's type. Left shifts discard high bits,
signed right shifts extend the sign, and unsigned right shifts insert
zeroes. Both operands evaluate exactly once, left to right.

Counts must be between zero and the left element width minus one. Literal
and already-folded scalar counts outside this range are rejected at compile
time. Other counts, including every lane of a vector count, are checked
before narrowing; an invalid count triggers the existing arithmetic runtime
error. Counts never silently wrap or mask. Valid constant counts can have
their checks eliminated by LLVM. The operations lower to LLVM vector shifts;
actual instruction selection depends on the configured CPU. Compile-time
vector evaluation and whole-vector compound shifts remain unsupported.

## Saturating integer arithmetic

```ultima
simd u8[4] a = {250, 100, 200, 255};
simd u8[4] b = {10, 20, 100, 1};
simd u8[4] result = saturating_add(a, b); // {255, 120, 255, 255}
u8 level = 250;
u8 brighter = saturating_add(level, 10); // 255
```

`saturating_add(a, b)` and `saturating_sub(a, b)` accept matching signed or
unsigned integer scalars or numeric integer vectors. A scalar integer
literal can adopt the other typed scalar operand's type if it fits. Two
literal operands use the first literal's inferred integer type; use an
explicit cast to specify a different width. No implicit vector broadcasts
or conversions between typed operands are performed. Each argument evaluates
once, left to right. Results retain the operand type. Overflow and underflow
clamp to the representable maximum or minimum independently per lane; an
unsigned subtraction that would be negative clamps to zero. Ordinary `+`
and `-` still wrap. LLVM's signed and unsigned saturation intrinsics lower
according to the selected target; packed 8- and 16-bit saturation is native
on x86-64 SSE2. These intrinsics support both runtime and compile-time
evaluation, require their results to be used, and may be shadowed by
user-defined functions. Saturating multiplication is not supported yet.

## Integer bit rotations

```ultima
u32 hash = rotate_left(value, 13);
simd u32[4] rotated = rotate_right(values, 7);
simd u32[4] independent = rotate_left(values, counts);
```

`rotate_left(value, count)` and `rotate_right(value, count)` operate on the
bits of integer scalars and integer vectors, signed or unsigned. The result
retains the value type. Counts can be any integer scalar (broadcast once
for vectors), or integer vectors with matching lane counts. Count widths
and signedness may differ. Counts are reduced modulo the value's element
width, including negative counts: rotating left by -1 is rotating right
by 1. A zero or full-width rotation is the identity. Unlike shifts, no
out-of-range count trap is needed. Each argument evaluates once, left to
right. LLVM funnel shifts with identical source operands implement these
operations directly. Rotations also support compile-time evaluation and require
their results to be used; user functions can shadow the intrinsics.

## Integer bit manipulation

```ultima
u32 n = popcount(bits);
u32 leading = count_leading_zeros(bits);
u32 trailing = count_trailing_zeros(bits);
simd u32[4] reversed = reverse_bits(values);
simd u32[4] swapped = byte_swap(values);
```

All five intrinsics accept integer scalars or integer vectors and preserve
exactly the operand type, including signedness. Each vector lane operates
independently. `popcount` counts set bits. Leading and trailing zero counts
return the element bit width for zero (never undefined or poison).
`reverse_bits` reverses all bits within each element; `byte_swap` reverses
bytes within each element without changing lane order, and is identity for
8-bit elements. Signed operands are interpreted as their raw integer bit
patterns, with no sign conversion. Counts are nonnegative and fit in the
original element type. Each argument is evaluated once. LLVM lowers these
operations according to the configured CPU features; unsupported native
instructions may use equivalent sequences. These intrinsics support compile-time
evaluation, require their results to be used, and may be shadowed by user functions.

## Compile-time vectors and masks

```ultima
const simd f32[4] WEIGHTS = {1.0, 2.0, 3.0, 4.0};
const SCALED = WEIGHTS * (simd f32[4])0.5;
const mask[4] LARGE = SCALED > (simd f32[4])1.0;

simd u32[4] squares() {
  simd u32[4] result = (simd u32[4])0;
  for (u32 i = 0; i < 4; i++) result[i] = i * i;
  return result;
}
const TABLE = squares();
global simd u32[4] values = TABLE;
```

Typed literals, inferred constants, explicit `@comptime` vector expressions,
vector arithmetic, integer bitwise operations and shifts, numeric conversions,
scalar broadcasts, comparisons and mask AND/OR/XOR/NOT all use the existing
compile-time evaluator. Vectors and masks can be copied, passed and returned
by value, and contained in owned arrays and structs. Automatic frame locals
can be assigned and indexed using checked lane indices. Constants cannot
capture mutable frame locals or runtime storage. Named vector and mask
constants cannot be modified or addressed. Copy them into mutable storage
first. Braced literals require an explicit type, as for other aggregates.

Each vector lane uses one evaluator scalar slot. Floating-point rounding,
integer wrapping, invalid shift and conversion checks, and the shared
100,000-step/64-frame evaluation limits follow the scalar evaluator.
Exact floating-point NaN payloads are not guaranteed. Vector constants are
materialized as typed literal lanes; runtime reads may create private read-only
backing data. Compile-time-only constants require no native storage.

Selection, shuffling and reductions also work in constant expressions and
ordinary functions executed during compilation:

```ultima
const TOTAL = reduce_add(WEIGHTS);
const NORMALIZED = WEIGHTS / (simd f32[4])TOTAL;
const REVERSED = shuffle(NORMALIZED, 3, 2, 1, 0);
const ACTIVE = NORMALIZED > (simd f32[4])0.2;
const FILTERED = select(ACTIVE, NORMALIZED, (simd f32[4])0.0);
const ENERGY = dot(FILTERED, FILTERED);
const HAS_ACTIVE = any(ACTIVE);
```

The interpreter uses the same adjacent-pair reduction tree, signedness,
wrapping rules, NaN propagation and signed-zero selection as native code.
Both alternatives to `select` are evaluated, even if all mask lanes are
identical. Shuffle indices obey the existing compile-time integer and bounds
rules. Source arguments execute once in source order. Each lane operation
is charged to the shared compile-time evaluation budget. No SIMD support
is needed on the compiler host to evaluate these operations. Bitcasts, hardware-dependent estimates, and vector memory operations
remain runtime-only.

Saturating addition/subtraction, rotations and the five integer bit-manipulation
intrinsics support scalar and vector evaluation during compilation as well:

```ultima
const simd u32[4] SEEDS = {1, 3, 7, 15};
const COUNTS = popcount(SEEDS);
const ROTATED = rotate_left(SEEDS, 13);
const HASHES = ROTATED ^ reverse_bits(ROTATED);
const u8 LIMIT = saturating_add((u8)250, 10);
```

The evaluator uses unsigned integer bit patterns to avoid signed host overflow,
including at the 64-bit limits. Rotation counts wrap modulo the element width;
zero counts return the original value. Leading/trailing zero counts on zero
return the element width. Byte swaps reverse bytes within each lane, not lane
order. Each evaluated lane is charged to the shared step budget. The native
LLVM lowering and CPU feature requirements are unchanged. Runtime storage and
side effects remain unavailable to compile-time evaluation.

Precise mathematical intrinsics and fused multiply-add also support scalar and
vector compile-time evaluation:

```ultima
const simd f32[4] DIRECTION = {1.0, 2.0, 2.0, 0.0};
const LENGTH = sqrt(dot(DIRECTION, DIRECTION));
const NORMALIZED = DIRECTION / (simd f32[4])LENGTH;
const SHIFTED = fma(NORMALIZED, (simd f32[4])2.0, (simd f32[4])1.0);
```

The evaluator invokes precision-specific host C math functions under the
compiler's ordinary floating-point environment. In particular `fmaf` is used
for f32 to avoid double rounding. Signed integer absolute value wraps at the
minimum representable value; floating absolute value clears the sign bit.
NaNs and signed zero follow the precise operations' rules, but exact NaN
payloads and floating-point exception flags are not part of the portable
compile-time contract. Each lane counts toward the existing budget. No host
SIMD instruction set is required. `reciprocal_approx` and `rsqrt_approx`
remain runtime-only to avoid processor-specific compile-time estimates.
