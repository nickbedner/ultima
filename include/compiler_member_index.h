#pragma once
#include "compiler_arena.h"
#include <string.h>
#include <limits.h>

// The first member of each indexed record is a name pointer. Store only
// one-based ordinals so an identical copy of the record array shares the
// index safely. Ordinals support lists up to the signed native index range.
struct CompilerMemberIndex {
  u32* slots;
  size_t capacity;
};
#define COMPILER_MEMBER_INDEX_THRESHOLD 8

static inline const char* compiler_member_name(const void* records, size_t stride, unsigned i) {
  char* name;
  memcpy(&name, (const unsigned char*)records + stride * i, sizeof(name));
  return name;
}
static inline u64 compiler_member_hash(const char* name) {
  u64 hash = UINT64_C(14695981039346656037);
  for (; *name; name++) {
    hash ^= (unsigned char)*name;
    hash *= UINT64_C(1099511628211);
  }
  return hash;
}
static inline b8 compiler_member_equal(const char* a, const char* b) {
  return a == b || strcmp(a, b) == 0;
}
static inline size_t compiler_member_slot(struct CompilerMemberIndex index,
    const void* records, size_t stride, const char* name) {
  size_t slot = (size_t)compiler_member_hash(name) & (index.capacity - 1);
  while (index.slots[slot] && !compiler_member_equal(
      compiler_member_name(records, stride, index.slots[slot] - 1), name))
    slot = (slot + 1) & (index.capacity - 1);
  return slot;
}
static inline int compiler_member_find(struct CompilerMemberIndex index,
    const void* records, size_t stride, unsigned count, const char* name) {
  if (index.capacity)
    return (int)index.slots[compiler_member_slot(index, records, stride, name)] - 1;
  for (unsigned i = 0; i < count; i++)
    if (compiler_member_equal(compiler_member_name(records, stride, i), name)) return (int)i;
  return -1;
}
static inline b8 compiler_member_build(struct CompilerArena* arena, struct CompilerMemberIndex* index,
    const void* records, size_t stride, unsigned count) {
  *index = (struct CompilerMemberIndex){0};
  if (count < COMPILER_MEMBER_INDEX_THRESHOLD) return TRUE;
  if (count > INT_MAX || (size_t)count > SIZE_MAX / 2) return FALSE;
  size_t capacity = 16;
  while (capacity < (size_t)count * 2) {
    if (capacity > SIZE_MAX / 2) return FALSE;
    capacity *= 2;
  }
  if (capacity > SIZE_MAX / sizeof(u32)) return FALSE;
  u32* slots = compiler_arena_alloc(arena, capacity * sizeof(*slots), TRUE);
  if (!slots) return FALSE;
  *index = (struct CompilerMemberIndex){slots, capacity};
  for (unsigned i = 0; i < count; i++) {
    size_t slot = compiler_member_slot(*index, records, stride, compiler_member_name(records, stride, i));
    // First declaration wins, preserving duplicate-name diagnostics.
    if (!slots[slot]) slots[slot] = (u32)(i + 1);
  }
  return TRUE;
}

// Append after the caller has stored the new record. Indices borrow only
// ordinals, so geometrically growing the record array is safe.
static inline b8 compiler_member_append(struct CompilerArena* arena, struct CompilerMemberIndex* index,
    const void* records, size_t stride, unsigned count) {
  if (count < COMPILER_MEMBER_INDEX_THRESHOLD) return TRUE;
  if (!index->capacity || count > index->capacity / 2)
    return compiler_member_build(arena, index, records, stride, count);
  size_t slot = compiler_member_slot(*index, records, stride,
      compiler_member_name(records, stride, count - 1));
  if (!index->slots[slot]) index->slots[slot] = count;
  return TRUE;
}
