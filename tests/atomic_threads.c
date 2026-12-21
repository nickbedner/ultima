#include <stdint.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <pthread.h>
#endif

typedef int32_t (*worker_fn)(void*);
struct worker_context { worker_fn worker; void* user; };
#ifdef _WIN32
static DWORD WINAPI thread_entry(LPVOID arg) {
  struct worker_context* ctx = arg;
  return (DWORD)ctx->worker(ctx->user);
}
#else
static void* thread_entry(void* arg) {
  struct worker_context* ctx = arg;
  ctx->worker(ctx->user);
  return 0;
}
#endif
int32_t run_workers(worker_fn worker, void* user) {
  struct worker_context ctx = {worker, user};
#ifdef _WIN32
  HANDLE threads[4];
#else
  pthread_t threads[4];
#endif
  int started = 0, error = 0;
  for (; started < 4; started++) {
#ifdef _WIN32
    threads[started] = CreateThread(0, 0, thread_entry, &ctx, 0, 0);
    if (!threads[started]) break;
#else
    if (pthread_create(&threads[started], 0, thread_entry, &ctx)) break;
#endif
  }
  for (int i = 0; i < started; i++) {
#ifdef _WIN32
    if (WaitForSingleObject(threads[i], INFINITE) != WAIT_OBJECT_0) error = 1;
    CloseHandle(threads[i]);
#else
    if (pthread_join(threads[i], 0)) error = 1;
#endif
  }
  return started == 4 && !error ? 0 : 1;
}
