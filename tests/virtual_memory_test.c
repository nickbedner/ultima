#include "../lib/memory.h"
#include <stdio.h>
#include <stdint.h>
#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <signal.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

static int inaccessible(void* address) {
#if defined(_WIN32)
  MEMORY_BASIC_INFORMATION info;
  if (!VirtualQuery(address, &info, sizeof(info))) return 0;
  return info.State == MEM_RESERVE ||
         (info.State == MEM_COMMIT && (info.Protect & PAGE_NOACCESS));
#else
  pid_t child = fork();
  if (child < 0) return 0;
  if (child == 0) {
    struct rlimit limit = {0, 0};
    setrlimit(RLIMIT_CORE, &limit);
    volatile uint8_t value = *(volatile uint8_t*)address;
    (void)value;
    _exit(0);
  }
  int status = 0;
  if (waitpid(child, &status, 0) != child) return 0;
  return WIFSIGNALED(status) &&
         (WTERMSIG(status) == SIGSEGV || WTERMSIG(status) == SIGBUS);
#endif
}

int main(void) {
  uintptr_t page = memory_page_size();
  if (!page) return 1;
  uint8_t* base = memory_reserve(page * 2);
  if (!base) return 2;
  int result = 0;
  if (!inaccessible(base) || !inaccessible(base + page)) result = 3;
  else if (!memory_commit(base, page)) result = 4;
  else {
    base[0] = 42;
    if (base[0] != 42 || !inaccessible(base + page)) result = 5;
    else if (!memory_decommit(base, page) || !inaccessible(base)) result = 6;
    else if (!memory_commit(base, page) || base[0] != 0) result = 7;
  }
  if (!memory_release(base, page * 2)) result = 8;
  if (result) fprintf(stderr, "virtual memory protection test failed: %d\n", result);
  return result;
}
