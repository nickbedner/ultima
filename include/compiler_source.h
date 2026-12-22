#pragma once

#include <limits.h>
#include <stdio.h>
#include <string.h>
#include "compiler_arena.h"

// Source spans, token lengths, and diagnostic end columns use signed ints.
// Leave room for the one-based EOF column and its one-byte diagnostic span.
#define COMPILER_SOURCE_MAX_BYTES ((size_t)INT_MAX - 2)

enum CompilerSourceResult {
  SOURCE_READ_OK,
  SOURCE_READ_ERROR,
  SOURCE_READ_TOO_LARGE,
  SOURCE_READ_NUL
};

// Both root and included source files use the same bounds and binary checks.
// The caller owns the FILE and the arena, including failure cleanup.
static inline enum CompilerSourceResult compiler_source_read(FILE* file,
    struct CompilerArena* arena, char** text, size_t* length) {
#ifdef _WIN32
  if (_fseeki64(file, 0, SEEK_END)) return SOURCE_READ_ERROR;
  long long end = _ftelli64(file);
#else
  if (fseek(file, 0, SEEK_END)) return SOURCE_READ_ERROR;
  long end = ftell(file);
#endif
  if (end < 0) return SOURCE_READ_ERROR;
  if ((unsigned long long)end > COMPILER_SOURCE_MAX_BYTES) return SOURCE_READ_TOO_LARGE;
  if (fseek(file, 0, SEEK_SET)) return SOURCE_READ_ERROR;
  size_t size = (size_t)end;
  char* buffer = compiler_arena_alloc(arena, size + 1, FALSE);
  if (!buffer || fread(buffer, 1, size, file) != size) return SOURCE_READ_ERROR;
  if (memchr(buffer, 0, size)) return SOURCE_READ_NUL;
  buffer[size] = 0;
  *text = buffer;
  *length = size;
  return SOURCE_READ_OK;
}
