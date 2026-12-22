# Inline assembly (x86-64 and ARM64)

`asm(result_type, "instructions", "constraints", inputs...)` inserts an
LLVM inline assembly call using native instruction syntax (Intel on x86-64).
The examples and constraint tables below use x86-64 unless stated otherwise;
see the ARM64 section for AArch64 operand rules. The first two
arguments after the type must be literal strings. Use `\n` between instructions.
`asm` and `asm_outputs` are contextual reserved call names. It is not an ordinary function,
method, or callback and cannot be executed at compile time.

```ult
u32 swap(u32 value) @expression {
  asm(u32, "bswap $0", "=r,0", value);
}

vector f32[4] packed_add(vector f32[4] a, vector f32[4] b) @expression {
  asm(vector f32[4], "addps $0, $2", "=x,0,x", a, b);
}

void write(u32* address, u32 value) {
  asm(void, "mov dword ptr [$0], $1", "r,r", address, value);
}
```

The result is `void`, a scalar integer or float, a 128-, 256-, or 512-bit numeric vector, or a mask.
Non-void results must be consumed. Inputs support scalar integers, scalar
floats, 128-, 256-, or 512-bit numeric vectors, masks, raw pointers and null. Inputs are evaluated
once, left to right, except for immediate inputs which are evaluated at compile time. Use an explicit cast to specify a register input literal's operand width.
Arrays must be passed as explicit element pointers; pointer outputs are not
supported (a `usize` output may be explicitly converted when appropriate).

Constraints are comma-separated, without spaces, in this order: one output
(if non-void), one input constraint per expression, then register clobbers.

| Constraint | Meaning |
| --- | --- |
| `r` | General-purpose register, integer or pointer |
| `i` | Compile-time integer immediate (input only) |
| `x` | SIMD register, scalar float or 128-, 256-, or 512-bit numeric vector |
| `k` | AVX-512 predicate register (k1–k7), mask operand |
| `=r`, `=x`, `=k` | Output register |
| `=&r`, `=&x`, `=&k` | Early-clobber output (written before all inputs are consumed) |
| `0` | Input tied to output 0; matching type or integer width |
| `{eax}`, `{rax}`, `{xmm0}`, `{ymm0}`, `{zmm0}` | Fixed register (prefix `=` for output) |
| `~{rax}`, `~{xmm2}`, `~{ymm2}`, `~{zmm2}` | Explicit register clobber |

Outputs are numbered first, followed by inputs, including tied inputs.
`$0`, `$1`, etc. substitute the corresponding LLVM operands. A void block's
first input is `$0`. With an output and a tied input, the output is `$0`, the
matching input is `$1`, and the next input is `$2`. The programmer must write
the output on every path. Use early-clobber constraints whenever necessary.

Fixed integer registers are supported for 32- or 64-bit operands: eax/rax,
ebx/rbx, ecx/rcx, edx/rdx, esi/rsi, edi/rdi, and r8d/r8 through r15d/r15.
XMM0 through XMM15, YMM0 through YMM15 and ZMM0 through ZMM15
(lowercase names) are supported for float/vector operands. Fixed SIMD register
width must match the operand (scalar floating-point values use XMM).
Fixed register aliases are checked for overlap, except that the explicit
matching input uses constraint `0`. Stack and frame pointer constraints are
not supported. Arbitrary LLVM constraint alternatives,
SIMD registers numbered 16 through 31, and asm-goto are
not supported in this release.

By default, every block is volatile (LLVM `sideeffect`) and automatically receives memory,
flags, direction flag, and floating status register clobbers. Do not repeat
these in the constraint string. A compiler memory clobber is **not** a hardware
memory fence. Other modified registers must be explicitly declared as outputs
or clobbers. Instructions must preserve the stack and obey the target ABI;
no calls, stack manipulation, nonlocal branches, or unwinding across the block
are supported. The assembler does not verify these programmer obligations.
The compiler validates constraints but cannot prove the correctness of an
instruction template. `--check` does not assemble the template; assembly
syntax and operand encoding errors are diagnosed during object generation.

