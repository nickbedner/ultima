#pragma once
#include <stddef.h>
#include "ultima_base.h"

// Compiler-only, stable-address, bulk-release/rewind storage. Zero initialization
// creates an empty arena. Stats are optional and may accumulate over arenas.
struct CompilerArenaBlock;
struct CompilerArenaStats {
  u64 allocations, requested_bytes, blocks, mapped_bytes, live_bytes, peak_bytes;
  u64 reused_blocks, rewinds;
};
struct CompilerArena {
  struct CompilerArenaBlock* block;
  struct CompilerArenaStats* stats;
  struct CompilerArenaBlock* spare;
  size_t spare_bytes;
};
// Marks must be used in stack order and never after disposal. Rewinding
// invalidates allocations made after the mark, not earlier allocations.
struct CompilerArenaMark {
  struct CompilerArena* owner;
  struct CompilerArenaBlock* block;
  size_t used;
};
struct CompilerArenaMark compiler_arena_mark(struct CompilerArena* arena);
void compiler_arena_rewind(struct CompilerArena* arena, struct CompilerArenaMark mark);
void* compiler_arena_alloc(struct CompilerArena* arena, size_t bytes, b8 clear);
// Release idle spare mappings above the caller's retention budget.
// Active allocations and outstanding marks are unaffected.
void compiler_arena_trim_spares(struct CompilerArena* arena, size_t max_bytes);
void compiler_arena_dispose(struct CompilerArena* arena);
