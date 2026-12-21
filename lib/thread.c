#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#if defined(_WIN32) && !defined(_WIN32_WINNT)
#define _WIN32_WINNT 0x0600
#endif
#include "thread.h"
#include <stddef.h>
#include <string.h>
#if defined(_WIN32)
#include <process.h>
#elif defined(__linux__) || defined(__APPLE__)
#include <pthread.h>
#include <sched.h>
#include <time.h>
#include <errno.h>
#else
#error "Ultima threading library supports Windows, Linux and macOS"
#endif

#if defined(_WIN32)
static unsigned __stdcall entry_adapter(void* arg) {
  thread_start start = *(thread_start*)arg;
  return (unsigned)(uint32_t)start.entry(start.data);
}
#else
_Static_assert(sizeof(pthread_t) <= sizeof(uintptr_t), "unsupported pthread_t");
static void* entry_adapter(void* arg) {
  thread_start start = *(thread_start*)arg;
  return (void*)(intptr_t)start.entry(start.data);
}
#endif

int32_t thread_create(thread_handle* out, thread_start* start) {
  if (!out || out->native || out->id || !start || !start->entry)
    return THREAD_INVALID;
#if defined(_WIN32)
  unsigned id = 0;
  uintptr_t native = _beginthreadex(NULL, 0, entry_adapter, start, 0, &id);
  if (!native) return THREAD_ERROR;
  out->native = native;
  out->id = id;
#else
  pthread_t native;
  if (pthread_create(&native, NULL, entry_adapter, start)) return THREAD_ERROR;
  out->native = (uintptr_t)native;
  out->id = (uintptr_t)native;
#endif
  return THREAD_OK;
}

uintptr_t thread_current(void) {
#if defined(_WIN32)
  return (uintptr_t)GetCurrentThreadId();
#else
  return (uintptr_t)pthread_self();
#endif
}

uintptr_t thread_id(thread_handle* thread) {
  return thread && thread->native ? thread->id : 0;
}

int32_t thread_equal(uintptr_t a, uintptr_t b) {
  if (!a || !b) return 0;
#if defined(_WIN32)
  return a == b;
#else
  return pthread_equal((pthread_t)a, (pthread_t)b) != 0;
#endif
}

int32_t thread_join(thread_handle* thread, int32_t* result) {
  if (!thread || !thread->native || !thread->id) return THREAD_INVALID;
#if defined(_WIN32)
  HANDLE native = (HANDLE)thread->native;
  // A terminated thread's numeric ID may have been reused by the caller.
  if (thread_equal(thread->id, thread_current()) &&
      WaitForSingleObject(native, 0) == WAIT_TIMEOUT) return THREAD_INVALID;
  DWORD code;
  if (WaitForSingleObject(native, INFINITE) != WAIT_OBJECT_0 ||
      !GetExitCodeThread(native, &code) || !CloseHandle(native)) return THREAD_ERROR;
  uint32_t bits = (uint32_t)code;
  if (result) memcpy(result, &bits, sizeof(bits));
#else
  if (thread_equal(thread->id, thread_current())) return THREAD_INVALID;
  void* code;
  if (pthread_join((pthread_t)thread->native, &code)) return THREAD_ERROR;
  if (result) *result = (int32_t)(intptr_t)code;
#endif
  thread->native = 0;
  thread->id = 0;
  return THREAD_OK;
}

int32_t thread_detach(thread_handle* thread) {
  if (!thread || !thread->native || !thread->id) return THREAD_INVALID;
#if defined(_WIN32)
  if (!CloseHandle((HANDLE)thread->native)) return THREAD_ERROR;
#else
  if (pthread_detach((pthread_t)thread->native)) return THREAD_ERROR;
#endif
  thread->native = 0;
  thread->id = 0;
  return THREAD_OK;
}

void thread_exit(int32_t result) {
#if defined(_WIN32)
  _endthreadex((unsigned)(uint32_t)result);
#else
  pthread_exit((void*)(intptr_t)result);
#endif
}

void thread_yield(void) {
#if defined(_WIN32)
  SwitchToThread();
#else
  sched_yield();
#endif
}