Inline instructions are explicit. Ensure the executing CPU and operating
system support them; `@cpu` and `cpu_supports` can be used for specialization
and dispatch but do not automatically validate every manually written
instruction. Inline assembly supports native x86-64 and ARM64.

## Multiple outputs

Use `asm_outputs("instructions", "constraints", destinations..., inputs...)`
when an instruction or instruction sequence writes more than one register.
The leading output constraints determine the number of destination expressions
(one to eight). Each destination must be a raw pointer to a writable integer,
floating scalar, 128-, 256-, or 512-bit numeric vector, or mask. There is no return value in Ultima.

```ult
u64 read_timestamp() {
  u32 low = 0;
  u32 high = 0;
  asm_outputs("rdtsc", "={eax},={edx}", &low, &high);
  return ((u64)high << 32) | (u64)low;
}
```

`rdtsc` is not a serialized timer or a memory fence. It is shown to illustrate
an instruction with two fixed outputs, not as a complete benchmarking API.

Output constraints come first, then input constraints, then clobbers. Output
destinations are not register operands and do not consume template operand
numbers. Numbering starts at `$0` for the first output, with ordinary inputs
numbered immediately after the last output. Matching input constraints `0`
through `7` refer to the corresponding outputs. Each output can have at most
one matching input of compatible type or integer width.

```ult
void increment_pair(u32* a, u32* b) {
  asm_outputs("add $0, 1\nadd $1, 2", "=r,=r,0,1", a, b, *a, *b);
}
```

All destination address expressions are evaluated once, left to right, before
ordinary runtime input expressions (also once, left to right). Immediate inputs
are evaluated during compilation. Assembly executes once;
outputs are then stored in destination order. Overlapping destinations are
allowed, with later stores overwriting earlier ones. These stores are ordinary,
non-atomic stores using conservative byte alignment. The caller must guarantee
that the destinations remain valid and writable for the full output widths.
Use `=&r` or `=&x` if an output can be written before every input is consumed.
All the existing restrictions on register clobbers, instruction availability,
ABI safety, and compile-time execution apply. LLVM returns multiple register
results in an internal aggregate; there is no user-visible tuple or runtime
allocation. The original single-output `asm(...)` syntax remains unchanged.

## Wide SIMD registers

The `x` constraint selects the register class by the operand's width: XMM for
scalar floats and 128-bit vectors, YMM for 256-bit vectors, and ZMM for
512-bit vectors. Fixed-register constraints must match the vector width.
XMM, YMM and ZMM registers with the same number are aliases, including when
used as clobbers. Masks use the separate `k` constraint; sub-128-bit numeric vectors remain unsupported.

```ult
void packed_add(f32* a, f32* b, f32* result) @cpu("+avx2") {
  vector f32[8] x = vector_load_unaligned(a, 8);
  vector f32[8] y = vector_load_unaligned(b, 8);
  vector f32[8] sum = asm(vector f32[8], "vaddps $0, $1, $2", "=x,x,x", x, y);
  vector_store_unaligned(result, sum);
}
```

Wide operands and explicit wide clobbers require the relevant CPU profile or
feature enable: AVX (or AVX2) for YMM, AVX512F for ZMM. The width gate takes
account of global `--cpu`, `--features` and local `@cpu` overrides, including
explicit disables of prerequisite features. It is conservative: enable the
base feature explicitly rather than relying on an extension to imply it.
This is a register-class check, not an instruction validator. For example,
256-bit integer arithmetic instructions may additionally require AVX2.
Dispatch specialized functions only when `cpu_supports` confirms all the
features used by the implementation; preserve scalar/pointer ABI boundaries.
The existing volatile, memory-clobbering behavior and eight-output limit
remain unchanged.

## Immediate operands

