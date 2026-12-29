# Native data-oriented layouts

**Status:** fixed-size automatic local SoA storage, field indexing, bounded column borrowing, whole-record access and initialization are implemented. Fixed-size local AoSoA storage and explicit physical block access are implemented. Logical AoSoA indexing, conversions and general layout/ABI facilities remain proposals.

The goal is to separate the logical type of a record from the physical layout
of a collection of records. A particle, vertex, animation joint or physics body
should not need a second hand-maintained struct definition just to change the
way a batch is stored and processed.

```ult
struct Particle alias Particle {
  vec3 position;
  vec3 velocity;
  f32 lifetime;
};
```

## Array of structures (AoS)

An ordinary `Particle[1024]` owns a contiguous array of records, with the
normal struct layout and element stride. This is convenient when accessing
most fields of one particle, copying records, or exposing a compatible native
record layout. Its disadvantage for field-wise operations is that consecutive
values of a single field may be separated by unrelated fields and padding.

```text
[P0 V0 L0] [P1 V1 L1] [P2 V2 L2] ...
```

## Structure of arrays (SoA)

Supported local declaration and field-wise access (with `dt` defined in the surrounding function):

```ult
soa Particle[1024] particles;

for (i32 i = 0; i < 1024; i++) {
  particles.position[i] += particles.velocity[i] * dt;
}
```

```text
[P0 P1 P2 ... P1023]
[V0 V1 V2 ... V1023]
[L0 L1 L2 ... L1023]
```

Each top-level field has its own contiguous column with its natural
element layout, suitable alignment, and a common logical element count. `i`
identifies the same particle in each column. The compiler derives the columns
from `Particle`, in field declaration order, as a private nominal aggregate
of fixed-size arrays. Native ABI padding is permitted between columns and at
the end; `size(particles)` includes that padding and `size(particles.position)`
is the byte size of the whole column. `alignment` queries work in the same way.

The initial contract is intentionally narrow:

- `soa Particle[N] p;` (or `soa struct Particle[N] p;` for a tag) requires a
  previously declared record and a positive integer literal count. The storage
  is automatic and zero-initialized by default at each declaration, including in loops.
- Numeric scalar, bool, char and numeric SIMD fields are supported. Pointers,
  strings, enums, masks, nested records, unions and array-valued fields are
  deferred. Vector fields keep their normal padded element stride.
- `p.field[i]` supports reads and writes, checked indices, numeric compound
  updates and vector component/swizzle access. Individual elements have normal
  addresses. Whole columns may be inspected with layout queries or passed to
  existing array parameters without copying. Direct whole-column assignment is
  not supported. Raw element pointers do not retain logical bounds.
- `q = p;` copies independent storage for the same nominal record and count.
  `p[i]` gathers a record by value; `p[i] = record` scatters its fields.
  No implicit whole-collection conversion to AoS or `Particle*` to a split
  record. `soa` is contextual syntax, not a new reserved identifier.
- The compile-time evaluator supports local SoA within its ordinary slot and
  execution budgets. Global, persistent, thread-local and parameter SoA syntax,
  dynamic sizing and external ABI are not yet supported.

For the particle above on the usual 16-byte-aligned `vec3` targets, 1024
records occupy 36,864 bytes (two 16,384-byte columns plus one 4,096-byte
column), versus 49,152 bytes for 1024 ordinary 48-byte records. Query the
actual target layout; these values do not imply an execution-speed improvement.

## Whole-record access

```ult
Particle current = particles[5];
current.position += current.velocity * dt;
particles[5] = current;
particles[5].lifetime -= dt;
```

A gather produces an ordinary independent value of the original nominal
record type. A scatter requires that same type, evaluates the destination
index once, checks its bound, then evaluates the entire source record before
writing any field. Self-assignment and copies between records are supported.
A record can be passed or returned by value. Direct field access `p[i].field`
lowers to `p.field[i]`, with no gather or scatter of unrelated columns.
Existing component, swizzle and bounded scalar update rules apply.