int32_t thread_sleep(uint64_t nanoseconds) {
#if defined(_WIN32)
  uint64_t ms = nanoseconds / 1000000 + (nanoseconds % 1000000 != 0);
  while (ms >= INFINITE) {
    Sleep(INFINITE - 1);
    ms -= INFINITE - 1;
  }
  Sleep((DWORD)ms);
#else
  uint64_t seconds = nanoseconds / 1000000000;
  time_t sec = (time_t)seconds;
  if (sec < 0 || (uint64_t)sec != seconds) return THREAD_INVALID;
  struct timespec remaining = {sec, (long)(nanoseconds % 1000000000)};
  while (nanosleep(&remaining, &remaining) != 0) {
    if (errno != EINTR) return THREAD_ERROR;
  }
#endif
  return THREAD_OK;
}

_Static_assert(sizeof(mutex) == 128 && _Alignof(mutex) == _Alignof(uint64_t),
               "native mutex does not fit Ultima storage");
_Static_assert(sizeof(condition) == 64 && _Alignof(condition) == _Alignof(uint64_t),
               "native condition does not fit Ultima storage");

static int mutex_valid(const mutex* lock) {
  return lock && (lock->impl.kind == MUTEX_PLAIN || lock->impl.kind == MUTEX_RECURSIVE);
}

static int condition_valid(const condition* cond) {
  return cond && cond->impl.initialized == 1;
}

#if !defined(_WIN32)
static int32_t sync_status(int error) {
  if (!error) return THREAD_OK;
  if (error == EBUSY) return THREAD_BUSY;
  if (error == ETIMEDOUT) return THREAD_TIMEOUT;
  return THREAD_ERROR;
}

static int realtime_deadline(uint64_t ns, struct timespec* deadline) {
  struct timespec now;
  if (clock_gettime(CLOCK_REALTIME, &now) != 0 || now.tv_sec < 0) return 0;
  uint64_t nanos = (uint64_t)now.tv_nsec + ns % 1000000000;
  uint64_t add = ns / 1000000000 + nanos / 1000000000;
  if (UINT64_MAX - (uint64_t)now.tv_sec < add) return 0;
  uint64_t seconds = (uint64_t)now.tv_sec + add;
  time_t sec = (time_t)seconds;
  if (sec < 0 || (uint64_t)sec != seconds) return 0;
  deadline->tv_sec = sec;
  deadline->tv_nsec = (long)(nanos % 1000000000);
  return 1;
}
#endif

int32_t mutex_init(mutex* lock, uint32_t kind) {
  if (!lock || lock->impl.kind || (kind != MUTEX_PLAIN && kind != MUTEX_RECURSIVE))
    return THREAD_INVALID;
#if defined(_WIN32)
  if (kind == MUTEX_PLAIN) InitializeSRWLock(&lock->impl.native.plain);
  else if (!InitializeCriticalSectionEx(&lock->impl.native.recursive, 0, 0)) return THREAD_ERROR;
#else
  pthread_mutexattr_t attr;
  if (pthread_mutexattr_init(&attr)) return THREAD_ERROR;
  int error = pthread_mutexattr_settype(&attr, kind == MUTEX_PLAIN ? PTHREAD_MUTEX_NORMAL : PTHREAD_MUTEX_RECURSIVE);
  if (!error) error = pthread_mutex_init(&lock->impl.native, &attr);
  pthread_mutexattr_destroy(&attr);
  if (error) return THREAD_ERROR;
#endif
  lock->impl.kind = kind;
  return THREAD_OK;
}

int32_t mutex_destroy(mutex* lock) {
  if (!mutex_valid(lock)) return THREAD_INVALID;
#if defined(_WIN32)
  if (lock->impl.kind == MUTEX_RECURSIVE) DeleteCriticalSection(&lock->impl.native.recursive);
#else
  int error = pthread_mutex_destroy(&lock->impl.native);
  if (error) return sync_status(error);
#endif
  lock->impl.kind = 0;
  return THREAD_OK;
}