Use `i` for an integer expression that must be evaluated at compile time.
Both `asm` and `asm_outputs` support immediate operands. They consume normal
operand numbers but do not allocate registers. `@comptime` is implicit for
these inputs; named constants, layout queries, and ordinary eligible
compile-time functions can be used directly.

```ult
const ROTATION = 13;

u32 rotate(u32 value) @expression {
  asm(u32, "rol $0, $2", "=r,0,i", value, ROTATION);
}

vector f32[4] reverse(vector f32[4] a) @expression {
  asm(vector f32[4], "shufps $0, $0, $2", "=x,0,i", a, 27);
}
```

Only integer scalars are accepted. Runtime variables, pointers, floats,
vectors, masks, booleans, and enums are not immediate operands (an enum may
be explicitly converted to an integer). Immediate values are extended to
64 bits according to the source integer's signedness. LLVM may spell a
64-bit bit pattern with a negative literal; the bits are unchanged. The
instruction determines the actual encoding width and allowed immediate range.
The assembler checks instruction-specific restrictions when emitting an
object file, not during `--check`. Use explicit casts to specify truncation
or signedness when needed. Immediate inputs cannot be outputs or clobbers.
The assembly itself is still runtime-only and volatile by default.

## Explicit memory operands

Use `m` for a readable, addressable numeric scalar or supported numeric vector
place. The compiler passes its address as an indirect LLVM memory operand,
without loading the value into a register first.

```ult
u32 add_from_memory(u32 value, u32* source) @expression {
  asm(u32, "add $0, $2", "=r,0,m", value, *source);
}

void set_value(u32* destination, u32 value) {
  asm_outputs("mov dword ptr $0, $1", "=m,r", destination, value);
}

void increment(u32* destination) {
  asm_outputs("add dword ptr $0, $1", "+m,i", destination, 1);
}
```

The `m` input takes a place expression (variable, field, indexed element, or
pointer dereference). The `=m` (write-only) and `+m` (read/write) output
constraints take destination pointers in `asm_outputs`, just like register
outputs. They can be mixed with register outputs. They are not allowed as
return constraints in `asm(type, ...)`; matching input constraints cannot
refer to a memory output. The implicit read of a `+m` output does not consume
an additional source-level operand number. Use only the documented operand
numbers in the template. The assembler renders a complete memory addressing
expression for a memory operand; do not add another pair of square brackets.
Use a size qualifier such as `dword ptr` when the instruction is ambiguous.

Each destination address is evaluated once, then each ordinary input is
evaluated once, in left-to-right order within each group. Memory outputs
are written directly by the assembly instructions, not by a subsequent
compiler-generated store; register outputs are stored after the block as
before. Explicit memory places must be mutable numeric scalar or 128-, 256-,
or 512-bit numeric vector objects. Constants, masks, pointer-valued objects,
and whole arrays or structures are not supported as memory operands.

The compiler retains the conservative memory and flags clobbers and volatile
behavior. Memory operands are not atomic and are not hardware memory fences.
The programmer must ensure valid addresses, sufficient object extent,
instruction-required alignment, correct read/write declarations and register
clobbers. Instruction encoding is checked during object generation.

## Opt-in pure assembly

`@pure asm(...)` and `@pure asm_outputs(...)` declare that the instruction
sequence is a deterministic register calculation. Ordinary assembly retains
its original volatile behavior and implicit memory barrier. Pure assembly
omits LLVM's sideeffect marker and the implicit memory clobber, while
retaining conservative flag clobbers and explicit register clobbers.

```ult
u32 swap_bytes(u32 value) @expression {
  @pure asm(u32, "bswap $0", "=r,0", value);
}

void increment_pair(u32* a, u32* b) {
  @pure asm_outputs("add $0, 1\nadd $1, 2", "=r,=r,0,1", a, b, *a, *b);
}
```

Pure blocks require at least one register output. Explicit memory operands
(`m`, `=m`, `+m`) and raw pointer inputs are rejected. Output destination
pointers for `asm_outputs` are still allowed: their evaluation and the
compiler-generated stores are ordinary language operations, not part of
the pure assembly template. Ordinary input expressions may also have side
effects; those effects are not covered by the purity promise. Evaluation
order and the non-void nodiscard rule are unchanged.

