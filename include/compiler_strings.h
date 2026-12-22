#pragma once
#include "compiler_arena.h"

// Compilation-owned immutable strings. Identifier addresses are canonical only
// within one pool; static names and derived names need not be interned.
struct CompilerStringEntry;
struct CompilerStrings {
  struct CompilerArena arena;
  struct CompilerStringEntry* entries;
  size_t count, capacity;
  u64 requests, input_bytes, unique_bytes;
};
char* compiler_string_alloc(struct CompilerStrings* strings, size_t bytes);
char* compiler_string_copy(struct CompilerStrings* strings, const char* text, size_t length);
char* compiler_string_intern(struct CompilerStrings* strings, const char* text, size_t length);
void compiler_strings_dispose(struct CompilerStrings* strings);
