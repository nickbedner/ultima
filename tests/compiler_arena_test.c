#include "compiler_arena.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(test) do { if (!(test)) return __LINE__; } while (0)
static int recycle(void) {
  struct CompilerArenaStats stats = {0};
  struct CompilerArena arena = {.stats = &stats};
  struct CompilerArenaMark empty = compiler_arena_mark(&arena);
  unsigned char* first = compiler_arena_alloc(&arena, 32, TRUE);
  CHECK(first); memset(first, 23, 32);
  struct CompilerArenaMark outer = compiler_arena_mark(&arena);
  unsigned char* tail = compiler_arena_alloc(&arena, 77, TRUE);
  CHECK(tail); memset(tail, 11, 77);
  struct CompilerArenaMark inner = compiler_arena_mark(&arena);
  unsigned char* large = compiler_arena_alloc(&arena, 200000, TRUE);
  CHECK(large); memset(large, 99, 200000);
  CHECK(stats.blocks == 2);
  compiler_arena_rewind(&arena, inner);
  CHECK(first[31] == 23 && tail[76] == 11);
  CHECK(stats.live_bytes == stats.mapped_bytes && arena.spare_bytes > 200000);
  unsigned char* reused = compiler_arena_alloc(&arena, 200000, TRUE);
  CHECK(reused == large && reused[0] == 0 && reused[199999] == 0);
  CHECK(stats.blocks == 2 && stats.reused_blocks == 1);
  compiler_arena_rewind(&arena, outer);
  unsigned char* same = compiler_arena_alloc(&arena, 77, TRUE);
  CHECK(same == tail && same[0] == 0 && same[76] == 0 && first[31] == 23);
  compiler_arena_rewind(&arena, empty);
  CHECK(!arena.block && arena.spare_bytes == stats.live_bytes);
  // Best fit selects the original small block instead of the larger one.
  CHECK(compiler_arena_alloc(&arena, 32, TRUE) == first);
  compiler_arena_rewind(&arena, empty);
  for (size_t i = 0; i < 2000; i++) {
    unsigned char* p = compiler_arena_alloc(&arena, 32, TRUE);
    CHECK(p == first && p[0] == 0 && p[31] == 0);
    memset(p, 42, 32);
    compiler_arena_rewind(&arena, empty);
  }
  CHECK(stats.blocks == 2 && stats.reused_blocks == 2002);
  CHECK(stats.rewinds == 2004);
  // Large allocations are allowed but must not exceed the idle cache cap.
  CHECK(compiler_arena_alloc(&arena, 2 * 1024 * 1024, FALSE));
  compiler_arena_rewind(&arena, empty);
  CHECK(arena.spare_bytes <= 1024 * 1024 && stats.live_bytes == arena.spare_bytes);
  for (int i = 0; i < 32; i++) CHECK(compiler_arena_alloc(&arena, 60000, FALSE));
  compiler_arena_rewind(&arena, empty);
  CHECK(arena.spare_bytes <= 1024 * 1024 && stats.live_bytes == arena.spare_bytes);
  CHECK(compiler_arena_alloc(&arena, 100, FALSE));
  CHECK(arena.block && arena.spare);
  compiler_arena_dispose(&arena);
  CHECK(!arena.block && !arena.spare && !arena.spare_bytes && !stats.live_bytes);
  compiler_arena_dispose(&arena);
  return 0;
}

int main(int argc, char** argv) {
  if (argc > 1 && strcmp(argv[1], "recycle") == 0) return recycle();
  struct CompilerArenaStats stats = {0};
  struct CompilerArena arena = {.stats = &stats};
  CHECK(!compiler_arena_alloc(&arena, SIZE_MAX, TRUE));
  CHECK(!stats.blocks);
  unsigned char* first = compiler_arena_alloc(&arena, 17, TRUE);
  CHECK(first && (uintptr_t)first % _Alignof(max_align_t) == 0);
  for (size_t i = 0; i < 17; i++) CHECK(first[i] == 0);
  memset(first, 123, 17);
  for (size_t i = 0; i < 6000; i++) {
    unsigned char* p = compiler_arena_alloc(&arena, 23, TRUE);
    CHECK(p && (uintptr_t)p % _Alignof(max_align_t) == 0);
    CHECK(p[0] == 0 && p[22] == 0);
    memset(p, 45, 23);
  }
  unsigned char* large = compiler_arena_alloc(&arena, 190001, TRUE);
  CHECK(large && large[0] == 0 && large[190000] == 0);
  large[190000] = 99;
  CHECK(first[0] == 123 && first[16] == 123);
  CHECK(compiler_arena_alloc(&arena, 0, TRUE));
  CHECK(stats.allocations == 6003 && stats.blocks > 1 && stats.blocks < 20);
  CHECK(stats.requested_bytes == 17 + 6000 * 23 + 190001);
  CHECK(stats.live_bytes == stats.mapped_bytes && stats.peak_bytes == stats.live_bytes);
  compiler_arena_dispose(&arena);
  CHECK(!arena.block && !stats.live_bytes);
  compiler_arena_dispose(&arena);
  CHECK(compiler_arena_alloc(&arena, 64, TRUE));
  CHECK(stats.allocations == 6004);
  compiler_arena_dispose(&arena);
  CHECK(!stats.live_bytes);
  struct CompilerArena unprofiled = {0};
  CHECK(compiler_arena_alloc(&unprofiled, 1, FALSE));
  compiler_arena_dispose(&unprofiled);
  return 0;
}