`&p[i]` is rejected because the record has no contiguous address; methods
requiring an implicit record pointer are also rejected on split records.
`&p[i].field` is permitted under ordinary field address rules. Gather and
scatter work in automatic compile-time storage as well.

## Collection initialization

```ult
Particle initial = {vec3(0), vec3(0), 10.0};
soa Particle[1024] filled = initial;
Particle[1024] source = initial;
soa Particle[1024] converted = source;
Particle[1024] restored = converted;
```

An initializer of the original nominal record type is evaluated once and its
fields are broadcast across the columns. A braced record initializer is also
accepted. A named, bounded AoS array of the same nominal record type and exact
count instead initializes each corresponding record. The result owns independent
storage. A larger or smaller source, an unsized array, or a raw pointer is not
accepted. Folded constant AoS arrays also work. Record fills and array conversion
work in compile-time evaluation within the existing budgets. Runtime lowering
uses a bounded loop instead of emitting one sequence of instructions per record.
The reverse conversion initializes an ordinary automatic AoS array from a
named SoA collection of the same nominal record type and exact length. It
uses a bounded gather loop (or equivalent compile-time slot copies) and owns
independent record storage. Converting again preserves field values, not
padding bytes. No raw pointer or alias to the original collection is created.
There is no hidden heap allocation. Existing collections also support
explicit cross-layout assignment using the same bounded conversion loops:

```ult
Particle[1024] records = initial;
soa Particle[1024] columns;
columns = records;
records = columns;
```

The source and destination must have matching nominal record types and exact
known lengths. The destination must be mutable. Bounded AoS parameters work
at runtime, including writing back to the borrowed storage. Named constant
AoS sources are allowed and may require temporary backing storage. Same-layout
assignment is unchanged. Compile-time conversions use temporary slots before
publishing the destination. Cross-layout assignment is not a pointer cast or
an overlapping-memory operation through manually aliased raw pointers.
Dynamic arrays, array-returning calls as collection initializers, and
same-layout SoA declaration copies remain separate future features.

## Borrowed field columns

A column is a fixed-size array, so it can be passed directly to a bounded
array parameter. No separate view object or dynamic slice is required:

```ult
void integrate(vec3[4] position, vec3[4] velocity, f32[4] lifetime, f32 dt) {
  for (i32 i = 0; i < 4; i++) {
    position[i] += velocity[i] * dt;
    lifetime[i] -= dt;
  }
}

void simulate(f32 dt) {
  soa Particle[8] p;
  integrate(p.position, p.velocity, p.lifetime, dt);
}
```

The callee receives each column's address, with the declared bound of four
rather than eight. Writes affect the caller; indices outside that prefix
are rejected or trap. A smaller actual column, mismatched element type or
raw pointer without a statically known bound cannot satisfy this signature.
Passing one column to multiple parameters preserves aliasing. Whole-array
fill/copy through a bounded parameter affects only its declared prefix.
Unsized array and raw-pointer parameters are also available at runtime but
have unchecked indexing. Borrowing does not extend storage lifetime.

The compile-time evaluator supports bounded numeric scalar, bool, char and
numeric SIMD array parameters for value-returning functions, using references
into its own automatic storage. It preserves aliasing and bounds across nested
calls. Constants, globals, persistent storage, runtime locals and raw or
unsized pointers cannot be borrowed for evaluation. No target memory address
is exposed. Compile-time void calls remain unsupported.

Scalar columns can also be passed directly to existing runtime SIMD memory
intrinsics, e.g. `vector_load_unaligned(p.lifetime, 4)` and
`vector_store_unaligned(p.lifetime, v)`, with known-bound checks. Vector
columns keep their ordinary vector stride, and are not scalar streams.
See [Arrays and pointers](arrays.md) for the parameter contract.

## Array of structures of arrays (AoSoA)

An AoSoA groups records into fixed-size blocks, each laid out as a small SoA.
For a block width of eight:

```text
Block 0: [P0 ... P7]   [V0 ... V7]   [L0 ... L7]
Block 1: [P8 ... P15]  [V8 ... V15]  [L8 ... L15]
...
```

Block width is an explicit integer literal, a power of two from 1 to 64.
The logical count must be a positive integer literal. A declaration creates
`ceil(N / width)` contiguous blocks in a private nominal aggregate, with one
naturally aligned array per record field in each block. For example:

```ult
aosoa(8) Particle[1024] particles;
particles.blocks[2].position[3] += particles.blocks[2].velocity[3] * dt;
```

Both indices are checked against the physical block count and width. A final
partial block is allocated at full width and initialized to zero, including
unused lanes. Explicit physical access can read or write those padding lanes;
they are not logical records. Limit logical work to `b * width + lane < N`.
No automatic masking of the tail is performed yet. A contiguous scalar field
array within one block can be borrowed or passed to SIMD loads/stores using
ordinary bounded array rules. It is not contiguous across blocks.

Logical field indexing is also supported:

```ult
aosoa(8) Particle[1024] particles;
particles.position[i] += particles.velocity[i] * dt;
```

The index is evaluated once per selection and checked against the logical
count, then split into a block index and lane using a shift and mask. This
works for scalar and SIMD fields, including component and swizzle access,
compound assignment, and taking the address of an individual field element.
A logical column by itself is not an array value, cannot be borrowed or
implicitly decayed to a pointer, and has no whole-column size query. A raw
pointer to an element does not grant contiguous access across blocks. Use
physical block fields for contiguous SIMD loads/stores. The name `blocks`
is reserved for the physical view; a record field with that name remains
accessible through `p.blocks[b].blocks[lane]`.

The initial contract supports automatic locals, numeric scalars, bool, char,
and numeric SIMD fields, `size`/`alignment` queries, same-layout copying,
and compile-time access within evaluator budgets. The nominal type includes the
original record, width and logical count, so even collections with the same
physical size but different counts cannot be assigned to each other. Each
block uses the target's ordinary field alignment and padding; there is no
extra cache-line alignment guarantee. A `vec3` field keeps its native stride.
AoSoA supports the same whole-record access as SoA:

```ult
Particle record = p[i];
p[j] = record;
p[i].position += p[i].velocity * dt;
```

Gather/scatter select one block and lane, check the logical bound, and copy
only the original nominal record's fields. A scatter checks the destination
index once before evaluating the complete right-hand value. Padded lanes
are never accessed through logical record indexing. Direct record-field
access lowers to logical field indexing, not a whole-record gather. A field
named `blocks` is accessible as `p[i].blocks`; `p.blocks` still denotes the
physical block array. Individual fields have ordinary addresses, but complete
split records do not. Pointer-receiver methods are rejected. These operations
also work at compile time within evaluator budgets.

AoSoA supports broadcasting a single record at declaration time:

```ult
Particle initial = {vec3(0), vec3(0), 10.0};
aosoa(8) Particle[1024] p = initial;
aosoa(4) Particle[5] q = {vec3(0), vec3(1), 3.0};
```

The initializer is evaluated once before copying its fields into every logical
record. Braced values, ordinary record expressions, and record-returning
functions follow the same nominal type rules as ordinary struct initialization.
Unused lanes in a partial block are initially zero, not copies of the record.
The runtime implementation uses a bounded scatter loop; compile-time execution
uses evaluator slots and remains subject to its ordinary budgets. Collections
own their storage independently.

All three layouts support exact-size declaration conversions:

```ult
Particle initial = {vec3(0), vec3(0), 10.0};
Particle[5] aos = initial;
aosoa(4) Particle[5] blocked = aos;
soa Particle[5] columns = blocked;
aosoa(8) Particle[5] wider = columns;
aosoa(2) Particle[5] narrower = wider;
Particle[5] result = narrower;
```

