#pragma once
#include "compiler_arena.h"
#include <stdio.h>
#include <stdlib.h>

// Checked array allocation; caller owns the arena and controls its lifetime.
// Preserve the driver/backend fatal-allocation policy.
static inline void* compiler_storage_alloc(struct CompilerArena* arena, size_t count,
                                           size_t size, b8 clear) {
  void* result = size && count > SIZE_MAX / size ? NULL : compiler_arena_alloc(arena, count * size, clear);
  if (!result) {
    fprintf(stderr, "Out of memory allocating compiler storage\n");
    exit(1);
  }
  return result;
}
