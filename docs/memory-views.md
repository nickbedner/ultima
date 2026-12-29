# Non-owning memory views

Ultima provides memory representation and checked addressing, not allocation
policies. There is no standard heap allocator, owning dynamic container,
automatic growth, allocator interface or hidden backing-storage allocation.
Users can build their own memory systems from the existing page primitives
in [virtual memory](virtual-memory.md) and [raw memory](raw-memory.md).

## Contiguous view foundation

```c
i32[4] storage = 0;
view i32[] values = {storage, 4};
values[2] += 42;
```

A view is an automatic local descriptor consisting of a typed `T* data` and
`usize length`. It does not own, initialize, copy or release backing storage.
The descriptor's length is the number of accessible elements, not an active
entity count or a capacity-management policy. A declaration with no
initializer creates `{null, 0}`. A descriptor can be copied or reassigned to
another view of exactly the same element type; the descriptors are independent
but refer to the same backing data. `size(view_variable)` describes the
**descriptor**, not the referenced storage.

```c
view i32[] values;
values.data = storage;
values.length = 4;
view i32[] alias_view = values;
```

The fields remain explicitly writable. Assigning them is a
manual binding operation, not a proof of mapping ownership or actual allocated
length. Typed pointer rules apply. The programmer must ensure the entire
advertised span is live, sufficiently large, writable when written, and
committed; avoid concurrent descriptor mutation without synchronization.
When backing memory is released, all views and pointers into it become invalid.

`values[i]` evaluates the index once, checks against the current runtime
length, and rejects null, misaligned, unrepresentable or address-wrapping
spans using native element size and alignment. Invalid descriptors trap via
the existing bounds error path. Signed negative indices are rejected. These
checks cannot establish actual mapping length, lifetime or protection. Explicit
`.data` access is an ordinary raw pointer and bypasses view bounds checking.
Individual elements are addressable; pointers derived from them also follow
ordinary raw pointer rules.

Numeric scalars, bool, char, numeric SIMD values and earlier declared nonempty
value structs are supported. Persistent views and compile-time pointer
manipulation are unsupported.

## Explicit virtual memory example

See `examples/view_pages.ult` for a view backed by a programmer-managed
reservation. Commit additional pages before extending the advertised length;
never access uncommitted pages. The example uses the existing memory page
interface, with no new runtime allocation functions.

## Backing storage layout queries

```c
view vec3[] positions;
usize slots = 1024;
usize bytes = layout_size(positions, slots);
usize align = layout_alignment(positions);
```

Both queries take an addressable contiguous view and return `usize`. They use the
native target ABI allocation size (including padding) and alignment of the
**element**, not the descriptor. They do not read or modify the descriptor,
require it to be bound, or touch any backing memory. The size query evaluates
its unsigned `usize` extent once, independently of the descriptor's length.
It returns zero for an empty extent or if the required bytes would exceed
`PTRDIFF_MAX`; nonzero requests returning zero must be treated as failure.
Signed variable counts require an explicit conversion after validating them.
These reserved query forms may also be evaluated at compile time when target
ABI information and a constant extent are available. Neither query reserves,
commits, initializes, binds or releases memory. Page rounding remains the
programmer's responsibility and must also be checked for overflow.

## Validated binding

```c
view i32[] values;
i32[4] storage = 0;
if (!layout_bind(&values, storage, size(storage), 4)) return 1;
values[0] = 42;
if (!layout_bind(&values, null, 0, 0)) return 2;
```

`layout_bind(&view, memory, available_bytes, extent)` is a runtime-only,
`@nodiscard` bool-returning intrinsic. Its first argument is the address of a
named mutable view, an addressable embedded view field, or a named pointer-to-view parameter. For contiguous
views, the second argument is a matching mutable typed pointer or array, `void*`,
or `null`, followed by two unsigned `usize` values. As with other ordinary
intrinsics, a user-defined function may shadow the name. Argument expressions
are evaluated once in source order before changing the descriptor.

Binding succeeds only when the element alignment is satisfied, the required
bytes fit within `PTRDIFF_MAX` and the advertised byte span, the advertised
address range does not wrap, and (for a direct bounded array) the advertised
span does not exceed that array's known size. Null is accepted only when both
extent and available bytes are zero. A nonnull aligned pointer with an empty
extent may also be bound. A failed binding leaves both descriptor fields
unchanged; a successful binding changes only those fields. It does not access
backing storage or invalidate other copies of the descriptor.

