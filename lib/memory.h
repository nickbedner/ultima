#pragma once

#include <stdint.h>

// All sizes and addresses must be page-aligned. The caller owns the reservation.
uintptr_t memory_page_size(void);
void* memory_reserve(uintptr_t size);
int32_t memory_commit(void* address, uintptr_t size);
int32_t memory_decommit(void* address, uintptr_t size);
// Pass the original base and complete reservation size on every platform.
int32_t memory_release(void* address, uintptr_t size);

// Portable access modes for committed pages. Protection preserves contents.
#define MEMORY_NO_ACCESS 0u
#define MEMORY_READ_ONLY 1u
#define MEMORY_READ_WRITE 2u
int32_t memory_protect(void* address, uintptr_t size, uint32_t protection);

// Byte operations accept null pointers only when size is zero.
// Copy requires non-overlapping ranges; move also supports overlap.
void memory_copy(void* destination, const void* source, uintptr_t size);
void memory_move(void* destination, const void* source, uintptr_t size);
// Only the low eight bits of value are used.
void memory_set(void* destination, uint32_t value, uintptr_t size);
void memory_zero(void* destination, uintptr_t size);
// Lexicographic unsigned-byte comparison, returning -1, 0 or 1.
int32_t memory_compare(const void* a, const void* b, uintptr_t size);
