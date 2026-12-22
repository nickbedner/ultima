#pragma once
#include "compiler_arena.h"

// Serialize already-optimized LLVM bitcode with a ThinLTO module summary.
// The configured Clang uses its minimal O0 summary-emission pipeline.
b8 compiler_thinlto_write(struct CompilerArena* arena, const char* clang,
  const char* triple, const void* bytes, size_t size,
  const char* output);
