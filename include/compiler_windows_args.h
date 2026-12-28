#pragma once
#include "compiler_arena.h"
#include <string.h>

// The Windows CRT concatenates arguments into a command line. This helper
// returns arena-owned storage or NULL; callers retain their failure policy.
// The clear flag preserves each caller's existing arena clearing policy.
static inline char* compiler_windows_quote_argument(struct CompilerArena* arena,
                                                     const char* arg, b8 clear) {
  size_t length = strlen(arg);
  if (length > (SIZE_MAX - 3) / 2)
    return NULL;
  char* result = compiler_arena_alloc(arena, length * 2 + 3, clear);
  if (!result)
    return NULL;
  char* out = result;
  *out++ = '"';
  while (*arg) {
    size_t slashes = 0;
    while (*arg == '\\') {
      slashes++;
      arg++;
    }
    size_t count = (*arg == '"' || !*arg) ? slashes * 2 : slashes;
    while (count--) {
      *out++ = '\\';
    }
    if (*arg == '"')
      *out++ = '\\';
    if (*arg)
      *out++ = *arg++;
  }
  *out++ = '"';
  *out = 0;
  return result;
}