Sources must be named collections with the same nominal record type and known
logical length; named constant AoS arrays and bounded AoS parameters are also
accepted. Same-layout declaration copies use the same logical conversion rule.
Conversions preserve record order and field values, not physical padding: unused
source lanes are ignored and unused destination lanes start at zero. Existing
same-type whole-layout assignments retain their physical-copy semantics.
Conversion emits a bounded loop without allocating a full intermediate AoS array
(except backing storage for folded constant AoS arrays). Compile-time conversions
use evaluator storage and ordinary budgets.

Existing collections also support cross-layout assignment:

```ult
columns = blocked;
wider = columns;
narrower = wider;
result = narrower;
```

These assignments reuse destination storage, require the same nominal record
and exact logical count, ignore unused source lanes and reset unused destination
lanes to zero. Same-type assignments (including self-assignment) remain physical
copies. Bounded AoS parameters can be assigned to or read from at runtime;
unknown bounds, mismatched record types and compound layout assignments are
rejected. Manually constructed overlapping raw-pointer storage is not supported.
Dynamic allocation and public ABI remain future work.

AoSoA can balance locality between fields and SIMD-friendly blocks. It is not
always faster than AoS or SoA; access patterns, alignment, cache capacity,
field sizes, and actual code generation determine performance.

## Relationship to native SIMD and game vectors

A `vec3` stores three computational lanes for **one** particle, with 16-byte
native size and alignment today. A column of `vec3` values therefore has a
16-byte element stride, not three independent packed coordinate streams.
Top-level SoA must not silently reinterpret it as an array of `f32` values.

For SIMD across eight particles, a program might want eight X coordinates,
eight Y coordinates, and eight Z coordinates, each in a `simd f32[8]` value.
Whether to support recursive component splitting, explicit component views,
transpose operations, gather/scatter, or blocked scalar columns is a further
design decision. The example loop expresses field-wise intent; it does not
guarantee SIMD across particles, automatic parallelism, or an exact speedup.

See [native SIMD vectors](vectors.md) for existing layout and memory intrinsics.

## Component-split AoSoA

Use `aosoa_components(W) Record[N]` to explicitly transpose each numeric
SIMD field inside each block. The original struct declaration and ordinary
AoS, SoA and AoSoA layouts are unchanged.

```c
struct Body alias Body {
  vec3 position;
  vec3 velocity;
  f32 lifetime;
};

aosoa_components(8) Body[1024] bodies;
for (i32 b = 0; b < 128; b++) {
  simd f32[8] x = vector_load_unaligned(bodies.blocks[b].position.x, 8);
  simd f32[8] vx = vector_load_unaligned(bodies.blocks[b].velocity.x, 8);
  vector_store_unaligned(bodies.blocks[b].position.x, x + vx);
}
```

- The same literal count and power-of-two block widths (1 through 64) as
  ordinary AoSoA apply. Only automatic local storage is supported.
- Each two-, three- or four-lane numeric SIMD field becomes a private nested
  aggregate of two, three or four contiguous scalar arrays, named `x`, `y`,
  `z`, `w` in lane order. Scalar fields retain ordinary AoSoA columns.
  Masks, wider vectors and pointers are not supported. Nested value structs
  can be split recursively using the physical-block interface described below.
- Fields are naturally aligned according to their physical scalar element
  types, not the original SIMD alignment. Use unaligned SIMD memory operations
  unless the actual address satisfies the stronger alignment requirement.
  Three-lane vectors no longer pay per-vector padding inside these blocks.
- `size` and `alignment` describe actual storage. The final block has full
  physical width; default initialization zeros every physical element.
  Block and lane bounds are physical bounds. The programmer must exclude
  unused tail lanes when operating on logical records.
- Component columns can be borrowed through ordinary bounded scalar array
  parameters. Individual scalar elements are addressable. Compile-time
  physical access and same-layout declaration/assignment copies are supported.
- Checked logical access is available for scalar fields (`bodies.lifetime[i]`)
  and individual named vector components (`bodies.position.x[i]`). The index
  is evaluated once and checked against the logical count before block/lane
  selection. Components use the physical names `x`, `y`, `z`, `w`, not swizzles.
  Logical columns are not contiguous array values; borrow a physical block
  column instead. A single logical scalar or component has an ordinary address.
  The name `blocks` remains reserved for physical block selection.
