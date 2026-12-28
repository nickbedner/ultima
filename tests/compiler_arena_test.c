#include "compiler_arena.h"
#include "compiler_worker.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <time.h>
#define CHECK(test) do { if (!(test)) return __LINE__; } while (0)
static int worker_idle(void) {
  struct CompilerArenaStats stats = {0};
  struct CompilerArena arena = {.stats = &stats};
  struct CompilerArenaMark empty = compiler_arena_mark(&arena);
  char* args[6] = {"ultima", "-c", NULL, NULL, NULL, NULL};
  // Exercise the same completion helper used by both live transports. The
  // fake paths need not be legal operating-system filenames.
  args[2] = compiler_arena_alloc(&arena, 32, FALSE);
  args[3] = "-o";
  args[4] = compiler_arena_alloc(&arena, 200000, FALSE);
  CHECK(args[2] && args[4]);
  memset(args[2], 1, 32);
  memset(args[4], 2, 200000);
  size_t before = (size_t)stats.live_bytes;
  compiler_worker_finish_request(&arena, empty, args, 2);
  CHECK(before > 200000 && arena.spare_bytes == 65536);
  CHECK(!arena.block && stats.live_bytes == arena.spare_bytes);
  CHECK(args[0] && args[1] && !args[2] && !args[3] && !args[4]);
  printf("worker request mappings: %zu -> %zu bytes\n", before, arena.spare_bytes);
  for (unsigned i = 0; i < 2000; i++) {
    args[2] = compiler_arena_alloc(&arena, 32, TRUE);
    args[3] = "-o";
    args[4] = compiler_arena_alloc(&arena, 32, TRUE);
    CHECK(args[2] && args[4] && !args[2][0] && !args[4][31]);
    memset(args[2], 3, 32);
    compiler_worker_finish_request(&arena, empty, args, 2);
    CHECK(arena.spare_bytes == 65536 && stats.live_bytes == 65536);
  }
  CHECK(stats.blocks == 2 && stats.reused_blocks == 2000);
  // Trimming spares must not touch active allocations or invalidate marks.
  char* keep = compiler_arena_alloc(&arena, 16, TRUE);
  CHECK(keep); memset(keep, 5, 16);
  struct CompilerArenaMark outer = compiler_arena_mark(&arena);
  CHECK(compiler_arena_alloc(&arena, 200000, FALSE));
  compiler_arena_rewind(&arena, outer);
  compiler_arena_trim_spares(&arena, 0);
  CHECK(!arena.spare && !arena.spare_bytes && keep[15] == 5);
  CHECK(stats.live_bytes == 65536);
  compiler_arena_rewind(&arena, empty);
  compiler_arena_dispose(&arena);
  CHECK(!stats.live_bytes && !arena.block && !arena.spare);
  return 0;
}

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

// Test both partial dirty prefixes and retained blocks. Inspect every byte,
// including a fresh suffix that crosses a previous allocation boundary.
static int zero_ranges(void) {
  struct CompilerArena arena = {0};
  struct CompilerArenaMark empty = compiler_arena_mark(&arena);
  unsigned char* keep = compiler_arena_alloc(&arena, 19, FALSE);
  CHECK(keep); memset(keep, 0xa5, 19);
  struct CompilerArenaMark mark = compiler_arena_mark(&arena);
  unsigned char* p = compiler_arena_alloc(&arena, 4097, FALSE);
  CHECK(p); memset(p, 0x5a, 4097);
  compiler_arena_rewind(&arena, mark);
  unsigned char* short_alloc = compiler_arena_alloc(&arena, 23, TRUE);
  CHECK(short_alloc == p);
  for (size_t i = 0; i < 23; ++i) CHECK(!short_alloc[i]);
  memset(short_alloc, 0xc3, 23);
  compiler_arena_rewind(&arena, mark);
  // A smaller rewind must not erase the older high-water mark.
  p = compiler_arena_alloc(&arena, 19001, TRUE);
  CHECK(p == short_alloc);
  for (size_t i = 0; i < 19001; ++i) CHECK(!p[i]);
  for (size_t i = 0; i < 19; ++i) CHECK(keep[i] == 0xa5);
  memset(p, 0x77, 19001);
  unsigned char* big = compiler_arena_alloc(&arena, 200000, FALSE);
  CHECK(big); memset(big, 0x88, 200000);
  compiler_arena_rewind(&arena, empty);
  CHECK(compiler_arena_alloc(&arena, 0, TRUE) == keep);
  compiler_arena_rewind(&arena, empty);
  p = compiler_arena_alloc(&arena, 30000, TRUE);
  CHECK(p == keep);
  for (size_t i = 0; i < 30000; ++i) CHECK(!p[i]);
  p = compiler_arena_alloc(&arena, 200000, TRUE);
  CHECK(p == big);
  for (size_t i = 0; i < 200000; ++i) CHECK(!p[i]);
  // Rewind and write a short uncleared allocation; a later wider clear
  // must clear both the new bytes and old dirty bytes after it.
  compiler_arena_rewind(&arena, empty);
  p = compiler_arena_alloc(&arena, 33, FALSE);
  CHECK(p == keep); memset(p, 0xef, 33);
  compiler_arena_rewind(&arena, empty);
  p = compiler_arena_alloc(&arena, 40000, TRUE);
  CHECK(p == keep);
  for (size_t i = 0; i < 40000; ++i) CHECK(!p[i]);
  compiler_arena_dispose(&arena);
  return 0;
}

// Include actual writes to the returned storage, not only virtual mappings.
// Fresh: allocate 4 MiB of logical payload per iteration and dispose.
// Reuse: rewind the same small working set, retaining mapped pages.
static int benchmark(int argc, char** argv) {
  unsigned long rounds = argc > 2 ? strtoul(argv[2], NULL, 10) : 200;
  b8 reuse = argc > 3 && strcmp(argv[3], "reuse") == 0;
  size_t count = reuse ? 1024 : 8192;
  struct CompilerArena arena = {0};
  struct CompilerArenaMark empty = compiler_arena_mark(&arena);
  volatile unsigned char checksum = 0;
  if (!rounds) return 2;
  clock_t begin = clock();
  for (unsigned long r = 0; r < rounds; ++r) {
    for (size_t i = 0; i < count; ++i) {
      unsigned char* p = compiler_arena_alloc(&arena, 512, TRUE);
      CHECK(p);
      checksum ^= p[i % 512];
      // Representative partial initialization; touch every cache line.
      for (size_t j = 0; j < 512; j += 64) p[j] = (unsigned char)(i + j + 1);
    }
    if (reuse) compiler_arena_rewind(&arena, empty);
    else compiler_arena_dispose(&arena);
  }
  compiler_arena_dispose(&arena);
  double seconds = (double)(clock() - begin) / CLOCKS_PER_SEC;
  printf("%s %.3f MiB/s (%g s CPU, checksum=%u)\n", reuse ? "reuse" : "fresh",
      seconds > 0 ? (double)rounds * count * 512 / (1024.0 * 1024.0) / seconds : 0.0,
      seconds, (unsigned)checksum);
  return checksum ? 1 : 0;
}

int main(int argc, char** argv) {
  if (argc > 1 && strcmp(argv[1], "worker_idle") == 0) return worker_idle();
  if (argc > 1 && strcmp(argv[1], "recycle") == 0) return recycle();
  if (argc > 1 && strcmp(argv[1], "zero_ranges") == 0) return zero_ranges();
  if (argc > 1 && strcmp(argv[1], "--benchmark") == 0) return benchmark(argc, argv);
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
