#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#include <io.h>
#else
#include <unistd.h>
#define _getcwd getcwd
#endif
#include <inttypes.h>
#include <limits.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "compiler_driver.h"
#include "compiler_native.h"
#include "ultima_base.h"
#include "ast.h"
#include "integer.h"
#include "numeric.h"
#include "parser.h"
#include "semantic.h"
#include "token.h"
#include "target_options.h"
#include "compiler_profile.h"
#include "compiler_dependencies.h"
#include "compiler_storage.h"
#include "compiler_source.h"
#include "compiler_object_cache.h"
#include "compiler_pdb.h"
#include "compiler_link.h"
#include "compiler_toolchain.h"

#ifndef ULTIMA_CLANG_PATH
#define ULTIMA_CLANG_PATH "C:\\LLVM-dev\\bin\\clang.exe"
#endif
#ifndef ULTIMA_RUNTIME_PATH
#define ULTIMA_RUNTIME_PATH "..\\src\\runtime.c"
#endif
#ifndef ULTIMA_RUNTIME_OBJECT_PATH
// Manual/non-CMake compiler builds retain source linking.
#define ULTIMA_RUNTIME_OBJECT_PATH ""
#endif

internal enum OptimizationLevel optimization_parse(const char* arg) {
  if (!strcmp(arg, "-Odev")) return OPT_DEV;
  if (!strcmp(arg, "-O0")) return OPT_O0;
  if (!strcmp(arg, "-O1")) return OPT_O1;
  if (!strcmp(arg, "-O2")) return OPT_O2;
  if (!strcmp(arg, "-O3")) return OPT_O3;
  if (!strcmp(arg, "-Os")) return OPT_OS;
  if (!strcmp(arg, "-Oz")) return OPT_OZ;
  return OPT_LEGACY;
}

static inline char* read_file(const char* path, struct CompilerArena* arena, struct ObjectCache* cache) {
  FILE* f = fopen(path, "rb");
  if (!f) {
    fprintf(stderr, "Failed to open %s\n", path);
    exit(1);
  }

  char* buffer = NULL;
  size_t length;
  enum CompilerSourceResult result = compiler_source_read(f, arena, &buffer, &length);
  if (result == SOURCE_READ_OK && cache && cache->valid)
    object_cache_snapshot(cache, path, f, buffer, length);
  fclose(f);
  if (result == SOURCE_READ_OK) return buffer;
  compiler_arena_dispose(arena);
  if (result == SOURCE_READ_TOO_LARGE || result == SOURCE_READ_NUL) {
    diagnostic_error((struct SourceSpan){1, 1, 1, path, NULL},
      result == SOURCE_READ_TOO_LARGE
        ? "Source file exceeds maximum byte length for source coordinates: %s"
        : "Source file contains an embedded NUL byte: %s", path);
  } else fprintf(stderr, "Failed to read %s\n", path);
  exit(1);
}

// Keep the ordinary fast stack path, but never print an uninitialized buffer
// when the directory exceeds it (or the working directory is inaccessible).
internal void print_working_directory(struct CompilerArena* arena) {
  char local_buffer[1024];
  if (_getcwd(local_buffer, sizeof(local_buffer))) { printf("CWD: %s\n", local_buffer); return; }
  if (errno == ERANGE) {
    struct CompilerArenaMark mark = compiler_arena_mark(arena);
    size_t capacity = sizeof(local_buffer);
    while (capacity <= (size_t)INT_MAX / 2) {
      capacity *= 2;
      char* path = compiler_arena_alloc(arena, capacity, FALSE);
      if (!path) break;
      if (_getcwd(path, (int)capacity)) {
        printf("CWD: %s\n", path);
        compiler_arena_rewind(arena, mark);
        return;
      }
      if (errno != ERANGE) break;
    }
    compiler_arena_rewind(arena, mark);
  }
  puts("CWD: <unavailable>");
}

