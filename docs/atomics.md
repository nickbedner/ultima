# Atomic operations

Atomics are explicit native compiler intrinsics. They operate on ordinary integer or raw pointer storage through a raw pointer, not a special wrapper type. The compiler emits LLVM atomic instructions and does not insert a thread library, mutex, allocator, or runtime scheduling policy.

```c
global align(64) u32 counter = 0;

void increment() {
  atomic_add(&counter, 1, memory_order.RELAXED);
}

u32 read_counter() {
  return atomic_load(&counter, memory_order.ACQUIRE);
}
```

## Operations

`T` is any signed or unsigned 8-, 16-, 32-, or 64-bit integer type, including native `usize`/`isize`, or a raw pointer type. The type is inferred from the first argument, a raw `T*`. The value arguments follow ordinary implicit conversion rules. Enum-valued, bool-valued, floating-point, callback-valued, and aggregate-valued atomics are not implemented (pointers to these types are permitted where supported by the language).

| Intrinsic | Result |
|---|---|
| `atomic_load(T* ptr, memory_order order)` | Current value |
| `atomic_store(T* ptr, T value, memory_order order)` | void |
| `atomic_exchange(T* ptr, T value, memory_order order)` | Previous value |
| `atomic_add(T* ptr, T value, memory_order order)` | Previous value |
| `atomic_sub(T* ptr, T value, memory_order order)` | Previous value |
| `atomic_and(T* ptr, T value, memory_order order)` | Previous value |
| `atomic_or(T* ptr, T value, memory_order order)` | Previous value |
| `atomic_xor(T* ptr, T value, memory_order order)` | Previous value |
| `atomic_compare_exchange(T* ptr, T expected, T desired, memory_order success, memory_order failure)` | Observed previous value |
| `atomic_fence(memory_order order)` | void |

Pointer values support only load, store, exchange, and compare-and-exchange. The storage argument must be a pointer to a pointer, and the other arguments must match the stored pointer's element type and depth under the normal pointer conversion rules, or be `null`. Pointers to nominally different aggregate types are not interchangeable without an explicit cast. Pointer arithmetic and bitwise atomic operations are rejected. Pointer results preserve the original pointer type, including nominal aggregate identity and indirection depth.

```c
struct node alias node {
  u32 value;
  node* next;
};

global node* head = null;

node* read_head() {
  return atomic_load(&head, memory_order.ACQUIRE);
}

node* replace_head(node* expected, node* replacement) {
  return atomic_compare_exchange(&head, expected, replacement,
    memory_order.ACQ_REL, memory_order.ACQUIRE);
}
```

LLVM emits pointer-typed atomic operations directly, using native pointer-size alignment. No conversion to an integer representation is required. Pointer CAS compares addresses, not the contents of pointed-to objects. The operation does not solve ABA, memory reclamation, or pointee lifetime management: those remain application responsibilities.

Integer add/subtract wrap at the integer width. Compare-and-exchange is strong: it writes `desired` only when the observed value equals `expected`. It returns the observed old value on either outcome; success is `observed == expected`. Unlike C's compare-exchange interface, it does not modify an expected-value pointer and does not return a bool.

```c
u32 observed = atomic_compare_exchange(&counter, 0, 1,
  memory_order.ACQ_REL, memory_order.ACQUIRE);
bool acquired = observed == 0;
```

## Memory ordering

`memory_order` is a built-in strongly typed enum with underlying `u8`. No include is needed. Its members and compile-time constants of this type can be used in order arguments. Arbitrary runtime values and unnamed enum values are rejected. A computed order can be folded explicitly using `@comptime` or a `const` declaration.

| Order | Load | Store | Read-modify-write | Fence |
|---|---|---|---|---|
| RELAXED | yes | yes | yes | no |
| ACQUIRE | yes | no | yes | yes |
| RELEASE | no | yes | yes | yes |
| ACQ_REL | no | no | yes | yes |
| SEQ_CST | yes | yes | yes | yes |

The failure order of compare-exchange must be RELAXED, ACQUIRE, or SEQ_CST, and may not be stronger than the success order (ACQUIRE failure requires ACQUIRE, ACQ_REL, or SEQ_CST success; SEQ_CST failure requires SEQ_CST success). RELAXED fences are rejected rather than treated as no-ops. There is no separate consume order.

## Storage and concurrency

The programmer must provide live, writable storage for modifications and live, readable storage for loads. The pointer address must be aligned to at least the size of the stored integer or pointer type. Explicit casts and raw pointer arithmetic can violate this requirement; there is no runtime alignment or lifetime check. Use aligned storage if necessary. Do not concurrently mix ordinary non-atomic accesses with atomic accesses to the same object without synchronization. Atomic operations do not by themselves protect multi-object invariants or guarantee lock-free progress on every target. LLVM chooses the native lowering for the compilation target.

Atomic operations are runtime-only. They cannot be executed by the compile-time evaluator, and the intrinsic names cannot be declared as ordinary functions or variables. Unevaluated layout queries can still inspect their result types. No additional runtime thread API or thread-local storage is introduced by pointer atomics.

The native test suite exercises every integer width, valid and invalid memory-order combinations, compare-exchange success and failure, and concurrent increments through native C-created threads calling an Ultima callback. Pointer tests exercise typed nulls, nominal aggregate pointers, multiple indirection levels, layout queries, rejected conversions, and concurrent publication of caller-owned nodes. Windows and POSIX thread fixture implementations are included; the Linux x86-64 tests were executed locally.