The programmer is responsible for the actual mapping, committed pages,
permissions, lifetime and synchronization. An explicit pointer cast can erase
known array bounds. Binding is not an atomic descriptor update. The operation
never reserves, commits, releases, initializes, copies or relocates memory.
The page-backed example uses checked binding after each explicit commit.

## Native SoA views

```c
struct Particle alias Particle {
  vec3 position;
  vec3 velocity;
  f32 lifetime;
};
view soa Particle[] particles;
align(32) u8[4096] backing = 0;
if (!layout_bind(&particles, backing, size(backing), 64)) return 1;
particles.length = 12;
particles.position[0] += particles.velocity[0];
```

A SoA view is a non-owning descriptor with a private backing pointer, a
public `usize length`, and a private physical column extent. It starts empty.
`layout_size(view, extent)` lays out one array of each field, in declaration
order, aligning each start to that field's target ABI alignment and rounding
the final size to the maximum field alignment. `layout_alignment(view)`
returns that maximum. The bytes match fixed-size native SoA with the same
record and extent. Numeric scalars, bool, char and numeric SIMD fields are
supported; nested records, pointers, arrays, unions and masks are not yet
supported. Queries do not read the descriptor and are available at compile
time with target ABI information. Zero denotes empty or unrepresentable size.

Use `layout_bind` to bind mutable `u8` storage (bounded arrays, unsized arrays,
or pointers), `void*`, or null under the existing empty-span rules. It checks
alignment, required bytes, available span, address overflow, and known byte
array bounds, then sets both length and physical extent to the supplied
extent. Failed binding preserves all descriptor fields. Binding does not
initialize or read any backing storage. A raw pointer or cast cannot prove
allocation size, commitment or lifetime.

Changing `.length` only changes accessible bounds, never column offsets.
Indexing traps if length exceeds the bound physical extent, if the index is
outside length, or if the descriptor's address range is invalid. Rebinding to
a different physical extent can change the offsets; it does not migrate any
existing values. A user must explicitly arrange such storage changes. Copies
of the same nominal SoA view share backing memory but have independent
lengths. `layout_bind(&particles, null, 0, 0)` unbinds only that descriptor.

Logical field access (`particles.position[i]`), normal vector operations,
and pointers to individual fields are supported. The logical index is
computed once. An unindexed field is not a pointer or borrowable array.
The only source-visible descriptor field is `.length`; a record field named
`length` is accessible as `.length[i]`. A record field named `blocks` is
also valid. Whole-record access uses the original nominal record type:

```c
Particle p = particles[i];
p.position += p.velocity;
particles[i] = p;
particles[i].lifetime -= 1.0;
```

Whole-record reads gather independent values, and assignments scatter the
fully evaluated source record. The destination index is evaluated once and
the descriptor is validated before the source is evaluated. The selection
uses the physical extent and accessible length, with one bounds check per
whole-record access. Direct record-field selection is lowered to the same
column access as `particles.lifetime[i]`; it does not gather unrelated
fields. `&particles[i].lifetime` is valid, but `&particles[i]` and methods
requiring a contiguous record pointer are not. Record values can be passed
to and returned from ordinary functions. Persistent storage, compile-time
backing memory access and whole-collection cross-layout transfers are deferred. Backing storage must be committed and live throughout
access (including evaluation of the source of an assignment); there is no
allocation, page tracking, automatic growth or ownership policy.

## Native AoSoA views

```c
view aosoa(8) Particle[] particles;
usize bytes = layout_size(particles, slots);
if (!layout_bind(&particles, memory, bytes, slots)) return 1;
particles[0].position += particles[0].velocity;
```

AoSoA views have the same three descriptor fields and binding rules as SoA
views. Width is a power of two from 1 to 64 and is part of nominal type
identity. Each physical block is one ABI-aligned SoA of width W; backing
size is `ceil(extent / W) * block_size`, checked against `PTRDIFF_MAX`.
A final partial block occupies a full block. Alignment and size match
fixed-size native AoSoA of the same record, width and extent. Queries do
not read the descriptor. Binding neither initializes tail slots nor touches
backing bytes. Failed binding preserves the descriptor.