// Used only in cache mode. Keep the directory in the driver arena because
// the key must distinguish relative paths from different working directories.
internal char* object_cache_cwd(struct CompilerArena* arena) {
  for (size_t capacity=1024; capacity<=(size_t)INT_MAX/2; capacity*=2) {
    char* path=compiler_arena_alloc(arena,capacity,FALSE);
    if (!path) return NULL;
    if (_getcwd(path,(int)capacity)) return path;
    if (errno!=ERANGE) return NULL;
  }
  return NULL;
}
internal b8 prepare_object_cache(struct ObjectCache* cache, const struct TargetOptions* options,
                                 const char* clang_path) {
  if (!cache->valid) return FALSE;
  struct CompilerArenaMark mark=compiler_arena_mark(cache->arena);
  char* cwd=object_cache_cwd(cache->arena);
  b8 ok = native_cache_prepare(cache, options, cwd, clang_path);
  if(!ok) { cache->valid=FALSE; compiler_arena_rewind(cache->arena,mark); }
  return ok;
}
internal int compile_main(int argc, char** argv, struct CompilerArena* driver, struct CompilerArena* backend) {
#ifdef ULTIMA_PORTABLE_TOOLCHAIN
  struct CompilerToolchain toolchain = {0};
#else
  struct CompilerToolchain toolchain = {NULL, ULTIMA_CLANG_PATH, ULTIMA_RUNTIME_PATH, ULTIMA_RUNTIME_OBJECT_PATH};
#endif
  if (!compiler_toolchain_resolve(driver,&toolchain)) return 1;
  b8 check_only = FALSE;
  b8 object_only = FALSE;
  b8 runtime_source = FALSE;
  const char* source_path = NULL;
  const char* depfile = NULL;
  const char* header_cache = NULL;
  b8 cache_stats = FALSE;
  const char* object_cache_directory = NULL;
  b8 object_cache_stats = FALSE;
  // Zero inherits the mode default, one forces the dump, two suppresses it.
  unsigned token_dump_policy = 0;
  struct TargetOptions target_options = {0};
  struct DependencyList dependencies = {.arena = driver};
  b8 json_format = FALSE;
  const char* input_file = NULL;
  const char* out_exe = NULL;
  const char** link_inputs = NULL;
  int link_count = 0;

  for (int i = 1; i < argc; i++) {
    if (strcmp(argv[i], "--check") == 0) {
      check_only = TRUE;
    } else if (!strcmp(argv[i], "--profile-compile") || !strcmp(argv[i], "--profile-compile=json")) {
      if (compile_profile.mode) {
        fprintf(stderr, "Duplicate compilation profile option\n");
        return 2;
      }
      compile_profile.mode = !strcmp(argv[i], "--profile-compile=json") ? 2 : 1;
    } else if (!strcmp(argv[i], "--dump-tokens") || !strcmp(argv[i], "--no-token-dump")) {
      if (token_dump_policy) {
        fprintf(stderr, "Duplicate or conflicting token dump option\n");
        return 2;
      }
      token_dump_policy = !strcmp(argv[i], "--dump-tokens") ? 1 : 2;
    } else if (strcmp(argv[i], "-g") == 0 && !target_options.debug) {
      target_options.debug = TRUE;
    } else if (strcmp(argv[i], "--runtime-source") == 0 && !runtime_source) {
      runtime_source = TRUE;
    } else if ((!strcmp(argv[i], "--lto") || !strcmp(argv[i], "--lto=thin")) && !target_options.lto) {
      target_options.lto = TRUE;
      target_options.thin_lto = !strcmp(argv[i], "--lto=thin");
    } else if (!strcmp(argv[i], "--profile-generate") && !target_options.pgo) {
      target_options.pgo = TRUE;
    } else if (!strcmp(argv[i], "--profile-use") && !target_options.pgo && i+1<argc &&
               *argv[i+1] && *argv[i+1]!='-' && *argv[i+1]!='@') {
      target_options.pgo = TRUE;
      target_options.profile = argv[++i];
    } else if (strcmp(argv[i], "-c") == 0) {
      object_only = TRUE;
    } else if (strncmp(argv[i], "-O", 2) == 0) {
      enum OptimizationLevel level = optimization_parse(argv[i]);
      if (level == OPT_LEGACY || target_options.optimization != OPT_LEGACY) {
        fprintf(stderr, "Invalid or duplicate optimization level: %s (expected -Odev, -O0, -O1, -O2, -O3, -Os, -Oz)\n", argv[i]);
        return 2;
      }
      target_options.optimization = level;
    } else if (strcmp(argv[i], "--cpu") == 0 && !target_options.cpu && i + 1 < argc) {
      target_options.cpu = argv[++i];
      if (!target_cpu_valid(target_options.cpu)) {
        fprintf(stderr, "Invalid --cpu name: %s\n", target_options.cpu);
        return 2;
      }
    } else if (strcmp(argv[i], "--features") == 0 && !target_options.features && i + 1 < argc) {
      target_options.features = argv[++i];
      if (!target_features_valid(target_options.features)) {
        fprintf(stderr, "Invalid --features list (expected +feature,-feature): %s\n", target_options.features);
        return 2;
      }
    } else if (strcmp(argv[i], "--header-cache") == 0 && !header_cache && i + 1 < argc) {
      header_cache = argv[++i];
    } else if (strcmp(argv[i], "--object-cache") == 0 && !object_cache_directory && i+1<argc) {
      object_cache_directory=argv[++i];
    } else if (strcmp(argv[i], "--object-cache-stats") == 0 && !object_cache_stats) {
      object_cache_stats=TRUE;
    } else if (strcmp(argv[i], "--header-cache-stats") == 0 && !cache_stats) {
      cache_stats = TRUE;
    } else if (strcmp(argv[i], "--depfile") == 0 && !depfile && i + 1 < argc) {
      depfile = argv[++i];
    } else if (strcmp(argv[i], "--source-path") == 0 && i + 1 < argc) {
      source_path = argv[++i];
    } else if (strcmp(argv[i], "--diagnostic-format=json") == 0) {
      json_format = TRUE;
    } else if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) {
      out_exe = argv[++i];
    } else if (strcmp(argv[i], "--link") == 0 && i + 1 < argc) {
      const char* path = argv[++i];
      if (!*path || *path == '-' || *path == '@') {
        fprintf(stderr, "Invalid --link path: %s\n", path);
        return 2;
      }
      if (!link_inputs) link_inputs = compiler_storage_alloc(driver, (size_t)argc, sizeof(*link_inputs), FALSE);
      link_inputs[link_count++] = path;
    } else if (strcmp(argv[i], "--library") == 0 && i + 1 < argc) {
      const char* name = argv[++i];
      if (!valid_library_name(name)) {
        fprintf(stderr, "Invalid --library name: %s\n", name);
        return 2;
      }
      if (!link_inputs) link_inputs = compiler_storage_alloc(driver, (size_t)argc, sizeof(*link_inputs), FALSE);
      link_inputs[link_count++] = "-l";
      link_inputs[link_count++] = name;
    } else if (!input_file && argv[i][0] != '-') {
      input_file = argv[i];
    } else {
      fprintf(stderr, "Unknown or duplicate argument: %s\n", argv[i]);
      return 2;
    }
  }

  if (target_options.debug && check_only) {
    fprintf(stderr, "-g requires code generation (not --check)\n");
    return 2;
  }
