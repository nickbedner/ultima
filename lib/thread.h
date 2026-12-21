#pragma once
#include <stdint.h>

typedef int32_t (*thread_entry)(void*);
typedef struct thread_start {
  thread_entry entry;
  void* data;
} thread_start;

typedef struct thread_handle {
  uintptr_t native;
  uintptr_t id;
} thread_handle;

#define THREAD_OK 0
#define THREAD_INVALID 1
#define THREAD_ERROR 2

/* Start with a zero-initialized handle. Keep start and its data valid until
   the worker no longer needs them; joining is the simplest guarantee. */
int32_t thread_create(thread_handle* out, thread_start* start);
/* Join/detach consume the handle on success. Result may be NULL. */
int32_t thread_join(thread_handle* thread, int32_t* result);
int32_t thread_detach(thread_handle* thread);
uintptr_t thread_current(void);
uintptr_t thread_id(thread_handle* thread);
int32_t thread_equal(uintptr_t a, uintptr_t b);
void thread_exit(int32_t result);
void thread_yield(void);
/* Relative duration, in nanoseconds; actual resolution is OS-dependent. */
int32_t thread_sleep(uint64_t nanoseconds);

/* Caller-owned, address-stable synchronization objects. Initialize with {0}.
   The native members are private to this library. Never copy a live object. */
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif defined(__linux__) || defined(__APPLE__)
#include <pthread.h>
#else
#error "Ultima synchronization supports Windows, Linux and macOS"
#endif

#define THREAD_BUSY 3
#define THREAD_TIMEOUT 4
#define MUTEX_PLAIN 1u
#define MUTEX_RECURSIVE 2u

typedef union mutex {
  uint64_t reserved;
  uint8_t storage[128];
  struct {
    uint32_t kind;
#if defined(_WIN32)
    union { SRWLOCK plain; CRITICAL_SECTION recursive; } native;
#else
    pthread_mutex_t native;
#endif
  } impl;
} mutex;

typedef union condition {
  uint64_t reserved;
  uint8_t storage[64];
  struct {
    uint32_t initialized;
#if defined(_WIN32)
    CONDITION_VARIABLE native;
#else
    pthread_cond_t native;
#endif
  } impl;
} condition;

int32_t mutex_init(mutex* lock, uint32_t kind);
int32_t mutex_destroy(mutex* lock);
int32_t mutex_lock(mutex* lock);
int32_t mutex_try_lock(mutex* lock);
int32_t mutex_timed_lock(mutex* lock, uint64_t nanoseconds);
int32_t mutex_unlock(mutex* lock);
int32_t condition_init(condition* cond);
int32_t condition_destroy(condition* cond);
int32_t condition_wait(condition* cond, mutex* lock);
int32_t condition_timed_wait(condition* cond, mutex* lock, uint64_t nanoseconds);
int32_t condition_signal(condition* cond);
int32_t condition_broadcast(condition* cond);

/* Owning, zero-initialized key. Do not copy or destroy while in use.
   Values are per-thread, initially NULL. For destructor keys, values must
   be cleared or their threads joined before destroying the key. */
typedef void (*tls_destructor)(void*);
typedef struct tls_key {
  uintptr_t native;
  uintptr_t active;
} tls_key;
int32_t tls_create(tls_key* key);
int32_t tls_create_with_destructor(tls_key* key, tls_destructor destructor);
int32_t tls_destroy(tls_key* key);
int32_t tls_get(tls_key* key, void** value);
int32_t tls_set(tls_key* key, void* value);

/* Start with {0}. Do not copy, reset or relocate after first use. The
   callback must return normally and must not recursively use this flag. */
typedef void (*once_entry)(void);
#if !defined(_WIN32)
#include <stdatomic.h>
#endif
typedef union once_flag {
  uint64_t reserved;
#if defined(_WIN32)
  INIT_ONCE native;
#else
  _Atomic(uint32_t) state;
#endif
} once_flag;
int32_t call_once(once_flag* flag, once_entry entry);
