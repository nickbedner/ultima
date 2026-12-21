#if defined(__linux__) && !defined(_DEFAULT_SOURCE)
#define _DEFAULT_SOURCE
#endif

#include <stdint.h>
#include <stddef.h>
#include <string.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#elif defined(__linux__)
#include <sys/mman.h>
#include <unistd.h>
#else
#error "Ultima virtual memory library supports Windows and Linux"
#endif

#include "memory.h"

uintptr_t memory_page_size(void) {
#if defined(_WIN32)
  SYSTEM_INFO info;
  GetSystemInfo(&info);
  return (uintptr_t)info.dwPageSize;
#else
  long size = sysconf(_SC_PAGESIZE);
  return size > 0 ? (uintptr_t)size : 0;
#endif
}

static int valid_size(uintptr_t size, uintptr_t page_size) {
  return page_size != 0 && size != 0 && size % page_size == 0;
}

static int valid_range(void* address, uintptr_t size) {
  uintptr_t page_size = memory_page_size();
  uintptr_t base = (uintptr_t)address;
  return address != NULL && valid_size(size, page_size) &&
         base % page_size == 0 && size <= UINTPTR_MAX - base;
}

void* memory_reserve(uintptr_t size) {
  if (!valid_size(size, memory_page_size())) return NULL;
#if defined(_WIN32)
  return VirtualAlloc(NULL, (SIZE_T)size, MEM_RESERVE, PAGE_NOACCESS);
#else
  void* result = mmap(NULL, (size_t)size, PROT_NONE,
                      MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (result == MAP_FAILED) return NULL;
  if (result == NULL) {
    munmap(result, (size_t)size);
    return NULL;
  }
  return result;
#endif
}

int32_t memory_commit(void* address, uintptr_t size) {
  if (!valid_range(address, size)) return 0;
#if defined(_WIN32)
  return VirtualAlloc(address, (SIZE_T)size, MEM_COMMIT,
                      PAGE_READWRITE) == address;
#else
  return mprotect(address, (size_t)size, PROT_READ | PROT_WRITE) == 0;
#endif
}

int32_t memory_decommit(void* address, uintptr_t size) {
  if (!valid_range(address, size)) return 0;
#if defined(_WIN32)
  return VirtualFree(address, (SIZE_T)size, MEM_DECOMMIT) != 0;
#else
  // Private anonymous mappings return zero-filled pages after MADV_DONTNEED.
  if (mprotect(address, (size_t)size, PROT_NONE) != 0) return 0;
  return madvise(address, (size_t)size, MADV_DONTNEED) == 0;
#endif
}

int32_t memory_release(void* address, uintptr_t size) {
  if (!valid_range(address, size)) return 0;
#if defined(_WIN32)
  // MEM_RELEASE requires the original reservation base and a zero size.
  return VirtualFree(address, 0, MEM_RELEASE) != 0;
#else
  return munmap(address, (size_t)size) == 0;
#endif
}

int32_t memory_protect(void* address, uintptr_t size, uint32_t protection) {
  if (!valid_range(address, size)) return 0;
#if defined(_WIN32)
  DWORD native_protection;
  switch (protection) {
    case MEMORY_NO_ACCESS: native_protection = PAGE_NOACCESS; break;
    case MEMORY_READ_ONLY: native_protection = PAGE_READONLY; break;
    case MEMORY_READ_WRITE: native_protection = PAGE_READWRITE; break;
    default: return 0;
  }
  DWORD old_protection;
  return VirtualProtect(address, (SIZE_T)size, native_protection,
                        &old_protection) != 0;
#else
  int native_protection;
  switch (protection) {
    case MEMORY_NO_ACCESS: native_protection = PROT_NONE; break;
    case MEMORY_READ_ONLY: native_protection = PROT_READ; break;
    case MEMORY_READ_WRITE: native_protection = PROT_READ | PROT_WRITE; break;
    default: return 0;
  }
  return mprotect(address, (size_t)size, native_protection) == 0;
#endif
}

void memory_copy(void* destination, const void* source, uintptr_t size) {
  if (size != 0) memcpy(destination, source, (size_t)size);
}

void memory_move(void* destination, const void* source, uintptr_t size) {
  if (size != 0) memmove(destination, source, (size_t)size);
}

void memory_set(void* destination, uint32_t value, uintptr_t size) {
  if (size != 0) memset(destination, (int)(value & 0xffu), (size_t)size);
}

void memory_zero(void* destination, uintptr_t size) {
  memory_set(destination, 0, size);
}

int32_t memory_compare(const void* a, const void* b, uintptr_t size) {
  if (size == 0) return 0;
  int result = memcmp(a, b, (size_t)size);
  return (result > 0) - (result < 0);
}
