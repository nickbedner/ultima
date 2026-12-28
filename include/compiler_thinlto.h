#pragma once
#include <stddef.h>
#include "ultima_base.h"

struct CompilerArena;

// Serialize already-optimized LLVM bitcode with a ThinLTO module summary.
// The configured Clang uses its minimal O0 summary-emission pipeline.
b8 compiler_thinlto_write(struct CompilerArena* arena, const char* clang,
  const char* triple, const void* bytes, size_t size,
  const char* output);

// Compile unoptimized IR through Clang's IR-level PGO pipeline. A NULL
// profile selects instrumentation; otherwise consume indexed profile data.
// lto is NULL for native objects, or "-flto=full" / "-flto=thin" for bitcode.
b8 compiler_pgo_write(struct CompilerArena* arena, const char* clang,
  const char* triple, const void* bytes, size_t size, const char* output,
  const char* level, const char* profile, const char* lto);