#if !defined(__linux__) && !defined(_WIN32)
  if (target_options.debug && !object_only) {
    fprintf(stderr, "-g currently requires -c on this platform; use the native debug linker externally\n");
    return 2;
  }
#endif
  if (target_options.lto) {
    if (target_options.optimization == OPT_LEGACY) target_options.optimization = OPT_O2;
    if (!object_only || check_only || (target_options.optimization != OPT_O2 && target_options.optimization != OPT_O3)) {
      fprintf(stderr, "--lto requires -c and -O2 or -O3 (use UltimaBuild for executable linking)\n");
      return 2;
    }
  }
  if (target_options.pgo) {
    if (target_options.optimization == OPT_LEGACY) target_options.optimization = OPT_O2;
    if (check_only ||
        (target_options.optimization != OPT_O2 && target_options.optimization != OPT_O3)) {
      fprintf(stderr,"PGO requires -O2 or -O3 and code generation\n");
      return 2;
    }
    const char* override=getenv("CCC_OVERRIDE_OPTIONS");
    if(override&&*override) {fprintf(stderr,"PGO does not support CCC_OVERRIDE_OPTIONS\n");return 2;}
    if(target_options.profile) {
      FILE* f=fopen(target_options.profile,"rb");
      if(!f) {fprintf(stderr,"Cannot open PGO profile: %s\n",target_options.profile);return 1;}
      fclose(f);
    }
  }
  if (!input_file || (runtime_source && (check_only || object_only)) || (check_only && token_dump_policy == 1) || (json_format && !check_only) || (object_only && link_count) ||
      (source_path && !check_only) || (depfile && (!object_only || check_only || !*depfile)) ||
      (header_cache && !*header_cache) || (cache_stats && !header_cache) ||
      (object_cache_directory && (!*object_cache_directory || !object_only || check_only)) ||
      (object_cache_stats && !object_cache_directory)) {
    fprintf(stderr,
            "Usage: ultima [--check] [--diagnostic-format=json] [--profile-compile|--profile-compile=json] [-c] <file.ult> [-o output] [--source-path path] [--depfile path] [--header-cache directory] [--header-cache-stats] [--object-cache directory] [--object-cache-stats] [--lto|--lto=thin] [--profile-generate|--profile-use file] [-g] [-Odev|-O0|-O1|-O2|-O3|-Os|-Oz] [--dump-tokens|--no-token-dump] [--cpu name] [--features +name,-name] [--link path] [--library name] [--runtime-source]\n"
            "The JSON diagnostic format requires --check. --dump-tokens requires compilation without --check. --depfile requires object compilation (-c, without --check). --runtime-source requires executable compilation. --object-cache requires object compilation (-c, without --check).\n");
    return 2;
  }

  if (compile_profile.mode) {
    compile_profile.started = profile_clock();
    semantic_set_profile_observer(profile_comptime);
  }
  if (!target_options_supported(&target_options)) return 2;

  diagnostic_set_format(json_format
    ? DIAGNOSTIC_FORMAT_JSON : DIAGNOSTIC_FORMAT_TEXT);

  if (!out_exe) out_exe = object_only ? "main.obj" : "hello.exe";
  const char* pdb = NULL;