The programmer promises no hidden memory accesses, I/O, synchronization,
traps, timing or random-number reads, dependence on incoming flags or
other undeclared processor state, or externally observable effects. Declare
all registers modified by the instructions; obey the same ABI restrictions
as volatile assembly. The compiler cannot verify the promise from the
instruction string. An incorrectly annotated block may be misoptimized.
Do not use `@pure` for fences, counters, device access or floating-point
operations whose environment changes are observable. It is runtime-only,
not a compile-time execution feature. LLVM may remove, move, or combine
eligible computations; the exact optimization is not guaranteed. Ultima
currently uses native backend optimization without a general LLVM IR
optimization pipeline.

## AVX-512 mask registers

The `k` constraint accepts Ultima `mask[N]` values for inputs and outputs.
It allocates only k1–k7, which can be used in EVEX predication. Fixed `{k0}`
through `{k7}` constraints and `~{k0}` through `~{k7}` clobbers are also
supported. k0 can be used for mask arithmetic but not as an explicit
predication mask. Fixed register/clobber overlap is rejected. Tied inputs
must have exactly the same mask type as their output.

Masks retain their normal byte-per-lane language storage. At an assembly
boundary, lane 0 maps to bit 0, lane 1 to bit 1, and so on. Inputs with fewer
than 16 lanes have their upper bits cleared; output bits above the declared
lane count are discarded. Unpacked lanes are canonical boolean bytes (0/1).
The packed register widths and conservative feature requirements are:

| Mask | Packed operand | Required feature |
| --- | --- | --- |
| `mask[2]`, `mask[4]`, `mask[8]`, `mask[16]` | 16 bits | AVX512F |
| `mask[32]` | 32 bits | AVX512F and AVX512BW |
| `mask[64]` | 64 bits | AVX512F and AVX512BW |

```ult
void masked_add(vector f32[16]* dst, mask[16]* active) @cpu("+avx512f") {
  vector f32[16] a = *dst;
  *dst = @pure asm(vector f32[16],
    "vaddps $0 {$3} {z}, $1, $2", "=x,x,x,k", a, a, *active);
}
```

The `{z}` modifier requests zero-masking; merge masking requires an initialized
output tied to an input so its inactive lanes are defined. Mask arithmetic
(e.g. `kandw`, `knotw`) uses the same constraint. Mixed mask, integer, SIMD
and memory outputs are supported in `asm_outputs`, with mask outputs unpacked
before the compiler-generated destination store. `m`, `=m`, and `+m` still
reject mask places. Explicit CPU feature checks apply to both generic and
fixed operands and clobbers; dispatch on every feature used before executing
specialized code. Register availability does not imply instruction availability
(e.g. AVX512VL or AVX512DQ may be required by a particular instruction).

## Native assembly blocks

Native block statements provide the same backend without hand-written
constraint strings or numbered LLVM operands. Existing `asm(...)` and
`asm_outputs(...)` calls are unchanged.

```ult
u64 read_timestamp() {
  u32 low = 0;
  u32 high = 0;
  asm {
    rdtsc;
  } outputs(eax: low, edx: high);
  return ((u64)high << 32) | (u64)low;
}

u32 add(u32 a, u32 b) {
  u32 result = 0;
  @pure asm {
    mov $sum, $lhs;
    add $sum, $rhs;
  } outputs(r sum: result) inputs(r lhs: a, r rhs: b);
  return result;
}
```

The syntax is `[@pure] asm { instructions } [outputs(...)] [inputs(...)]
[clobbers(...)];`. Clauses are optional, occur at most once, and must appear
in this order. The final semicolon is required, including when there are
no clauses. A block is a statement, not a value expression. It accepts up
to eight outputs and 30 total explicit outputs and inputs. An output
names an assignable place (not its pointer); the compiler takes its address.
Each destination address is evaluated once, then ordinary inputs once,
left to right. Register outputs are stored in order after the block.