int32_t mutex_lock(mutex* lock) {
  if (!mutex_valid(lock)) return THREAD_INVALID;
#if defined(_WIN32)
  if (lock->impl.kind == MUTEX_PLAIN) AcquireSRWLockExclusive(&lock->impl.native.plain);
  else EnterCriticalSection(&lock->impl.native.recursive);
  return THREAD_OK;
#else
  return sync_status(pthread_mutex_lock(&lock->impl.native));
#endif
}

int32_t mutex_try_lock(mutex* lock) {
  if (!mutex_valid(lock)) return THREAD_INVALID;
#if defined(_WIN32)
  int acquired = lock->impl.kind == MUTEX_PLAIN ? TryAcquireSRWLockExclusive(&lock->impl.native.plain)
                                                : TryEnterCriticalSection(&lock->impl.native.recursive);
  return acquired ? THREAD_OK : THREAD_BUSY;
#else
  return sync_status(pthread_mutex_trylock(&lock->impl.native));
#endif
}

#if defined(_WIN32) || defined(__APPLE__)
static int monotonic_milliseconds(uint64_t* milliseconds) {
#if defined(_WIN32)
  *milliseconds = GetTickCount64();
#else
  struct timespec now;
  if (clock_gettime(CLOCK_MONOTONIC, &now) != 0 || now.tv_sec < 0 ||
      (uint64_t)now.tv_sec > (UINT64_MAX - 999) / 1000) return 0;
  *milliseconds = (uint64_t)now.tv_sec * 1000 + (uint64_t)now.tv_nsec / 1000000;
#endif
  return 1;
}
#endif

int32_t mutex_timed_lock(mutex* lock, uint64_t nanoseconds) {
  if (!mutex_valid(lock)) return THREAD_INVALID;
  int32_t result = mutex_try_lock(lock);
  if (result != THREAD_BUSY) return result;
  if (!nanoseconds) return THREAD_TIMEOUT;
#if defined(__linux__)
  struct timespec deadline;
  if (!realtime_deadline(nanoseconds, &deadline)) return THREAD_ERROR;
  return sync_status(pthread_mutex_timedlock(&lock->impl.native, &deadline));
#else
  /* SRWLOCK/CRITICAL_SECTION and macOS pthread mutexes have no portable
     native timed-lock operation. Sleep between attempts, never busy-spin. */
  uint64_t start, now;
  uint64_t ms = nanoseconds / 1000000 + (nanoseconds % 1000000 != 0);
  if (!monotonic_milliseconds(&start)) return THREAD_ERROR;
  for (;;) {
    if (thread_sleep(1000000) != THREAD_OK || !monotonic_milliseconds(&now)) return THREAD_ERROR;
    if (now - start >= ms) return THREAD_TIMEOUT;
    result = mutex_try_lock(lock);
    if (result != THREAD_BUSY) return result;
  }
#endif
}

int32_t mutex_unlock(mutex* lock) {
  if (!mutex_valid(lock)) return THREAD_INVALID;
#if defined(_WIN32)
  if (lock->impl.kind == MUTEX_PLAIN) ReleaseSRWLockExclusive(&lock->impl.native.plain);
  else LeaveCriticalSection(&lock->impl.native.recursive);
  return THREAD_OK;
#else
  return sync_status(pthread_mutex_unlock(&lock->impl.native));
#endif
}

int32_t condition_init(condition* cond) {
  if (!cond || cond->impl.initialized) return THREAD_INVALID;
#if defined(_WIN32)
  InitializeConditionVariable(&cond->impl.native);
#else
  if (pthread_cond_init(&cond->impl.native, NULL)) return THREAD_ERROR;
#endif
  cond->impl.initialized = 1;
  return THREAD_OK;
}

int32_t condition_destroy(condition* cond) {
  if (!condition_valid(cond)) return THREAD_INVALID;
#if !defined(_WIN32)
  int error = pthread_cond_destroy(&cond->impl.native);
  if (error) return sync_status(error);
#endif
  cond->impl.initialized = 0;
  return THREAD_OK;
}

