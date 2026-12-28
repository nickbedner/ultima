#include "compiler_arena.h"
#include <stdint.h>
#include <assert.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

struct CompilerArenaBlock {
  struct CompilerArenaBlock* next;
  size_t size, used;
  // Upper bound of bytes exposed before a rewind. Beyond this point, all
  // unallocated storage is still zero from the original OS mapping.
  size_t dirty_end;
  max_align_t alignment;
};

#define ARENA_SPARE_LIMIT ((size_t)1024 * 1024)

static void arena_release_block(struct CompilerArena* arena, struct CompilerArenaBlock* block) {
  size_t size = block->size;
  if (arena->stats) arena->stats->live_bytes -= size;
#ifdef _WIN32
  VirtualFree(block, 0, MEM_RELEASE);
#else
  munmap(block, size);
#endif
}

static size_t arena_page_size(void) {
#ifdef _WIN32
  SYSTEM_INFO info;
  GetSystemInfo(&info);
  return info.dwPageSize;
#else
  long page = sysconf(_SC_PAGESIZE);
  return page > 0 ? (size_t)page : 4096;
#endif
}

void* compiler_arena_alloc(struct CompilerArena* arena, size_t bytes, b8 clear) {
  const size_t alignment = _Alignof(max_align_t);
  size_t needed = bytes ? bytes : 1;
  if (needed > SIZE_MAX - (alignment - 1)) return NULL;
  needed = (needed + alignment - 1) / alignment * alignment;
  struct CompilerArenaBlock* block = arena->block;
  if (!block || needed > block->size - block->used) {
    if (needed > SIZE_MAX - sizeof(*block)) return NULL;
    size_t size = needed + sizeof(*block);
    // Best fit among retained blocks; never consume a large block if a
    // smaller suitable one exists. The spare list has a bounded capacity.
    struct CompilerArenaBlock** best = NULL;
    for (struct CompilerArenaBlock** at = &arena->spare; *at; at = &(*at)->next) {
      if ((*at)->size >= size && (!best || (*at)->size < (*best)->size)) {
        best = at;
        // No block can be smaller than either the request or the minimum
        // mapping size. Avoid scanning the rest of the spare list on a hit.
        if ((*at)->size == size || (*at)->size == 65536) break;
      }
    }
    if (best) {
      block = *best;
      *best = block->next;
      arena->spare_bytes -= block->size;
      if (arena->stats) arena->stats->reused_blocks++;
    } else {
      if (size < 65536) size = 65536;
      size_t page = arena_page_size();
      if (!page || size > SIZE_MAX - (page - 1)) return NULL;
      size = (size + page - 1) / page * page;
#ifdef _WIN32
      block = VirtualAlloc(NULL, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
      if (!block) return NULL;
#else
      void* memory = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
      if (memory == MAP_FAILED) return NULL;
      block = memory;
#endif
      block->size = size;
      block->dirty_end = sizeof(*block);
      if (arena->stats) {
        struct CompilerArenaStats* s = arena->stats;
        s->blocks++; s->mapped_bytes += size; s->live_bytes += size;
        if (s->peak_bytes < s->live_bytes) s->peak_bytes = s->live_bytes;
      }
    }
    block->next = arena->block;
    block->used = sizeof(*block);
    arena->block = block;
  }
  size_t start = block->used;
  void* data = (unsigned char*)block + start;
  block->used = start + needed;
  // mmap/VirtualAlloc provide zero-filled fresh pages. Only clear the
  // intersection with storage that may have been written before a rewind.
  if (clear && start < block->dirty_end) {
    size_t dirty = block->dirty_end - start;
    memset(data, 0, bytes < dirty ? bytes : dirty);
  }
  if (arena->stats) {
    arena->stats->allocations++;
    arena->stats->requested_bytes += bytes;
  }
  return data;
}

struct CompilerArenaMark compiler_arena_mark(struct CompilerArena* arena) {
  return (struct CompilerArenaMark){arena, arena->block, arena->block ? arena->block->used : 0};
}

void compiler_arena_rewind(struct CompilerArena* arena, struct CompilerArenaMark mark) {
  assert(mark.owner == arena);
  // Check before mutating in debug builds. Marks are internal trusted values.
#ifndef NDEBUG
  struct CompilerArenaBlock* at = arena->block;
  while (at && at != mark.block) at = at->next;
  assert(at == mark.block && (!at || (mark.used >= sizeof(*at) && mark.used <= at->used)));
#endif
  while (arena->block != mark.block) {
    struct CompilerArenaBlock* block = arena->block;
    arena->block = block->next;
    if (block->size <= ARENA_SPARE_LIMIT - arena->spare_bytes) {
      if (block->dirty_end < block->used) block->dirty_end = block->used;
      block->used = sizeof(*block);
      block->next = arena->spare;
      arena->spare = block;
      arena->spare_bytes += block->size;
    } else arena_release_block(arena, block);
  }
  if (arena->block) {
    struct CompilerArenaBlock* block = arena->block;
    if (block->dirty_end < block->used) block->dirty_end = block->used;
    block->used = mark.used;
  }
  if (arena->stats) arena->stats->rewinds++;
}

void compiler_arena_trim_spares(struct CompilerArena* arena, size_t max_bytes) {
  size_t retained = 0;
  struct CompilerArenaBlock** at = &arena->spare;
  while (*at) {
    struct CompilerArenaBlock* block = *at;
    if (block->size <= max_bytes - retained) {
      retained += block->size;
      at = &block->next;
    } else {
      *at = block->next;
      arena_release_block(arena, block);
    }
  }
  arena->spare_bytes = retained;
}

void compiler_arena_dispose(struct CompilerArena* arena) {
  while (arena->block) {
    struct CompilerArenaBlock* block = arena->block;
    arena->block = block->next;
    arena_release_block(arena, block);
  }
  compiler_arena_trim_spares(arena, 0);
}
