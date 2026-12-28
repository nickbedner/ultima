#pragma once
#include "ultima_base.h"

struct CompilerArena;

// Windows CRT argument encoding; also available to platform-independent tests.
char* compiler_quote_windows_argument(struct CompilerArena* arena, const char* arg);
// Synchronous direct execution (no shell). Args includes argv[0] and count
// excludes the required trailing NULL. Returns child exit status (127 on POSIX exec failure) or -1 on launch/wait failure.
// Temporary quoted arguments belong to the caller's scratch arena; caller rewinds.
intptr_t compiler_process_run(struct CompilerArena* arena, const char* path,
                              const char** args, int count);
