#include "compiler_process.h"
#include "compiler_arena.h"
#include "compiler_storage.h"
#include "compiler_windows_args.h"
#include <string.h>
#ifdef _WIN32
#include <process.h>
#else
#include <errno.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

// The CRT spawn functions concatenate arguments into a Windows command line.
// Quote each argument and escape backslashes before quotes and closing quotes.
char* compiler_quote_windows_argument(struct CompilerArena* arena, const char* arg) {
  size_t length = strlen(arg);
  if (length > (SIZE_MAX - 3) / 2) {
    fprintf(stderr, "Linker argument too long\n");
    exit(1);
  }
  char* result = compiler_windows_quote_argument(arena, arg, FALSE);
  if (!result) {
    fprintf(stderr, "Out of memory allocating compiler storage\n");
    exit(1);
  }
  return result;
}

intptr_t compiler_process_run(struct CompilerArena* arena, const char* path,
                              const char** args, int count) {
#ifdef _WIN32
  const char** quoted = compiler_storage_alloc(arena, (size_t)count + 1, sizeof(*quoted), TRUE);
  for (int i = 0; i < count; i++) {
    quoted[i] = compiler_quote_windows_argument(arena, args[i]);
  }
  intptr_t rc = _spawnv(_P_WAIT, path, quoted);
#else
  (void)arena;
  (void)count;
  // Pass arguments directly rather than constructing a shell command.
  int rc = -1;
  pid_t pid = fork();
  if (pid == 0) {
    execv(path, (char* const*)args);
    perror("could not start linker");
    _exit(127);
  } else if (pid > 0) {
    int status;
    pid_t waited;
    do {
      waited = waitpid(pid, &status, 0);
    } while (waited < 0 && errno == EINTR);
    if (waited == pid && WIFEXITED(status))
      rc = WEXITSTATUS(status);
  }
#endif
  return rc;
}
