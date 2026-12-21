# Native threads

`lib/thread.hult` declares an optional library; explicitly link `lib/thread.c`.
No changes to the default runtime are required to use this library.
The library uses the C runtime's `_beginthreadex` on Windows and POSIX
pthreads on Linux and macOS. Windows and macOS implementations have not
been tested in the Linux development environment.

From the repository root (adjust include paths relative to your source):

```text
Ultima.exe examples/threads/join.ult --link lib/thread.c -o example.exe
Ultima examples/threads/join.ult --link lib/thread.c --library pthread -o example
```

The first command is for Windows and the second for Linux/macOS.

```c
include "../../lib/thread.hult";

i32 worker(void* data) {
  i32* value = (i32*)data;
  *value = *value + 3;
  return -42;
}

i64 main() {
  i32 value = 7;
  thread_start start = {worker, (void*)&value};
  thread_handle thread = {0, 0};
  if (thread_create(&thread, &start) != THREAD_OK) return 1;
  i32 result = 0;
  if (thread_join(&thread, &result) != THREAD_OK) return 2;
  print(value);  // 10
  print(result); // -42
  return 0;
}
```

## Ownership and lifetime

The caller provides a zero-initialized `thread_handle` and a `thread_start`
containing an `i32(void*)` callback and an explicit data pointer. The adapter
copies the descriptor in the new thread before invoking the callback. There is
no separate allocation by the library for the descriptor or handle; native
thread creation still allocates an operating-system thread stack and resources.

Keep the descriptor unchanged and alive until the new thread has copied it.
Keeping it alive through a successful join is the simplest rule. The same
immutable descriptor can be shared by several workers. Keep the pointed-to data
alive for as long as the worker uses it. Detached workers require an independent
lifetime and synchronization strategy; detaching does not wait for completion.
Do not assume returning from main waits for detached workers.

Handles are unique owning values, not reference-counted objects. Do not copy
an owning handle, overwrite it, mutate its fields, or use one concurrently from
multiple callers. A successful join or detach consumes it and resets both fields
to zero so it can be reused. A failed operation leaves a valid owning handle
unchanged. An empty handle cannot be joined or detached. Joining oneself is
rejected. Joining synchronizes with the worker's completion. Use atomics or other
appropriate synchronization for communication while workers are running; a
thread handle does not make ordinary data accesses atomic.

## API

| Function | Behavior |
| --- | --- |
| `thread_create(thread_handle*, thread_start*)` | Start a worker, store an owning handle. |
| `thread_join(thread_handle*, i32*)` | Wait, consume the handle, optionally store the signed result (`null` discards it). |
| `thread_detach(thread_handle*)` | Release ownership without waiting. |
| `thread_current()` | Return current thread identity (`usize`). |
| `thread_id(thread_handle*)` | Return identity stored in a nonempty handle; otherwise zero. |
| `thread_equal(usize, usize)` | Compare valid live identities; return 1 if equal, 0 otherwise. Zero is invalid. |
| `thread_exit(i32)` | Terminate the calling thread with the given result; does not return. |
| `thread_yield()` | Hint to the operating-system scheduler. |
| `thread_sleep(u64)` | Sleep for a relative duration in nanoseconds. |

Status-returning operations use `THREAD_OK` (0), `THREAD_INVALID` (1), and
`THREAD_ERROR` (2). The last represents a native failure; OS-specific error codes
are not exposed. `@nodiscard` requires consuming these status results.

Thread identities are non-owning tokens, not handles. Do not pass invented or
expired nonzero identities to `thread_equal`. IDs may be recycled when threads
terminate; they are not globally unique. Use a thread handle, not an ID, for
joining or detaching. `thread_exit` is intended for worker threads; calling it
from the initial thread has platform-specific process-lifetime implications.

Sleep is relative rather than a deadline. Windows rounds positive durations up
to milliseconds and uses the OS timer resolution; POSIX restarts nanosleep after
EINTR. Actual delay depends on the platform and scheduler. Yield does not promise
that another thread will run. No scheduling priority, affinity, cancellation,
or custom stack sizing are provided yet.

## Mutexes and condition variables

Synchronization uses the same optional `thread.hult` / `thread.c` library.
Objects are caller-owned, address-stable, and initially zeroed. `mutex` is
128 bytes and `condition` is 64 bytes, each aligned as `u64`. These are
opaque storage unions; the fields exist for native storage, not application
access. The C implementation checks native size and alignment at build time.
No extra heap allocation is made by the library; the OS may allocate its own
resources. Do not copy, move, clear, or modify a live synchronization object.
Initialize once, then destroy only when unlocked and no threads can access
or wait on it. Successful destruction permits reinitialization.

