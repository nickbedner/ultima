#include "compiler_dependencies.h"
#include "compiler_file_identity.h"
#include "compiler_profile.h"
#include <stdio.h>
#include <string.h>

#define CHECK(test) do { if (!(test)) { fprintf(stderr, "driver utility check failed at line %d\n", __LINE__); return 1; } } while (0)

static int dependencies(void) {
  struct CompilerArena arena = {0};
  struct DependencyList deps = {.arena = &arena};
  const char* source = "driver source #$.ult";
  const char* output = "driver output #$.obj";
  const char* depfile = "driver output.d";
  FILE* file = fopen(source, "wb");
  CHECK(file);
  CHECK(fputs("source", file) >= 0 && fclose(file) == 0);
  dependency_add(&deps, source);
  dependency_add(&deps, source);
  CHECK(deps.count == 1);
  char path[64];
  for (unsigned i = 0; i < 40; i++) {
    snprintf(path, sizeof(path), "header%u.hult", i);
    dependency_add(&deps, path);
  }
  CHECK(deps.count == 41 && deps.capacity >= deps.count);
  CHECK(strcmp(deps.paths[1], "header0.hult") == 0);
  CHECK(strcmp(deps.paths[40], "header39.hult") == 0);
  CHECK(dependency_same_file(source, "./driver source #$.ult"));
  CHECK(compiler_same_file(source, "./driver source #$.ult"));
  CHECK(compiler_same_file(output, output)); // Identical paths, even if absent.
  CHECK(!compiler_same_file(source, output));
  CHECK(!compiler_same_file(output, depfile));
  CHECK(!dependency_validate(&deps, source, output));
  CHECK(!dependency_validate(&deps, depfile, source));
  CHECK(!dependency_validate(&deps, output, output));
  CHECK(dependency_validate(&deps, depfile, output));
  CHECK(dependency_validate_paths(&deps, output));
  CHECK(!dependency_validate_paths(&deps, "bad;name.obj"));
  CHECK(dependency_write(&deps, depfile, output));
  CHECK(dependency_write(&deps, depfile, output));
  file = fopen(depfile, "rb");
  CHECK(file);
  char actual[2048] = {0}, expected[2048] = {0};
  size_t length = fread(actual, 1, sizeof(actual) - 1, file);
  CHECK(!ferror(file) && feof(file) && fclose(file) == 0);
  size_t used = (size_t)snprintf(expected, sizeof(expected), "driver\\ output\\ \\#$$.obj: driver\\ source\\ \\#$$.ult");
  for (unsigned i = 0; i < 40; i++)
    used += (size_t)snprintf(expected + used, sizeof(expected) - used, " header%u.hult", i);
  expected[used++] = '\n';
  CHECK(length == used && !memcmp(actual, expected, used));
  CHECK(remove(depfile) == 0 && remove(source) == 0);
  compiler_arena_dispose(&arena);
  return 0;
}

static int profile(unsigned mode) {
  profile_reset();
  CHECK(!compile_profile.mode && profile_begin() == 0);
  profile_end(PROF_PARSE, 0);
  CHECK(!compile_profile.calls[PROF_PARSE]);
  compile_profile.mode = mode;
  compile_profile.started = profile_clock();
  double start = profile_begin();
  profile_end(PROF_PARSE, start);
  profile_comptime(TRUE, 0);
  profile_comptime(FALSE, 42);
  CHECK(compile_profile.calls[PROF_PARSE] == 1 && compile_profile.calls[PROF_CT] == 1);
  CHECK(compile_profile.ct_steps == 42 && compile_profile.elapsed[PROF_PARSE] >= 0);
  compile_profile.identifier_requests = 7;
  compile_profile.identifier_unique = 3;
  compile_profile.object_cache_status = "hit";
  compile_profile.object_cache_stored = TRUE;
  struct CompilerArena arena = {.stats = &compile_profile.driver_arena_stats};
  CHECK(compiler_arena_alloc(&arena, 32, TRUE));
  compiler_arena_dispose(&arena);
  CHECK(compile_profile.driver_arena_stats.allocations == 1);
  struct CompilerArena cache = {.stats = &compile_profile.object_cache_arena_stats};
  CHECK(compiler_arena_alloc(&cache, 48, FALSE));
  compiler_arena_dispose(&cache);
  CHECK(compile_profile.object_cache_arena_stats.allocations == 1);
  CHECK(!compile_profile.object_cache_arena_stats.live_bytes);
  if (mode == 1 || mode == 2) profile_report("check");
  // The next worker request starts without state from the previous one.
  profile_reset();
  const unsigned char* bytes = (const unsigned char*)&compile_profile;
  for (size_t i = 0; i < sizeof(compile_profile); i++) CHECK(bytes[i] == 0);
  return 0;
}

int main(int argc, char** argv) {
  CHECK(argc == 2);
  if (!strcmp(argv[1], "dependencies")) return dependencies();
  if (!strcmp(argv[1], "json")) return profile(2);
  if (!strcmp(argv[1], "text")) return profile(1);
  if (!strcmp(argv[1], "reset")) return profile(3);
  return 1;
}
