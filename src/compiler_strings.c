#include "compiler_strings.h"
#include <stdint.h>
#include <string.h>

struct CompilerStringEntry {
  char* text;
  size_t length;
  u64 hash;
};

char* compiler_string_alloc(struct CompilerStrings* strings, size_t bytes) {
  return compiler_arena_alloc(&strings->arena, bytes, FALSE);
}

char* compiler_string_copy(struct CompilerStrings* strings, const char* text, size_t length) {
  if (length == SIZE_MAX) return NULL;
  char* copy = compiler_string_alloc(strings, length + 1);
  if (!copy) return NULL;
  if (length) memcpy(copy, text, length);
  copy[length] = 0;
  return copy;
}

static u64 string_hash(const char* text, size_t length) {
  u64 hash = UINT64_C(14695981039346656037);
  for (size_t i = 0; i < length; i++) {
    hash ^= (unsigned char)text[i];
    hash *= UINT64_C(1099511628211);
  }
  return hash;
}

static struct CompilerStringEntry* string_slot(struct CompilerStringEntry* entries, size_t capacity,
                                                const char* text, size_t length, u64 hash) {
  size_t i = (size_t)hash & (capacity - 1);
  for (;;) {
    struct CompilerStringEntry* e = &entries[i];
    if (!e->text || (e->hash == hash && e->length == length &&
                    (!length || !memcmp(e->text, text, length)))) return e;
    i = (i + 1) & (capacity - 1);
  }
}

static b8 strings_grow(struct CompilerStrings* strings) {
  if (strings->capacity > SIZE_MAX / 2) return FALSE;
  size_t capacity = strings->capacity ? strings->capacity * 2 : 128;
  if (capacity > SIZE_MAX / sizeof(struct CompilerStringEntry)) return FALSE;
  struct CompilerStringEntry* entries = compiler_arena_alloc(&strings->arena,
      capacity * sizeof(*entries), TRUE);
  if (!entries) return FALSE;
  for (size_t i = 0; i < strings->capacity; i++) {
    struct CompilerStringEntry* e = &strings->entries[i];
    if (e->text) *string_slot(entries, capacity, e->text, e->length, e->hash) = *e;
  }
  // Old tables remain in the compilation arena. Geometric growth bounds their
  // combined capacity below that of the current table; strings never move.
  strings->entries = entries;
  strings->capacity = capacity;
  return TRUE;
}

char* compiler_string_intern(struct CompilerStrings* strings, const char* text, size_t length) {
  if (length == SIZE_MAX) return NULL;
  u64 hash = string_hash(text, length);
  struct CompilerStringEntry* entry = NULL;
  if (strings->capacity) {
    entry = string_slot(strings->entries, strings->capacity, text, length, hash);
    if (entry->text) {
      strings->requests++;
      strings->input_bytes += length + 1;
      return entry->text;
    }
  }
  if (!strings->capacity || strings->count >= strings->capacity - strings->capacity / 4) {
    if (!strings_grow(strings)) return NULL;
    entry = string_slot(strings->entries, strings->capacity, text, length, hash);
  }
  char* copy = compiler_string_copy(strings, text, length);
  if (!copy) return NULL;
  *entry = (struct CompilerStringEntry){copy, length, hash};
  strings->count++;
  strings->requests++;
  strings->input_bytes += length + 1;
  strings->unique_bytes += length + 1;
  return copy;
}

void compiler_strings_dispose(struct CompilerStrings* strings) {
  compiler_arena_dispose(&strings->arena);
  *strings = (struct CompilerStrings){0};
}