| Binding | Example | Meaning |
| --- | --- | --- |
| Fixed register | `eax: result` | The instruction text can use literal `eax` |
| Named general register | `r dst: result` | Use `$dst` in the instruction text |
| Named SIMD register | `x src: values` | XMM, YMM or ZMM chosen by operand type |
| Named mask register | `k pred: active` | k1–k7, subject to CPU features |
| Immediate input | `i shift: ROTATION` | Compile-time integer |
| Memory input | `m src: *pointer` | Direct memory read |
| Memory output | `m dst: *pointer` | Direct memory write |
| Read-write memory output | `+m cell: *pointer` | Direct memory read and write |

Binding names must be identifiers. Reusing an output name as an input
(e.g. `outputs(r dst: result) inputs(dst: initial)`) ties that input to the
output register; the placeholder `$dst` refers to the output. Fixed register
names can likewise be tied. Ties are limited to register outputs and one
input per output. Named bindings are local to the assembly template, not
Ultima variables. Register outputs are all conservatively early-clobber
because the compiler does not analyze when instructions consume inputs.
Declare modified unbound registers with `clobbers(ecx, xmm2)`. The same
register-width, alias, immediate, purity and CPU-feature checks apply as
for constraint strings.

```ult
void increment(u32* pointer) {
  asm {
    add dword ptr $cell, $amount;
  } outputs(+m cell: *pointer) inputs(i amount: 1);
}
```

Instruction lines can be separated by semicolons or newlines. Ultima `//`
comments are stripped; nested balanced braces used by EVEX decorators are
retained (e.g. `vaddps $dst {$pred} {z}, $lhs, $rhs`). Instruction text uses
native instruction syntax and the ordinary Ultima lexer, not a complete independent
assembler lexer. `$name` is translated to an operand number; raw `$0`
references, LLVM template escapes and other unsupported lexical constructs
should use the original string form instead. Literal fixed register names,
labels and actual instruction semantics are the programmer's responsibility.
This does not introduce hygienic assembler labels. `--check` checks bindings,
not instruction encodings. Like the string forms, native blocks are runtime
only, native x86-64 or ARM64, and volatile unless explicitly `@pure`.

## Standalone assembly functions (`@naked`)

A file-scope definition may have the `@naked` attribute and a body containing
exactly one native `asm { ... };` block, with no operand or clobber clauses.
Unlike inline assembly inside an ordinary function, this is the entire
machine-code body, not an operation with compiler-managed registers.

```ult
u64 read_timestamp() @naked @nodiscard {
  asm {
    rdtsc;
    shl rdx, 32;
    or rax, rdx;
    ret;
  };
}
```

The caller still uses the native function ABI. The body is emitted as a
single side-effecting assembly operation in a naked, non-inlined function,
without parameter slots, a compiler-generated prologue or epilogue, or an
implicit return. The programmer must return or otherwise transfer control
explicitly. The compiler may still emit alignment padding and object metadata.
`rdtsc` is not a serialized benchmarking timer.

Parameter names are for the function signature only; they cannot be used as
assembly operands. Register and stack argument locations differ between
Windows x64 and System V x86-64. For example:

```ult
@comptime if (target.os == OS_WINDOWS) {
  u64 sum(u64 a, u64 b) @naked {
    asm { lea rax, [rcx+rdx]; ret; };
  }
} else {
  u64 sum(u64 a, u64 b) @naked {
    asm { lea rax, [rdi+rsi]; ret; };
  }
}
```

The initial implementation accepts 32- and 64-bit integer and floating-point
ABI values, raw pointer arguments/results, and `void` results. Narrow integers,
bools, enums, callback-valued parameters/results, borrowed arrays, and
aggregate/vector/mask values are intentionally excluded. Pointers to these
objects can be passed instead. Both native x86-64 and ARM64 are supported. Internal linkage,
ordinary forward declarations, separate compilation, callbacks referencing a
matching naked function, `@nodiscard` and `@cpu` remain supported. The attribute
is definition-only, cannot annotate `main` or methods, and cannot combine with
`@expression`. Naked functions cannot execute at compile time.