- Whole-vector logical reads (`bodies.position[i]`), assignments and compound
  updates gather/scatter the individual scalar components. Named component
  access (`bodies.position[i].y`, including rgba aliases) directly selects the
  scalar column; the scalar can be addressed. Swizzle reads and unique-lane
  swizzle assignments work, with the source evaluated before any writes.
  Whole-vector indices are evaluated once and checked against the logical count.
  A whole vector has no contiguous address. Dynamic vector lane reads
  (`bodies.position[i][lane]`) work, but indexed lane writes and addresses do not
  yet; use a named component or a physical component column for those.
- Whole-record reads and assignments (`bodies[i]`, `bodies[i] = record`)
  gather/scatter scalar fields and split vector components using one checked
  logical selection. The source record is evaluated before destination writes.
  Direct field access (`bodies[i].position`, `bodies[i].position.y`) uses the
  corresponding logical column rather than gathering unrelated fields.
  `bodies[i].blocks` selects a record field named blocks if present, while
  `bodies.blocks` still denotes physical storage. Complete split records and
  split vectors cannot be addressed or used as pointer-based method receivers.
- A record initializer (`aosoa_components(8) Body[1024] bodies = seed;`)
  or a braced record initializer evaluates the original nominal record once,
  then broadcasts its scalar fields and vector components to every logical
  record. Unused tail lanes remain zeroed. This works at runtime and compile time.
  Same-layout declaration and assignment copies retain explicitly written
  padding lanes. Declaration conversions now accept exact-size named AoS, SoA,
  AoSoA and component-AoSoA sources and destinations, including different
  component block widths. Folded constant AoS arrays and bounded AoS parameters
  are accepted. Conversions ignore source padding and zero unused destination
  lanes; identical component layouts retain physical-copy semantics. Runtime
  split-to-split conversion uses a bounded gather/scatter loop without a full
  intermediate array. Compile-time conversion uses the shared record-transfer
  evaluator. Cross-layout assignments also support all four layouts and
  different block widths, reusing existing destination storage. Exact nominal
  record type and logical length are required. Identical layout assignments,
  including self-assignment, preserve physical slots; cross-layout assignments
  ignore source tail lanes and zero destination tail lanes. Bounded AoS
  parameters can be read and written at runtime. Manually overlapping storage
  created with raw pointers is not supported.

## Recursive component-split storage

```c
struct Transform alias Transform { vec3 position; vec3 rotation; };
struct Entity alias Entity { Transform transform; u32 flags; };
aosoa_components(8) Entity[1024] entities;
entities.blocks[0].transform.position.x[3] = 5.0;
```

Nested, nonempty value structs are recursively transformed into private
physical field groups, preserving source field names and order. Numeric, bool,
char and two- to four-lane numeric SIMD leaves become contiguous arrays of the
block width. Both tagged struct references and aliases are supported when the
referenced record is known at declaration time. Unions, pointers, array fields,
unknown nested types and unsupported leaves are rejected; recursive value
cycles are not supported. The parser bounds recursive construction depth.

This initial stage supports automatic local storage, physical block/column
bounds, zero initialization (including unused lanes), same-layout declaration
and assignment copies, `size`/`alignment`, component borrowing and addressability,
and compile-time physical access. Physical access may include unused tail lanes.
Identical-layout copies preserve them. Checked logical scalar leaf access is
also supported, for example `entities.transform.position.x[i]` or
`entities.flags[i]`. The compiler resolves each nested field ordinal, checks
logical bounds once, and selects the block and lane. Scalar leaves support
reads, writes, compound assignment and individual addresses at runtime, and
compile-time reads and writes. Logical columns cannot be borrowed as contiguous
arrays. Only `x`, `y`, `z` and `w` component names are supported in logical
paths; `blocks` at the root still selects physical storage. Whole nested vector
leaves (`entities.transform.position[i]`) support gather/scatter, compound
assignments, swizzles, named lanes (including RGBA aliases), and dynamic lane
reads. Named lanes are addressable; complete vectors and dynamic lane writes
or addresses are not. The index is evaluated once per selection. Whole records (`entities[i]`) and nested records (`entities[i].transform`,
`entities.transform[i]`) support logical gather/scatter. Direct nested field
access selects only the requested leaf or subgroup. Split record addresses
are prohibited; assignment evaluates the destination index once and the
source value before scattering. A recursive collection can broadcast a
single record expression or nested braced initializer at declaration time:

```c
Entity initial = {{vec3(0), vec3(1)}, 0};
aosoa_components(8) Entity[1024] entities = initial;
```

The initializer is evaluated once, then recursively scattered to every logical
record. Unused lanes remain zeroed; identical-layout copies preserve physical
slots. Recursive collections support exact-size declaration conversions from
ordinary AoS arrays and other recursive component layouts, including different
block widths, and can initialize an ordinary AoS array:

```c
Entity[1024] source = initial;
aosoa_components(4) Entity[1024] narrow = source;
aosoa_components(8) Entity[1024] wide = narrow;
Entity[1024] result = wide;
```

Conversions preserve logical field values, ignore unused source lanes and zero
unused destination lanes. Identical component layouts preserve physical slots.
Existing collections also support exact-size cross-layout assignment, reusing
storage and the same recursive transfer rules:

```c
narrow = source;
wide = narrow;
result = wide;
```

Same-layout assignments (including self-assignment) preserve physical slots;
cross-layout assignments ignore unused source lanes and clear unused destination
lanes. Bounded AoS parameters can be written back at runtime. Manually overlapping
storage through raw pointers is unsupported. Nested records are not yet supported
by ordinary SoA or non-component AoSoA layouts.
Ordinary flat component-split layouts retain all existing features.

## Proposed layout contract and open decisions

- Preserve ordinary `Particle[N]` semantics and nominal record identity. Layout
  is explicit, and storage with different layouts is not implicitly ABI-compatible.
- Specify field alignment, padding, allocation size and logical bounds. Use
  existing `size`/`alignment` conventions where appropriate; define layout-specific
  queries before exposing the ABI.
- Define field views and indexing. An AoSoA column is not necessarily contiguous
  across blocks; do not implicitly convert it to a plain `T*`.
- Specify record reads/writes, field assignment, method receiver semantics,
  nested aggregates, initialization, copying and explicit AoS/SoA/AoSoA conversions.
  Do not pretend that a split record has a normal `Particle*` address.
- Decide which storage durations, borrowed parameters, slices, dynamic sizes,
  external linkage and GPU buffer formats are supported. Reject unsupported
  operations rather than silently allocating, copying or changing layout.
- Validate bounds, tails, alignment, compile-time behavior where applicable,
  independent translation units and native target code generation.

## Suggested implementation order

1. Fixed-size top-level SoA storage with field indexing and layout queries (implemented for automatic locals).
2. Field views, initialization, and explicit record access/conversion.
3. Fixed-width AoSoA storage, physical block access, logical field and record indexing, record broadcasting, declaration conversions and cross-layout assignments (implemented).
4. Component-level SIMD-friendly storage and portable SIMD operations (physical blocks, logical scalar/component indexing and whole-vector and whole-record gather/scatter and record broadcasts, declaration conversions and cross-layout assignments implemented).
5. Recursive aggregate splitting (physical blocks, logical leaves, record access, broadcasting, declaration conversions and cross-layout assignments implemented).
6. Engine benchmarks comparing AoS, SoA and AoSoA on representative particle,
   rendering and physics kernels, including memory footprint and throughput.

This is motivated by practical data-oriented rendering and simulation work,
including Casey Muratori's SIMD-oriented approach. The feature should be judged
by measurable benefits, transparent memory behavior and usability, not by a
promise that every data layout is automatically optimal.
