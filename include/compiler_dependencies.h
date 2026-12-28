#pragma once
#include "compiler_arena.h"

// Paths and the growable list belong to the caller-provided driver arena.
struct DependencyList {
  struct CompilerArena* arena;
  char** paths;
  size_t count;
  size_t capacity;
};

void dependency_add(void* context, const char* path);
b8 dependency_same_file(const char* a, const char* b);
b8 dependency_validate(const struct DependencyList* deps, const char* path, const char* object);
b8 dependency_validate_paths(const struct DependencyList* deps, const char* object);
b8 dependency_write(const struct DependencyList* deps, const char* path, const char* object);