```c
mutex lock = {0};
condition ready = {0};
if (mutex_init(&lock, MUTEX_PLAIN) != THREAD_OK) return 1;
if (condition_init(&ready) != THREAD_OK) return 2;
if (mutex_lock(&lock) != THREAD_OK) return 3;
// Access shared state here.
if (mutex_unlock(&lock) != THREAD_OK) return 4;
if (condition_destroy(&ready) != THREAD_OK) return 5;
if (mutex_destroy(&lock) != THREAD_OK) return 6;
```

| Function | Behavior |
| --- | --- |
| `mutex_init(mutex*, u32)` | Initialize with `MUTEX_PLAIN` or `MUTEX_RECURSIVE`. |
| `mutex_destroy(mutex*)` | Destroy an unused, unlocked mutex. |
| `mutex_lock(mutex*)` | Block until acquired. |
| `mutex_try_lock(mutex*)` | Acquire immediately or return `THREAD_BUSY`. |
| `mutex_timed_lock(mutex*, u64)` | Acquire within a relative timeout in nanoseconds, or return `THREAD_TIMEOUT`. |
| `mutex_unlock(mutex*)` | Release one acquisition by the owning thread. |
| `condition_init(condition*)` | Initialize a condition variable. |
| `condition_destroy(condition*)` | Destroy a condition variable with no waiters or concurrent users. |
| `condition_wait(condition*, mutex*)` | Release the held mutex, wait, and reacquire before returning successfully. |
| `condition_timed_wait(condition*, mutex*, u64)` | Same, with a relative nanosecond timeout. On timeout the mutex is reacquired. |
| `condition_signal(condition*)` | Wake one waiting thread, if any. |
| `condition_broadcast(condition*)` | Wake all waiting threads. |

All functions return `i32` status values and are `@nodiscard`. In addition to
`THREAD_OK`, `THREAD_INVALID`, and `THREAD_ERROR`, synchronization adds
`THREAD_BUSY` (3) and `THREAD_TIMEOUT` (4). Kind constants have type `u32` so
that the interface can use the existing C FFI without by-value enum support.
All mutex kinds support timed acquisition; no separate timed kind is required.

A plain mutex is nonrecursive: never lock it again while owning it. A recursive
mutex permits multiple acquisitions by its owner, with one unlock for each.
Unlock only from the owning thread. The programmer is responsible for these
preconditions; native APIs do not consistently diagnose misuse. Null pointers,
zero-initialized inactive objects and repeated initialization are checked, but
arbitrary invalid pointers, concurrent destruction, copying live objects and
incorrect ownership are not supported.

A condition variable is not an event flag; a signal does not accumulate when
there are no waiters. Protect a shared predicate with the same mutex and check
it in a loop. Wakeups may be spurious, or another thread may consume the work
before a woken thread reacquires the lock. Wait only with the mutex held exactly
once, including recursive mutexes; do not concurrently bind a condition to
different mutexes. On success or timeout the caller owns the mutex again.
A relative timeout is per call, so a predicate loop may need to recompute its
remaining budget to implement an overall deadline. A zero timed-lock duration
tries acquisition immediately; a zero timed condition wait still releases and
reacquires the mutex and may report a wakeup or timeout.

Linux uses native pthread timed mutex acquisition. Windows uses SRW locks for
plain mutexes, critical sections for recursive mutexes and native condition
variables. Windows and macOS timed mutex acquisition use a monotonic-clock
retry loop with one-millisecond sleeps (not busy spinning). POSIX native timed
waits use realtime absolute deadlines calculated from the relative duration,
so wall-clock adjustments can affect them. Windows rounds condition wait
durations up to milliseconds and rejects timeouts at or above the reserved
`INFINITE` value (roughly 49.7 days). Timing accuracy and wakeup order depend
on the scheduler. Windows and macOS implementations are not locally verified.


## Thread-specific storage keys

A `tls_key` is a caller-owned, initially zeroed owning handle. Each native
thread has a separate pointer value for a given key, initially null. Windows
uses `TlsAlloc`/`TlsGetValue`/`TlsSetValue`/`TlsFree`; POSIX uses pthread keys.
The library does not allocate pointed-to objects. Plain keys do not invoke destructors.

```c
tls_key key = {0,0};
if (tls_create(&key) != THREAD_OK) return 1;
i32 value = 42;
if (tls_set(&key, (void*)&value) != THREAD_OK) return 2;
void* result = null;
if (tls_get(&key, &result) != THREAD_OK) return 3;
print(*(i32*)result);
if (tls_destroy(&key) != THREAD_OK) return 4;
```

