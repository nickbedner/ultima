#include "../lib/memory.h"
#include <stdint.h>
#include <stdio.h>
#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <signal.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

static int denies_access(void* address, int write_access) {
#if defined(_WIN32)
  MEMORY_BASIC_INFORMATION info;
  if (!VirtualQuery(address, &info, sizeof(info))) return 0;
  if (info.State == MEM_RESERVE) return 1;
  if (info.State != MEM_COMMIT) return 0;
  return info.Protect == PAGE_NOACCESS ||
         (write_access && info.Protect == PAGE_READONLY);
#else
  pid_t child = fork();
  if (child < 0) return 0;
  if (child == 0) {
    struct rlimit limit = {0, 0};
    setrlimit(RLIMIT_CORE, &limit);
    volatile uint8_t* byte = address;
    if (write_access) *byte = 99;
    else (void)*byte;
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
  if (!page || page > UINTPTR_MAX / 3) return 1;
  uint8_t* base = memory_reserve(page * 3);
  if (!base) return 2;
  uint8_t* middle = base + page;
  int result = 0;
  if (!memory_commit(middle, page)) result = 3;
  else {
    middle[0] = 42;
    middle[page - 1] = 17;
    if (!denies_access(base + page - 1, 0) ||
        !denies_access(middle + page, 1)) result = 4;
    else if (!memory_protect(middle, page, MEMORY_READ_ONLY)) result = 5;
    else if (middle[0] != 42 || !denies_access(middle, 1)) result = 6;
    else if (!memory_protect(middle, page, MEMORY_NO_ACCESS)) result = 7;
    else if (!denies_access(middle, 0) || !denies_access(middle, 1)) result = 8;
    else if (!memory_protect(middle, page, MEMORY_READ_WRITE)) result = 9;
    else if (middle[0] != 42 || middle[page - 1] != 17) result = 10;
    else {
      middle[0] = 33;
      if (middle[0] != 33 || !denies_access(base, 0) ||
          !denies_access(middle + page, 0)) result = 11;
      else if (memory_protect(middle, page, UINT32_MAX) ||
               memory_protect((void*)(UINTPTR_MAX - UINTPTR_MAX % page), page,
                              MEMORY_READ_ONLY)) result = 12;
      else if (middle[0] != 33) result = 13;
    }
  }
  if (!memory_release(base, page * 3)) result = 14;
  if (result) fprintf(stderr, "memory protection test failed: %d\n", result);
  return result;
}