#ifdef _WIN32
  if (target_options.debug && !object_only) {
    pdb=compiler_pdb_path(driver,out_exe);
    if(!pdb||!compiler_pdb_safe(pdb,TRUE)||!compiler_pdb_executable_safe(out_exe,TRUE)||
       dependency_same_file(pdb,out_exe)||dependency_same_file(pdb,input_file)||
       dependency_same_file(out_exe,input_file)||dependency_same_file(pdb,argv[0])||
       dependency_same_file(out_exe,argv[0])||dependency_same_file(pdb,toolchain.clang)||
       dependency_same_file(out_exe,toolchain.clang)) {
      fprintf(stderr,"Unsafe debug executable or PDB output: %s\n",out_exe);return 1;
    }
    for(int i=0;i<link_count;i++)if(dependency_same_file(pdb,link_inputs[i])||dependency_same_file(out_exe,link_inputs[i])) {
      fprintf(stderr,"Debug output aliases link input: %s\n",link_inputs[i]);return 1;
    }
  }
#endif
  // Protect the shared build artifact (and its source) from accidental output
  // aliases, including existing hard links and symbolic links.
  const char* runtime_object = toolchain.runtime_object;
  const char* runtime_path = (!runtime_source && *runtime_object) ? runtime_object : toolchain.runtime_source;
  if (!check_only) {
    const char* outputs[] = {out_exe, depfile, (object_only || pdb) ? NULL : "main.obj", pdb};
    for (size_t i = 0; i < sizeof(outputs)/sizeof(outputs[0]); i++) {
      if (target_options.pgo && outputs[i] &&
          ((target_options.profile && dependency_same_file(outputs[i],target_options.profile)) ||
           dependency_same_file(outputs[i],input_file) || dependency_same_file(outputs[i],argv[0]) ||
           dependency_same_file(outputs[i],toolchain.clang))) {
        fprintf(stderr,"PGO output aliases a protected input: %s\n",outputs[i]);return 1;
      }
      if(target_options.pgo && outputs[i]) {
        for(int j=0;j<link_count;j++)if(dependency_same_file(outputs[i],link_inputs[j])) {
          fprintf(stderr,"PGO output aliases link input: %s\n",outputs[i]);return 1;
        }
      }
      if (outputs[i] && ((*runtime_object && dependency_same_file(outputs[i], runtime_object)) ||
                         dependency_same_file(outputs[i], toolchain.runtime_source))) {
        fprintf(stderr, "Output must not overwrite the shared runtime: %s\n", outputs[i]);
        return 1;
      }
    }
    if (!object_only && !runtime_source && *runtime_object) {
      FILE* runtime = fopen(runtime_object, "rb");
      if (!runtime) {
        fprintf(stderr, "Cannot open precompiled runtime: %s; rebuild Ultima or use --runtime-source\n", runtime_object);
        return 1;
      }
      fclose(runtime);
    }
  }
  struct ObjectCache object_cache={.arena=driver,.directory=object_cache_directory,
    .valid=object_cache_directory!=NULL && token_dump_policy!=1,
    .pgo=target_options.pgo,.profile=target_options.profile};
  double started = profile_begin();
  struct CompilerArena source_storage = {0};
  if (compile_profile.mode) source_storage.stats = &compile_profile.source_arena_stats;
  char* source = read_file(input_file, &source_storage, &object_cache);
  profile_end(PROF_READ, started);
  diagnostic_set_source(source_path ? source_path : input_file, source);

  if (object_cache_directory) {
    double lookup_started=profile_begin();
    compile_profile.object_cache_status="bypass";
    if (prepare_object_cache(&object_cache,&target_options,toolchain.clang)) {
      compile_profile.object_cache_status="miss";
      // Refuse existing aliases of the cache bundle, including hard links.
      if ((target_options.profile && dependency_same_file(target_options.profile,object_cache.entry)) ||
          dependency_same_file(out_exe,object_cache.entry) ||
          (depfile && dependency_same_file(depfile,object_cache.entry))) {
        fprintf(stderr,"Output must not overwrite an object cache entry\n");
        compiler_arena_dispose(&source_storage);
        return 1;
      }
      struct CompilerArena cache_read={0};
      if (compile_profile.mode) cache_read.stats = &compile_profile.object_cache_arena_stats;
      struct CachedObject cached;
      if (object_cache_lookup(&object_cache,&cache_read,&cached)) {
        struct DependencyList cached_deps={.arena=&cache_read};
        for (struct ObjectCacheDependency* d=cached.dependencies;d;d=d->next)
          dependency_add(&cached_deps,d->path);
        if (!dependency_validate(&cached_deps,depfile,out_exe) ||
            (depfile && !dependency_validate_paths(&cached_deps,out_exe))) {
          compiler_arena_dispose(&cache_read); compiler_arena_dispose(&source_storage);
          return 1;
        }
        if (object_cache_restore(&cached,out_exe,&cache_read)) {
          compile_profile.object_cache_status="hit";
          if (compile_profile.mode) compile_profile.object_cache_lookup_ms=(profile_clock()-lookup_started)*1000;
          if (cache_stats) fprintf(stderr,"Header token cache: 0 hits, 0 misses, 0 writes (object cache hit)\n");
          started=profile_begin();
          b8 ok=!depfile||dependency_write(&cached_deps,depfile,out_exe);
          if (depfile) profile_end(PROF_DEPFILE,started);
          compiler_arena_dispose(&cache_read); compiler_arena_dispose(&source_storage);
          compiler_arena_dispose(driver); compiler_arena_dispose(backend);
          if (!ok) return 1;
          printf("Built object: %s (cached)\n",out_exe);
          report_object_cache(object_cache_stats);
          profile_report("object");
          return 0;
        }
      }
      compiler_arena_dispose(&cache_read);
    }
    if (compile_profile.mode) compile_profile.object_cache_lookup_ms=(profile_clock()-lookup_started)*1000;
  }

  // The parser lexes on demand. This diagnostic pass is redundant for codegen.
  // Retain the historical output by default outside development mode.
  if (!check_only && (token_dump_policy == 1 ||
      (!token_dump_policy && !object_cache_directory && target_options.optimization != OPT_DEV))) {
    struct Lexer l;
    init_lexer(&l, source);
    started = profile_begin();
    while (true) {
      struct Token t = next_token(&l);
      printf("Token kind: %d, text: %.*s\n", t.kind, t.length, t.start);
      if (t.kind == TOK_EOF)
        break;
    }
    profile_end(PROF_TOKEN_DUMP, started);
  }
  started = profile_begin();
  struct Parser parser;
  parser_init(&parser, source);
  // Transfer root source ownership to the parser (no outstanding marks).
  parser.sources = source_storage;
  source_storage = (struct CompilerArena){0};
  if (compile_profile.mode) {
    parser.nodes.stats = &compile_profile.parser_arena_stats;
    parser.strings.arena.stats = &compile_profile.string_arena_stats;
    parser.tokens.stats = &compile_profile.token_arena_stats;
    parser.temporary.stats = &compile_profile.temporary_arena_stats;
    parser.arrays.stats = &compile_profile.array_arena_stats;
    parser.builders.stats = &compile_profile.builder_arena_stats;
    parser.metadata.stats = &compile_profile.metadata_arena_stats;
  }
  parser.input_path = input_file;
  parser.allow_empty_unit = object_only;
  parser.condition = native_select_condition;
  struct NativeConditionContext selection = {.options = target_options, .backend_scratch = backend};
  if (compile_profile.mode) {
    selection.scratch.prefix.stats = &compile_profile.prefix_arena_stats;
    selection.scratch.comptime.stats = &compile_profile.comptime_arena_stats;
    selection.scratch.frames.stats = &compile_profile.frame_arena_stats;
  }
  parser.condition_context = &selection;
  parser.header_cache = header_cache;
  if (depfile || object_cache_directory || pdb || target_options.pgo) {
    parser.dependency = dependency_add;
    parser.dependency_context = &dependencies;
  }
  if (object_cache.valid) {
    parser.snapshot=object_cache_snapshot;
    parser.snapshot_context=&object_cache;
  }

  struct Ast* program = parse_program(&parser);
  // Conditional selection clones are never used by final semantic analysis.
  // Release retained prefix blocks now; keep reusable evaluator/frame arenas.
  compiler_arena_dispose(&selection.scratch.prefix);
  // LLVM assembly directives can read arbitrary external files. Until that
  // dependency channel is tracked, never publish units containing assembly.
  if (target_options.lto || target_options.pgo) {
    // Naked bodies contain unreachable IR after an assembly return, and
    // volatile assembly requires machine-code liveness guarantees. Do not
    // expose either to a second, link-time optimization pipeline yet.
    if (parser.uses_assembly) {
      fprintf(stderr, "%s does not support inline or naked assembly\n",target_options.pgo?"PGO":"--lto");
      semantic_scratch_dispose(&selection.scratch);
      parser_dispose(&parser);
      return 1;
    }
    for (struct Ast* fn = program; fn; fn = fn->function.next) {
      if (fn->function.optimize_policy) {
        fprintf(stderr, "%s does not support explicit @optimize function levels\n",target_options.pgo?"PGO":"--lto");
        semantic_scratch_dispose(&selection.scratch);
        parser_dispose(&parser);
        return 1;
      }
    }
  }
  if (object_cache_directory && parser.uses_assembly) {
    object_cache.valid=FALSE;
    compile_profile.object_cache_status="bypass";
  }
  if (compile_profile.mode) {
    compile_profile.identifier_requests = parser.strings.requests;
    compile_profile.identifier_unique = parser.strings.count;
    compile_profile.identifier_input_bytes = parser.strings.input_bytes;
    compile_profile.identifier_unique_bytes = parser.strings.unique_bytes;
  }
  profile_end(PROF_PARSE, started);
  if (cache_stats)
    fprintf(stderr, "Header token cache: %zu hits, %zu misses, %zu writes\n",
            parser.cache_stats.hits, parser.cache_stats.misses, parser.cache_stats.writes);

  // Initialize the target lazily if semantic evaluation needs its layout.
  struct NativeCompilation native = {0};
  native.options = target_options;
  native.scratch = backend;
  started = profile_begin();
  struct CompilerArena semantic_storage = {0};
  if (compile_profile.mode) semantic_storage.stats = &compile_profile.semantic_arena_stats;
  b8 semantic_valid = semantic_analyze_unit_with_scratch(program, !object_only, native_query, &native,
      target_options_asm_width(&target_options), &selection.scratch, &semantic_storage);
  semantic_scratch_dispose(&selection.scratch);
  if (!semantic_valid) {
    native_dispose(&native);
    compiler_arena_dispose(&semantic_storage);
    parser_dispose(&parser);
    return 1;
  }

  profile_end(PROF_SEMANTIC, started);

  // Check mode may query ABI metadata, but never generates code or links.
  if (check_only) {
    if (target_options.cpu || target_options.features) {
      started = profile_begin();
      native_prepare(&native, program->function.program->struct_defs);
      profile_end(PROF_PREPARE, started);
    }
    diagnostic_check_success();
    started = profile_begin();
    native_dispose(&native);
    compiler_arena_dispose(&semantic_storage);
    parser_dispose(&parser);
    profile_end(PROF_DISPOSE, started);
    compiler_arena_dispose(driver);
    compiler_arena_dispose(backend);
    profile_report("check");
    return 0;
  }

  if (pdb && !dependency_validate(&dependencies,pdb,out_exe)) {
    native_dispose(&native);compiler_arena_dispose(&semantic_storage);parser_dispose(&parser);return 1;
  }
  if (target_options.pgo && !object_only && !pdb && !dependency_validate(&dependencies,NULL,"main.obj")) {
    native_dispose(&native);compiler_arena_dispose(&semantic_storage);parser_dispose(&parser);return 1;
  }
  if ((depfile || object_cache_directory || target_options.pgo) && (!dependency_validate(&dependencies, depfile, out_exe) ||
                  (depfile && !dependency_validate_paths(&dependencies, out_exe)))) {
    native_dispose(&native);
    compiler_arena_dispose(&semantic_storage);
    parser_dispose(&parser);
    return 1;
  }
  started = profile_begin();
  native_prepare(&native, program->function.program->struct_defs);
  profile_end(PROF_PREPARE, started);
  if (target_options.thin_lto || target_options.pgo) {
    // ThinLTO computes GUIDs for internal symbols from the source filename.
    // The ordinary module name is identical in every Ultima translation unit.
    // Include cwd so independently compiled relative source paths are distinct.
    char* cwd = object_cache_cwd(driver);
    if (!cwd || strlen(cwd) > SIZE_MAX - strlen(input_file) - 2) {
      fprintf(stderr, "Cannot identify external optimization compilation unit\n");
      native_dispose(&native);
      compiler_arena_dispose(&semantic_storage);
      parser_dispose(&parser);
      return 1;
    }
    size_t length = strlen(cwd) + strlen(input_file) + 2;
    char* identity = compiler_storage_alloc(driver, length, 1, FALSE);
    snprintf(identity, length, "%s/%s", cwd, input_file);
    native_set_identity(&native, identity, length - 1);
  }
  const char* debug_directory = target_options.debug ? object_cache_cwd(driver) : NULL;
  if (target_options.debug && !debug_directory) {
    fprintf(stderr, "Cannot determine working directory for debug information\n");
    native_dispose(&native);
    compiler_arena_dispose(&semantic_storage);
    parser_dispose(&parser);
    return 1;
  }
  native_generate(&native, program, target_options.debug ? input_file : NULL, debug_directory);

  print_working_directory(driver);

  started = profile_begin();
  native_verify(&native);
  profile_end(PROF_VERIFY, started);
  char* obj_path = object_only ? (char*)out_exe : "main.obj";
  const char* debug_stage = NULL;
  if(pdb) {
    debug_stage=compiler_pdb_directory(driver,out_exe);
    obj_path=debug_stage?compiler_pdb_join(driver,debug_stage,"unit.obj"):NULL;
    if(!obj_path) {
      if(debug_stage)compiler_pdb_cleanup(debug_stage,NULL,NULL);
      fprintf(stderr,"Cannot stage debug object\n");
      native_dispose(&native);compiler_arena_dispose(&semantic_storage);parser_dispose(&parser);return 1;
    }
  }
  started = profile_begin();
  if (!native_emit(&native, driver, toolchain.clang, obj_path)) {
    if (debug_stage && (target_options.pgo || !target_options.lto)) {
      remove(obj_path); compiler_pdb_cleanup(debug_stage,NULL,NULL);
    }
    native_dispose(&native);
    compiler_arena_dispose(&semantic_storage);
    parser_dispose(&parser);
    return 1;
  }
  profile_end(PROF_OBJECT, started);
  started = profile_begin();
  native_dispose(&native);
  compiler_arena_dispose(&semantic_storage);
  parser_dispose(&parser);
  compiler_arena_dispose(backend);
  profile_end(PROF_DISPOSE, started);

  if (object_only) {
    started = profile_begin();
    b8 ok = !depfile || dependency_write(&dependencies, depfile, out_exe);
    if (depfile) profile_end(PROF_DEPFILE, started);
    if (ok && object_cache_directory && object_cache.valid && object_cache.entry) {
      // Check again now that previously absent destinations exist. Do not
      // replace output/depfile paths with a cache bundle on a lexical alias.
      if ((!target_options.profile || !dependency_same_file(target_options.profile,object_cache.entry)) &&
          !dependency_same_file(out_exe,object_cache.entry) &&
          (!depfile || !dependency_same_file(depfile,object_cache.entry))) {
        double store_started=profile_begin();
        struct CompilerArena cache_write={0};
        if (compile_profile.mode) cache_write.stats = &compile_profile.object_cache_arena_stats;
        compile_profile.object_cache_stored=object_cache_store(&object_cache,out_exe,&cache_write);
        compiler_arena_dispose(&cache_write);
        if (compile_profile.mode) compile_profile.object_cache_store_ms=(profile_clock()-store_started)*1000;
      }
    }
    if (object_cache_directory && !object_cache.valid) compile_profile.object_cache_status="bypass";
    compiler_arena_dispose(driver);
    if (!ok) return 1;
    report_object_cache(object_cache_stats);
    printf("Built object: %s\n", out_exe);
    profile_report("object");
    return 0;
  }

  // Link step to turn obj in exe
  started = profile_begin();
  link_executable(toolchain.clang, obj_path, runtime_path, out_exe,
                  link_inputs, link_count, driver, target_options.debug, pdb, debug_stage,
                  target_options.pgo, target_options.pgo && !target_options.profile);
  profile_end(PROF_LINK, started);
  printf("Built: %s\n", out_exe);
  if(pdb)printf("Debug symbols: %s\n",pdb);
  compiler_arena_dispose(driver);
  profile_report("executable");

  return 0;
}

int compile_request(int argc, char** argv) {
  // A worker can execute multiple requests. None of these counters or source
  // pointers may survive into the next compilation.
  profile_reset();
  semantic_set_profile_observer(NULL);
  diagnostic_set_format(DIAGNOSTIC_FORMAT_TEXT);
  diagnostic_set_source(NULL,NULL);
  // Both arenas have explicit ownership, including early argument/semantic
  // rejection. Fatal diagnostics that exit the process are unchanged.
  struct CompilerArena driver = {0}, backend = {0};
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "--profile-compile") || !strcmp(argv[i], "--profile-compile=json")) {
      driver.stats = &compile_profile.driver_arena_stats;
      backend.stats = &compile_profile.backend_arena_stats;
      break;
    }
  }
  int result = compile_main(argc, argv, &driver, &backend);
  compiler_arena_dispose(&backend);
  compiler_arena_dispose(&driver);
  diagnostic_set_source(NULL,NULL);
  semantic_set_profile_observer(NULL);
  return result;
}

