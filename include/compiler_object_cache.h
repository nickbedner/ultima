#pragma once

#include <stdio.h>
#include "compiler_arena.h"

// A local, opt-in object cache. All owned storage is in the driver's arena;
// cache reads use separate temporary storage so corrupt entries can be dropped.
struct ObjectCacheDependency {
  struct ObjectCacheDependency* next;
  const char* path;
  u64 identity[3];
  u64 size;
  u8 digest[32];
};

struct ObjectCache {
  struct CompilerArena* arena;
  const char* directory;
  char* entry;
  b8 valid;
  b8 pgo;
  const char* profile; // NULL for instrumentation (or non-PGO).
  u8 profile_digest[32];
  u8 key[32];
  struct ObjectCacheDependency* first;
  struct ObjectCacheDependency* last;
  u32 count;
};

struct CachedObject {
  struct ObjectCacheDependency* dependencies;
  const u8* bytes;
  size_t size;
};

// Capture a source from the actual open stream. If bytes is NULL (an include
// skipped by the identity guard), hash the stream instead of parsed text.
void object_cache_snapshot(void* context, const char* path, FILE* file,
                           const char* bytes, size_t length);
// The key includes the first (root) snapshot, working directory, target and
// toolchain. The two addresses identify the loaded compiler and LLVM images.
b8 object_cache_prepare(struct ObjectCache* cache, const char* cwd,
                        const char* target, const char* cpu, const char* features,
                        const char* host_cpu, const char* host_features,
                        unsigned optimization, const char* external_driver, const void* compiler_address,
                        const void* llvm_address);
b8 object_cache_lookup(const struct ObjectCache* cache, struct CompilerArena* temporary,
                       struct CachedObject* result);
b8 object_cache_restore(const struct CachedObject* object, const char* output,
                        struct CompilerArena* temporary);
b8 object_cache_store(const struct ObjectCache* cache, const char* output,
                      struct CompilerArena* temporary);

// Stable streaming content fingerprint for a regular input file.
b8 compiler_cache_file_digest(const char* path, u8 digest[32]);
b8 compiler_cache_file_matches(const char* path, const u8 digest[32]);

// Local incremental link records contain only a request key and the digest of
// the published executable. They never contain executable bytes.
struct LinkCacheRequest {
  const char* directory;
  const char* stamp;
  const char* dependency_file; // Optional private LLD dependency file.
  b8 coff_dependencies; // COFF /reproduce archive, rather than ELF make rules.
  const char* output;
  const char* pdb; // Optional final debug sidecar.
  const char* driver;
  const char* runtime;
  const char* lto_level; // NULL for ordinary native linking.
  b8 thin_lto, debug, pgo;
  const char* profile;
  const u8* profile_digest; // Captured before dispatching compilation workers.
  unsigned thin_jobs;
  const char* const* objects;
  size_t object_count;
  const char* const* inputs;
  size_t input_count;
};
struct LinkCacheDependency {
  struct LinkCacheDependency* next;
  const char* path;
  u8 digest[32];
};
struct LinkCache {
  char* entry;
  u8 key[32];
  b8 automatic;
  struct LinkCacheDependency* dependencies;
  size_t dependency_count;
};
b8 link_cache_prepare(const struct LinkCacheRequest* request,
                      struct CompilerArena* arena, struct LinkCache* cache);
b8 link_cache_hit(const struct LinkCache* cache, const char* output, const char* pdb);
// Compute from the private staged executable, before publication. Publish the
// record only after executable publication succeeds.
b8 link_cache_result(const struct LinkCacheRequest* request, struct LinkCache* cache,
                     struct CompilerArena* arena, const char* staged, const char* staged_pdb, u8 digest[32]);
b8 link_cache_store(const struct LinkCache* cache, struct CompilerArena* arena,
                    const u8 digest[32]);