Logical field and whole-record indexing use `index / W` and `index % W`
after validating the descriptor and index. Both `particles.position[i]`
and `particles[i].position` are supported. Individual field addresses are
valid; whole records and logical columns are not contiguous arrays. The
accessible length can be adjusted within the bound extent, with no changes
to block offsets. Rebinding to a larger extent at the same address keeps
existing block offsets unchanged, but the programmer must ensure the larger
span is committed and live. The view never commits pages or copies records. See
`examples/view_aosoa_pages.ult` for explicit incremental page commitment
and rebinding at the same base address.
Explicit physical access selects a full block: `particles.blocks[b].position[lane]`.
The block index must be below `ceil(length / W)` and the descriptor must be
valid. The last accessible block exposes all W physical lanes, even those
beyond the current logical length. This is deliberate for explicit SIMD
loads and stores: the programmer must initialize any lanes they read and
mask or skip inactive records as appropriate. Later blocks are inaccessible,
even when the physical extent is larger. Lane indices have the ordinary
fixed-array bound W. A physical field is a contiguous bounded array and can
be borrowed by existing array parameters or SIMD memory intrinsics. A full
physical block has the same type as a fixed-size AoSoA block with matching
record and width. `blocks` is reserved for physical selection; a record field
named `blocks` remains accessible as `particles[i].blocks`. An unindexed
`particles.blocks` is not an array or pointer value. Cross-layout descriptor
conversion is not supported.

## Component-split AoSoA views

`view aosoa_components(W) Record[] p;` creates a non-owning descriptor with
an explicit power-of-two block width (1 to 64). Binding, byte sizing and
alignment use the exact ABI of the corresponding fixed-size physical block,
including scalar alignment rather than original vector padding. No backing
memory is allocated or initialized. Physical blocks are bounded by
`ceil(p.length / W)` and expose all W lanes of each accessible block.

```c
view aosoa_components(8) Particle[] p;
if (!layout_bind(&p, memory, bytes, slots)) return 1;
simd f32[8] x = vector_load_unaligned(p.blocks[b].position.x, 8);
vector_store_unaligned(p.blocks[b].position.x, x + 1.0);
```

Component columns are ordinary bounded scalar arrays. A physical block is
nominally compatible with fixed-size component AoSoA of the same record and
width. Descriptor copies alias backing memory; different layout types and
widths cannot be assigned to one another. This stage supports flat scalar
and numeric two- to four-lane vector fields.

Logical scalar fields and vector components can be indexed directly:

```c
p.position.x[i] += p.velocity.x[i] * dt;
p.lifetime[i] -= dt;
f32* x = &p.position.x[i];
```

Each selection evaluates its index once, validates the descriptor and checks
`i < p.length` before selecting the physical block and lane. Logical indexing
excludes unused lanes even when they are accessible through physical blocks.
It uses the same ABI block layout and does not allocate or initialize memory.
The entire logical column cannot be borrowed as a contiguous array; borrow
an individual physical block's column instead. Component names are x, y, z
and w, according to the vector width. Whole-vector logical reads and writes
also gather and scatter the scalar columns:

```c
p.position[i] += p.velocity[i] * dt;
p.velocity[i].y += gravity * dt;
p.position[i].xz = p.position[i].zx;
vec3 value = p.position[i];
```

Each whole-vector selection evaluates the index once, snapshots the descriptor
and validates runtime bounds before forming scalar addresses. Compound updates
and swizzle assignments use the existing vector arithmetic; the source is
computed before destination stores. Named lanes (including rgba aliases)
resolve directly to scalar columns and can be addressed. A complete split
vector has no contiguous address. Dynamically indexed lane reads are supported;
indexed lane writes and addresses are not yet supported. Backing storage is
runtime-only, and must remain accessible throughout the operation, including
any source expression evaluation. Whole-record reads and writes use the same
checked block/lane selection as vector operations:

```c
Particle value = p[i];
value.position += value.velocity * dt;
p[j] = value;
p[i].position.y += gravity * dt;
```

A read gathers an independent nominal record, and a write captures the
selection and evaluates its complete source before scattering fields. Direct
record-field access selects only the requested field or component. Aliased
views and self-assignment are supported as long as backing storage remains
accessible. A complete split record has no contiguous address and cannot be
a mutable method receiver. `p[i].blocks` selects a record field named blocks,
not the physical block interface `p.blocks[b]`. Nested value structures are supported in component views through explicit
physical blocks:

```c
view aosoa_components(8) Entity[] entities;
if (!layout_bind(&entities, memory, bytes, slots)) return 1;
entities.blocks[b].transform.position.x[lane] = 10.0;
```

The recursive block generator is shared with fixed-size component AoSoA,
so identical record and width combinations have the same nominal physical
block type. Layout queries use the entire recursive block's target ABI,
including all nested field alignment. Nested value structs may contain
scalar and numeric two- to four-lane vector leaves; pointers, arrays,
unions, cyclic value structures and excessive nesting remain unsupported.
Bounded nested columns support borrowing, SIMD loads and stores, and
individual element addresses. Full physical blocks intersecting `.length`
are accessible, including final-block tail lanes; binding never initializes
any of those lanes. Recursive views support descriptor copying and whole
physical block copying. Logical scalar leaves are accessible at any supported
nesting depth, including scalar fields of the outer record:

```c
entities.transform.position.x[i] += entities.velocity.x[i] * dt;
entities.flags[i] = 1;
f32* x = &entities.transform.position.x[i];
```

Each selection validates the descriptor and checks the logical index against
`.length` once, then follows the physical field path in the selected block.
The logical interface excludes tail lanes; explicit physical block access
continues to expose them. Logical columns are not contiguous across blocks,
so only individual leaf addresses and bounded physical arrays may be borrowed.
Backing memory must remain accessible during the operation; these views never
allocate, initialize or commit storage. Whole nested vector selections use the
same checked path and gather/scatter machinery as flat component views:

```c
entities.transform.position[i] += entities.velocity[i] * dt;
entities.transform.rotation[i].y += angle;
entities.transform.position[i].xz = entities.transform.position[i].zx;
```

Named components resolve to scalar addresses; swizzles update the selected
lanes only. Dynamic lane reads are supported, but dynamic lane writes and
addresses are not. A split vector cannot be addressed as a whole. Nested
record groups are not vectors, even if they have two to four scalar fields.
Whole recursive records and nested record groups can be gathered and
scattered independently:

```c
Entity e = entities[i];
entities[j] = e;
Transform t = entities[i].transform;
entities.transform[j] = t;
entities[i].transform.position += velocity * dt;
```

The selected index is evaluated once, and the checked block and nested
physical group are captured before evaluating the complete source of a
write. Nested fields can be accessed without gathering unrelated fields.
Split record groups have no contiguous address and cannot be mutable
method receivers. Binding and record transfer never allocate or initialize
unselected storage, including physical-only tail lanes.

## View function parameters

All four view layouts can be passed by value to ordinary Ultima functions.
The parameter is a local copy of the small descriptor, not a copy of the
backing collection. The record type, layout and block width must match;
no implicit conversions or raw-array-to-view coercions occur.

```c
void integrate(view aosoa_components(8) Entity[] entities, f32 dt) {
  for (usize i = 0; i < entities.length; i++) {
    entities[i].transform.position += entities[i].velocity * dt;
  }
}
```

Call `integrate(entities, dt)` with a bound view. Record writes affect the
original backing storage, but assigning `.length`, copying or rebinding a
parameter changes only its local descriptor. Forwarding copies that descriptor
again, preserving backing aliases. Bounds checks use the callee's current
length; layout queries and checked binding work on the parameter. Passing a
view neither validates nor touches its backing memory until an operation
requires it. The programmer remains responsible for lifetime, commitment and
synchronization. View parameters are runtime-only and are not supported in
native `extern` signatures or callback type declarations.

## View return values

Ordinary file-scope Ultima functions can return any of the four view layouts
by value, including recursive component views. The return type interns the
same nominal descriptor as local declarations and parameters. For example:

```c
view aosoa_components(8) Entity[] bind_entities(void* memory, usize bytes,
                                               usize slots) {
  view aosoa_components(8) Entity[] result;
  if (!layout_bind(&result, memory, bytes, slots)) return result;
  return result;
}
```

The caller can initialize or assign a matching view from the result, or pass
it directly to a matching view parameter. Returning an empty view is valid.
No implicit layout or block-width conversion occurs. The descriptor is
copied, not the backing storage; a returned view must not outlive the memory
it references. In particular, returning a descriptor bound to a callee's
automatic local array can produce a dangling view. The compiler does not
track backing lifetimes or validate memory on return. Returning a view is
runtime-only; external functions, callbacks, methods and pointer-to-view
return syntax are not supported by this stage. Bind failures must still be
handled by the user; the example returns an empty view on failure.