#if defined(_WIN32)
static int32_t condition_wait_windows(condition* cond, mutex* lock, DWORD milliseconds) {
  BOOL ok = lock->impl.kind == MUTEX_PLAIN
    ? SleepConditionVariableSRW(&cond->impl.native, &lock->impl.native.plain, milliseconds, 0)
    : SleepConditionVariableCS(&cond->impl.native, &lock->impl.native.recursive, milliseconds);
  if (ok) return THREAD_OK;
  return GetLastError() == ERROR_TIMEOUT ? THREAD_TIMEOUT : THREAD_ERROR;
}
#endif

int32_t condition_wait(condition* cond, mutex* lock) {
  if (!condition_valid(cond) || !mutex_valid(lock)) return THREAD_INVALID;
#if defined(_WIN32)
  return condition_wait_windows(cond, lock, INFINITE);
#else
  return sync_status(pthread_cond_wait(&cond->impl.native, &lock->impl.native));
#endif
}

int32_t condition_timed_wait(condition* cond, mutex* lock, uint64_t nanoseconds) {
  if (!condition_valid(cond) || !mutex_valid(lock)) return THREAD_INVALID;
#if defined(_WIN32)
  uint64_t ms = nanoseconds / 1000000 + (nanoseconds % 1000000 != 0);
  if (ms >= INFINITE) return THREAD_INVALID;
  return condition_wait_windows(cond, lock, (DWORD)ms);
#else
  struct timespec deadline;
  if (!realtime_deadline(nanoseconds, &deadline)) return THREAD_ERROR;
  return sync_status(pthread_cond_timedwait(&cond->impl.native, &lock->impl.native, &deadline));
#endif
}

int32_t condition_signal(condition* cond) {
  if (!condition_valid(cond)) return THREAD_INVALID;
#if defined(_WIN32)
  WakeConditionVariable(&cond->impl.native);
  return THREAD_OK;
#else
  return sync_status(pthread_cond_signal(&cond->impl.native));
#endif
}

int32_t condition_broadcast(condition* cond) {
  if (!condition_valid(cond)) return THREAD_INVALID;
#if defined(_WIN32)
  WakeAllConditionVariable(&cond->impl.native);
  return THREAD_OK;
#else
  return sync_status(pthread_cond_broadcast(&cond->impl.native));
#endif
}

#if !defined(_WIN32)
_Static_assert(sizeof(pthread_key_t) <= sizeof(uintptr_t), "unsupported pthread_key_t");
#endif

enum { TLS_PLAIN = 1, TLS_DESTRUCTOR = 2 };

static int tls_valid(const tls_key* key) {
  return key && (key->active == TLS_PLAIN || key->active == TLS_DESTRUCTOR);
}

static int32_t tls_create_impl(tls_key* key, tls_destructor destructor) {
  if (!key || key->active || key->native) return THREAD_INVALID;
#if defined(_WIN32)
  DWORD native;
  if (destructor) {
#if defined(_WIN64)
    // Windows 64-bit C and FLS callbacks use the same calling convention.
    native = FlsAlloc((PFLS_CALLBACK_FUNCTION)destructor);
    if (native == FLS_OUT_OF_INDEXES) return THREAD_ERROR;
#else
    // The 32-bit FLS callback calling convention differs from C callbacks.
    return THREAD_ERROR;
#endif
  } else {
    native = TlsAlloc();
    if (native == TLS_OUT_OF_INDEXES) return THREAD_ERROR;
  }
#else
  pthread_key_t native;
  if (pthread_key_create(&native, destructor)) return THREAD_ERROR;
#endif
  key->native = (uintptr_t)native;
  key->active = destructor ? TLS_DESTRUCTOR : TLS_PLAIN;
  return THREAD_OK;
}

int32_t tls_create(tls_key* key) {
  return tls_create_impl(key, NULL);
}

int32_t tls_create_with_destructor(tls_key* key, tls_destructor destructor) {
  if (!destructor) return THREAD_INVALID;
  return tls_create_impl(key, destructor);
}

