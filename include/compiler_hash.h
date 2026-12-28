#pragma once
#include "ultima_base.h"
#include <stddef.h>
#include <string.h>

// FNV-1a over bytes. Token slices need not be NUL-terminated; names are.
static inline u64 compiler_hash_bytes(const char* text, size_t length) {
  u64 hash = UINT64_C(14695981039346656037);
  for (size_t i = 0; i < length; i++) {
    hash ^= (unsigned char)text[i];
    hash *= UINT64_C(1099511628211);
  }
  return hash;
}

static inline u64 compiler_hash_name(const char* name) {
  u64 hash = UINT64_C(14695981039346656037);
  for (; *name; name++) {
    hash ^= (unsigned char)*name;
    hash *= UINT64_C(1099511628211);
  }
  return hash;
}

static inline b8 compiler_name_equal(const char* a, const char* b) {
  return a == b || strcmp(a, b) == 0;
}
