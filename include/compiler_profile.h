#pragma once
#include "compiler_arena.h"

// Optional wall-clock profiling; detail measurements overlap top-level stages.
enum ProfileStage {
  PROF_READ, PROF_TOKEN_DUMP, PROF_PARSE, PROF_SEMANTIC, PROF_PREPARE,
  PROF_IR, PROF_OPT, PROF_VERIFY, PROF_OBJECT, PROF_DISPOSE, PROF_DEPFILE,
  PROF_LINK, PROF_CT, PROF_TARGET, PROF_COUNT
};

// One active compilation per process; reset before each worker request.
struct CompileProfile {
  unsigned mode;
  double started, ct_started;
  double elapsed[PROF_COUNT];
  u64 calls[PROF_COUNT], ct_steps;
  struct CompilerArenaStats parser_arena_stats, prefix_arena_stats, comptime_arena_stats;
  struct CompilerArenaStats semantic_arena_stats, frame_arena_stats, string_arena_stats;
  struct CompilerArenaStats source_arena_stats, token_arena_stats, temporary_arena_stats;
  struct CompilerArenaStats array_arena_stats, builder_arena_stats, backend_arena_stats, driver_arena_stats;
  struct CompilerArenaStats metadata_arena_stats, object_cache_arena_stats;
  u64 identifier_requests, identifier_unique, identifier_input_bytes, identifier_unique_bytes;
  const char* object_cache_status;
  b8 object_cache_stored;
  double object_cache_lookup_ms, object_cache_store_ms;
};
extern struct CompileProfile compile_profile;

void profile_reset(void);
double profile_clock(void);
double profile_begin(void);
void profile_end(enum ProfileStage stage, double started);
void profile_comptime(b8 begin, u64 steps);
void profile_report(const char* mode);
void report_object_cache(b8 stats);
