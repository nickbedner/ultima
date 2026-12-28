#pragma once
#include <stddef.h>
#include "ultima_base.h"

// The first member of each indexed record is a name pointer. Store only
// one-based ordinals so an identical copy of the record array shares the
// index safely. Ordinals support lists up to the signed native index range.
struct CompilerMemberIndex {
  u32* slots;
  size_t capacity;
};
#define COMPILER_MEMBER_INDEX_THRESHOLD 8
