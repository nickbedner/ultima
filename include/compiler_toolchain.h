#pragma once
#include "compiler_arena.h"
#include <stdio.h>
#include <string.h>

// Build-tree paths remain the default. Distribution builds deliberately use
// only the installed layout, never the build machine or the working directory.
struct CompilerToolchain {
  const char* compiler;
  const char* clang;
  const char* runtime_source;
  const char* runtime_object;
};

#ifdef ULTIMA_PORTABLE_TOOLCHAIN
#ifdef _WIN32
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#include <stdlib.h>
#else
#include <unistd.h>
#endif

static inline char* compiler_toolchain_join(struct CompilerArena* arena,
                                            const char* directory, const char* suffix) {
  size_t n=strlen(directory), m=strlen(suffix);
  if (n > SIZE_MAX-m-2) return NULL;
  char* path=compiler_arena_alloc(arena,n+m+2,FALSE);
  if (!path) return NULL;
  memcpy(path,directory,n); path[n]='/'; memcpy(path+n+1,suffix,m+1);
  return path;
}

static inline b8 compiler_toolchain_resolve(struct CompilerArena* arena,
                                            struct CompilerToolchain* paths) {
  // Bounded OS paths; no argv[0] or PATH lookup, including in worker requests.
  char executable[32768];
#ifdef _WIN32
  DWORD count=GetModuleFileNameA(NULL,executable,(DWORD)sizeof executable);
  if (!count || count >= sizeof executable) goto failed;
#elif defined(__APPLE__)
  char raw[sizeof executable];
  uint32_t capacity=(uint32_t)sizeof raw;
  if (_NSGetExecutablePath(raw,&capacity) != 0 || !realpath(raw,executable)) goto failed;
#elif defined(__linux__)
  ssize_t count=readlink("/proc/self/exe",executable,sizeof executable-1);
  if (count <= 0 || (size_t)count >= sizeof executable-1) goto failed;
  executable[count]='\0';
#else
  goto failed;
#endif
  char* slash=strrchr(executable,'/');
#ifdef _WIN32
  char* backslash=strrchr(executable,'\\');
  if (backslash && (!slash || backslash > slash)) slash=backslash;
#endif
  if (!slash) goto failed;
  *slash='\0';
#ifdef _WIN32
  paths->compiler=compiler_toolchain_join(arena,executable,"Ultima.exe");
  paths->clang=compiler_toolchain_join(arena,executable,"clang.exe");
#else
  paths->compiler=compiler_toolchain_join(arena,executable,"Ultima");
  paths->clang=compiler_toolchain_join(arena,executable,"clang");
#endif
  paths->runtime_source=compiler_toolchain_join(arena,executable,"../lib/ultima/src/runtime.c");
  paths->runtime_object=compiler_toolchain_join(arena,executable,"../lib/ultima/ultima-runtime.obj");
  if (paths->compiler && paths->clang && paths->runtime_source && paths->runtime_object) return TRUE;
failed:
  fputs("Cannot resolve the installed Ultima toolchain relative to its executable\n",stderr);
  return FALSE;
}
#else
static inline b8 compiler_toolchain_resolve(struct CompilerArena* arena,
                                            struct CompilerToolchain* paths) {
  (void)arena; (void)paths;
  return TRUE;
}
#endif