| Function | Behavior |
| --- | --- |
| `tls_create(tls_key*)` | Allocate an OS TLS key without a destructor. |
| `tls_create_with_destructor(tls_key*, tls_destructor)` | Allocate a key with a non-null `void(void*)` cleanup callback. |
| `tls_set(tls_key*, void*)` | Set the current thread's pointer, including null. |
| `tls_get(tls_key*, void**)` | Return status and write the current thread's pointer on success. |
| `tls_destroy(tls_key*)` | Release the key and reset its handle on success. |

Do not copy a live key. Publish it to workers after creation and destroy it
only after all users have stopped accessing it. Plain key deletion does not
free the values or run callbacks. See the destructor-key rules below. A key
can be reused after successful destruction.
`THREAD_INVALID` indicates invalid arguments or handle state; `THREAD_ERROR`
indicates an OS error. Native TLS key allocation is finite and may fail.
For statically declared per-thread data, use the language's `thread_local`
modifier (see `storage.md`), which requires no optional library.


## One-time initialization

`call_once(once_flag*, once_entry)` initializes shared data exactly once per
flag. It returns `THREAD_OK` after the callback has completed, including on
calls that did not execute it. A successful return synchronizes with the
callback's writes; ordinary shared data initialized there can then be read
without further synchronization provided it is not subsequently modified.

```c
global once_flag initialized = {0};
global u32 capacity = 0;

void initialize_resources() {
  capacity = 1024;
}

u32 get_capacity() {
  if (call_once(&initialized, initialize_resources) != THREAD_OK)
    return 0;
  return capacity;
}
```

The callback has signature `void()` and receives no arguments. A flag is an
8-byte, `u64`-aligned, caller-owned opaque object, initialized with `{0}`
before publication. No separate initialization, allocation or destruction
function is needed. Keep it alive and address-stable during all calls; never
copy, modify or reset it after use. Null arguments return `THREAD_INVALID`.
`call_once` is `@nodiscard` and returns `THREAD_ERROR` on native errors.
If different callbacks are supplied, only the callback of the winning caller
runs; ordinarily all callers should supply the same callback.

A callback must return normally. Do not call `thread_exit`, cancel the
initializing thread, perform nonlocal jumps, or recursively call `call_once`
with the same flag. Such cases are unsupported and may leave waiters blocked.
Nested calls on independent flags are supported, provided dependencies are
acyclic. Callback failure is not automatically retried; the callback is
responsible for publishing any application-specific failure status.

Windows uses `InitOnceExecuteOnce`. POSIX uses an atomic acquire-load fast
path for completed flags, and a shared statically initialized pthread mutex
and condition variable for the slow path. The callback runs outside the
shared mutex. Completion publishes writes with release ordering and wakes
waiters, which recheck their own flag. Distinct flags can initialize in
parallel; no per-flag OS object or library heap allocation is required.
Slow paths can contend or wake unrelated waiters. Windows and macOS are not
locally verified.

## TLS destructor callbacks

```c
void cleanup(void* data) {
  // Release resources referenced by data.
}

tls_key key = {0,0};
if (tls_create_with_destructor(&key, cleanup) != THREAD_OK) return 1;
```

For a destructor-enabled key, normal thread return and `thread_exit` invoke
the native destructor for a non-null value. The pointer must remain valid
after the worker returns; do not store a pointer to a worker's automatic local
variable for cleanup at exit. A successful `thread_join` waits for cleanup.
Clearing or replacing a value does not call its destructor; explicitly clean
up any value displaced by `tls_set` if needed. A null callback is invalid.

POSIX uses `pthread_key_create` with the callback. 64-bit Windows uses FLS
(`FlsAlloc`, `FlsGetValue`, `FlsSetValue`, `FlsFree`) for destructor-enabled
keys only, using the common native callback calling convention. Plain keys
retain Win32 TLS behavior. 32-bit Windows returns `THREAD_ERROR` for
destructor-enabled key creation. FLS values follow fibers if an application
uses native fiber switching; this API guarantees thread semantics only for
ordinary threads without fiber switching. FLS cleanup may also occur on
fiber deletion or FLS index release.

Destroy a destructor key only after all users have exited or cleared their
values, and no concurrent accesses or callbacks are possible. Destruction
returns `THREAD_BUSY` if the current thread has a non-null value; it cannot
check other threads' values. Under these ownership rules, destruction does
not run callbacks. Do not destroy or re-arm the same key in its destructor.
POSIX repeated destructor iterations and destructor ordering are not part
of the portable contract. Do not rely on cleanup during forced termination,
process exit, or after the callback code or its data have been unloaded.
Callbacks must return normally; avoid blocking or waiting on other threads
during native exit cleanup. No library heap allocation is introduced.
Windows and macOS remain unverified locally.