The programmer owns the calling convention, preservation of nonvolatile
registers, stack alignment/restoration, Windows shadow space, and instruction
availability. Do not unwind through a handwritten stack frame: no automatic
unwind description for such a frame is generated. The compiler cannot verify
that the assembly returns correctly or that all register/stack effects obey the
ABI. As with ordinary inline assembly, `--check` does not assemble instructions.
Raw assembly symbol references are not tracked as Ultima calls; use ordinary
function calls for language-managed linkage. Do not rely on compiler-generated
stack probes, exception cleanup, or automatic `vzeroupper` in a naked body.

## ARM64 (AArch64)

Use `target.arch == ARCH_ARM64` to select AArch64 code at compile time.
The three assembly interfaces use the same binding and evaluation rules as
x86-64, but AArch64 instruction syntax and register constraints. The generic
`r` constraint accepts 32- and 64-bit integers and pointer inputs. `w`
accepts `f32`, `f64`, and 64- or 128-bit numeric NEON vectors. `x` and `k`
are x86-only constraints. AArch64 SVE/predicate registers are not exposed.

```ult
u32 add(u32 a, u32 b) {
  u32 result = 0;
  @pure asm {
    add $dst:w, $lhs:w, $rhs:w;
  } outputs(r dst: result) inputs(r lhs: a, r rhs: b);
  return result;
}

vector f32[4] packed_add(vector f32[4] a, vector f32[4] b) {
  vector f32[4] result = (vector f32[4])0.0;
  @pure asm {
    fadd $dst.4s, $lhs.4s, $rhs.4s;
  } outputs(w dst: result) inputs(w lhs: a, w rhs: b);
  return result;
}

u64 answer() @naked {
  asm { mov x0, #42; ret; };
}
```

LLVM prints generic register operands as X or V register names by default.
For a 32-bit general-purpose register use `$name:w` in native blocks (or
`${0:w}` in strings); for a floating scalar use `:s` or `:d`. The supported
single-letter spelling modifiers are `w`, `x`, `s`, `d`, `q`, `b`, and `h`;
these are textual LLVM modifiers, not numeric conversions, and must match
instruction requirements. Append an arrangement such as `.4s` to a V
register operand for NEON. The assembler checks instruction syntax and
immediate encodings during object generation. Literal `#` immediates are
accepted within native assembly blocks, not in ordinary Ultima code. The `i`
constraint emits an AArch64 immediate including its `#` prefix: write `$amount`,
not `#$amount`.

Fixed W/X registers 0–28 (excluding platform register 18) and SIMD registers
S/D/Q/V 0–31 are supported. W and X names alias each other; S, D, Q, and V
names with the same number alias each other. For fixed SIMD operands use S
for `f32`, D for `f64` or a 64-bit vector, Q for a 128-bit vector, and V for
64- or 128-bit vectors. Stack, frame and link register bindings are excluded.
Do not change reserved registers in inline templates. Explicit clobbers must
list all internally modified registers; NZCV flags are conservatively
clobbered. Ordinary blocks also clobber memory; `@pure` retains its register-only
contract. Memory operands use `m`, `=m`, and `+m` as before; unlike x86,
AArch64 typically requires explicit load/store instructions to operate on memory.

Naked functions use the native AArch64 ABI, including platform-specific ABI
rules. The programmer owns stack alignment, preserved registers, link register,
return instruction and unwind obligations. LLVM may emit an unreachable trap
after the handwritten return on some ARM64 targets (observed in Mach-O and
COFF object emission); no compiler-generated prologue or epilogue is inserted
before the explicit return. No cross-compilation interface is
introduced. Native ARM64 execution tests are registered on ARM64 builds.
