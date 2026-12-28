#include "compiler_profile.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#endif

internal const char* profile_names[PROF_COUNT] = {
  "source_read", "token_dump", "parse", "semantic", "prepare", "ir_generation",
  "optimization", "verification", "object_generation", "backend_cleanup",
  "dependency_file", "link", "comptime", "target_setup"
};

struct CompileProfile compile_profile;

void profile_reset(void) {
  memset(&compile_profile, 0, sizeof(compile_profile));
}

internal void profile_arena(const char* name, const struct CompilerArenaStats* a, b8 json) {
  if (json)
    fprintf(stderr, "\"%s\":{\"allocations\":%" PRIu64 ",\"requested_bytes\":%" PRIu64 ",\"blocks\":%" PRIu64 ",\"mapped_bytes\":%" PRIu64 ",\"peak_bytes\":%" PRIu64 ",\"live_bytes\":%" PRIu64 ",\"reused_blocks\":%" PRIu64 ",\"rewinds\":%" PRIu64 "}", name, a->allocations, a->requested_bytes, a->blocks, a->mapped_bytes, a->peak_bytes, a->live_bytes, a->reused_blocks, a->rewinds);
  else
    fprintf(stderr, "  %s arena: %" PRIu64 " allocations, %" PRIu64 " page blocks, %" PRIu64 " requested bytes, %" PRIu64 " mapped bytes, %" PRIu64 " peak bytes, %" PRIu64 " block reuses, %" PRIu64 " rewinds\n", name, a->allocations, a->blocks, a->requested_bytes, a->mapped_bytes, a->peak_bytes, a->reused_blocks, a->rewinds);
}
double profile_clock(void) {
#ifdef _WIN32
  static LARGE_INTEGER frequency;
  LARGE_INTEGER ticks;
  if (!frequency.QuadPart && !QueryPerformanceFrequency(&frequency))
    return 0;
  if (!QueryPerformanceCounter(&ticks))
    return 0;
  return (double)ticks.QuadPart / (double)frequency.QuadPart;
#else
  struct timespec ticks;
  if (clock_gettime(CLOCK_MONOTONIC, &ticks) != 0)
    return 0;
  return (double)ticks.tv_sec + (double)ticks.tv_nsec / 1000000000.0;
#endif
}
double profile_begin(void) {
  return compile_profile.mode ? profile_clock() : 0;
}
void profile_end(enum ProfileStage stage, double started) {
  if (!compile_profile.mode)
    return;
  double elapsed = profile_clock() - started;
  if (elapsed >= 0 && started > 0)
    compile_profile.elapsed[stage] += elapsed;
  compile_profile.calls[stage]++;
}
void profile_comptime(b8 begin, u64 steps) {
  if (begin)
    compile_profile.ct_started = profile_begin();
  else {
    profile_end(PROF_CT, compile_profile.ct_started);
    compile_profile.ct_steps += steps;
  }
}
void profile_report(const char* mode) {
  if (!compile_profile.mode)
    return;
  double total = (profile_clock() - compile_profile.started) * 1000.0;
  if (total < 0 || compile_profile.started <= 0)
    total = 0;
  if (compile_profile.mode == 2) {
    fprintf(stderr, "{\"version\":1,\"kind\":\"compile_profile\",\"mode\":\"%s\",\"total_ms\":%.6f,\"stages\":{", mode, total);
    for (int i = 0; i < PROF_CT; i++) {
      fprintf(stderr, "%s\"%s\":{\"ms\":%.6f,\"calls\":%" PRIu64 "}", i ? "," : "", profile_names[i], compile_profile.elapsed[i] * 1000, compile_profile.calls[i]);
    }
    fprintf(stderr, "},\"detail\":{");
    for (int i = PROF_CT; i < PROF_COUNT; i++) {
      fprintf(stderr, "%s\"%s\":{\"ms\":%.6f,\"calls\":%" PRIu64 "}", i == PROF_CT ? "" : ",", profile_names[i], compile_profile.elapsed[i] * 1000, compile_profile.calls[i]);
    }
    fprintf(stderr, "},\"comptime_steps\":%" PRIu64 ",\"arenas\":{", compile_profile.ct_steps);
    profile_arena("parser_nodes", &compile_profile.parser_arena_stats, TRUE);
    fputc(',', stderr);
    profile_arena("conditional_prefix", &compile_profile.prefix_arena_stats, TRUE);
    fputc(',', stderr);
    profile_arena("comptime_scratch", &compile_profile.comptime_arena_stats, TRUE);
    fputc(',', stderr);
    profile_arena("semantic_nodes", &compile_profile.semantic_arena_stats, TRUE);
    fputc(',', stderr);
    profile_arena("semantic_frames", &compile_profile.frame_arena_stats, TRUE);
    fputc(',', stderr);
    profile_arena("parser_strings", &compile_profile.string_arena_stats, TRUE);
    fputc(',', stderr);
    profile_arena("parser_sources", &compile_profile.source_arena_stats, TRUE);
    fputc(',', stderr);
    profile_arena("header_tokens", &compile_profile.token_arena_stats, TRUE);
    fputc(',', stderr);
    profile_arena("parser_temporary", &compile_profile.temporary_arena_stats, TRUE);
    fputc(',', stderr);
    profile_arena("parser_arrays", &compile_profile.array_arena_stats, TRUE);
    fputc(',', stderr);
    profile_arena("parser_builders", &compile_profile.builder_arena_stats, TRUE);
    fputc(',', stderr);
    profile_arena("parser_metadata", &compile_profile.metadata_arena_stats, TRUE);
    fputc(',', stderr);
    profile_arena("backend_scratch", &compile_profile.backend_arena_stats, TRUE);
    fputc(',', stderr);
    profile_arena("driver_storage", &compile_profile.driver_arena_stats, TRUE);
    fputc(',', stderr);
    profile_arena("object_cache_temporary", &compile_profile.object_cache_arena_stats, TRUE);
    fprintf(stderr, "},\"identifiers\":{\"requests\":%" PRIu64 ",\"unique\":%" PRIu64 ",\"input_bytes\":%" PRIu64 ",\"unique_bytes\":%" PRIu64 "}", compile_profile.identifier_requests, compile_profile.identifier_unique, compile_profile.identifier_input_bytes, compile_profile.identifier_unique_bytes);
    if (compile_profile.object_cache_status)
      fprintf(stderr, ",\"object_cache\":{\"status\":\"%s\",\"stored\":%s,\"lookup_ms\":%.6f,\"store_ms\":%.6f}",
              compile_profile.object_cache_status, compile_profile.object_cache_stored ? "true" : "false", compile_profile.object_cache_lookup_ms, compile_profile.object_cache_store_ms);
    fputs("}\n", stderr);
  } else {
    fprintf(stderr, "Compilation profile (%s, wall time):\n", mode);
    for (int i = 0; i < PROF_CT; i++) {
      fprintf(stderr, "  %-20s %10.3f ms%s\n", profile_names[i], compile_profile.elapsed[i] * 1000, compile_profile.calls[i] ? "" : " (skipped)");
    }
    fprintf(stderr, "  %-20s %10.3f ms\n", "total", total);
    fprintf(stderr, "  Included detail (not additive):\n");
    for (int i = PROF_CT; i < PROF_COUNT; i++) {
      fprintf(stderr, "  %-20s %10.3f ms (%" PRIu64 " calls)\n", profile_names[i], compile_profile.elapsed[i] * 1000, compile_profile.calls[i]);
    }
    fprintf(stderr, "  comptime budget units: %" PRIu64 "\n", compile_profile.ct_steps);
    profile_arena("parser_nodes", &compile_profile.parser_arena_stats, FALSE);
    profile_arena("conditional_prefix", &compile_profile.prefix_arena_stats, FALSE);
    profile_arena("comptime_scratch", &compile_profile.comptime_arena_stats, FALSE);
    profile_arena("semantic_nodes", &compile_profile.semantic_arena_stats, FALSE);
    profile_arena("semantic_frames", &compile_profile.frame_arena_stats, FALSE);
    profile_arena("parser_strings", &compile_profile.string_arena_stats, FALSE);
    profile_arena("parser_sources", &compile_profile.source_arena_stats, FALSE);
    profile_arena("header_tokens", &compile_profile.token_arena_stats, FALSE);
    profile_arena("parser_temporary", &compile_profile.temporary_arena_stats, FALSE);
    profile_arena("parser_arrays", &compile_profile.array_arena_stats, FALSE);
    profile_arena("parser_builders", &compile_profile.builder_arena_stats, FALSE);
    profile_arena("parser_metadata", &compile_profile.metadata_arena_stats, FALSE);
    profile_arena("backend_scratch", &compile_profile.backend_arena_stats, FALSE);
    profile_arena("driver_storage", &compile_profile.driver_arena_stats, FALSE);
    profile_arena("object_cache_temporary", &compile_profile.object_cache_arena_stats, FALSE);
    fprintf(stderr, "  identifiers: %" PRIu64 " requests, %" PRIu64 " unique, %" PRIu64 " input bytes, %" PRIu64 " unique bytes\n", compile_profile.identifier_requests, compile_profile.identifier_unique, compile_profile.identifier_input_bytes, compile_profile.identifier_unique_bytes);
    if (compile_profile.object_cache_status)
      fprintf(stderr, "  object cache: %s, %s, lookup %.3f ms, store %.3f ms\n", compile_profile.object_cache_status,
              compile_profile.object_cache_stored ? "stored" : "not stored", compile_profile.object_cache_lookup_ms, compile_profile.object_cache_store_ms);
  }
}

void report_object_cache(b8 stats) {
  if (stats && compile_profile.object_cache_status)
    fprintf(stderr, "Object cache: %s%s\n", compile_profile.object_cache_status, compile_profile.object_cache_stored ? ", stored" : "");
}