int32_t tls_destroy(tls_key* key) {
  if (!tls_valid(key)) return THREAD_INVALID;
  // FlsFree can invoke destructors for remaining values. Require callers
  // to clear all live values first; detect a non-null current value here.
  if (key->active == TLS_DESTRUCTOR) {
    void* value = NULL;
    int32_t status = tls_get(key, &value);
    if (status != THREAD_OK) return status;
    if (value) return THREAD_BUSY;
  }
#if defined(_WIN32)
  BOOL freed = key->active == TLS_DESTRUCTOR ? FlsFree((DWORD)key->native)
                                             : TlsFree((DWORD)key->native);
  if (!freed) return THREAD_ERROR;
#else
  if (pthread_key_delete((pthread_key_t)key->native)) return THREAD_ERROR;
#endif
  key->native = 0;
  key->active = 0;
  return THREAD_OK;
}

int32_t tls_get(tls_key* key, void** value) {
  if (!tls_valid(key) || !value) return THREAD_INVALID;
#if defined(_WIN32)
  SetLastError(ERROR_SUCCESS);
  void* result = key->active == TLS_DESTRUCTOR ? FlsGetValue((DWORD)key->native)
                                               : TlsGetValue((DWORD)key->native);
  if (!result && GetLastError() != ERROR_SUCCESS) return THREAD_ERROR;
#else
  void* result = pthread_getspecific((pthread_key_t)key->native);
#endif
  *value = result;
  return THREAD_OK;
}

int32_t tls_set(tls_key* key, void* value) {
  if (!tls_valid(key)) return THREAD_INVALID;
#if defined(_WIN32)
  BOOL set = key->active == TLS_DESTRUCTOR ? FlsSetValue((DWORD)key->native, value)
                                           : TlsSetValue((DWORD)key->native, value);
  if (!set) return THREAD_ERROR;
#else
  if (pthread_setspecific((pthread_key_t)key->native, value)) return THREAD_ERROR;
#endif
  return THREAD_OK;
}

_Static_assert(sizeof(once_flag) == 8 && _Alignof(once_flag) == _Alignof(uint64_t),
               "native once flag does not fit Ultima storage");

#if defined(_WIN32)
static BOOL CALLBACK once_adapter(PINIT_ONCE native, PVOID parameter, PVOID* context) {
  (void)native;
  (void)context;
  (*(once_entry*)parameter)();
  return TRUE;
}
#else
_Static_assert(sizeof(_Atomic(uint32_t)) == sizeof(uint32_t), "unsupported once state representation");
/* Shared only by slow paths. Each completed flag has an acquire-load fast path.
   A callback runs outside the lock, so unrelated flags can initialize in parallel. */
static pthread_mutex_t once_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t once_ready = PTHREAD_COND_INITIALIZER;
static void once_unlock(void* arg) {
  pthread_mutex_unlock((pthread_mutex_t*)arg);
}
#endif

int32_t call_once(once_flag* flag, once_entry entry) {
  if (!flag || !entry) return THREAD_INVALID;
#if defined(_WIN32)
  return InitOnceExecuteOnce(&flag->native, once_adapter, &entry, NULL)
         ? THREAD_OK : THREAD_ERROR;
#else
  enum { ONCE_NEW = 0, ONCE_RUNNING = 1, ONCE_DONE = 2 };
  if (atomic_load_explicit(&flag->state, memory_order_acquire) == ONCE_DONE) return THREAD_OK;
  if (pthread_mutex_lock(&once_lock)) return THREAD_ERROR;
  uint32_t state;
  int error = 0;
  pthread_cleanup_push(once_unlock, &once_lock);
  while ((state = atomic_load_explicit(&flag->state, memory_order_acquire)) == ONCE_RUNNING) {
    error = pthread_cond_wait(&once_ready, &once_lock);
    if (error) break;
  }
  if (!error && state == ONCE_NEW)
    atomic_store_explicit(&flag->state, ONCE_RUNNING, memory_order_relaxed);
  pthread_cleanup_pop(1);
  if (error) return THREAD_ERROR;
  if (state == ONCE_DONE) return THREAD_OK;
  if (state != ONCE_NEW) return THREAD_INVALID;
  entry();
  if (pthread_mutex_lock(&once_lock)) return THREAD_ERROR;
  atomic_store_explicit(&flag->state, ONCE_DONE, memory_order_release);
  error = pthread_cond_broadcast(&once_ready);
  int unlock_error = pthread_mutex_unlock(&once_lock);
  return error || unlock_error ? THREAD_ERROR : THREAD_OK;
#endif
}