## Pointer-to-view parameters

Ordinary Ultima functions may accept a single pointer to a matching view
via `view T[]*` or the corresponding split-layout syntax. Unlike by-value
parameters, these point to the caller's descriptor:

```c
bool bind_entities(view aosoa_components(8) Entity[]* entities,
                   void* memory, usize bytes, usize slots) {
  return layout_bind(entities, memory, bytes, slots);
}
```

Call `bind_entities(&entities, memory, bytes, slots)` with a named view.
Forwarding the pointer retains descriptor identity. `p->length` accesses
its length directly, and `*p` reads or assigns an entire descriptor. To
index a split view through the pointer, first copy `*p` into a named local
view and use its ordinary checked indexing operations. Changing the local
copy does not update the original descriptor unless explicitly assigned back.

`layout_bind(p, ...)` accepts a named single-level view pointer and checks
its nonnull address, descriptor ABI alignment and representable descriptor
span in addition to the backing-memory checks. A null or numerically invalid
destination returns false without storing; a failed binding does not modify
the descriptor. All arguments are evaluated before the checks and stores.
This does not prove the descriptor pointer is mapped, writable or live;
ordinary raw-pointer dereferencing is still the programmer's responsibility.
No ownership, allocation or synchronization is implicit.

Parameters require exact nominal layout, record type and block width. The
syntax is runtime-only; pointer-to-view local declarations, pointer-to-view
returns, multiple indirections, callbacks and external signatures are not
introduced by this stage.

## Non-allocating layout conversion

`layout_copy(destination, source)` returns a mandatory boolean result and
copies logical values between two already-bound addressable views. The element
or nominal record type must match, but physical layouts and block widths
may differ. Both descriptors are snapshotted and checked before any store.
Equal accessible lengths are required; physical extents may differ. The
operation copies only accessible records and does not alter descriptors,
unused lanes or inaccessible records. Ordinary ABI padding bytes inside
copied records are not part of the value contract. It does not initialize
backing memory.

```c
view soa Particle[] columns;
view aosoa_components(8) Particle[] blocked;
// Bind both memory regions explicitly first.
if (!layout_copy(blocked, columns)) return 1;
```

Invalid lengths, alignment, null nonempty storage, size or address overflow,
and overlapping full bound backing spans return false without a backing
store. Identical layout, base, extent and length are a successful no-op;
valid equal empty lengths also succeed without touching backing memory.
Overlap detection is conservative: split view spans include unused lanes
and inaccessible physical capacity. This is not an in-place conversion or
memmove. Distinct virtual addresses mapping the same physical memory cannot
be detected; callers must avoid such aliasing. The programmer must ensure
source records are initialized and both memory regions are live and accessible
throughout the copy, and synchronize concurrent access. Actual faults are not
recoverable or transactional. Runtime-only; no intermediate collection, heap
allocation, ownership transfer or automatic commitment is involved.

## Next stages

SIMD tail masks and performance benchmarks. The user owns active counts,
growth policies and backing allocation.

## Embedded views

```ult
struct Body alias Body { vec3 position; vec3 velocity; };
struct System alias System {
  view aosoa_components(8) Body[] bodies;
  usize active_count;
};
view aosoa_components(8) Body[] empty;
System system = {empty, 0};
// memory, bytes and slots are supplied by the programmer.
if (!layout_bind(&system.bodies, memory, bytes, slots)) return 1;
system.bodies[0].position = vec3(1, 2, 3);
```

All four view types can be ordinary struct fields. An embedded descriptor
occupies the same inline storage and has the same nominal type as a standalone
view. Initialize a containing struct with matching initialized descriptors.
Copying a containing struct copies only descriptors and ordinary fields; backing
memory remains shared. Explicit binding, layout queries, record and logical
column access, physical blocks and `layout_copy` work through nested fields,
array elements of containing structs and pointers to containing structs.
Layout queries are type-only: the descriptor receiver is not evaluated.

Embedded descriptors require initialized automatic storage in this stage.
Unions, global/persistent containing objects, temporary descriptor selection,
and compile-time backing storage access are unsupported. No allocation,
initialization of backing storage, ownership or lifetime policy is introduced.
