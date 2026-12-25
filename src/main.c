#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#include <io.h>
#else
#include <unistd.h>
#include <sys/wait.h>
#include <sys/stat.h>
#define _getcwd getcwd
#endif
#include <inttypes.h>
#include <limits.h>
#include <errno.h>
#include <time.h>
#include <llvm-c/Analysis.h>
#include <llvm-c/BitWriter.h>
#include <llvm-c/Core.h>
#include <llvm-c/DebugInfo.h>
#include <llvm-c/ExecutionEngine.h>
#include <llvm-c/Error.h>
#include <llvm-c/Transforms/PassBuilder.h>
#include <llvm-c/Target.h>
#include <llvm-c/TargetMachine.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <process.h>
#endif

#include "ultima_base.h"
#include "ast.h"
#include "integer.h"
#include "numeric.h"
#include "parser.h"
#include "semantic.h"
#include "matrix_determinant.h"
#include "matrix_inverse.h"
#include "matrix_rotation.h"
#include "matrix_camera.h"
#include "matrix_perspective.h"
#include "token.h"
#include "target_options.h"
#include "compiler_member_index.h"
#include "compiler_debug.h"
#include "compiler_source.h"
#include "compiler_object_cache.h"
#include "compiler_pdb.h"
#include "compiler_thinlto.h"
#include "compiler_worker_live.h"
#include "compiler_worker_ipc.h"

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

// Optional wall-clock profiling; detail measurements overlap top-level stages.
enum ProfileStage {
  PROF_READ, PROF_TOKEN_DUMP, PROF_PARSE, PROF_SEMANTIC, PROF_PREPARE,
  PROF_IR, PROF_OPT, PROF_VERIFY, PROF_OBJECT, PROF_DISPOSE, PROF_DEPFILE,
  PROF_LINK, PROF_CT, PROF_TARGET, PROF_COUNT
};
internal const char* profile_names[PROF_COUNT] = {
  "source_read", "token_dump", "parse", "semantic", "prepare", "ir_generation",
  "optimization", "verification", "object_generation", "backend_cleanup",
  "dependency_file", "link", "comptime", "target_setup"
};
internal struct {
  unsigned mode;
  double started, ct_started;
  double elapsed[PROF_COUNT];
  u64 calls[PROF_COUNT], ct_steps;
} compile_profile;
internal struct CompilerArenaStats parser_arena_stats, prefix_arena_stats, comptime_arena_stats, semantic_arena_stats, frame_arena_stats, string_arena_stats, source_arena_stats, token_arena_stats, temporary_arena_stats, array_arena_stats, builder_arena_stats, backend_arena_stats, driver_arena_stats;
internal u64 identifier_requests, identifier_unique, identifier_input_bytes, identifier_unique_bytes;
internal const char* object_cache_status;
internal b8 object_cache_stored;
internal double object_cache_lookup_ms, object_cache_store_ms;
internal double profile_clock(void);
internal void profile_arena(const char* name, const struct CompilerArenaStats* a, b8 json) {
  if (json) fprintf(stderr, "\"%s\":{\"allocations\":%" PRIu64 ",\"requested_bytes\":%" PRIu64 ",\"blocks\":%" PRIu64 ",\"mapped_bytes\":%" PRIu64 ",\"peak_bytes\":%" PRIu64 ",\"live_bytes\":%" PRIu64 ",\"reused_blocks\":%" PRIu64 ",\"rewinds\":%" PRIu64 "}", name, a->allocations, a->requested_bytes, a->blocks, a->mapped_bytes, a->peak_bytes, a->live_bytes, a->reused_blocks, a->rewinds);
  else fprintf(stderr, "  %s arena: %" PRIu64 " allocations, %" PRIu64 " page blocks, %" PRIu64 " requested bytes, %" PRIu64 " mapped bytes, %" PRIu64 " peak bytes, %" PRIu64 " block reuses, %" PRIu64 " rewinds\n", name, a->allocations, a->blocks, a->requested_bytes, a->mapped_bytes, a->peak_bytes, a->reused_blocks, a->rewinds);
}
internal double profile_clock(void) {
#ifdef _WIN32
  static LARGE_INTEGER frequency;
  LARGE_INTEGER ticks;
  if (!frequency.QuadPart && !QueryPerformanceFrequency(&frequency)) return 0;
  if (!QueryPerformanceCounter(&ticks)) return 0;
  return (double)ticks.QuadPart / (double)frequency.QuadPart;
#else
  struct timespec ticks;
  if (clock_gettime(CLOCK_MONOTONIC, &ticks) != 0) return 0;
  return (double)ticks.tv_sec + (double)ticks.tv_nsec / 1000000000.0;
#endif
}
internal double profile_begin(void) {
  return compile_profile.mode ? profile_clock() : 0;
}
internal void profile_end(enum ProfileStage stage, double started) {
  if (!compile_profile.mode) return;
  double elapsed = profile_clock() - started;
  if (elapsed >= 0 && started > 0) compile_profile.elapsed[stage] += elapsed;
  compile_profile.calls[stage]++;
}
internal void profile_comptime(b8 begin, u64 steps) {
  if (begin) compile_profile.ct_started = profile_begin();
  else {
    profile_end(PROF_CT, compile_profile.ct_started);
    compile_profile.ct_steps += steps;
  }
}
internal void profile_report(const char* mode) {
  if (!compile_profile.mode) return;
  double total = (profile_clock() - compile_profile.started) * 1000.0;
  if (total < 0 || compile_profile.started <= 0) total = 0;
  if (compile_profile.mode == 2) {
    fprintf(stderr, "{\"version\":1,\"kind\":\"compile_profile\",\"mode\":\"%s\",\"total_ms\":%.6f,\"stages\":{", mode, total);
    for (int i = 0; i < PROF_CT; i++)
      fprintf(stderr, "%s\"%s\":{\"ms\":%.6f,\"calls\":%" PRIu64 "}", i ? "," : "", profile_names[i], compile_profile.elapsed[i]*1000, compile_profile.calls[i]);
    fprintf(stderr, "},\"detail\":{");
    for (int i = PROF_CT; i < PROF_COUNT; i++)
      fprintf(stderr, "%s\"%s\":{\"ms\":%.6f,\"calls\":%" PRIu64 "}", i == PROF_CT ? "" : ",", profile_names[i], compile_profile.elapsed[i]*1000, compile_profile.calls[i]);
    fprintf(stderr, "},\"comptime_steps\":%" PRIu64 ",\"arenas\":{", compile_profile.ct_steps);
    profile_arena("parser_nodes", &parser_arena_stats, TRUE); fputc(',', stderr);
    profile_arena("conditional_prefix", &prefix_arena_stats, TRUE); fputc(',', stderr);
    profile_arena("comptime_scratch", &comptime_arena_stats, TRUE); fputc(',', stderr);
    profile_arena("semantic_nodes", &semantic_arena_stats, TRUE); fputc(',', stderr);
    profile_arena("semantic_frames", &frame_arena_stats, TRUE); fputc(',', stderr);
    profile_arena("parser_strings", &string_arena_stats, TRUE); fputc(',', stderr);
    profile_arena("parser_sources", &source_arena_stats, TRUE); fputc(',', stderr);
    profile_arena("header_tokens", &token_arena_stats, TRUE); fputc(',', stderr);
    profile_arena("parser_temporary", &temporary_arena_stats, TRUE); fputc(',', stderr);
    profile_arena("parser_arrays", &array_arena_stats, TRUE); fputc(',', stderr);
    profile_arena("parser_builders", &builder_arena_stats, TRUE); fputc(',', stderr);
    profile_arena("backend_scratch", &backend_arena_stats, TRUE); fputc(',', stderr);
    profile_arena("driver_storage", &driver_arena_stats, TRUE);
    fprintf(stderr, "},\"identifiers\":{\"requests\":%" PRIu64 ",\"unique\":%" PRIu64 ",\"input_bytes\":%" PRIu64 ",\"unique_bytes\":%" PRIu64 "}", identifier_requests, identifier_unique, identifier_input_bytes, identifier_unique_bytes);
    if (object_cache_status)
      fprintf(stderr, ",\"object_cache\":{\"status\":\"%s\",\"stored\":%s,\"lookup_ms\":%.6f,\"store_ms\":%.6f}",
              object_cache_status, object_cache_stored ? "true" : "false", object_cache_lookup_ms, object_cache_store_ms);
    fputs("}\n", stderr);
  } else {
    fprintf(stderr, "Compilation profile (%s, wall time):\n", mode);
    for (int i = 0; i < PROF_CT; i++)
      fprintf(stderr, "  %-20s %10.3f ms%s\n", profile_names[i], compile_profile.elapsed[i]*1000, compile_profile.calls[i] ? "" : " (skipped)");
    fprintf(stderr, "  %-20s %10.3f ms\n", "total", total);
    fprintf(stderr, "  Included detail (not additive):\n");
    for (int i = PROF_CT; i < PROF_COUNT; i++)
      fprintf(stderr, "  %-20s %10.3f ms (%" PRIu64 " calls)\n", profile_names[i], compile_profile.elapsed[i]*1000, compile_profile.calls[i]);
    fprintf(stderr, "  comptime budget units: %" PRIu64 "\n", compile_profile.ct_steps);
    profile_arena("parser_nodes", &parser_arena_stats, FALSE);
    profile_arena("conditional_prefix", &prefix_arena_stats, FALSE);
    profile_arena("comptime_scratch", &comptime_arena_stats, FALSE);
    profile_arena("semantic_nodes", &semantic_arena_stats, FALSE);
    profile_arena("semantic_frames", &frame_arena_stats, FALSE);
    profile_arena("parser_strings", &string_arena_stats, FALSE);
    profile_arena("parser_sources", &source_arena_stats, FALSE);
    profile_arena("header_tokens", &token_arena_stats, FALSE);
    profile_arena("parser_temporary", &temporary_arena_stats, FALSE);
    profile_arena("parser_arrays", &array_arena_stats, FALSE);
    profile_arena("parser_builders", &builder_arena_stats, FALSE);
    profile_arena("backend_scratch", &backend_arena_stats, FALSE);
    profile_arena("driver_storage", &driver_arena_stats, FALSE);
    fprintf(stderr, "  identifiers: %" PRIu64 " requests, %" PRIu64 " unique, %" PRIu64 " input bytes, %" PRIu64 " unique bytes\n", identifier_requests, identifier_unique, identifier_input_bytes, identifier_unique_bytes);
    if (object_cache_status)
      fprintf(stderr, "  object cache: %s, %s, lookup %.3f ms, store %.3f ms\n", object_cache_status,
              object_cache_stored ? "stored" : "not stored", object_cache_lookup_ms, object_cache_store_ms);
  }
}

static inline void verify_llvm(LLVMModuleRef mod) {
  char* error = NULL;
  if (LLVMVerifyModule(mod, LLVMAbortProcessAction, &error)) {
    fprintf(stderr, "LLVM verify error: %s\n", error);
    LLVMDisposeMessage(error);
    exit(1);
  }
}

struct Local {
  const char* name;
  LLVMValueRef alloca;
  enum TypeKind type;
  i64 array_length;
  const char* struct_name;
  b8 borrowed;
  struct Ast* const_decl;
  u32 previous;
};

struct Function {
  const char* name;
  struct Ast* ast;
  enum TypeKind return_type;
  LLVMTypeRef llvm_type;
  LLVMValueRef llvm_fn;
};

struct CodegenStruct {
  const char* name;
  const char* alias;
  struct StructDef* definition;
  LLVMTypeRef llvm_type;
  LLVMTypeRef union_anchor;
  LLVMTypeRef union_tail;
  LLVMMetadataRef debug_forward, debug_type;
  b8 layout_ready;
};

// LLVM consumes these temporary arrays/strings synchronously. The caller
// owns their storage; nested users rewind only to their own mark.
internal void* backend_alloc(struct CompilerArena* arena, size_t count, size_t size, b8 clear) {
  void* result = size && count > SIZE_MAX / size ? NULL : compiler_arena_alloc(arena, count * size, clear);
  if (!result) { fprintf(stderr, "Out of memory allocating compiler storage\n"); exit(1); }
  return result;
}

struct CodegenDebugEnum {
  struct EnumDef* definition;
  LLVMMetadataRef type;
};

struct CodegenDefer {
  struct Ast* action;
  int visible_count;
  LLVMMetadataRef debug_scope;
  struct CodegenDefer* previous;
};

struct CodegenEscapeScope {
  const char* name;
  LLVMBasicBlockRef end;
  struct CodegenEscapeScope* previous;
  struct CodegenDefer* cleanup_stop;
};

struct Codegen {
  struct CompilerArena* scratch;
  b8 optimizing, lto;
  struct CompilerDebug debug;
  struct CodegenDebugEnum* debug_enums;
  size_t debug_enum_count;
  LLVMMetadataRef* debug_callbacks;
  size_t debug_callback_count;
  LLVMContextRef context;
  LLVMModuleRef mod;
  LLVMBuilderRef builder;
  LLVMTargetDataRef target_data;
  LLVMTargetMachineRef target_machine;
  LLVMTypeRef i1;
  LLVMTypeRef i32;
  LLVMTypeRef i64;
  LLVMValueRef cpu_supports_fn;
  LLVMTypeRef cpu_supports_type;
  LLVMValueRef print_i32_fn;
  LLVMTypeRef print_i32_type;
  LLVMValueRef print_i64_fn;
  LLVMTypeRef print_i64_type;
  LLVMValueRef print_u64_fn;
  LLVMTypeRef print_u64_type;
  LLVMValueRef print_char_fn;
  LLVMTypeRef print_char_type;
  LLVMValueRef print_str_fn;
  LLVMTypeRef print_str_type;
  LLVMValueRef print_bool_fn;
  LLVMTypeRef print_bool_type;
  LLVMValueRef print_r32_fn;
  LLVMTypeRef print_r32_type;
  LLVMValueRef print_r64_fn;
  LLVMTypeRef print_r64_type;
  LLVMValueRef arithmetic_error_fn;
  LLVMTypeRef arithmetic_error_type;
  LLVMValueRef bounds_error_fn;
  LLVMTypeRef bounds_error_type;
  struct CodegenStruct* structs;
  int struct_count;
  // Stable arena arrays survive the by-value native layout context copy.
  u32 *struct_tags, *struct_aliases;
  size_t struct_slots_capacity;
  struct Local inline_locals[8];
  struct Local* inline_local_chunks[4];
  struct Local** local_chunks;
  size_t local_chunk_capacity;
  u32* local_slots;
  size_t local_slots_capacity;
  int locals_count;
  int global_count;
  int scope_start;
  enum TypeKind current_return_type;
  const char* current_return_struct_name;
  i64 current_return_shape;
  struct Function* functions;
  int function_count;
  u32* function_slots;
  size_t function_slots_capacity;
  LLVMBasicBlockRef loop_continue;
  LLVMBasicBlockRef loop_break;
  struct CodegenEscapeScope* escape_scope;
  struct CodegenDefer* defers;
  struct CodegenDefer* break_cleanup_stop;
  struct CodegenDefer* continue_cleanup_stop;
  size_t cleanup_visible_plus_one;
};

// Indexes borrow names and record ordinals, never LLVM object ownership.
// Offset permits indexing both structure tags and optional aliases.
internal const char* backend_name(const void* records, size_t stride, size_t offset, unsigned i) {
  const char* name;
  memcpy(&name, (const unsigned char*)records + stride * i + offset, sizeof(name));
  return name;
}

// Compilation-wide indexes use 32-bit ordinals and are sized from declarations.
internal size_t backend_wide_slot(const u32* slots, size_t capacity,
    const void* records, size_t stride, size_t offset, const char* name) {
  size_t slot = (size_t)compiler_member_hash(name) & (capacity - 1);
  while (slots[slot] && !compiler_member_equal(
      backend_name(records, stride, offset, slots[slot] - 1), name))
    slot = (slot + 1) & (capacity - 1);
  return slot;
}

internal size_t backend_index_capacity(size_t count) {
  if (count < COMPILER_MEMBER_INDEX_THRESHOLD) return 0;
  size_t capacity = 16;
  while (count > capacity / 2) {
    if (capacity > SIZE_MAX / 2) {
      fprintf(stderr, "backend symbol index exceeds addressable range\n"); exit(1);
    }
    capacity *= 2;
  }
  return capacity;
}

internal int backend_find(const u32* slots, size_t capacity,
    const void* records, size_t stride, size_t offset, unsigned count, const char* name) {
  if (!name) return -1;
  if (count >= COMPILER_MEMBER_INDEX_THRESHOLD)
    return (int)slots[backend_wide_slot(slots, capacity, records, stride, offset, name)] - 1;
  for (unsigned i = 0; i < count; i++) {
    const char* key = backend_name(records, stride, offset, i);
    if (key && compiler_member_equal(key, name)) return (int)i;
  }
  return -1;
}

internal void backend_index_append(u32* slots, size_t capacity,
    const void* records, size_t stride, size_t offset, unsigned count) {
  if (count < COMPILER_MEMBER_INDEX_THRESHOLD) return;
  unsigned first = count == COMPILER_MEMBER_INDEX_THRESHOLD ? 0 : count - 1;
  for (unsigned i = first; i < count; i++) {
    const char* name = backend_name(records, stride, offset, i);
    if (!name) continue;
    size_t slot = backend_wide_slot(slots, capacity, records, stride, offset, name);
    if (!slots[slot]) slots[slot] = i + 1;
  }
}

// Stable-address chunks keep cached Local pointers valid across growth.
internal struct Local* locals_at(struct Codegen* cg, int index) {
  if (index < 8) return &cg->inline_locals[index];
  size_t slot = (size_t)index - 8;
  return &cg->local_chunks[slot / 64][slot % 64];
}

internal struct Local* locals_new(struct Codegen* cg) {
  if (cg->locals_count < 8) return &cg->inline_locals[cg->locals_count];
  size_t chunk = ((size_t)cg->locals_count - 8) / 64;
  if (!cg->local_chunks) {
    cg->local_chunks = cg->inline_local_chunks;
    cg->local_chunk_capacity = 4;
  }
  if (chunk >= cg->local_chunk_capacity) {
    size_t capacity = cg->local_chunk_capacity;
    while (chunk >= capacity) {
      if (capacity > SIZE_MAX / 2) { fprintf(stderr, "backend binding directory exceeds addressable range\n"); exit(1); }
      capacity *= 2;
    }
    struct Local** chunks = backend_alloc(cg->scratch, capacity, sizeof(*chunks), TRUE);
    memcpy(chunks, cg->local_chunks, cg->local_chunk_capacity * sizeof(*chunks));
    cg->local_chunks = chunks;
    cg->local_chunk_capacity = capacity;
  }
  if (!cg->local_chunks[chunk])
    cg->local_chunks[chunk] = backend_alloc(cg->scratch, 64, sizeof(struct Local), FALSE);
  return locals_at(cg, cg->locals_count);
}

internal size_t locals_slot(struct Codegen* cg, const char* name) {
  size_t mask = cg->local_slots_capacity - 1;
  size_t slot = (size_t)compiler_member_hash(name) & mask;
  while (cg->local_slots[slot] && !compiler_member_equal(
      locals_at(cg, (int)cg->local_slots[slot] - 1)->name, name))
    slot = (slot + 1) & mask;
  return slot;
}

internal int locals_index(struct Codegen* cg, const char* name) {
  if (cg->cleanup_visible_plus_one) {
    for (int i = (int)(cg->cleanup_visible_plus_one - 1) - 1; i >= 0; i--)
      if (compiler_member_equal(locals_at(cg, i)->name, name)) return i;
    return -1;
  }
  if (cg->local_slots && cg->locals_count >= COMPILER_MEMBER_INDEX_THRESHOLD)
    return (int)cg->local_slots[locals_slot(cg, name)] - 1;
  for (int i = cg->locals_count - 1; i >= 0; i--)
    if (compiler_member_equal(locals_at(cg, i)->name, name)) return i;
  return -1;
}

internal struct Local* locals_find(struct Codegen* cg, const char* name) {
  int index = locals_index(cg, name);
  return index < 0 ? NULL : locals_at(cg, index);
}

internal void locals_index_put(struct Codegen* cg, int index) {
  struct Local* local = locals_at(cg, index);
  size_t slot = locals_slot(cg, local->name);
  local->previous = cg->local_slots[slot];
  cg->local_slots[slot] = (u32)index + 1;
}

// Rebuild in declaration order to preserve all shadow links after growth.
internal void locals_grow_index(struct Codegen* cg) {
  cg->local_slots_capacity = backend_index_capacity((size_t)cg->locals_count);
  cg->local_slots = backend_alloc(cg->scratch, cg->local_slots_capacity, sizeof(*cg->local_slots), TRUE);
  for (int i = 0; i < cg->locals_count; i++) locals_index_put(cg, i);
}

// Pop bindings in reverse declaration order, restoring shadowed globals or locals.
internal void locals_restore(struct Codegen* cg, int count) {
  if (!cg->local_slots) { cg->locals_count = count; return; }
  const size_t mask = cg->local_slots_capacity - 1;
  while (cg->locals_count > count) {
    int index = --cg->locals_count;
    struct Local* local = locals_at(cg, index);
    size_t hole = locals_slot(cg, local->name);
    u32 previous = local->previous;
    cg->local_slots[hole] = previous;
    if (previous) continue;
    for (size_t scan = (hole + 1) & mask; cg->local_slots[scan]; scan = (scan + 1) & mask) {
      u32 entry = cg->local_slots[scan];
      size_t home = (size_t)compiler_member_hash(locals_at(cg, (int)entry - 1)->name) & mask;
      if (((hole - home) & mask) < ((scan - home) & mask)) {
        cg->local_slots[hole] = entry;
        cg->local_slots[scan] = 0;
        hole = scan;
      }
    }
  }
}

internal void locals_put(struct Codegen* cg, const char* name,
                         LLVMValueRef alloca, enum TypeKind type) {
  if (locals_index(cg, name) >= cg->scope_start) {
    fprintf(stderr, "duplicate variable: %s\n", name);
    exit(1);
  }
  if (cg->locals_count == INT_MAX) {
    fprintf(stderr, "backend binding count exceeds addressable index range\n");
    exit(1);
  }
  struct Local* local = locals_new(cg);
  int index = cg->locals_count++;
  *local = (struct Local){.name = name, .alloca = alloca, .type = type};
  if (cg->local_slots && (size_t)cg->locals_count <= cg->local_slots_capacity / 2) locals_index_put(cg, index);
  else if (cg->locals_count >= COMPILER_MEMBER_INDEX_THRESHOLD) locals_grow_index(cg);
}

internal LLVMTypeRef codegen_type(struct Codegen* cg, enum TypeKind type) {
  if (type_is_mask(type))
    return LLVMVectorType(codegen_type(cg, TYPE_U8), type_vector_lanes(type));
  if (type_is_vector(type))
    return LLVMVectorType(codegen_type(cg, type_vector_element(type)), type_vector_lanes(type));
  type = type_representation(type);
  if (type_is_callback(type)) return LLVMPointerTypeInContext(cg->context, 0);
  if (type_is_integer(type))
    return LLVMIntTypeInContext(cg->context, (unsigned)type_width(type));
  switch (type) {
    case TYPE_I32:
      return cg->i32;
    case TYPE_I64:
      return cg->i64;
    case TYPE_R32:
      return LLVMFloatTypeInContext(cg->context);
    case TYPE_R64:
      return LLVMDoubleTypeInContext(cg->context);
    case TYPE_CHAR:
      return LLVMIntTypeInContext(cg->context, 8);
    case TYPE_STR:
      return LLVMPointerTypeInContext(cg->context, 0);
    case TYPE_BOOL:
      return cg->i1;
    case TYPE_VOID:
      return LLVMVoidTypeInContext(cg->context);
    default:
      fprintf(stderr, "type not supported by codegen: %d\n", type);
      exit(1);
  }
}

internal struct CodegenStruct* structs_find(struct Codegen* cg, const char* name) {
  int index = backend_find(cg->struct_tags, cg->struct_slots_capacity, cg->structs, sizeof(cg->structs[0]),
    offsetof(struct CodegenStruct, name), cg->struct_count, name);
  return index < 0 ? NULL : &cg->structs[index];
}

internal struct CodegenStruct* structs_resolve(struct Codegen* cg,
    const char* name, b8 tagged) {
  if (tagged) return structs_find(cg, name);
  int index = backend_find(cg->struct_aliases, cg->struct_slots_capacity, cg->structs, sizeof(cg->structs[0]),
    offsetof(struct CodegenStruct, alias), cg->struct_count, name);
  return index < 0 ? NULL : &cg->structs[index];
}

internal LLVMTypeRef codegen_declared_type(struct Codegen* cg,
    enum TypeKind type, const char* struct_name, b8 tagged) {
  if (type != TYPE_STRUCT) return codegen_type(cg, type);
  struct CodegenStruct* def = structs_resolve(cg, struct_name, tagged);
  if (!def) { fprintf(stderr, "unknown struct type: %s\n", struct_name); exit(1); }
  return def->llvm_type;
}

internal LLVMTypeRef codegen_shaped_array(LLVMTypeRef element, i64 shape) {
  if (shape_is_multi_array(shape)) element = codegen_shaped_array(element, shape_deref(shape));
  return LLVMArrayType2(element, (u64)shape_array_count(shape));
}

internal LLVMTypeRef codegen_pointer_element(struct Codegen* cg, enum TypeKind type,
    const char* name, i64 shape) {
  if (shape_is_array_pointer(shape))
    return codegen_shaped_array(codegen_declared_type(cg, type, name, TRUE), shape_deref(shape));
  return shape < ARRAY_RAW_POINTER ? LLVMPointerTypeInContext(cg->context, 0)
    : codegen_declared_type(cg, type, name, TRUE);
}

struct PlaceType {
  enum TypeKind type;
  const char* struct_name;
  i64 array_length;
};

internal struct Function* functions_find(struct Codegen* cg, const char* name);
internal struct PlaceType codegen_place_type(struct Codegen* cg, struct Ast* expr);
internal struct PlaceType codegen_pointer_type(struct Codegen* cg, struct Ast* expr) {
  if (expr->kind == AST_CAST) {
    const char* name = expr->type_expr.type == TYPE_STRUCT
      ? structs_resolve(cg, expr->type_expr.struct_name, expr->type_expr.tagged)->name : NULL;
    return (struct PlaceType){expr->type_expr.type, name, expr->type_expr.shape};
  }
  if (expr->kind == AST_BINARY) return codegen_pointer_type(cg, expr->binary.left);
  if (expr->kind == AST_UNARY && expr->unary.op == UN_ADDRESS_OF) {
    struct PlaceType result = codegen_place_type(cg, expr->unary.operand);
    result.array_length = result.array_length > 0 ? shape_array_pointer(result.array_length)
      : shape_is_pointer(result.array_length) ? result.array_length - 1 : ARRAY_RAW_POINTER;
    return result;
  }
  if (expr->kind == AST_CALL) {
    struct Ast* fn = expr->call.signature;
    const char* name = fn->function.return_type == TYPE_STRUCT
      ? structs_resolve(cg, fn->function.return_struct_name,
                        fn->function.return_struct_tagged)->name : NULL;
    return (struct PlaceType){fn->function.return_type, name, fn->function.return_shape};
  }
  return codegen_place_type(cg, expr);
}

internal struct CodegenStruct* codegen_matrix_place(struct Codegen* cg, struct PlaceType place) {
  if (place.array_length || place.type != TYPE_STRUCT) return NULL;
  struct CodegenStruct* def = structs_find(cg, place.struct_name);
  return def && struct_is_native_matrix(def->definition) ? def : NULL;
}

internal struct CodegenStruct* codegen_view_blocks_owner(struct Codegen* cg, struct Ast* base) {
  if (base->kind != AST_FIELD || base->field.aosoa_column ||
      strcmp(base->field.field, "blocks") != 0 ||
      (base->field.base->kind != AST_IDENT &&
       !(base->field.base->kind == AST_FIELD && base->field.base->field.view_owner)))
    return NULL;
  struct PlaceType root = codegen_place_type(cg, base->field.base);
  struct CodegenStruct* view = root.type == TYPE_STRUCT && !root.array_length
    ? structs_find(cg, root.struct_name) : NULL;
  return view && struct_is_aosoa_view(view->definition) ? view : NULL;
}

// Resolve a field/index chain without emitting code, so type inference is pure.
internal struct PlaceType codegen_place_type(struct Codegen* cg, struct Ast* expr) {
  if (expr->kind == AST_IDENT) {
    struct Local* local = locals_find(cg, expr->name);
    if (!local) { fprintf(stderr, "unknown identifier: %s\n", expr->name); exit(1); }
    return (struct PlaceType){local->type, local->struct_name, local->array_length};
  }
  if (expr->kind == AST_INDEX) {
    if (expr->index.matrix_source) {
      struct CodegenStruct* matrix = structs_find(cg, expr->index.matrix_source);
      return (struct PlaceType){matrix->definition->fields[0].type, NULL, 0};
    }
    if (expr->index.value_source)
      return (struct PlaceType){type_vector_element(expr->index.value_source), NULL, 0};
    if (ast_is_aosoa_column(expr->index.base)) {
      struct Ast* column = expr->index.base;
      if (ast_is_split_vector(expr)) return (struct PlaceType){column->field.split_vector, NULL, 0};
      struct PlaceType owner = codegen_place_type(cg, ast_aosoa_column_owner(column));
      struct CodegenStruct* wrapper = structs_find(cg, owner.struct_name);
      if (struct_is_split_view(wrapper->definition) && !struct_is_component_view(wrapper->definition)) {
        struct CodegenStruct* record = structs_find(cg, split_view_record_tag(wrapper->definition));
        return (struct PlaceType){record->definition->fields[column->field.ordinal - 1].type, NULL, 0};
      }
      struct CodegenStruct* block = structs_find(cg, struct_is_component_view(wrapper->definition)
        ? wrapper->definition->view_block_tag : wrapper->definition->fields[0].struct_name);
      struct Ast* path[AOSOA_COLUMN_PATH_MAX];
      unsigned count = ast_aosoa_column_path(column, path);
      struct CodegenStruct* group = block;
      struct StructField* field = NULL;
      for (unsigned n = count; n > 0; n--) {
        field = &group->definition->fields[path[n - 1]->field.ordinal - 1];
        if (n > 1) group = structs_find(cg, field->struct_name);
      }
      const char* nested = field->type == TYPE_STRUCT
        ? recursive_group_record_tag(structs_find(cg, field->struct_name)->definition) : NULL;
      return (struct PlaceType){field->type, nested, 0};
    }
    struct CodegenStruct* blocks = codegen_view_blocks_owner(cg, expr->index.base);
    if (blocks) return (struct PlaceType){TYPE_STRUCT, blocks->definition->view_block_tag, 0};
    struct PlaceType base = codegen_pointer_type(cg, expr->index.base);
    struct CodegenStruct* matrix = codegen_matrix_place(cg, base);
    if (matrix) return (struct PlaceType){matrix->definition->fields[0].type, NULL, 0};
    if (!base.array_length && base.type == TYPE_STRUCT) {
      struct CodegenStruct* storage = structs_find(cg, base.struct_name);
      if (storage && struct_is_native_view(storage->definition)) {
        struct StructField* element = &storage->definition->fields[0];
        return (struct PlaceType){element->type, element->struct_name, 0};
      }
      if (storage && struct_is_split_view(storage->definition))
        return (struct PlaceType){TYPE_STRUCT, split_view_record_tag(storage->definition), 0};
      if (storage && struct_is_native_soa(storage->definition))
        return (struct PlaceType){TYPE_STRUCT, soa_record_tag(storage->definition), 0};
      if (storage && struct_is_native_aosoa(storage->definition))
        return (struct PlaceType){TYPE_STRUCT, aosoa_record_tag(storage->definition), 0};
      if (storage && struct_is_component_aosoa(storage->definition))
        return (struct PlaceType){TYPE_STRUCT, component_aosoa_record_tag(storage->definition), 0};
    }
    if (!base.array_length && type_is_vector(base.type)) {
      base.type = type_vector_element(base.type);
      return base;
    }
    if (!base.array_length) { fprintf(stderr, "indexing requires an array\n"); exit(1); }
    base.array_length = shape_deref(base.array_length);
    return base;
  }
  if (expr->kind == AST_FIELD) {
    struct PlaceType base = expr->field.value_source
      ? (struct PlaceType){expr->field.value_source, NULL, 0}
      : expr->field.aggregate_source ? (struct PlaceType){TYPE_STRUCT, expr->field.aggregate_source, 0}
      : codegen_place_type(cg, expr->field.base);
    if (!base.array_length && type_is_vector(base.type)) {
      enum TypeKind element = type_vector_element(base.type);
      if (type_vector_component(base.type, expr->field.field) >= 0)
        return (struct PlaceType){element, NULL, 0};
      unsigned indices[4];
      unsigned count = type_vector_swizzle(base.type, expr->field.field, indices);
      if (!count) { fprintf(stderr, "invalid named vector component or swizzle\n"); exit(1); }
      return (struct PlaceType){type_vector(element, count), NULL, 0};
    }
    if (base.array_length || base.type != TYPE_STRUCT) {
      fprintf(stderr, "field access requires a struct\n"); exit(1);
    }
    struct CodegenStruct* def = structs_find(cg, base.struct_name);
    if (!def) { fprintf(stderr, "unknown struct type\n"); exit(1); }
    int i = expr->field.ordinal ? (int)expr->field.ordinal - 1 :
      compiler_member_find(def->definition->field_index, def->definition->fields,
        sizeof(*def->definition->fields), (unsigned)def->definition->field_count, expr->field.field);
    if (i >= 0 && i < def->definition->field_count) {
      struct StructField* field = &def->definition->fields[i];
      const char* nested_name = NULL;
      if (field->type == TYPE_STRUCT) {
        struct CodegenStruct* nested = structs_resolve(cg,
          field->struct_name, field->struct_tagged);
        if (!nested) { fprintf(stderr, "unknown field struct type\n"); exit(1); }
        nested_name = nested->name;
      }
      return (struct PlaceType){field->type, nested_name,
        field->array_length ? field->array_length : shape_pointer(field->is_pointer)};
    }
    fprintf(stderr, "unknown struct field: %s\n", expr->field.field); exit(1);
  }
  fprintf(stderr, "not an assignable expression\n"); exit(1);
}

internal LLVMValueRef codegen_const_storage(struct Codegen* cg, struct Local* local);

// Borrowed parameters and raw pointers store an address in a local slot.
internal LLVMValueRef codegen_array_base(struct Codegen* cg, struct Local* local) {
  if (local->const_decl) return codegen_const_storage(cg, local);
  if (local->borrowed)
    return LLVMBuildLoad2(cg->builder, LLVMPointerTypeInContext(cg->context, 0),
                          local->alloca, "array.base");
  return local->alloca;
}

internal LLVMValueRef codegen_integer_offset(struct Codegen* cg, struct Ast* expr);
internal void codegen_shift_guard(struct Codegen* cg, LLVMValueRef invalid) {
  LLVMValueRef fn = LLVMGetBasicBlockParent(LLVMGetInsertBlock(cg->builder));
  LLVMBasicBlockRef fail = LLVMAppendBasicBlockInContext(cg->context, fn, "shift.fail");
  LLVMBasicBlockRef safe = LLVMAppendBasicBlockInContext(cg->context, fn, "shift.safe");
  LLVMBuildCondBr(cg->builder, invalid, fail, safe);
  LLVMPositionBuilderAtEnd(cg->builder, fail);
  LLVMValueRef reason = LLVMConstInt(cg->i32, 4, false);
  LLVMBuildCall2(cg->builder, cg->arithmetic_error_type, cg->arithmetic_error_fn, &reason, 1, "");
  LLVMBuildUnreachable(cg->builder);
  LLVMPositionBuilderAtEnd(cg->builder, safe);
}

// Validate the full count before narrowing it to the LLVM operand width.
internal LLVMValueRef codegen_shift(struct Codegen* cg, LLVMValueRef value,
    struct Ast* count, enum TypeKind type, b8 right) {
  LLVMValueRef amount = codegen_integer_offset(cg, count);
  LLVMValueRef invalid = LLVMBuildICmp(cg->builder, LLVMIntUGE, amount,
    LLVMConstInt(cg->i64, type_width(type), false), "shift.invalid");
  codegen_shift_guard(cg, invalid);
  if (type_width(type) < 64)
    amount = LLVMBuildTrunc(cg->builder, amount, codegen_type(cg, type), "shift.count");
  if (!right) return LLVMBuildShl(cg->builder, value, amount, "shift.left");
  return type_is_signed(type)
    ? LLVMBuildAShr(cg->builder, value, amount, "shift.signed")
    : LLVMBuildLShr(cg->builder, value, amount, "shift.unsigned");
}

internal LLVMValueRef codegen_pointer_expr(struct Codegen* cg, struct Ast* expr);
internal LLVMValueRef codegen_index_address(struct Codegen* cg,
    struct Ast* base, struct Ast* offset);
// Explicit alignment inserts zero-sized ABI anchors before requested fields.
// Source ordinals never include these private LLVM-only elements.
internal unsigned codegen_field_index(struct StructDef* def, unsigned field) {
  return field + def->fields[field].alignment_prefix;
}

internal LLVMValueRef codegen_struct_expr(struct Codegen* cg, struct Ast* expr, const char* struct_name);
internal LLVMValueRef codegen_switch(struct Codegen* cg, struct Ast* stmt, LLVMTypeRef result_type, const char* result_name);
internal LLVMValueRef codegen_alloca(struct Codegen* cg, LLVMTypeRef type, const char* name);

internal LLVMValueRef codegen_place_address(struct Codegen* cg, struct Ast* expr) {
  if (expr->kind == AST_IDENT) {
    struct Local* local = locals_find(cg, expr->name);
    if (!local) { fprintf(stderr, "unknown identifier: %s\n", expr->name); exit(1); }
    return local->const_decl ? codegen_const_storage(cg, local) : local->alloca;
  }
  if (expr->kind == AST_INDEX)
    return codegen_index_address(cg, expr->index.base, expr->index.offset);
  if (expr->kind == AST_FIELD) {
    struct PlaceType base = expr->field.aggregate_source
      ? (struct PlaceType){TYPE_STRUCT, expr->field.aggregate_source, 0}
      : codegen_place_type(cg, expr->field.base);
    if (!base.array_length && type_is_vector(base.type)) {
      int lane = type_vector_component(base.type, expr->field.field);
      if (lane < 0) { fprintf(stderr, "invalid named vector component\n"); exit(1); }
      LLVMValueRef address = codegen_place_address(cg, expr->field.base);
      LLVMValueRef index = LLVMConstInt(cg->i64, (unsigned)lane, false);
      return LLVMBuildGEP2(cg->builder, codegen_type(cg, type_vector_element(base.type)),
        address, &index, 1, "vector.component");
    }
    if (base.type != TYPE_STRUCT || base.array_length) {
      fprintf(stderr, "field access requires a struct\n"); exit(1);
    }
    struct CodegenStruct* def = structs_find(cg, base.struct_name);
    int i = expr->field.ordinal ? (int)expr->field.ordinal - 1 :
      compiler_member_find(def->definition->field_index, def->definition->fields,
        sizeof(*def->definition->fields), (unsigned)def->definition->field_count, expr->field.field);
    if (i >= 0 && i < def->definition->field_count) {
      LLVMValueRef address;
      if (expr->field.aggregate_source) {
        LLVMValueRef whole = codegen_struct_expr(cg, expr->field.base, base.struct_name);
        address = codegen_alloca(cg, def->llvm_type, "aggregate.temporary");
        LLVMBuildStore(cg->builder, whole, address);
      } else address = codegen_place_address(cg, expr->field.base);
      if (def->definition->is_union) return address;
      return LLVMBuildStructGEP2(cg->builder, def->llvm_type, address,
        codegen_field_index(def->definition, (unsigned)i), "struct.field");
    }
    fprintf(stderr, "unknown struct field\n"); exit(1);
  }
  fprintf(stderr, "not an addressable expression\n"); exit(1);
}

// A zero-element array retains its element ABI alignment without consuming
// storage. Verify the carrier on the actual target rather than assuming that
// all targets support the same vector alignment.
internal LLVMTypeRef codegen_alignment_anchor(struct Codegen* cg, unsigned requested, unsigned natural) {
  LLVMTypeRef byte = codegen_type(cg, TYPE_U8);
  if (natural >= requested) return LLVMArrayType2(byte, 0);
  LLVMTypeRef carrier = LLVMVectorType(byte, requested);
  if (LLVMABIAlignmentOfType(cg->target_data, carrier) != requested) {
    fprintf(stderr, "target ABI cannot represent requested aggregate alignment %u\n", requested);
    exit(1);
  }
  return LLVMArrayType2(carrier, 0);
}

internal void define_struct_layout(struct Codegen* cg, struct CodegenStruct* item) {
  if (item->layout_ready) return;
  struct StructDef* def = item->definition;
  LLVMTypeRef small_fields[64];
  struct CompilerArenaMark mark = compiler_arena_mark(cg->scratch);
  LLVMTypeRef* fields = def->field_count <= 64 ? small_fields :
    backend_alloc(cg->scratch, (size_t)def->field_count, sizeof(*fields), FALSE);
  for (int i = 0; i < def->field_count; i++) {
    struct StructField* field = &def->fields[i];
    if (!field->is_pointer && !shape_is_pointer_array(field->array_length) && field->type == TYPE_STRUCT)
      define_struct_layout(cg, structs_resolve(cg, field->struct_name, field->struct_tagged));
    fields[i] = (field->is_pointer || shape_is_pointer_array(field->array_length)) ? LLVMPointerTypeInContext(cg->context, 0) :
      codegen_declared_type(cg, field->type, field->struct_name, field->struct_tagged);
    if (field->array_length > 0) fields[i] = codegen_shaped_array(fields[i], field->array_length);
  }
  if (def->is_union) {
    unsigned max_align = 0;
    u64 max_size = 0;
    LLVMTypeRef carrier = NULL;
    for (int i = 0; i < def->field_count; i++) {
      unsigned align = LLVMABIAlignmentOfType(cg->target_data, fields[i]);
      u64 size = LLVMABISizeOfType(cg->target_data, fields[i]);
      if (align > max_align) { max_align = align; carrier = fields[i]; }
      if (size > max_size) max_size = size;
    }
    max_size = (max_size + max_align - 1) / max_align * max_align;
    LLVMTypeRef first = fields[0];
    if (!def->fields[0].is_pointer) {
      enum TypeKind type = def->fields[0].type;
      if (type == TYPE_BOOL) first = codegen_type(cg, TYPE_U8);
      if (type == TYPE_R32) first = codegen_type(cg, TYPE_U32);
      if (type == TYPE_R64) first = codegen_type(cg, TYPE_U64);
    }
    item->union_anchor = LLVMArrayType2(carrier, 0);
    item->union_tail = LLVMArrayType2(codegen_type(cg, TYPE_U8), max_size - LLVMABISizeOfType(cg->target_data, first));
    LLVMTypeRef storage[3] = {item->union_anchor, first, item->union_tail};
    LLVMStructSetBody(item->llvm_type, storage, 3, false);
  } else {
    unsigned count = (unsigned)def->field_count;
    unsigned extra = def->explicit_alignment ? 1 : 0;
    for (unsigned i = 0; i < count; i++) if (def->fields[i].explicit_alignment) extra++;
    if (!extra) LLVMStructSetBody(item->llvm_type, fields, count, false);
    else {
      if (count > UINT_MAX - extra) { fprintf(stderr, "aligned struct field count overflow\n"); exit(1); }
      LLVMTypeRef* body = backend_alloc(cg->scratch, count + extra, sizeof(*body), FALSE);
      unsigned n = 0, max_align = 1;
      for (unsigned i = 0; i < count; i++) {
        unsigned natural = LLVMABIAlignmentOfType(cg->target_data, fields[i]);
        unsigned requested = def->fields[i].explicit_alignment;
        if (requested) body[n++] = codegen_alignment_anchor(cg, requested, natural);
        body[n++] = fields[i];
        if (natural > max_align) max_align = natural;
        if (requested > max_align) max_align = requested;
      }
      if (def->explicit_alignment)
        body[n++] = codegen_alignment_anchor(cg, def->explicit_alignment, max_align);
      LLVMStructSetBody(item->llvm_type, body, n, false);
    }
  }
  item->layout_ready = TRUE;
  compiler_arena_rewind(cg->scratch, mark);
}

internal void declare_structs(struct Codegen* cg, struct StructDef* first) {
  // Register all named LLVM structs before resolving nested, forward fields.
  size_t count = 0;
  for (struct StructDef* def = first; def; def = def->next) {
    if (count == INT_MAX) { fprintf(stderr, "structure record count exceeds addressable index range\n"); exit(1); }
    count++;
  }
  if (!count) return;
  cg->structs = backend_alloc(cg->scratch, count, sizeof(*cg->structs), TRUE);
  cg->struct_slots_capacity = backend_index_capacity(count);
  if (cg->struct_slots_capacity) {
    cg->struct_tags = backend_alloc(cg->scratch, cg->struct_slots_capacity, sizeof(*cg->struct_tags), TRUE);
    cg->struct_aliases = backend_alloc(cg->scratch, cg->struct_slots_capacity, sizeof(*cg->struct_aliases), TRUE);
  }
  for (struct StructDef* def = first; def; def = def->next) {
    struct CodegenStruct* item = &cg->structs[cg->struct_count++];
    item->name = def->name;
    item->alias = def->alias;
    item->definition = def;
    item->llvm_type = LLVMStructCreateNamed(cg->context, def->name);
    backend_index_append(cg->struct_tags, cg->struct_slots_capacity, cg->structs, sizeof(cg->structs[0]),
      offsetof(struct CodegenStruct, name), cg->struct_count);
    backend_index_append(cg->struct_aliases, cg->struct_slots_capacity, cg->structs, sizeof(cg->structs[0]),
      offsetof(struct CodegenStruct, alias), cg->struct_count);
  }
  for (int j = 0; j < cg->struct_count; j++)
    define_struct_layout(cg, &cg->structs[j]);
}

// Enum IDs include their representation in the low five bits. Index by
// declaration ordinal, including the parser's two built-in enums. Create
// potentially large enumerator lists only when a type is actually referenced.
internal LLVMMetadataRef codegen_debug_enum(struct Codegen* cg, enum TypeKind type) {
  size_t ordinal = (size_t)(type - TYPE_ENUM_BASE) / 32;
  if (ordinal >= cg->debug_enum_count) return NULL;
  struct CodegenDebugEnum* item = &cg->debug_enums[ordinal];
  struct EnumDef* def = item->definition;
  if (!def || def->type != type) return NULL;
  if (item->type) return item->type;
  enum TypeKind underlying = type_representation(type);
  LLVMMetadataRef small[64];
  struct CompilerArenaMark mark = compiler_arena_mark(cg->scratch);
  LLVMMetadataRef* members = def->member_count <= 64 ? small :
    backend_alloc(cg->scratch, (size_t)def->member_count, sizeof(*members), FALSE);
  for (int i = 0; i < def->member_count; i++)
    members[i] = compiler_debug_enumerator(&cg->debug, def->members[i].name,
      underlying, def->members[i].bits);
  unsigned align = LLVMABIAlignmentOfType(cg->target_data, codegen_type(cg, underlying));
  item->type = compiler_debug_enum(&cg->debug, def->name, def->span, underlying,
    align * 8, members, (unsigned)def->member_count);
  compiler_arena_rewind(cg->scratch, mark);
  return item->type;
}

// Debug types describe the source-level aggregate, not the synthetic LLVM
// carrier used for unions. Only emit members whose source type is supported.
internal LLVMMetadataRef codegen_debug_type(struct Codegen* cg, enum TypeKind type,
    const char* name, b8 tagged, i64 shape, b8 borrowed) {
  unsigned pointer_bits = LLVMPointerSize(cg->target_data) * 8;
  if (type_is_enum(type))
    return compiler_debug_shape(&cg->debug, codegen_debug_enum(cg, type), FALSE,
      shape, borrowed, pointer_bits);
  if (type_is_callback(type)) {
    size_t ordinal = (size_t)(type - TYPE_CALLBACK_BASE);
    LLVMMetadataRef base = ordinal < cg->debug_callback_count ? cg->debug_callbacks[ordinal] : NULL;
    return compiler_debug_shape_sized(&cg->debug, base, FALSE, shape, borrowed,
      pointer_bits, pointer_bits);
  }
  if (type_is_vector(type)) {
    LLVMTypeRef storage = codegen_type(cg, type);
    u64 bytes = LLVMABISizeOfType(cg->target_data, storage);
    unsigned align = LLVMABIAlignmentOfType(cg->target_data, storage);
    if (bytes > UINT64_MAX / 8 || align > UINT32_MAX / 8) return NULL;
    LLVMMetadataRef base = compiler_debug_vector(&cg->debug, type, bytes * 8, align * 8);
    return compiler_debug_shape_sized(&cg->debug, base, FALSE, shape, borrowed,
      pointer_bits, bytes * 8);
  }
  if (type != TYPE_STRUCT)
    return compiler_debug_type(&cg->debug, type_representation(type), shape, borrowed, pointer_bits);
  struct CodegenStruct* def = structs_resolve(cg, name, tagged);
  LLVMMetadataRef base = def ? (def->debug_forward ? def->debug_forward : def->debug_type) : NULL;
  return compiler_debug_shape(&cg->debug, base, FALSE, shape, borrowed, pointer_bits);
}
internal void codegen_debug_nominals(struct Codegen* cg, struct AstProgram* program) {
  for (struct EnumDef* def = program->enums; def; def = def->next) cg->debug_enum_count++;
  if (cg->debug_enum_count) {
    cg->debug_enums = backend_alloc(cg->scratch, cg->debug_enum_count, sizeof(*cg->debug_enums), TRUE);
    for (struct EnumDef* def = program->enums; def; def = def->next) {
      size_t ordinal = (size_t)(def->type - TYPE_ENUM_BASE) / 32;
      if (ordinal < cg->debug_enum_count) cg->debug_enums[ordinal].definition = def;
    }
  }
  for (struct CallbackType* cb = program->callbacks; cb; cb = cb->next) cg->debug_callback_count++;
  if (!cg->debug_callback_count) return;
  cg->debug_callbacks = backend_alloc(cg->scratch, cg->debug_callback_count,
    sizeof(*cg->debug_callbacks), TRUE);
  struct CompilerArenaMark outer = compiler_arena_mark(cg->scratch);
  struct CallbackType** ordered = backend_alloc(cg->scratch, cg->debug_callback_count,
    sizeof(*ordered), TRUE);
  for (struct CallbackType* cb = program->callbacks; cb; cb = cb->next) {
    size_t ordinal = (size_t)(cb->type - TYPE_CALLBACK_BASE);
    if (ordinal < cg->debug_callback_count) ordered[ordinal] = cb;
  }
  LLVMTypeRef pointer = LLVMPointerTypeInContext(cg->context, 0);
  unsigned pointer_bits = LLVMPointerSize(cg->target_data) * 8;
  unsigned align_bits = LLVMABIAlignmentOfType(cg->target_data, pointer) * 8;
  // Callback signatures can reference only previously declared callbacks.
  // Struct forward debug references already exist, including structures
  // that themselves contain a callback of this type.
  for (size_t i = 0; i < cg->debug_callback_count; i++) {
    struct CallbackType* cb = ordered[i];
    if (!cb) continue;
    struct Ast* sig = cb->signature;
    unsigned count = (unsigned)sig->function.parameter_count + 1;
    LLVMMetadataRef small[33];
    struct CompilerArenaMark mark = compiler_arena_mark(cg->scratch);
    LLVMMetadataRef* types = count <= 33 ? small :
      backend_alloc(cg->scratch, count, sizeof(*types), FALSE);
    types[0] = codegen_debug_type(cg, sig->function.return_type, sig->function.return_struct_name,
      sig->function.return_struct_tagged, sig->function.return_shape, FALSE);
    b8 complete = types[0] || (sig->function.return_type == TYPE_VOID && !sig->function.return_shape);
    for (unsigned j = 1; j < count && complete; j++) {
      struct Parameter* param = &sig->function.parameters[j - 1];
      types[j] = codegen_debug_type(cg, param->type, param->struct_name,
        param->struct_tagged, param->array_length, TRUE);
      if (!types[j]) complete = FALSE;
    }
    if (complete)
      cg->debug_callbacks[i] = compiler_debug_callback(&cg->debug, cb->name, sig->span,
        types, count, pointer_bits, align_bits);
    compiler_arena_rewind(cg->scratch, mark);
  }
  compiler_arena_rewind(cg->scratch, outer);
}
internal void codegen_debug_composites(struct Codegen* cg, struct AstProgram* program) {
  // All native layouts have been defined before the debug builder starts.
  // Establish a reference for every tag before walking fields, without
  // recursing through the type graph (which may contain pointer cycles).
  for (int i = 0; i < cg->struct_count; i++) {
    struct CodegenStruct* item = &cg->structs[i];
    struct StructDef* def = item->definition;
    u64 bytes = LLVMABISizeOfType(cg->target_data, item->llvm_type);
    unsigned align = LLVMABIAlignmentOfType(cg->target_data, item->llvm_type);
    if (bytes > UINT64_MAX / 8 || align > UINT32_MAX / 8) continue;
    item->debug_forward = compiler_debug_composite_forward(&cg->debug, def->name,
      def->span, def->is_union, bytes * 8, align * 8);
  }
  codegen_debug_nominals(cg, program);
  for (int i = 0; i < cg->struct_count; i++) {
    struct CodegenStruct* item = &cg->structs[i];
    struct StructDef* def = item->definition;
    if (!item->debug_forward) continue;
    LLVMMetadataRef small[64];
    struct CompilerArenaMark mark = compiler_arena_mark(cg->scratch);
    LLVMMetadataRef* members = def->field_count <= 64 ? small :
      backend_alloc(cg->scratch, (size_t)def->field_count, sizeof(*members), FALSE);
    unsigned count = 0;
    for (int j = 0; j < def->field_count; j++) {
      struct StructField* field = &def->fields[j];
      i64 shape = field->array_length ? field->array_length : shape_pointer(field->is_pointer);
      LLVMMetadataRef type = codegen_debug_type(cg, field->type, field->struct_name,
        field->struct_tagged, shape, FALSE);
      if (!type) continue;
      LLVMTypeRef storage = (field->is_pointer || shape_is_pointer_array(field->array_length)) ? LLVMPointerTypeInContext(cg->context, 0) :
        codegen_declared_type(cg, field->type, field->struct_name, field->struct_tagged);
      if (field->array_length > 0) storage = codegen_shaped_array(storage, field->array_length);
      u64 bytes = LLVMABISizeOfType(cg->target_data, storage);
      unsigned align = LLVMABIAlignmentOfType(cg->target_data, storage);
      if (field->explicit_alignment > align) align = field->explicit_alignment;
      u64 offset = def->is_union ? 0 : LLVMOffsetOfElement(cg->target_data, item->llvm_type,
        codegen_field_index(def, (unsigned)j));
      if (bytes > UINT64_MAX / 8 || offset > UINT64_MAX / 8 || align > UINT32_MAX / 8) continue;
      members[count++] = compiler_debug_member(&cg->debug, item->debug_forward, field->name,
        field->span, type, bytes * 8, align * 8, offset * 8);
    }
    item->debug_type = compiler_debug_composite(&cg->debug, def->name, def->span, def->is_union,
      LLVMABISizeOfType(cg->target_data, item->llvm_type) * 8,
      LLVMABIAlignmentOfType(cg->target_data, item->llvm_type) * 8, members, count);
    compiler_arena_rewind(cg->scratch, mark);
  }
  // Resolve only after all member arrays have been consumed by LLVM. No
  // caller retains a temporary type or an untracked reference to a member.
  for (int i = 0; i < cg->struct_count; i++) {
    struct CodegenStruct* item = &cg->structs[i];
    if (!item->debug_forward) continue;
    compiler_debug_resolve_composite(item->debug_forward, item->debug_type);
    item->debug_forward = NULL;
  }
}

internal u64 native_layout_amount(struct Codegen* cg, struct Ast* expr) {
  LLVMTypeRef queried = (shape_is_pointer(expr->type_expr.shape) || shape_is_pointer_array(expr->type_expr.shape))
    ? LLVMPointerTypeInContext(cg->context, 0)
    : codegen_declared_type(cg, expr->type_expr.type, expr->type_expr.struct_name,
                            expr->type_expr.tagged);
  if (expr->kind == AST_OFFSET) {
    struct StructDef* def = structs_resolve(cg, expr->type_expr.struct_name, expr->type_expr.tagged)->definition;
    if (def->is_union) return 0;
    return LLVMOffsetOfElement(cg->target_data, queried, codegen_field_index(def, expr->type_expr.offset_index));
  }
  if (expr->type_expr.shape > 0)
    queried = codegen_shaped_array(queried, expr->type_expr.shape);
  return expr->kind == AST_SIZE
    ? LLVMABISizeOfType(cg->target_data, queried)
    : LLVMABIAlignmentOfType(cg->target_data, queried);
}

internal struct Function* functions_find(struct Codegen* cg, const char* name) {
  int index = backend_find(cg->function_slots, cg->function_slots_capacity, cg->functions, sizeof(cg->functions[0]),
    offsetof(struct Function, name), cg->function_count, name);
  return index < 0 ? NULL : &cg->functions[index];
}

// Comparisons produce bool, but their operands may have another type.
internal b8 is_comparison(enum BinaryOp op) {
  return op == BIN_EQUAL || op == BIN_NOT_EQUAL ||
         op == BIN_LESS || op == BIN_LESS_EQUAL ||
         op == BIN_GREATER || op == BIN_GREATER_EQUAL;
}

internal b8 is_integer_type(enum TypeKind type) {
  return type_is_integer(type);
}

// Convert only when every source value is representable by the destination.
internal LLVMValueRef codegen_widen(struct Codegen* cg, LLVMValueRef value,
                                    enum TypeKind from, enum TypeKind to) {
  if (from == to) return value;
  if (!type_can_widen(from, to)) {
    fprintf(stderr, "cannot implicitly convert %s to %s\n",
            type_name(from), type_name(to));
    exit(1);
  }
  LLVMTypeRef target = codegen_type(cg, to);
  if (type_is_float(to)) {
    if (type_is_float(from))
      return LLVMBuildFPExt(cg->builder, value, target, "widen.float");
    if (type_is_signed(from))
      return LLVMBuildSIToFP(cg->builder, value, target, "widen.int.float");
    return LLVMBuildUIToFP(cg->builder, value, target, "widen.uint.float");
  }
  if (type_is_signed(from))
    return LLVMBuildSExt(cg->builder, value, target, "widen.signed");
  return LLVMBuildZExt(cg->builder, value, target, "widen.unsigned");
}

// Infer the type of an expression used without a declared destination.
internal b8 codegen_pointer_candidate(struct Codegen* cg, struct Ast* expr) {
  if (expr->kind == AST_CAST) return shape_is_pointer(expr->type_expr.shape);
  if (expr->kind == AST_NULL ||
      (expr->kind == AST_UNARY && expr->unary.op == UN_ADDRESS_OF)) return TRUE;
  if (expr->kind == AST_BINARY &&
      (expr->binary.op == BIN_ADD || expr->binary.op == BIN_SUB))
    return codegen_pointer_candidate(cg, expr->binary.left) &&
      !(expr->binary.op == BIN_SUB && codegen_pointer_candidate(cg, expr->binary.right));
  if (expr->kind == AST_IDENT || expr->kind == AST_FIELD || expr->kind == AST_INDEX)
    return shape_is_pointer(codegen_place_type(cg, expr).array_length);
  if (expr->kind == AST_CALL) {
    struct Ast* fn = expr->call.signature;
    return fn && shape_is_pointer(fn->function.return_shape);
  }
  return FALSE;
}

internal b8 codegen_is_pointer_difference(struct Codegen* cg, struct Ast* expr) {
  return expr->binary.op == BIN_SUB &&
    codegen_pointer_candidate(cg, expr->binary.left) &&
    codegen_pointer_candidate(cg, expr->binary.right);
}

internal b8 codegen_is_pointer_comparison(struct Codegen* cg, struct Ast* expr) {
  return is_comparison(expr->binary.op) &&
    (codegen_pointer_candidate(cg, expr->binary.left) ||
     codegen_pointer_candidate(cg, expr->binary.right));
}

internal enum TypeKind infer_expr_type(struct Codegen* cg, struct Ast* expr) {
  switch (expr->kind) {
    case AST_STRUCT_LITERAL: return expr->struct_literal.vector_type;
    case AST_SWITCH_EXPR: return expr->switch_stmt.result_type;
    case AST_COMPTIME_VALUE: return expr->comptime.type;
    case AST_FUNCTION_REF: return expr->function_ref.type;
    case AST_CALLBACK_EQUAL: return TYPE_BOOL;
    case AST_LAYOUT_SIZE: case AST_LAYOUT_ALIGNMENT: return TYPE_USIZE;
    case AST_SIZE:
    case AST_OFFSET:
    case AST_ALIGNMENT: return TYPE_U64;
    case AST_CAST: return expr->type_expr.type;
    case AST_INT:
      return integer_literal_default(expr);

    case AST_FLOAT:
      return TYPE_R64;

    case AST_CHAR:
      return TYPE_CHAR;

    case AST_STRING:
      return TYPE_STR;

    case AST_BOOL:
      return TYPE_BOOL;

    case AST_UNARY: {
      enum TypeKind operand = infer_expr_type(cg, expr->unary.operand);
      if (expr->unary.op == UN_LOGICAL_NOT) {
        if (type_is_mask(operand)) return operand;
        if (operand != TYPE_BOOL) {
          fprintf(stderr, "logical not requires bool\n");
          exit(1);
        }
        return TYPE_BOOL;
      }
      if (expr->unary.op == UN_BIT_NOT) return operand;
      if (!type_is_signed(operand) && !type_is_float(operand)) {
        fprintf(stderr, "unary negation requires integer of signed type\n");
        exit(1);
      }
      return operand;
    }

    case AST_IDENT: {
      struct Local* local = locals_find(cg, expr->name);
      if (!local) {
        fprintf(stderr, "unknown identifier: %s\n", expr->name);
        exit(1);
      }
      if (local->array_length) {
        fprintf(stderr, "array cannot be used as a value: %s\n", expr->name);
        exit(1);
      }
      return local->type;
    }

    case AST_FIELD:
    case AST_INDEX:
      return codegen_place_type(cg, expr).type;

    case AST_CALL: {
      if (!expr->call.indirect && strcmp(expr->call.callee, "print") == 0) {
        fprintf(stderr, "print cannot be used as an expression\n");
        exit(1);
      }

      return expr->call.signature->function.return_type;
    }

    case AST_BINARY: {
      if (expr->binary.matrix_product_name)
        return structs_find(cg, expr->binary.matrix_product_name)->definition->fields[0].type;
      if (codegen_is_pointer_difference(cg, expr)) return TYPE_ISIZE;
      if (codegen_is_pointer_comparison(cg, expr)) return TYPE_BOOL;
      enum TypeKind left = infer_expr_type(cg, expr->binary.left);
      enum TypeKind right = infer_expr_type(cg, expr->binary.right);
      if (type_is_vector(left) || type_is_vector(right)) {
        enum TypeKind vector = type_is_vector(left) ? left : right;
        return is_comparison(expr->binary.op) && !type_is_mask(vector)
          ? type_mask(type_vector_lanes(vector)) : vector;
      }

      if (expr->binary.op == BIN_LOGICAL_AND ||
          expr->binary.op == BIN_LOGICAL_OR) {
        if (left != TYPE_BOOL || right != TYPE_BOOL) {
          fprintf(stderr, "logical operators require bool\n");
          exit(1);
        }
        return TYPE_BOOL;
      }

      if (binary_is_shift(expr->binary.op)) return left;
      if (binary_is_bitwise(expr->binary.op))
        return integer_common_operand_type(expr->binary.left, left, expr->binary.right, right);
      if (is_comparison(expr->binary.op)) {
        if (expr->binary.op == BIN_EQUAL || expr->binary.op == BIN_NOT_EQUAL) {
          if ((left == TYPE_BOOL && right == TYPE_BOOL) ||
              (left == TYPE_CHAR && right == TYPE_CHAR) ||
              ((type_is_enum(left) || type_is_distinct(left)) && left == right) ||
              (type_is_numeric(left) && type_is_numeric(right)))
            return TYPE_BOOL;

          fprintf(stderr, "incompatible types in equality comparison\n");
          exit(1);
        }

        if (type_is_numeric(left) && type_is_numeric(right))
          return TYPE_BOOL;

        fprintf(stderr, "ordered comparison requires integers\n");
        exit(1);
      }

      if (!type_is_numeric(left) || !type_is_numeric(right)) {
        fprintf(stderr, "arithmetic requires integers\n");
        exit(1);
      }
      if (expr->binary.op == BIN_MOD &&
          (!is_integer_type(left) || !is_integer_type(right))) {
        fprintf(stderr, "remainder requires integer operands\n");
        exit(1);
      }

      enum TypeKind common = numeric_common_operand_type(
        expr->binary.left, left, expr->binary.right, right);
      if (common == TYPE_INVALID) {
        fprintf(stderr, "no safe common integer type\n");
        exit(1);
      }
      return common;
    }

    default:
      fprintf(stderr, "cannot infer expression type: %d\n", expr->kind);
      exit(1);
  }
}

// Guard against division by zero, and against signed MIN / -1 overflow.
// Unsigned division has no signed-overflow case and uses udiv/urem.
internal LLVMValueRef codegen_divrem(struct Codegen* cg, LLVMValueRef left,
                                     LLVMValueRef right, enum TypeKind type,
                                     b8 remainder) {
  LLVMTypeRef llvm_type = codegen_type(cg, type);
  LLVMValueRef zero = LLVMConstInt(llvm_type, 0, false);
  LLVMValueRef by_zero = LLVMBuildICmp(cg->builder, LLVMIntEQ,
    right, zero, "div.is_zero");
  LLVMValueRef invalid = by_zero;

  if (type_is_signed(type)) {
    u64 min_bits = 1ULL << (type_width(type) - 1);
    LLVMValueRef minimum = LLVMConstInt(llvm_type, min_bits, false);
    LLVMValueRef negative_one = LLVMConstAllOnes(llvm_type);
    LLVMValueRef min_value = LLVMBuildICmp(cg->builder, LLVMIntEQ,
      left, minimum, "div.is_min");
    LLVMValueRef by_negative_one = LLVMBuildICmp(cg->builder, LLVMIntEQ,
      right, negative_one, "div.is_negative_one");
    LLVMValueRef overflow = LLVMBuildAnd(cg->builder, min_value,
      by_negative_one, "div.overflow");
    invalid = LLVMBuildOr(cg->builder, by_zero, overflow, "div.invalid");
  }

  LLVMValueRef reason = LLVMBuildSelect(cg->builder, by_zero,
    LLVMConstInt(cg->i32, 1, false), LLVMConstInt(cg->i32, 2, false),
    "div.error_reason");
  LLVMBasicBlockRef current = LLVMGetInsertBlock(cg->builder);
  LLVMValueRef function = LLVMGetBasicBlockParent(current);
  LLVMBasicBlockRef fail_block = LLVMAppendBasicBlockInContext(cg->context,
    function, "div.fail");
  LLVMBasicBlockRef safe_block = LLVMAppendBasicBlockInContext(cg->context,
    function, "div.safe");

  LLVMBuildCondBr(cg->builder, invalid, fail_block, safe_block);
  LLVMPositionBuilderAtEnd(cg->builder, fail_block);
  LLVMValueRef args[] = {reason};
  LLVMBuildCall2(cg->builder, cg->arithmetic_error_type,
    cg->arithmetic_error_fn, args, 1, "");
  LLVMBuildUnreachable(cg->builder);

  LLVMPositionBuilderAtEnd(cg->builder, safe_block);
  if (type_is_unsigned(type))
    return remainder ? LLVMBuildURem(cg->builder, left, right, "remtmp")
                     : LLVMBuildUDiv(cg->builder, left, right, "divtmp");
  return remainder ? LLVMBuildSRem(cg->builder, left, right, "remtmp")
                   : LLVMBuildSDiv(cg->builder, left, right, "divtmp");
}

internal LLVMValueRef codegen_call(struct Codegen* cg, struct Ast* call);
internal LLVMValueRef codegen_struct_expr(struct Codegen* cg, struct Ast* expr,
                                          const char* struct_name);
internal LLVMValueRef codegen_expr(struct Codegen* cg, struct Ast* expr,
                                   enum TypeKind expected);

// Dynamic bounds checks are shared by reads and writes. An unsigned
// comparison also rejects negative signed indices after sign extension.
internal LLVMValueRef codegen_integer_offset(struct Codegen* cg, struct Ast* expr) {
  enum TypeKind type = infer_expr_type(cg, expr);
  LLVMValueRef offset = codegen_expr(cg, expr, type);
  if (type_width(type) < 64)
    offset = type_is_signed(type)
      ? LLVMBuildSExt(cg->builder, offset, cg->i64, "index.signed")
      : LLVMBuildZExt(cg->builder, offset, cg->i64, "index.unsigned");
  return offset;
}

internal LLVMValueRef codegen_pointer_expr(struct Codegen* cg, struct Ast* expr);

// Array operands decay only in explicit pointer/address casts.
internal b8 codegen_cast_source_pointer(struct Codegen* cg, struct Ast* expr) {
  if (expr->kind == AST_IDENT || expr->kind == AST_FIELD || expr->kind == AST_INDEX)
    return codegen_place_type(cg, expr).array_length != 0;
  return codegen_pointer_candidate(cg, expr);
}

// Scalar and lane-wise casts share signedness, width and range rules.
internal LLVMValueRef codegen_numeric_cast(struct Codegen* cg, LLVMValueRef value,
    enum TypeKind from, enum TypeKind to, unsigned lanes) {
  if (from == to) return value;
  LLVMTypeRef target = codegen_type(cg, lanes ? type_vector(to, lanes) : to);
  if (type_is_integer(from) && type_is_integer(to)) {
    if (type_width(from) == type_width(to)) return value;
    if (type_width(from) > type_width(to))
      return LLVMBuildTrunc(cg->builder, value, target, "cast.truncate");
    return type_is_signed(from)
      ? LLVMBuildSExt(cg->builder, value, target, "cast.signed")
      : LLVMBuildZExt(cg->builder, value, target, "cast.unsigned");
  }
  if (type_is_float(from) && type_is_float(to))
    return from == TYPE_R32
      ? LLVMBuildFPExt(cg->builder, value, target, "cast.extend")
      : LLVMBuildFPTrunc(cg->builder, value, target, "cast.round");
  if (type_is_integer(from))
    return type_is_signed(from)
      ? LLVMBuildSIToFP(cg->builder, value, target, "cast.signed.float")
      : LLVMBuildUIToFP(cg->builder, value, target, "cast.unsigned.float");

  // Guard the conversion before LLVM's fptosi/fptoui can produce poison.
  // Compare in double precision so small integer boundaries are exact.
  LLVMTypeRef real = codegen_type(cg, TYPE_R64);
  if (lanes) real = LLVMVectorType(real, lanes);
  LLVMValueRef wide = from == TYPE_R32
    ? LLVMBuildFPExt(cg->builder, value, real, "cast.check.extend") : value;
  double power = (double)(1ULL << (type_width(to) - 1));
  double minimum = type_is_signed(to) ? -power : 0.0;
  double maximum_exclusive = type_is_signed(to) ? power : power * 2.0;
  double lower_exclusive = minimum - 1.0;
  LLVMValueRef lower = LLVMConstReal(codegen_type(cg, TYPE_R64), lower_exclusive);
  LLVMValueRef upper = LLVMConstReal(codegen_type(cg, TYPE_R64), maximum_exclusive);
  if (lanes) {
    LLVMValueRef lower_lanes[64], upper_lanes[64];
    for (unsigned i = 0; i < lanes; i++) {
      lower_lanes[i] = lower;
      upper_lanes[i] = upper;
    }
    lower = LLVMConstVector(lower_lanes, lanes);
    upper = LLVMConstVector(upper_lanes, lanes);
  }
  LLVMValueRef low = LLVMBuildFCmp(cg->builder,
    lower_exclusive == minimum ? LLVMRealOGE : LLVMRealOGT,
    wide, lower, "cast.lower");
  LLVMValueRef high = LLVMBuildFCmp(cg->builder, LLVMRealOLT,
    wide, upper, "cast.upper");
  LLVMValueRef valid = LLVMBuildAnd(cg->builder, low, high, "cast.valid");
  if (lanes) {
    LLVMValueRef all = LLVMConstInt(LLVMInt1TypeInContext(cg->context), 1, false);
    for (unsigned i = 0; i < lanes; i++) {
      LLVMValueRef lane = LLVMBuildExtractElement(cg->builder, valid,
        LLVMConstInt(cg->i32, i, false), "cast.valid.lane");
      all = LLVMBuildAnd(cg->builder, all, lane, "cast.valid.all");
    }
    valid = all;
  }
  LLVMValueRef fn = LLVMGetBasicBlockParent(LLVMGetInsertBlock(cg->builder));
  LLVMBasicBlockRef safe = LLVMAppendBasicBlockInContext(cg->context, fn, "cast.safe");
  LLVMBasicBlockRef fail = LLVMAppendBasicBlockInContext(cg->context, fn, "cast.fail");
  LLVMBuildCondBr(cg->builder, valid, safe, fail);
  LLVMPositionBuilderAtEnd(cg->builder, fail);
  LLVMValueRef reason = LLVMConstInt(cg->i32, 3, false);
  LLVMBuildCall2(cg->builder, cg->arithmetic_error_type, cg->arithmetic_error_fn, &reason, 1, "");
  LLVMBuildUnreachable(cg->builder);
  LLVMPositionBuilderAtEnd(cg->builder, safe);
  return type_is_signed(to)
    ? LLVMBuildFPToSI(cg->builder, value, target, "cast.float.signed")
    : LLVMBuildFPToUI(cg->builder, value, target, "cast.float.unsigned");
}

internal LLVMValueRef codegen_cast(struct Codegen* cg, struct Ast* expr) {
  struct Ast* operand = expr->type_expr.operand;
  enum TypeKind to = expr->type_expr.type;
  if (expr->type_expr.reinterpret_bits) {
    enum TypeKind from = infer_expr_type(cg, operand);
    LLVMValueRef value = codegen_expr(cg, operand, from);
    return LLVMBuildBitCast(cg->builder, value, codegen_type(cg, to), "bitcast");
  }
  if (codegen_cast_source_pointer(cg, operand)) {
    LLVMValueRef value = codegen_pointer_expr(cg, operand);
    // LLVM opaque pointers already have the same representation.
    if (expr->type_expr.shape) return value;
    return LLVMBuildPtrToInt(cg->builder, value, codegen_type(cg, to), "cast.address");
  }
  enum TypeKind from = infer_expr_type(cg, operand);
  LLVMValueRef value = codegen_expr(cg, operand, from);
  if (expr->type_expr.shape)
    return LLVMBuildIntToPtr(cg->builder, value,
      LLVMPointerTypeInContext(cg->context, 0), "cast.pointer");
  from = type_representation(from);
  to = type_representation(to);
  if (type_is_mask(to)) return value;
  if (type_is_vector(to)) {
    unsigned lanes = type_vector_lanes(to);
    enum TypeKind element = type_vector_element(to);
    if (type_is_vector(from))
      return codegen_numeric_cast(cg, value, type_vector_element(from), element, lanes);
    value = codegen_numeric_cast(cg, value, from, element, 0);
    LLVMValueRef seed = LLVMBuildInsertElement(cg->builder,
      LLVMGetUndef(codegen_type(cg, to)), value, LLVMConstInt(cg->i32, 0, false), "broadcast.seed");
    LLVMValueRef mask = LLVMConstNull(LLVMVectorType(cg->i32, lanes));
    return LLVMBuildShuffleVector(cg->builder, seed, LLVMGetUndef(codegen_type(cg, to)), mask, "broadcast");
  }
  return codegen_numeric_cast(cg, value, from, to, 0);
}

internal LLVMValueRef codegen_pointer_expr(struct Codegen* cg, struct Ast* expr) {
  if (expr->kind == AST_CAST) return codegen_cast(cg, expr);
  if (expr->kind == AST_CALL) return codegen_call(cg, expr);
  if (expr->kind == AST_NULL)
    return LLVMConstNull(LLVMPointerTypeInContext(cg->context, 0));
  if (expr->kind == AST_UNARY && expr->unary.op == UN_ADDRESS_OF)
    return codegen_place_address(cg, expr->unary.operand);
  if (expr->kind == AST_BINARY) {
    struct PlaceType type = codegen_pointer_type(cg, expr->binary.left);
    LLVMValueRef base = codegen_pointer_expr(cg, expr->binary.left);
    LLVMValueRef offset = codegen_integer_offset(cg, expr->binary.right);
    if (expr->binary.op == BIN_SUB)
      offset = LLVMBuildNeg(cg->builder, offset, "pointer.negate");
    return LLVMBuildGEP2(cg->builder, codegen_pointer_element(cg, type.type, type.struct_name, type.array_length), base, &offset, 1, "pointer.offset");
  }
  if (expr->kind == AST_IDENT)
    return codegen_array_base(cg, locals_find(cg, expr->name));
  if ((expr->kind == AST_FIELD || expr->kind == AST_INDEX) && codegen_place_type(cg, expr).array_length > 0)
    return codegen_place_address(cg, expr);
  return LLVMBuildLoad2(cg->builder, LLVMPointerTypeInContext(cg->context, 0),
    codegen_place_address(cg, expr), "pointer.field");
}

internal void codegen_index_guard_value(struct Codegen* cg, LLVMValueRef index, LLVMValueRef bound) {
  LLVMValueRef invalid = LLVMBuildICmp(cg->builder, LLVMIntUGE, index,
    bound, "array.out_of_bounds");
  LLVMValueRef fn = LLVMGetBasicBlockParent(LLVMGetInsertBlock(cg->builder));
  LLVMBasicBlockRef fail = LLVMAppendBasicBlockInContext(cg->context, fn, "array.fail");
  LLVMBasicBlockRef safe = LLVMAppendBasicBlockInContext(cg->context, fn, "array.safe");
  LLVMBuildCondBr(cg->builder, invalid, fail, safe);
  LLVMPositionBuilderAtEnd(cg->builder, fail);
  LLVMValueRef args[2] = {index, bound};
  LLVMBuildCall2(cg->builder, cg->bounds_error_type, cg->bounds_error_fn, args, 2, "");
  LLVMBuildUnreachable(cg->builder);
  LLVMPositionBuilderAtEnd(cg->builder, safe);
}

internal void codegen_index_guard(struct Codegen* cg, LLVMValueRef index, u64 length) {
  codegen_index_guard_value(cg, index, LLVMConstInt(cg->i64, length, false));
}

// Select the physical block and lane after the caller checks logical bounds.
internal LLVMValueRef codegen_aosoa_block(struct Codegen* cg,
    struct CodegenStruct* wrapper, struct CodegenStruct* block,
    LLVMValueRef base, LLVMValueRef index, LLVMValueRef* lane) {
  struct StructField* first = &block->definition->fields[0];
  while (first->type == TYPE_STRUCT) {
    struct CodegenStruct* group = structs_find(cg, first->struct_name);
    first = &group->definition->fields[0];
  }
  u64 width = (u64)first->array_length;
  unsigned shift = 0;
  for (u64 n = width; n > 1; n >>= 1) shift++;
  LLVMValueRef block_index = LLVMBuildLShr(cg->builder, index,
    LLVMConstInt(cg->i64, shift, false), "aosoa.block.index");
  *lane = LLVMBuildAnd(cg->builder, index,
    LLVMConstInt(cg->i64, width - 1, false), "aosoa.lane");
  LLVMValueRef blocks = LLVMBuildStructGEP2(cg->builder, wrapper->llvm_type, base, 0, "aosoa.blocks");
  return LLVMBuildGEP2(cg->builder, block->llvm_type, blocks, &block_index, 1, "aosoa.block");
}

// Runtime SoA layout is the ABI-aligned sequence of equally long columns.
// Unsigned arithmetic may wrap on invalid inputs; the sticky validity bit
// prevents using any invalid result for binding or addressing.
internal u64 codegen_soa_view_alignment(struct Codegen* cg, struct CodegenStruct* record) {
  u64 alignment = 1;
  for (int i = 0; i < record->definition->field_count; i++) {
    u64 a = LLVMABIAlignmentOfType(cg->target_data, codegen_type(cg, record->definition->fields[i].type));
    if (a > alignment) alignment = a;
  }
  return alignment;
}
internal u64 codegen_split_view_alignment(struct Codegen* cg, struct CodegenStruct* view,
    struct CodegenStruct* record) {
  if (struct_is_component_view(view->definition)) {
    struct CodegenStruct* block = structs_find(cg, view->definition->view_block_tag);
    return LLVMABIAlignmentOfType(cg->target_data, block->llvm_type);
  }
  return codegen_soa_view_alignment(cg, record);
}
internal LLVMValueRef codegen_soa_view_size(struct Codegen* cg, struct CodegenStruct* record,
    LLVMValueRef extent, int selected, LLVMValueRef* column, LLVMValueRef* valid) {
  LLVMTypeRef t = LLVMTypeOf(extent);
  LLVMValueRef cap = LLVMConstInt(t, PTRDIFF_MAX, false);
  LLVMValueRef bytes = LLVMConstNull(t);
  *valid = LLVMConstInt(cg->i1, 1, false);
  u64 max_align = codegen_soa_view_alignment(cg, record);
  for (int i = 0; i < record->definition->field_count; i++) {
    LLVMTypeRef element = codegen_type(cg, record->definition->fields[i].type);
    u64 a = LLVMABIAlignmentOfType(cg->target_data, element);
    u64 stride = LLVMABISizeOfType(cg->target_data, element);
    bytes = LLVMBuildAnd(cg->builder, LLVMBuildAdd(cg->builder, bytes, LLVMConstInt(t, a-1, false), "soa.align.add"),
      LLVMConstInt(t, ~(a-1), false), "soa.column.start");
    // A negative selection with a nonnull output requests every offset.
    if (column) {
      if (selected < 0) column[i] = bytes;
      else if (i == selected) *column = bytes;
    }
    LLVMValueRef fits = LLVMBuildICmp(cg->builder, LLVMIntULE, extent,
      LLVMConstInt(t, stride ? (u64)PTRDIFF_MAX / stride : 0, false), "soa.extent.fits");
    *valid = LLVMBuildAnd(cg->builder, *valid, fits, "soa.extent.valid");
    *valid = LLVMBuildAnd(cg->builder, *valid, LLVMBuildICmp(cg->builder, LLVMIntULE, bytes, cap, "soa.start.fits"), "soa.start.valid");
    LLVMValueRef size = LLVMBuildMul(cg->builder, extent, LLVMConstInt(t, stride, false), "soa.column.bytes");
    LLVMValueRef remaining = LLVMBuildSub(cg->builder, cap, bytes, "soa.remaining");
    *valid = LLVMBuildAnd(cg->builder, *valid, LLVMBuildICmp(cg->builder, LLVMIntULE, size, remaining, "soa.column.fits"), "soa.column.valid");
    bytes = LLVMBuildAdd(cg->builder, bytes, size, "soa.column.end");
  }
  bytes = LLVMBuildAnd(cg->builder, LLVMBuildAdd(cg->builder, bytes, LLVMConstInt(t, max_align-1, false), "soa.tail.add"),
    LLVMConstInt(t, ~(max_align-1), false), "soa.layout.bytes");
  *valid = LLVMBuildAnd(cg->builder, *valid, LLVMBuildICmp(cg->builder, LLVMIntULE, bytes, cap, "soa.layout.fits"), "soa.layout.valid");
  return bytes;
}

// AoSoA consists of full-width, ABI-aligned SoA blocks. Compute rounded
// block count without an overflowing add and check total byte size.
internal LLVMValueRef codegen_split_view_size(struct Codegen* cg, struct CodegenStruct* view,
    struct CodegenStruct* record, LLVMValueRef extent, int selected, LLVMValueRef* columns,
    LLVMValueRef* valid, LLVMValueRef* block_stride) {
  unsigned width = view->definition->view_block_width;
  if (!width) return codegen_soa_view_size(cg, record, extent, selected, columns, valid);
  LLVMTypeRef t = LLVMTypeOf(extent);
  LLVMValueRef w = LLVMConstInt(t, width, false);
  LLVMValueRef stride;
  if (struct_is_component_view(view->definition)) {
    // Component views use exactly the same block ABI as
    // fixed-size component storage; original vector stride is irrelevant.
    struct CodegenStruct* block = structs_find(cg, view->definition->view_block_tag);
    u64 bytes = LLVMABISizeOfType(cg->target_data, block->llvm_type);
    stride = LLVMConstInt(t, bytes, false);
    *valid = LLVMConstInt(cg->i1, bytes && bytes <= (u64)PTRDIFF_MAX, false);
  } else stride = codegen_soa_view_size(cg, record, w, selected, columns, valid);
  if (block_stride) *block_stride = stride;
  LLVMValueRef blocks = LLVMBuildUDiv(cg->builder, extent, w, "aosoa.view.blocks");
  LLVMValueRef remainder = LLVMBuildAnd(cg->builder, extent, LLVMConstInt(t, width - 1, false), "aosoa.view.remainder");
  LLVMValueRef partial = LLVMBuildICmp(cg->builder, LLVMIntNE, remainder, LLVMConstNull(t), "aosoa.view.partial");
  blocks = LLVMBuildAdd(cg->builder, blocks, LLVMBuildZExt(cg->builder, partial, t, "aosoa.view.partial.count"), "aosoa.view.rounded.blocks");
  // The stride is a constant for a given target and view type. Avoid a
  // division by zero even for an invalid target layout.
  LLVMValueRef nonzero = LLVMBuildICmp(cg->builder, LLVMIntNE, stride, LLVMConstNull(t), "aosoa.view.stride.nonzero");
  LLVMValueRef divisor = LLVMBuildSelect(cg->builder, nonzero, stride, LLVMConstInt(t, 1, false), "aosoa.view.divisor");
  LLVMValueRef max_blocks = LLVMBuildUDiv(cg->builder, LLVMConstInt(t, PTRDIFF_MAX, false), divisor, "aosoa.view.max.blocks");
  *valid = LLVMBuildAnd(cg->builder, *valid, nonzero, "aosoa.view.stride.valid");
  *valid = LLVMBuildAnd(cg->builder, *valid, LLVMBuildICmp(cg->builder, LLVMIntULE, blocks, max_blocks, "aosoa.view.blocks.fit"), "aosoa.view.size.valid");
  return LLVMBuildMul(cg->builder, blocks, stride, "aosoa.view.bytes");
}

// Snapshot the descriptor after evaluating the index, and validate it once.
// Offsets and addresses remain based on this snapshot even if a later RHS
// call changes an alias of the descriptor. No backing memory is touched here.
internal LLVMValueRef codegen_soa_view_select(struct Codegen* cg, struct CodegenStruct* view,
    struct Ast* root, struct Ast* offset, int selected, LLVMValueRef* columns,
    LLVMValueRef* checked_index, b8 physical) {
  struct CodegenStruct* record = structs_find(cg, split_view_record_tag(view->definition));
  LLVMValueRef descriptor = codegen_place_address(cg, root);
  LLVMTypeRef t = codegen_type(cg, TYPE_USIZE);
  LLVMValueRef index = codegen_integer_offset(cg, offset);
  LLVMValueRef data = LLVMBuildLoad2(cg->builder, LLVMPointerTypeInContext(cg->context, 0),
    LLVMBuildStructGEP2(cg->builder, view->llvm_type, descriptor, 0, "soa.view.data.slot"), "soa.view.data");
  LLVMValueRef length = LLVMBuildLoad2(cg->builder, t,
    LLVMBuildStructGEP2(cg->builder, view->llvm_type, descriptor, 1, "soa.view.length.slot"), "soa.view.length");
  LLVMValueRef extent = LLVMBuildLoad2(cg->builder, t,
    LLVMBuildStructGEP2(cg->builder, view->llvm_type, descriptor, 2, "soa.view.extent.slot"), "soa.view.extent");
  LLVMValueRef valid, block_stride = NULL;
  LLVMValueRef bytes = codegen_split_view_size(cg, view, record, extent, selected, columns, &valid, &block_stride);
  LLVMValueRef zero = LLVMConstNull(t);
  LLVMValueRef address = LLVMBuildPtrToInt(cg->builder, data, t, "soa.view.address");
  u64 alignment = codegen_split_view_alignment(cg, view, record);
  valid = LLVMBuildAnd(cg->builder, valid, LLVMBuildICmp(cg->builder, LLVMIntNE, address, zero, "soa.view.nonnull"), "soa.view.pointer.valid");
  valid = LLVMBuildAnd(cg->builder, valid, LLVMBuildICmp(cg->builder, LLVMIntEQ,
    LLVMBuildAnd(cg->builder, address, LLVMConstInt(t, alignment-1, false), "soa.view.alignment.bits"), zero, "soa.view.aligned"), "soa.view.alignment.valid");
  valid = LLVMBuildAnd(cg->builder, valid, LLVMBuildICmp(cg->builder, LLVMIntULE, length, extent, "soa.view.length.fits"), "soa.view.length.valid");
  LLVMValueRef remaining = LLVMBuildSub(cg->builder, LLVMConstInt(t, UINTPTR_MAX, false), address, "soa.view.remaining");
  valid = LLVMBuildAnd(cg->builder, valid, LLVMBuildICmp(cg->builder, LLVMIntULE, bytes, remaining, "soa.view.range.fits"), "soa.view.range.valid");
  // Physical access exposes full blocks intersecting the accessible length,
  // including unused lanes of the last block, but never later blocks.
  LLVMValueRef accessible = length;
  if (physical) {
    unsigned width = view->definition->view_block_width;
    LLVMValueRef w = LLVMConstInt(t, width, false);
    LLVMValueRef full = LLVMBuildUDiv(cg->builder, length, w, "aosoa.view.accessible.full");
    LLVMValueRef rem = LLVMBuildAnd(cg->builder, length, LLVMConstInt(t, width-1, false), "aosoa.view.accessible.rem");
    LLVMValueRef partial = LLVMBuildICmp(cg->builder, LLVMIntNE, rem, zero, "aosoa.view.accessible.partial");
    accessible = LLVMBuildAdd(cg->builder, full, LLVMBuildZExt(cg->builder, partial, t, "aosoa.view.accessible.extra"), "aosoa.view.accessible.blocks");
  }
  LLVMValueRef bound = LLVMBuildSelect(cg->builder, valid, accessible, zero, "soa.view.bound");
  if (type_width(TYPE_USIZE) < 64) bound = LLVMBuildZExt(cg->builder, bound, cg->i64, "soa.view.bound.wide");
  codegen_index_guard_value(cg, index, bound);
  if (block_stride) {
    unsigned width = view->definition->view_block_width;
    LLVMTypeRef it = LLVMTypeOf(index);
    LLVMValueRef block = physical ? index : LLVMBuildUDiv(cg->builder, index, LLVMConstInt(it, width, false), "aosoa.view.block");
    if (LLVMTypeOf(block) != t) block = LLVMBuildTrunc(cg->builder, block, t, "aosoa.view.block.native");
    LLVMValueRef offset_bytes = LLVMBuildMul(cg->builder, block, block_stride, "aosoa.view.block.offset");
    data = LLVMBuildGEP2(cg->builder, codegen_type(cg, TYPE_U8), data, &offset_bytes, 1, "aosoa.view.block.address");
    if (!physical) index = LLVMBuildAnd(cg->builder, index, LLVMConstInt(it, width - 1, false), "aosoa.view.lane");
  }
  *checked_index = index;
  return data;
}

internal LLVMValueRef codegen_soa_view_element(struct Codegen* cg, enum TypeKind type,
    LLVMValueRef data, LLVMValueRef column, LLVMValueRef index) {
  LLVMValueRef base = LLVMBuildGEP2(cg->builder, codegen_type(cg, TYPE_U8), data, &column, 1, "soa.view.column");
  return LLVMBuildGEP2(cg->builder, codegen_type(cg, type), base, &index, 1, "soa.view.element");
}

internal LLVMValueRef codegen_soa_view_index(struct Codegen* cg, struct CodegenStruct* view,
    struct Ast* root, struct Ast* member, struct Ast* offset) {
  if (struct_is_component_view(view->definition)) {
    // Validate the descriptor and select a single block/lane once, then
    // follow the physical field path. No contiguous logical column exists.
    LLVMValueRef lane;
    LLVMValueRef column = codegen_soa_view_select(cg, view, root, offset, -1, NULL, &lane, FALSE);
    struct CodegenStruct* group = structs_find(cg, view->definition->view_block_tag);
    struct Ast* path[AOSOA_COLUMN_PATH_MAX];
    unsigned count = ast_aosoa_column_path(member, path);
    struct StructField* field = NULL;
    for (unsigned n = count; n > 0; n--) {
      unsigned ordinal = path[n - 1]->field.ordinal - 1;
      column = LLVMBuildStructGEP2(cg->builder, group->llvm_type, column, ordinal, "component.view.column");
      field = &group->definition->fields[ordinal];
      if (n > 1) group = structs_find(cg, field->struct_name);
    }
    return LLVMBuildGEP2(cg->builder, codegen_type(cg, field->type), column, &lane, 1, "component.view.element");
  }
  struct CodegenStruct* record = structs_find(cg, split_view_record_tag(view->definition));
  int selected = (int)member->field.ordinal - 1;
  LLVMValueRef column, index;
  LLVMValueRef data = codegen_soa_view_select(cg, view, root, offset, selected, &column, &index, FALSE);
  return codegen_soa_view_element(cg, record->definition->fields[selected].type, data, column, index);
}

internal LLVMValueRef codegen_index_address(struct Codegen* cg,
    struct Ast* base_expr, struct Ast* offset) {
  if (ast_is_aosoa_column(base_expr)) {
    if (base_expr->field.split_vector) { fprintf(stderr, "split vector has no contiguous address\n"); exit(1); }
    struct Ast* root = ast_aosoa_column_owner(base_expr);
    struct PlaceType owner = codegen_place_type(cg, root);
    struct CodegenStruct* wrapper = structs_find(cg, owner.struct_name);
    if (struct_is_split_view(wrapper->definition))
      return codegen_soa_view_index(cg, wrapper, root, base_expr, offset);
    struct CodegenStruct* block = structs_find(cg, wrapper->definition->fields[0].struct_name);
    LLVMValueRef base = codegen_place_address(cg, root);
    LLVMValueRef index = codegen_integer_offset(cg, offset);
    codegen_index_guard(cg, index, (u64)wrapper->definition->aosoa_count);
    LLVMValueRef lane;
    LLVMValueRef selected = codegen_aosoa_block(cg, wrapper, block, base, index, &lane);
    struct Ast* path[AOSOA_COLUMN_PATH_MAX];
    unsigned count = ast_aosoa_column_path(base_expr, path);
    struct CodegenStruct* group = block;
    struct StructField* field = NULL;
    LLVMValueRef column = selected;
    for (unsigned n = count; n > 0; n--) {
      unsigned ordinal = path[n - 1]->field.ordinal - 1;
      column = LLVMBuildStructGEP2(cg->builder, group->llvm_type, column, ordinal, "aosoa.column");
      field = &group->definition->fields[ordinal];
      if (n > 1) group = structs_find(cg, field->struct_name);
    }
    return LLVMBuildGEP2(cg->builder, codegen_type(cg, field->type), column, &lane, 1, "aosoa.element");
  }
  struct CodegenStruct* blocks = codegen_view_blocks_owner(cg, base_expr);
  if (blocks) {
    LLVMValueRef index;
    return codegen_soa_view_select(cg, blocks, base_expr->field.base, offset,
      -1, NULL, &index, TRUE);
  }
  struct PlaceType place = codegen_pointer_type(cg, base_expr);
  struct CodegenStruct* view = !place.array_length && place.type == TYPE_STRUCT
    ? structs_find(cg, place.struct_name) : NULL;
  if (view && struct_is_native_view(view->definition)) {
    LLVMValueRef descriptor = codegen_place_address(cg, base_expr);
    LLVMValueRef data_slot = LLVMBuildStructGEP2(cg->builder, view->llvm_type, descriptor, 0, "view.data.slot");
    LLVMValueRef length_slot = LLVMBuildStructGEP2(cg->builder, view->llvm_type, descriptor, 1, "view.length.slot");
    LLVMTypeRef pointer_type = LLVMPointerTypeInContext(cg->context, 0);
    LLVMValueRef data = LLVMBuildLoad2(cg->builder, pointer_type, data_slot, "view.data");
    LLVMValueRef length = LLVMBuildLoad2(cg->builder, codegen_type(cg, TYPE_USIZE), length_slot, "view.length");
    if (type_width(TYPE_USIZE) < 64) length = LLVMBuildZExt(cg->builder, length, cg->i64, "view.length.wide");
    LLVMValueRef index = codegen_integer_offset(cg, offset);
    struct StructField* field = &view->definition->fields[0];
    LLVMTypeRef element = codegen_declared_type(cg, field->type, field->struct_name, TRUE);
    u64 stride = LLVMABISizeOfType(cg->target_data, element);
    u64 alignment = LLVMABIAlignmentOfType(cg->target_data, element);
    // Reject malformed descriptor extents, null and misaligned data before
    // generating an element address. Mapping lifetime is the user's duty.
    LLVMValueRef address = LLVMBuildPtrToInt(cg->builder, data, cg->i64, "view.address");
    LLVMValueRef zero = LLVMConstInt(cg->i64, 0, false);
    LLVMValueRef valid = LLVMBuildICmp(cg->builder, LLVMIntNE, address, zero, "view.nonnull");
    LLVMValueRef aligned = LLVMBuildICmp(cg->builder, LLVMIntEQ,
      LLVMBuildAnd(cg->builder, address, LLVMConstInt(cg->i64, alignment - 1, false), "view.alignment.bits"), zero, "view.aligned");
    valid = LLVMBuildAnd(cg->builder, valid, aligned, "view.pointer.valid");
    LLVMValueRef fits = LLVMBuildICmp(cg->builder, LLVMIntULE, length,
      LLVMConstInt(cg->i64, (u64)PTRDIFF_MAX / (stride ? stride : 1), false), "view.extent.fits");
    valid = LLVMBuildAnd(cg->builder, valid, fits, "view.extent.valid");
    LLVMValueRef bytes = LLVMBuildMul(cg->builder, length, LLVMConstInt(cg->i64, stride, false), "view.bytes");
    LLVMValueRef remaining = LLVMBuildSub(cg->builder, LLVMConstInt(cg->i64, UINTPTR_MAX, false), address, "view.address.remaining");
    LLVMValueRef range = LLVMBuildICmp(cg->builder, LLVMIntULE, bytes, remaining, "view.range.fits");
    valid = LLVMBuildAnd(cg->builder, valid, range, "view.valid");
    LLVMValueRef bound = LLVMBuildSelect(cg->builder, valid, length, zero, "view.checked.length");
    codegen_index_guard_value(cg, index, bound);
    return LLVMBuildGEP2(cg->builder, element, data, &index, 1, "view.element");
  }
  b8 vector_lane = !place.array_length && type_is_vector(place.type);
  struct CodegenStruct* matrix = codegen_matrix_place(cg, place);
  LLVMValueRef base = (vector_lane || matrix) ? codegen_place_address(cg, base_expr) : codegen_pointer_expr(cg, base_expr);
  LLVMValueRef index = codegen_integer_offset(cg, offset);
  if (matrix) {
    codegen_index_guard(cg, index, (u64)matrix->definition->field_count);
    // Homogeneous native SIMD fields have identical alignment and stride,
    // including three-lane padding. GEP by column allocation size, not by
    // scalar lane count. The struct's first field starts at offset zero.
    LLVMValueRef first = LLVMBuildStructGEP2(cg->builder, matrix->llvm_type, base, 0, "matrix.first");
    return LLVMBuildGEP2(cg->builder, codegen_type(cg, matrix->definition->fields[0].type),
      first, &index, 1, "matrix.column.address");
  }
  if (vector_lane) place.array_length = (i64)type_vector_lanes(place.type);
  if (place.array_length > 0) codegen_index_guard(cg, index, (u64)shape_array_count(place.array_length));
  if (vector_lane)
    return LLVMBuildGEP2(cg->builder, codegen_type(cg, type_is_mask(place.type) ? TYPE_U8 : type_vector_element(place.type)),
      base, &index, 1, "vector.lane");
  LLVMTypeRef element_type = (place.array_length < ARRAY_RAW_POINTER || shape_is_pointer_array(place.array_length))
    ? LLVMPointerTypeInContext(cg->context, 0)
    : codegen_declared_type(cg, place.type, place.struct_name, TRUE);
  if (shape_is_array_pointer(place.array_length))
    element_type = codegen_pointer_element(cg, place.type, place.struct_name, place.array_length);
  else if (shape_is_multi_array(place.array_length))
    element_type = codegen_shaped_array(element_type, shape_deref(place.array_length));
  return LLVMBuildGEP2(cg->builder, element_type, base, &index, 1, "array.element");
}

// Gather/scatter use scalar addresses from one logical block/lane selection.
internal void codegen_split_vector_addresses(struct Codegen* cg, struct Ast* expr, LLVMValueRef addresses[4]) {
  struct Ast* member = expr->index.base;
  struct Ast* root = ast_aosoa_column_owner(member);
  struct PlaceType owner = codegen_place_type(cg, root);
  struct CodegenStruct* wrapper = structs_find(cg, owner.struct_name);
  b8 view = struct_is_component_view(wrapper->definition);
  struct CodegenStruct* block = structs_find(cg, view
    ? wrapper->definition->view_block_tag : wrapper->definition->fields[0].struct_name);
  struct Ast* path[AOSOA_COLUMN_PATH_MAX];
  unsigned count = ast_aosoa_column_path(member, path);
  LLVMValueRef lane, selected;
  if (view) {
    // Snapshot and validate the runtime descriptor once per selection.
    selected = codegen_soa_view_select(cg, wrapper, root, expr->index.offset,
      -1, NULL, &lane, FALSE);
  } else {
    LLVMValueRef base = codegen_place_address(cg, root);
    LLVMValueRef index = codegen_integer_offset(cg, expr->index.offset);
    codegen_index_guard(cg, index, (u64)wrapper->definition->aosoa_count);
    selected = codegen_aosoa_block(cg, wrapper, block, base, index, &lane);
  }
  struct CodegenStruct* components = block;
  LLVMValueRef columns = selected;
  for (unsigned n = count; n > 0; n--) {
    unsigned ordinal = path[n - 1]->field.ordinal - 1;
    columns = LLVMBuildStructGEP2(cg->builder, components->llvm_type, columns, ordinal, "split.columns");
    components = structs_find(cg, components->definition->fields[ordinal].struct_name);
  }
  LLVMTypeRef element = codegen_type(cg, components->definition->fields[0].type);
  for (unsigned i = 0; i < (unsigned)components->definition->field_count; i++) {
    LLVMValueRef column = LLVMBuildStructGEP2(cg->builder, components->llvm_type, columns, i, "split.column");
    addresses[i] = LLVMBuildGEP2(cg->builder, element, column, &lane, 1, "split.element");
  }
}

internal LLVMValueRef codegen_split_vector_gather(struct Codegen* cg, enum TypeKind type, LLVMValueRef addresses[4]) {
  LLVMValueRef value = LLVMGetUndef(codegen_type(cg, type));
  LLVMTypeRef element = codegen_type(cg, type_vector_element(type));
  for (unsigned i = 0; i < type_vector_lanes(type); i++) {
    LLVMValueRef lane = LLVMBuildLoad2(cg->builder, element, addresses[i], "split.load");
    value = LLVMBuildInsertElement(cg->builder, value, lane, LLVMConstInt(cg->i32, i, false), "split.gather");
  }
  return value;
}

internal struct CodegenStruct* codegen_soa_selection(struct Codegen* cg, struct Ast* expr) {
  if (expr->kind != AST_INDEX) return NULL;
  struct Ast* column = expr->index.base;
  if (codegen_view_blocks_owner(cg, column)) return NULL;
  b8 nested = ast_is_aosoa_column(column);
  if (nested && codegen_place_type(cg, expr).type != TYPE_STRUCT) return NULL;
  struct PlaceType base = codegen_pointer_type(cg, nested ? ast_aosoa_column_owner(column) : column);
  if (base.array_length || base.type != TYPE_STRUCT) return NULL;
  struct CodegenStruct* def = structs_find(cg, base.struct_name);
  return def && (struct_is_native_soa(def->definition) || struct_is_native_aosoa(def->definition) ||
    struct_is_component_aosoa(def->definition) || struct_is_split_view(def->definition)) ? def : NULL;
}

// For AoSoA, return the selected block and its lane so the existing SoA
// field gather/scatter loop can operate on it without recomputing the index.
internal LLVMValueRef codegen_soa_index(struct Codegen* cg, struct Ast* expr,
    struct CodegenStruct** storage, LLVMValueRef* base) {
  struct CodegenStruct* def = *storage;
  struct Ast* column = expr->index.base;
  b8 nested = ast_is_aosoa_column(column);
  *base = codegen_place_address(cg, nested ? ast_aosoa_column_owner(column) : column);
  LLVMValueRef index = codegen_integer_offset(cg, expr->index.offset);
  if (struct_is_native_aosoa(def->definition) || struct_is_component_aosoa(def->definition)) {
    codegen_index_guard(cg, index, (u64)def->definition->aosoa_count);
    struct CodegenStruct* block = structs_find(cg, def->definition->fields[0].struct_name);
    LLVMValueRef lane;
    *base = codegen_aosoa_block(cg, def, block, *base, index, &lane);
    *storage = block;
    if (nested) {
      struct Ast* path[AOSOA_COLUMN_PATH_MAX];
      unsigned count = ast_aosoa_column_path(column, path);
      for (unsigned n = count; n > 0; n--) {
        unsigned ordinal = path[n - 1]->field.ordinal - 1;
        *base = LLVMBuildStructGEP2(cg->builder, (*storage)->llvm_type, *base, ordinal, "record.nested");
        *storage = structs_find(cg, (*storage)->definition->fields[ordinal].struct_name);
      }
    }
    return lane;
  }
  codegen_index_guard(cg, index, (u64)def->definition->fields[0].array_length);
  return index;
}

internal LLVMValueRef codegen_soa_element(struct Codegen* cg, struct CodegenStruct* def,
    LLVMValueRef base, LLVMValueRef index, unsigned field) {
  LLVMValueRef column = LLVMBuildStructGEP2(cg->builder, def->llvm_type, base, field, "soa.column");
  return LLVMBuildGEP2(cg->builder, codegen_type(cg, def->definition->fields[field].type),
    column, &index, 1, "soa.element");
}

// Address the scalar arrays of one split vector in an already selected block.
internal void codegen_record_component_addresses(struct Codegen* cg,
    struct CodegenStruct* block, LLVMValueRef base, LLVMValueRef lane,
    unsigned field, LLVMValueRef addresses[4]) {
  struct CodegenStruct* components = structs_find(cg, block->definition->fields[field].struct_name);
  LLVMValueRef columns = LLVMBuildStructGEP2(cg->builder, block->llvm_type, base, field, "record.components");
  LLVMTypeRef element = codegen_type(cg, components->definition->fields[0].type);
  for (unsigned i = 0; i < (unsigned)components->definition->field_count; i++) {
    LLVMValueRef column = LLVMBuildStructGEP2(cg->builder, components->llvm_type, columns, i, "record.component");
    addresses[i] = LLVMBuildGEP2(cg->builder, element, column, &lane, 1, "record.component.element");
  }
}

internal LLVMValueRef codegen_record_gather(struct Codegen* cg,
    struct CodegenStruct* storage, struct CodegenStruct* record,
    LLVMValueRef base, LLVMValueRef index) {
  LLVMValueRef value = LLVMGetUndef(record->llvm_type);
  for (unsigned i = 0; i < (unsigned)storage->definition->field_count; i++) {
    enum TypeKind type = record->definition->fields[i].type;
    LLVMValueRef member;
    if (type == TYPE_STRUCT) {
      struct StructField* field = &record->definition->fields[i];
      struct CodegenStruct* nested = structs_resolve(cg, field->struct_name, field->struct_tagged);
      struct CodegenStruct* group = structs_find(cg, storage->definition->fields[i].struct_name);
      LLVMValueRef column = LLVMBuildStructGEP2(cg->builder, storage->llvm_type, base, i, "record.nested");
      member = codegen_record_gather(cg, group, nested, column, index);
    } else if (storage->definition->fields[i].type == TYPE_STRUCT) {
      LLVMValueRef addresses[4];
      codegen_record_component_addresses(cg, storage, base, index, i, addresses);
      member = codegen_split_vector_gather(cg, type, addresses);
    } else {
      LLVMValueRef address = codegen_soa_element(cg, storage, base, index, i);
      member = LLVMBuildLoad2(cg->builder, codegen_type(cg, type), address, "soa.gather");
    }
    value = LLVMBuildInsertValue(cg->builder, value, member, i, "soa.record");
  }
  return value;
}

internal void codegen_record_scatter(struct Codegen* cg,
    struct CodegenStruct* storage, struct CodegenStruct* record,
    LLVMValueRef base, LLVMValueRef index, LLVMValueRef value) {
  for (unsigned i = 0; i < (unsigned)storage->definition->field_count; i++) {
    LLVMValueRef member = LLVMBuildExtractValue(cg->builder, value, i, "soa.scatter");
    if (record->definition->fields[i].type == TYPE_STRUCT) {
      struct StructField* field = &record->definition->fields[i];
      struct CodegenStruct* nested = structs_resolve(cg, field->struct_name, field->struct_tagged);
      struct CodegenStruct* group = structs_find(cg, storage->definition->fields[i].struct_name);
      LLVMValueRef column = LLVMBuildStructGEP2(cg->builder, storage->llvm_type, base, i, "record.nested");
      codegen_record_scatter(cg, group, nested, column, index, member);
    } else if (storage->definition->fields[i].type == TYPE_STRUCT) {
      LLVMValueRef addresses[4];
      codegen_record_component_addresses(cg, storage, base, index, i, addresses);
      enum TypeKind type = record->definition->fields[i].type;
      for (unsigned c = 0; c < type_vector_lanes(type); c++) {
        LLVMValueRef component = LLVMBuildExtractElement(cg->builder, member,
          LLVMConstInt(cg->i32, c, false), "record.scatter.component");
        LLVMBuildStore(cg->builder, component, addresses[c]);
      }
    } else LLVMBuildStore(cg->builder, member, codegen_soa_element(cg, storage, base, index, i));
  }
}

// Gather or scatter a runtime-sized SoA record. The offsets are compiler
// scratch values, not runtime allocations. Validate the destination and
// capture its selection before evaluating the full RHS; store only after
// the RHS has been evaluated (including self-assignment and aliased views).
internal LLVMValueRef codegen_soa_view_record(struct Codegen* cg, struct CodegenStruct* view,
    struct Ast* selection, struct Ast* rhs) {
  struct CodegenStruct* record = structs_find(cg, split_view_record_tag(view->definition));
  if (struct_is_component_view(view->definition)) {
    // The component view uses the fixed-size physical block ABI. Select
    // once and reuse the record transfer helpers for that block and lane.
    struct CodegenStruct* block = structs_find(cg, view->definition->view_block_tag);
    LLVMValueRef lane;
    struct Ast* column = selection->index.base;
    b8 nested = ast_is_aosoa_column(column);
    LLVMValueRef base = codegen_soa_view_select(cg, view,
      nested ? ast_aosoa_column_owner(column) : column,
      selection->index.offset, -1, NULL, &lane, FALSE);
    if (nested) {
      struct Ast* path[AOSOA_COLUMN_PATH_MAX];
      unsigned count = ast_aosoa_column_path(column, path);
      for (unsigned n = count; n > 0; n--) {
        unsigned ordinal = path[n - 1]->field.ordinal - 1;
        base = LLVMBuildStructGEP2(cg->builder, block->llvm_type, base, ordinal, "view.record.nested");
        block = structs_find(cg, block->definition->fields[ordinal].struct_name);
      }
      record = structs_find(cg, recursive_group_record_tag(block->definition));
    }
    if (!rhs) return codegen_record_gather(cg, block, record, base, lane);
    LLVMValueRef value = codegen_struct_expr(cg, rhs, record->name);
    codegen_record_scatter(cg, block, record, base, lane, value);
    return value;
  }
  unsigned count = (unsigned)record->definition->field_count;
  LLVMValueRef small[64];
  struct CompilerArenaMark mark = compiler_arena_mark(cg->scratch);
  LLVMValueRef* columns = count <= 64 ? small :
    backend_alloc(cg->scratch, count, sizeof(*columns), FALSE);
  LLVMValueRef index;
  LLVMValueRef data = codegen_soa_view_select(cg, view, selection->index.base,
    selection->index.offset, -1, columns, &index, FALSE);
  LLVMValueRef value = rhs ? codegen_struct_expr(cg, rhs, record->name) : LLVMGetUndef(record->llvm_type);
  for (unsigned i = 0; i < count; i++) {
    enum TypeKind type = record->definition->fields[i].type;
    LLVMValueRef address = codegen_soa_view_element(cg, type, data, columns[i], index);
    if (rhs) {
      LLVMValueRef member = LLVMBuildExtractValue(cg->builder, value, i, "soa.view.scatter");
      LLVMBuildStore(cg->builder, member, address);
    } else {
      LLVMValueRef member = LLVMBuildLoad2(cg->builder, codegen_type(cg, type), address, "soa.view.gather");
      value = LLVMBuildInsertValue(cg->builder, value, member, i, "soa.view.record");
    }
  }
  compiler_arena_rewind(cg->scratch, mark);
  return value;
}

internal b8 codegen_mask_lane(struct Codegen* cg, struct Ast* expr) {
  if (expr->kind != AST_INDEX || ast_is_aosoa_column(expr->index.base) ||
      codegen_view_blocks_owner(cg, expr->index.base)) return FALSE;
  struct PlaceType base = codegen_pointer_type(cg, expr->index.base);
  return !base.array_length && type_is_mask(base.type);
}

// All counts must be valid before LLVM sees the shift. Unsigned comparison
// catches negative signed counts as well as excessively large positive counts.
internal LLVMValueRef codegen_vector_shift(struct Codegen* cg, LLVMValueRef value,
    struct Ast* count, enum TypeKind type, b8 right) {
  enum TypeKind element = type_vector_element(type);
  enum TypeKind count_type = infer_expr_type(cg, count);
  unsigned lanes = type_vector_lanes(type);
  LLVMTypeRef target = codegen_type(cg, type);
  LLVMValueRef amount;
  if (type_is_vector(count_type)) {
    enum TypeKind count_element = type_vector_element(count_type);
    amount = codegen_expr(cg, count, count_type);
    LLVMValueRef limits[64];
    for (unsigned i = 0; i < lanes; i++)
      limits[i] = LLVMConstInt(codegen_type(cg, count_element), type_width(element), false);
    LLVMValueRef invalid = LLVMBuildICmp(cg->builder, LLVMIntUGE, amount,
      LLVMConstVector(limits, lanes), "vector.shift.invalid");
    // Any set bit in the packed i1 comparison means at least one bad lane.
    LLVMTypeRef bits_type = LLVMIntTypeInContext(cg->context, lanes);
    LLVMValueRef bits = LLVMBuildBitCast(cg->builder, invalid, bits_type, "shift.invalid.bits");
    codegen_shift_guard(cg, LLVMBuildICmp(cg->builder, LLVMIntNE, bits,
      LLVMConstNull(bits_type), "shift.invalid.any"));
    amount = codegen_numeric_cast(cg, amount, count_element, element, lanes);
  } else {
    amount = codegen_integer_offset(cg, count);
    LLVMValueRef invalid = LLVMBuildICmp(cg->builder, LLVMIntUGE, amount,
      LLVMConstInt(cg->i64, type_width(element), false), "vector.shift.invalid");
    codegen_shift_guard(cg, invalid);
    if (type_width(element) < 64)
      amount = LLVMBuildTrunc(cg->builder, amount, codegen_type(cg, element), "shift.count");
    LLVMValueRef seed = LLVMBuildInsertElement(cg->builder, LLVMGetUndef(target),
      amount, LLVMConstInt(cg->i32, 0, false), "shift.seed");
    amount = LLVMBuildShuffleVector(cg->builder, seed, LLVMGetUndef(target),
      LLVMConstNull(LLVMVectorType(cg->i32, lanes)), "shift.broadcast");
  }
  if (!right) return LLVMBuildShl(cg->builder, value, amount, "vector.shift.left");
  return type_is_signed(element)
    ? LLVMBuildAShr(cg->builder, value, amount, "vector.shift.signed")
    : LLVMBuildLShr(cg->builder, value, amount, "vector.shift.unsigned");
}

// Semantics has already checked the scalar against the vector element type.
// Evaluate once, then replicate the value into all lanes without a memory spill.
internal LLVMValueRef codegen_vector_operand(struct Codegen* cg, struct Ast* expr,
                                           enum TypeKind vector) {
  if (type_is_vector(infer_expr_type(cg, expr))) return codegen_expr(cg, expr, vector);
  LLVMValueRef scalar = codegen_expr(cg, expr, type_vector_element(vector));
  LLVMTypeRef type = codegen_type(cg, vector);
  LLVMValueRef seed = LLVMBuildInsertElement(cg->builder, LLVMGetUndef(type), scalar,
    LLVMConstInt(cg->i32, 0, false), "broadcast.seed");
  return LLVMBuildShuffleVector(cg->builder, seed, LLVMGetUndef(type),
    LLVMConstNull(LLVMVectorType(cg->i32, type_vector_lanes(vector))), "broadcast");
}

internal LLVMValueRef codegen_vector_binary(struct Codegen* cg, enum TypeKind type,
    enum BinaryOp op, LLVMValueRef a, LLVMValueRef b) {
  b8 real = type_is_float(type_vector_element(type));
  switch (op) {
    case BIN_ADD: return real ? LLVMBuildFAdd(cg->builder, a, b, "vector.add") : LLVMBuildAdd(cg->builder, a, b, "vector.add");
    case BIN_SUB: return real ? LLVMBuildFSub(cg->builder, a, b, "vector.sub") : LLVMBuildSub(cg->builder, a, b, "vector.sub");
    case BIN_MUL: return real ? LLVMBuildFMul(cg->builder, a, b, "vector.mul") : LLVMBuildMul(cg->builder, a, b, "vector.mul");
    case BIN_DIV: return LLVMBuildFDiv(cg->builder, a, b, "vector.div");
    case BIN_BIT_AND: return LLVMBuildAnd(cg->builder, a, b, "vector.and");
    case BIN_BIT_OR: return LLVMBuildOr(cg->builder, a, b, "vector.or");
    case BIN_BIT_XOR: return LLVMBuildXor(cg->builder, a, b, "vector.xor");
    default: fprintf(stderr, "unsupported vector operator\n"); exit(1);
  }
}

// A swizzle is a value selection, never a pointer into contiguous storage.
internal LLVMValueRef codegen_swizzle_value(struct Codegen* cg, LLVMValueRef value,
    const unsigned indices[4], unsigned count) {
  LLVMValueRef mask[4];
  for (unsigned i = 0; i < count; i++) mask[i] = LLVMConstInt(cg->i32, indices[i], false);
  return LLVMBuildShuffleVector(cg->builder, value, LLVMGetUndef(LLVMTypeOf(value)),
    LLVMConstVector(mask, count), "swizzle");
}

internal void codegen_swizzle_update(struct Codegen* cg, struct Ast* target,
    enum TypeKind selected_type, enum AssignOp op, struct Ast* rhs) {
  struct PlaceType base = codegen_place_type(cg, target->field.base);
  unsigned indices[4];
  unsigned count = type_vector_swizzle(base.type, target->field.field, indices);
  if (!count) { fprintf(stderr, "invalid swizzle destination\n"); exit(1); }
  LLVMValueRef address = NULL, split[4];
  b8 scattered = ast_is_split_vector(target->field.base);
  if (scattered) codegen_split_vector_addresses(cg, target->field.base, split);
  else address = codegen_place_address(cg, target->field.base);
  LLVMValueRef result;
  if (op == ASSIGN_SET) result = codegen_expr(cg, rhs, selected_type);
  else {
    enum BinaryOp binary;
    if (!assign_binary_op(op, &binary)) { fprintf(stderr, "unsupported swizzle compound operator\n"); exit(1); }
    LLVMValueRef whole = scattered ? codegen_split_vector_gather(cg, base.type, split)
      : LLVMBuildLoad2(cg->builder, codegen_type(cg, base.type), address, "swizzle.old");
    LLVMValueRef old = codegen_swizzle_value(cg, whole, indices, count);
    if (binary_is_shift(binary))
      result = codegen_vector_shift(cg, old, rhs, selected_type, binary == BIN_SHIFT_RIGHT);
    else {
      LLVMValueRef amount = codegen_vector_operand(cg, rhs, selected_type);
      result = codegen_vector_binary(cg, selected_type, binary, old, amount);
    }
  }
  // Finish evaluating the RHS before any writes. Only store selected lanes:
  // unselected lanes may have been changed by a call on the RHS.
  LLVMTypeRef element = codegen_type(cg, type_vector_element(base.type));
  for (unsigned i = 0; i < count; i++) {
    LLVMValueRef index = LLVMConstInt(cg->i64, indices[i], false);
    LLVMValueRef lane = LLVMBuildExtractElement(cg->builder, result, LLVMConstInt(cg->i32, i, false), "swizzle.lane");
    LLVMValueRef dest = scattered ? split[indices[i]]
      : LLVMBuildGEP2(cg->builder, element, address, &index, 1, "swizzle.dest");
    LLVMBuildStore(cg->builder, lane, dest);
  }
}

internal void codegen_vector_update(struct Codegen* cg, LLVMValueRef address,
    enum TypeKind type, enum AssignOp op, struct Ast* rhs) {
  enum BinaryOp binary;
  if (!assign_binary_op(op, &binary)) {
    fprintf(stderr, "unsupported vector compound operator\n"); exit(1);
  }
  LLVMValueRef old = LLVMBuildLoad2(cg->builder, codegen_type(cg, type), address, "vector.old");
  LLVMValueRef result;
  if (binary_is_shift(binary))
    result = codegen_vector_shift(cg, old, rhs, type, binary == BIN_SHIFT_RIGHT);
  else {
    LLVMValueRef amount = codegen_vector_operand(cg, rhs, type);
    result = codegen_vector_binary(cg, type, binary, old, amount);
  }
  LLVMBuildStore(cg->builder, result, address);
}

// A pointer-valued place is a slot containing an address, not its pointee.
internal void codegen_pointer_update(struct Codegen* cg, LLVMValueRef address,
    enum TypeKind type, const char* name, i64 shape, enum AssignOp op, struct Ast* rhs) {
  LLVMTypeRef pointer = LLVMPointerTypeInContext(cg->context, 0);
  LLVMValueRef base = LLVMBuildLoad2(cg->builder, pointer, address, "pointer.old");
  LLVMValueRef offset = rhs ? codegen_integer_offset(cg, rhs) : LLVMConstInt(cg->i64, 1, false);
  if (op == ASSIGN_SUB || op == ASSIGN_DEC)
    offset = LLVMBuildNeg(cg->builder, offset, "pointer.negate");
  LLVMTypeRef element = codegen_pointer_element(cg, type, name, shape);
  LLVMValueRef result = LLVMBuildGEP2(cg->builder, element, base, &offset, 1, "pointer.update");
  LLVMBuildStore(cg->builder, result, address);
}

// Evaluate a numeric scalar place's address and old value once.
internal void codegen_component_update(struct Codegen* cg, LLVMValueRef address,
    enum TypeKind type, enum AssignOp op, struct Ast* rhs) {
  LLVMValueRef old = LLVMBuildLoad2(cg->builder, codegen_type(cg, type), address, "component.old");
  LLVMValueRef result;
  if (assign_is_shift(op))
    result = codegen_shift(cg, old, rhs, type, op == ASSIGN_SHIFT_RIGHT);
  else {
    LLVMTypeRef scalar = codegen_type(cg, type);
    LLVMValueRef amount = rhs ? codegen_expr(cg, rhs, type) : type_is_float(type)
      ? LLVMConstReal(scalar, 1.0) : LLVMConstInt(scalar, 1, false);
    switch (op) {
      case ASSIGN_INC: case ASSIGN_ADD: result = type_is_float(type) ? LLVMBuildFAdd(cg->builder, old, amount, "component.add") : LLVMBuildAdd(cg->builder, old, amount, "component.add"); break;
      case ASSIGN_DEC: case ASSIGN_SUB: result = type_is_float(type) ? LLVMBuildFSub(cg->builder, old, amount, "component.sub") : LLVMBuildSub(cg->builder, old, amount, "component.sub"); break;
      case ASSIGN_MUL: result = type_is_float(type) ? LLVMBuildFMul(cg->builder, old, amount, "component.mul") : LLVMBuildMul(cg->builder, old, amount, "component.mul"); break;
      case ASSIGN_DIV: result = type_is_float(type) ? LLVMBuildFDiv(cg->builder, old, amount, "component.div") : codegen_divrem(cg, old, amount, type, FALSE); break;
      case ASSIGN_MOD: result = codegen_divrem(cg, old, amount, type, TRUE); break;
      case ASSIGN_BIT_AND: result = LLVMBuildAnd(cg->builder, old, amount, "component.and"); break;
      case ASSIGN_BIT_OR: result = LLVMBuildOr(cg->builder, old, amount, "component.or"); break;
      case ASSIGN_BIT_XOR: result = LLVMBuildXor(cg->builder, old, amount, "component.xor"); break;
      default: fprintf(stderr, "unsupported component compound operator\n"); exit(1);
    }
  }
  LLVMBuildStore(cg->builder, result, address);
}

internal LLVMValueRef codegen_reduce_value(struct Codegen* cg, LLVMValueRef value,
    enum TypeKind element, unsigned lanes, enum VectorReduction op);

internal LLVMValueRef codegen_matrix_vector_values(struct Codegen* cg,
    enum TypeKind column, LLVMValueRef matrix, LLVMValueRef vector, b8 right) {
  unsigned lanes = type_vector_lanes(column);
  LLVMTypeRef vt = codegen_type(cg, column);
  LLVMValueRef result = LLVMGetUndef(vt);
  LLVMValueRef products[4];
  for (unsigned c = 0; c < lanes; c++) {
    LLVMValueRef col = LLVMBuildExtractValue(cg->builder, matrix, c, "matrix.column");
    if (right) {
      LLVMValueRef product = LLVMBuildFMul(cg->builder, vector, col, "matrix.dot.products");
      LLVMValueRef dot = codegen_reduce_value(cg, product,
        type_vector_element(column), lanes, VECTOR_REDUCE_ADD);
      result = LLVMBuildInsertElement(cg->builder, result, dot,
        LLVMConstInt(cg->i32, c, false), "matrix.row.result");
    } else {
      LLVMValueRef indices[4];
      for (unsigned j = 0; j < lanes; j++) indices[j] = LLVMConstInt(cg->i32, c, false);
      LLVMValueRef splat = LLVMBuildShuffleVector(cg->builder, vector,
        LLVMGetUndef(vt), LLVMConstVector(indices, lanes), "matrix.weight");
      products[c] = LLVMBuildFMul(cg->builder, col, splat, "matrix.weighted.column");
    }
  }
  if (right) return result;
  for (unsigned n = lanes; n > 1; n = (n+1)/2) {
    for (unsigned j = 0; j < n/2; j++)
      products[j] = LLVMBuildFAdd(cg->builder, products[2*j], products[2*j+1], "matrix.sum");
    if (n & 1) products[n/2] = products[n-1];
  }
  return products[0];
}

internal LLVMValueRef codegen_matrix_vector_product(struct Codegen* cg,
    struct Ast* expr, enum TypeKind column) {
  const char* name = expr->binary.matrix_product_name;
  b8 right = expr->binary.matrix_product_right;
  LLVMValueRef matrix, vector;
  if (right) {
    vector = codegen_expr(cg, expr->binary.left, column);
    matrix = codegen_struct_expr(cg, expr->binary.right, name);
  } else {
    matrix = codegen_struct_expr(cg, expr->binary.left, name);
    vector = codegen_expr(cg, expr->binary.right, column);
  }
  return codegen_matrix_vector_values(cg, column, matrix, vector, right);
}

// Compile an expression using the destination's integer width when applicable.
internal LLVMValueRef codegen_expr(struct Codegen* cg, struct Ast* expr,
                                   enum TypeKind expected) {
  LLVMTypeRef type = codegen_type(cg, expected);
  if (expr->kind == AST_SWITCH_EXPR) {
    enum TypeKind actual = expr->switch_stmt.result_type;
    LLVMValueRef value = codegen_switch(cg, expr, codegen_type(cg, actual), NULL);
    return actual == expected ? value : codegen_widen(cg, value, actual, expected);
  }
  if (type_is_vector(expected)) {
    if (type_is_mask(expected) && expr->kind == AST_UNARY && expr->unary.op == UN_LOGICAL_NOT) {
      LLVMValueRef operand = codegen_expr(cg, expr->unary.operand, expected);
      LLVMTypeRef bits_type = LLVMVectorType(cg->i1, type_vector_lanes(expected));
      LLVMValueRef bits = LLVMBuildTrunc(cg->builder, operand, bits_type, "mask.bits");
      return LLVMBuildZExt(cg->builder, LLVMBuildNot(cg->builder, bits, "mask.not"), type, "mask.bytes");
    }
    if (expr->kind == AST_STRUCT_LITERAL) {
      LLVMValueRef value = LLVMGetUndef(type);
      for (int i = 0; i < expr->struct_literal.count; i++) {
        LLVMValueRef lane = codegen_expr(cg, expr->struct_literal.values[i], type_vector_element(expected));
        if (type_is_mask(expected)) lane = LLVMBuildZExt(cg->builder, lane, codegen_type(cg, TYPE_U8), "mask.lane");
        value = LLVMBuildInsertElement(cg->builder, value, lane, LLVMConstInt(cg->i32, (unsigned)i, false), "vector.insert");
      }
      return value;
    }
    if (expr->kind == AST_BINARY) {
      if (expr->binary.matrix_product_name)
        return codegen_matrix_vector_product(cg, expr, expected);
      if (type_is_mask(expected) && is_comparison(expr->binary.op)) {
        enum TypeKind operands = infer_expr_type(cg, expr->binary.left);
        if (!type_is_vector(operands)) operands = infer_expr_type(cg, expr->binary.right);
        enum TypeKind element = type_vector_element(operands);
        LLVMValueRef left = codegen_vector_operand(cg, expr->binary.left, operands);
        LLVMValueRef right = codegen_vector_operand(cg, expr->binary.right, operands);
        LLVMValueRef bits;
        if (type_is_float(element)) {
          LLVMRealPredicate pred;
          switch (expr->binary.op) {
            case BIN_EQUAL: pred = LLVMRealOEQ; break;
            case BIN_NOT_EQUAL: pred = LLVMRealUNE; break;
            case BIN_LESS: pred = LLVMRealOLT; break;
            case BIN_LESS_EQUAL: pred = LLVMRealOLE; break;
            case BIN_GREATER: pred = LLVMRealOGT; break;
            case BIN_GREATER_EQUAL: pred = LLVMRealOGE; break;
            default: abort();
          }
          bits = LLVMBuildFCmp(cg->builder, pred, left, right, "mask.compare");
        } else {
          LLVMIntPredicate pred;
          b8 u = type_is_unsigned(element);
          switch (expr->binary.op) {
            case BIN_EQUAL: pred = LLVMIntEQ; break;
            case BIN_NOT_EQUAL: pred = LLVMIntNE; break;
            case BIN_LESS: pred = u ? LLVMIntULT : LLVMIntSLT; break;
            case BIN_LESS_EQUAL: pred = u ? LLVMIntULE : LLVMIntSLE; break;
            case BIN_GREATER: pred = u ? LLVMIntUGT : LLVMIntSGT; break;
            case BIN_GREATER_EQUAL: pred = u ? LLVMIntUGE : LLVMIntSGE; break;
            default: abort();
          }
          bits = LLVMBuildICmp(cg->builder, pred, left, right, "mask.compare");
        }
        return LLVMBuildZExt(cg->builder, bits, type, "mask.bytes");
      }
      LLVMValueRef a = codegen_vector_operand(cg, expr->binary.left, expected);
      if (binary_is_shift(expr->binary.op))
        return codegen_vector_shift(cg, a, expr->binary.right, expected,
          expr->binary.op == BIN_SHIFT_RIGHT);
      LLVMValueRef b = codegen_vector_operand(cg, expr->binary.right, expected);
      return codegen_vector_binary(cg, expected, expr->binary.op, a, b);
    }
  }

  switch (expr->kind) {
    case AST_COMPTIME_VALUE: {
      enum TypeKind actual = expr->comptime.type;
      LLVMValueRef value;
      if (type_is_float(actual)) {
        LLVMTypeRef integer = codegen_type(cg, actual == TYPE_R32 ? TYPE_U32 : TYPE_U64);
        value = LLVMConstBitCast(LLVMConstInt(integer, expr->comptime.bits, false),
                                codegen_type(cg, actual));
      } else value = LLVMConstInt(codegen_type(cg, actual), expr->comptime.bits, false);
      return codegen_widen(cg, value, actual, expected);
    }
    case AST_FUNCTION_REF:
      return functions_find(cg, expr->function_ref.name)->llvm_fn;
    case AST_NULL:
      if (type_is_callback(expected)) return LLVMConstNull(type);
      fprintf(stderr, "null requires a pointer context\n"); exit(1);
    case AST_CALLBACK_EQUAL: {
      LLVMValueRef left = codegen_expr(cg, expr->binary.left, expr->binary.callback_type);
      LLVMValueRef right = codegen_expr(cg, expr->binary.right, expr->binary.callback_type);
      return LLVMBuildICmp(cg->builder, expr->binary.op == BIN_EQUAL ? LLVMIntEQ : LLVMIntNE,
        left, right, "callback.compare");
    }
    case AST_LAYOUT_SIZE: case AST_LAYOUT_ALIGNMENT: {
      struct Ast query = *expr;
      query.kind = expr->kind == AST_LAYOUT_SIZE ? AST_SIZE : AST_ALIGNMENT;
      query.type_expr.operand = NULL;
      query.type_expr.length_expr = NULL;
      LLVMTypeRef usize_type = codegen_type(cg, TYPE_USIZE);
      struct CodegenStruct* view = query.type_expr.type == TYPE_STRUCT
        ? structs_find(cg, query.type_expr.struct_name) : NULL;
      if (view && struct_is_split_view(view->definition)) {
        struct CodegenStruct* record = structs_find(cg, split_view_record_tag(view->definition));
        LLVMValueRef value;
        if (expr->kind == AST_LAYOUT_ALIGNMENT)
          value = LLVMConstInt(usize_type, codegen_split_view_alignment(cg, view, record), false);
        else {
          LLVMValueRef length = codegen_expr(cg, expr->type_expr.length_expr, TYPE_USIZE), valid;
          LLVMValueRef bytes = codegen_split_view_size(cg, view, record, length, -1, NULL, &valid, NULL);
          value = LLVMBuildSelect(cg->builder, valid, bytes, LLVMConstNull(usize_type), "soa.layout.checked.bytes");
        }
        return codegen_widen(cg, value, TYPE_USIZE, expected);
      }
      u64 amount = native_layout_amount(cg, &query);
      LLVMValueRef value = LLVMConstInt(usize_type, amount, false);
      if (expr->kind == AST_LAYOUT_SIZE) {
        LLVMValueRef length = codegen_expr(cg, expr->type_expr.length_expr, TYPE_USIZE);
        LLVMValueRef fits = LLVMBuildICmp(cg->builder, LLVMIntULE, length,
          LLVMConstInt(usize_type, amount ? (u64)PTRDIFF_MAX / amount : 0, false), "layout.fits");
        LLVMValueRef bytes = LLVMBuildMul(cg->builder, length, value, "layout.bytes");
        value = LLVMBuildSelect(cg->builder, fits, bytes, LLVMConstNull(usize_type), "layout.checked.bytes");
      }
      return codegen_widen(cg, value, TYPE_USIZE, expected);
    }
    case AST_OFFSET: case AST_SIZE: case AST_ALIGNMENT: {
      u64 amount = native_layout_amount(cg, expr);
      return codegen_widen(cg, LLVMConstInt(cg->i64, amount, false), TYPE_U64, expected);
    }
    case AST_CAST:
      return codegen_widen(cg, codegen_cast(cg, expr), expr->type_expr.type, expected);
    case AST_CALL: {
      if (!expr->call.indirect && strcmp(expr->call.callee, "print") == 0) {
        fprintf(stderr, "print cannot be used as an expression\n");
        exit(1);
      }

      enum TypeKind actual = expr->call.signature->function.return_type;
      LLVMValueRef value = codegen_call(cg, expr);
      if (actual == expected)
        return value;
      if (type_can_widen(actual, expected))
        return codegen_widen(cg, value, actual, expected);
      if (actual == TYPE_BOOL || expected == TYPE_BOOL) {
        fprintf(stderr, "cannot implicitly convert bool and integer\n");
        exit(1);
      }
      fprintf(stderr, "cannot implicitly convert %s to %s\n",
        type_name(actual), type_name(expected));
      exit(1);
    }

    case AST_CHAR:
      if (expected != TYPE_CHAR) {
        fprintf(stderr, "cannot implicitly convert char to %s\n", type_name(expected));
        exit(1);
      }
      return LLVMConstInt(type, expr->char_value, false);

    case AST_STRING:
      if (expected != TYPE_STR) {
        fprintf(stderr, "cannot implicitly convert str to %s\n", type_name(expected));
        exit(1);
      }
      return LLVMBuildGlobalStringPtr(cg->builder, expr->string_value, "str.literal");

    case AST_FLOAT:
      if (!type_is_float(expected) ||
          !numeric_literal_fits_float(expr, expected)) {
        fprintf(stderr, "floating-point literal does not fit in %s\n",
                type_name(expected));
        exit(1);
      }
      return LLVMConstReal(type, expr->float_value);

    case AST_BOOL:
      if (expected != TYPE_BOOL) {
        fprintf(stderr, "cannot implicitly convert bool to integer\n");
        exit(1);
      }
      return LLVMConstInt(cg->i1, expr->bool_value, false);

    case AST_INT:
      if (type_is_float(expected)) {
        if (!numeric_literal_fits_float(expr, expected)) {
          fprintf(stderr, "integer literal is not exactly representable in %s\n",
                  type_name(expected));
          exit(1);
        }
        double number = (double)expr->integer_magnitude;
        return LLVMConstReal(type, expr->integer_negative ? -number : number);
      }
      if (!type_is_numeric(expected)) {
        fprintf(stderr, "cannot implicitly convert numeric expression to %s\n",
                type_name(expected));
        exit(1);
      }
      if (!type_literal_fits(expected, expr->integer_magnitude,
                             expr->integer_negative)) {
        fprintf(stderr, "integer literal does not fit in %s\n",
                type_name(expected));
        exit(1);
      }
      // Mask to the LLVM integer width (LLVM 23 asserts otherwise).
      u64 bits = expr->integer_negative
        ? (u64)(0 - expr->integer_magnitude) : expr->integer_magnitude;
      int width = type_width(expected);
      if (width < 64)
        bits &= (1ULL << width) - 1;
      return LLVMConstInt(type, bits, false);

    case AST_UNARY: {
      if (expr->unary.op == UN_BIT_NOT) {
        enum TypeKind actual = infer_expr_type(cg, expr);
        LLVMValueRef operand = codegen_expr(cg, expr->unary.operand, actual);
        return codegen_widen(cg, LLVMBuildNot(cg->builder, operand, "bit.not"), actual, expected);
      }
      if (expr->unary.op == UN_LOGICAL_NOT) {
        if (expected != TYPE_BOOL ||
            infer_expr_type(cg, expr->unary.operand) != TYPE_BOOL) {
          fprintf(stderr, "logical not requires bool\n");
          exit(1);
        }
        LLVMValueRef value = codegen_expr(cg, expr->unary.operand, TYPE_BOOL);
        return LLVMBuildNot(cg->builder, value, "nottmp");
      }
      if (!(type_is_signed(expected) || type_is_float(expected)) ||
          !(type_is_signed(infer_expr_type(cg, expr->unary.operand)) ||
            type_is_float(infer_expr_type(cg, expr->unary.operand)))) {
        fprintf(stderr, "unary negation requires integer of signed type\n");
        exit(1);
      }

      if (expr->unary.op == UN_NEGATE) {
        LLVMValueRef value = codegen_expr(cg, expr->unary.operand, expected);
        return type_is_float(expected)
          ? LLVMBuildFNeg(cg->builder, value, "fnegtmp")
          : LLVMBuildNeg(cg->builder, value, "negtmp");
      }

      fprintf(stderr, "unknown unary operator\n");
      exit(1);
    }

    case AST_FIELD:
    case AST_INDEX: {
      struct PlaceType place = codegen_place_type(cg, expr);
      if (place.type == TYPE_STRUCT) {
        fprintf(stderr, "struct cannot be used as a whole value\n"); exit(1);
      }
      if (expr->kind == AST_INDEX && expr->index.matrix_source) {
        const char* name = expr->index.matrix_source;
        struct CodegenStruct* matrix = structs_find(cg, name);
        LLVMValueRef whole = codegen_struct_expr(cg, expr->index.base, name);
        LLVMValueRef index = codegen_integer_offset(cg, expr->index.offset);
        unsigned n = (unsigned)matrix->definition->field_count;
        codegen_index_guard(cg, index, n);
        // The matrix is an SSA aggregate, not an addressable place. Extract
        // the columns and select the requested value without stack storage.
        LLVMValueRef value = LLVMBuildExtractValue(cg->builder, whole, 0, "matrix.column");
        for (unsigned c = 1; c < n; c++) {
          LLVMValueRef column = LLVMBuildExtractValue(cg->builder, whole, c, "matrix.column");
          LLVMValueRef match = LLVMBuildICmp(cg->builder, LLVMIntEQ, index,
            LLVMConstInt(cg->i64, c, false), "matrix.column.match");
          value = LLVMBuildSelect(cg->builder, match, column, value, "matrix.column.select");
        }
        return value;
      }
      enum TypeKind source = expr->kind == AST_FIELD ? expr->field.value_source : expr->index.value_source;
      if (source) {
        struct Ast* base = expr->kind == AST_FIELD ? expr->field.base : expr->index.base;
        LLVMValueRef whole = codegen_expr(cg, base, source);
        LLVMValueRef value;
        if (expr->kind == AST_FIELD && expr->field.ordinal == AST_FIELD_SWIZZLE_ORDINAL) {
          unsigned indices[4];
          unsigned count = type_vector_swizzle(source, expr->field.field, indices);
          value = codegen_swizzle_value(cg, whole, indices, count);
        } else {
          LLVMValueRef index;
          if (expr->kind == AST_FIELD) {
            index = LLVMConstInt(cg->i32, (unsigned)type_vector_component(source, expr->field.field), false);
          } else {
            index = codegen_integer_offset(cg, expr->index.offset);
            codegen_index_guard(cg, index, type_vector_lanes(source));
            index = LLVMBuildTrunc(cg->builder, index, cg->i32, "vector.index");
          }
          value = LLVMBuildExtractElement(cg->builder, whole, index, "vector.select");
          if (type_is_mask(source)) value = LLVMBuildTrunc(cg->builder, value, cg->i1, "mask.lane");
        }
        return place.type == expected ? value : codegen_widen(cg, value, place.type, expected);
      }
      if (ast_is_split_vector(expr)) {
        LLVMValueRef addresses[4];
        codegen_split_vector_addresses(cg, expr, addresses);
        return codegen_split_vector_gather(cg, place.type, addresses);
      }
      LLVMValueRef address = codegen_place_address(cg, expr);
      b8 mask_lane = codegen_mask_lane(cg, expr);
      LLVMValueRef value = LLVMBuildLoad2(cg->builder,
        codegen_type(cg, mask_lane ? TYPE_U8 : place.type), address, "aggregate.load");
      if (mask_lane) value = LLVMBuildTrunc(cg->builder, value, cg->i1, "mask.lane");
      if (place.type == expected) return value;
      return codegen_widen(cg, value, place.type, expected);
    }

    case AST_IDENT: {
      struct Local* local = locals_find(cg, expr->name);
      if (!local) {
        fprintf(stderr, "unknown identifier: %s\n", expr->name);
        exit(1);
      }
      if (local->array_length) {
        fprintf(stderr, "array cannot be used as a value: %s\n", expr->name);
        exit(1);
      }

      LLVMValueRef value = LLVMBuildLoad2(cg->builder,
        codegen_type(cg, local->type), local->const_decl ? codegen_const_storage(cg, local) : local->alloca, expr->name);

      if (local->type == expected)
        return value;

      if (type_can_widen(local->type, expected))
        return codegen_widen(cg, value, local->type, expected);

      if (local->type == TYPE_BOOL || expected == TYPE_BOOL) {
        fprintf(stderr, "cannot implicitly convert bool and integer: %s\n", expr->name);
        exit(1);
      }

      fprintf(stderr, "cannot implicitly convert %s to %s: %s\n",
        type_name(local->type), type_name(expected), expr->name);
      exit(1);
    }

    case AST_BINARY: {
      if (binary_is_bitwise(expr->binary.op)) {
        enum TypeKind actual = infer_expr_type(cg, expr);
        LLVMValueRef left = codegen_expr(cg, expr->binary.left, actual);
        LLVMValueRef result;
        if (binary_is_shift(expr->binary.op)) {
          result = codegen_shift(cg, left, expr->binary.right, actual,
                                 expr->binary.op == BIN_SHIFT_RIGHT);
        } else {
          LLVMValueRef right = codegen_expr(cg, expr->binary.right, actual);
          if (expr->binary.op == BIN_BIT_AND) result = LLVMBuildAnd(cg->builder, left, right, "bit.and");
          else if (expr->binary.op == BIN_BIT_OR) result = LLVMBuildOr(cg->builder, left, right, "bit.or");
          else result = LLVMBuildXor(cg->builder, left, right, "bit.xor");
        }
        return codegen_widen(cg, result, actual, expected);
      }
      if (expr->binary.op == BIN_LOGICAL_AND ||
          expr->binary.op == BIN_LOGICAL_OR) {
        if (expected != TYPE_BOOL ||
            infer_expr_type(cg, expr->binary.left) != TYPE_BOOL ||
            infer_expr_type(cg, expr->binary.right) != TYPE_BOOL) {
          fprintf(stderr, "logical operators require bool\n");
          exit(1);
        }

        // The left side always runs. The right side runs only when needed.
        LLVMValueRef left = codegen_expr(cg, expr->binary.left, TYPE_BOOL);
        LLVMBasicBlockRef left_block = LLVMGetInsertBlock(cg->builder);
        LLVMValueRef fn = LLVMGetBasicBlockParent(left_block);
        LLVMBasicBlockRef right_block = LLVMAppendBasicBlockInContext(
          cg->context, fn, "logical.rhs");
        LLVMBasicBlockRef end_block = LLVMAppendBasicBlockInContext(
          cg->context, fn, "logical.end");
        b8 is_and = expr->binary.op == BIN_LOGICAL_AND;

        LLVMBuildCondBr(cg->builder, left,
          is_and ? right_block : end_block,
          is_and ? end_block : right_block);

        LLVMPositionBuilderAtEnd(cg->builder, right_block);
        LLVMValueRef right = codegen_expr(cg, expr->binary.right, TYPE_BOOL);
        // RHS may contain nested logical operators; capture its actual exit block.
        LLVMBasicBlockRef right_exit = LLVMGetInsertBlock(cg->builder);
        LLVMBuildBr(cg->builder, end_block);

        LLVMPositionBuilderAtEnd(cg->builder, end_block);
        LLVMValueRef result = LLVMBuildPhi(cg->builder, cg->i1, "logical.result");
        LLVMValueRef values[2] = {
          LLVMConstInt(cg->i1, is_and ? 0 : 1, false), right
        };
        LLVMBasicBlockRef predecessors[2] = {left_block, right_exit};
        LLVMAddIncoming(result, values, predecessors, 2);
        return result;
      }

      if (codegen_is_pointer_difference(cg, expr)) {
        struct PlaceType place = codegen_pointer_type(cg, expr->binary.left);
        LLVMTypeRef element = codegen_pointer_element(cg, place.type, place.struct_name, place.array_length);
        LLVMTypeRef native = codegen_type(cg, TYPE_ISIZE);
        LLVMValueRef left = codegen_pointer_expr(cg, expr->binary.left);
        LLVMValueRef right = codegen_pointer_expr(cg, expr->binary.right);
        left = LLVMBuildPtrToInt(cg->builder, left, native, "pointer.left.address");
        right = LLVMBuildPtrToInt(cg->builder, right, native, "pointer.right.address");
        // Divide the unsigned magnitude before applying the sign. This avoids
        // losing a representable element count when the byte distance is large.
        LLVMValueRef negative = LLVMBuildICmp(cg->builder, LLVMIntULT, left, right, "pointer.negative");
        LLVMValueRef forward = LLVMBuildSub(cg->builder, left, right, "pointer.forward");
        LLVMValueRef backward = LLVMBuildSub(cg->builder, right, left, "pointer.backward");
        LLVMValueRef bytes = LLVMBuildSelect(cg->builder, negative, backward, forward, "pointer.bytes");
        LLVMValueRef stride = LLVMConstInt(native, LLVMABISizeOfType(cg->target_data, element), false);
        LLVMValueRef count = LLVMBuildUDiv(cg->builder, bytes, stride, "pointer.elements");
        LLVMValueRef negated = LLVMBuildNeg(cg->builder, count, "pointer.negative.elements");
        LLVMValueRef result = LLVMBuildSelect(cg->builder, negative, negated, count, "pointer.difference");
        return codegen_widen(cg, result, TYPE_ISIZE, expected);
      }
      if (codegen_is_pointer_comparison(cg, expr)) {
        LLVMValueRef left = codegen_pointer_expr(cg, expr->binary.left);
        LLVMValueRef right = codegen_pointer_expr(cg, expr->binary.right);
        LLVMIntPredicate predicate;
        switch (expr->binary.op) {
          case BIN_EQUAL: predicate = LLVMIntEQ; break;
          case BIN_NOT_EQUAL: predicate = LLVMIntNE; break;
          case BIN_LESS: predicate = LLVMIntULT; break;
          case BIN_LESS_EQUAL: predicate = LLVMIntULE; break;
          case BIN_GREATER: predicate = LLVMIntUGT; break;
          case BIN_GREATER_EQUAL: predicate = LLVMIntUGE; break;
          default: fprintf(stderr, "invalid pointer comparison\n"); exit(1);
        }
        return LLVMBuildICmp(cg->builder, predicate, left, right, "pointer.compare");
      }
      if (is_comparison(expr->binary.op)) {
        // Validate operands independently of the requested destination type.
        enum TypeKind left_type = infer_expr_type(cg, expr->binary.left);
        enum TypeKind right_type = infer_expr_type(cg, expr->binary.right);
        enum TypeKind operand_type;

        if (expr->binary.op == BIN_EQUAL || expr->binary.op == BIN_NOT_EQUAL) {
          if (left_type == TYPE_BOOL && right_type == TYPE_BOOL)
            operand_type = TYPE_BOOL;
          else if (left_type == TYPE_CHAR && right_type == TYPE_CHAR)
            operand_type = TYPE_CHAR;
          else if ((type_is_enum(left_type) || type_is_distinct(left_type)) && left_type == right_type)
            operand_type = left_type;
          else if (type_is_numeric(left_type) && type_is_numeric(right_type))
            operand_type = numeric_common_operand_type(
              expr->binary.left, left_type, expr->binary.right, right_type);
          else {
            fprintf(stderr, "incompatible types in equality comparison\n");
            exit(1);
          }
        } else {
          if (!type_is_numeric(left_type) || !type_is_numeric(right_type)) {
            fprintf(stderr, "ordered comparison requires integers\n");
            exit(1);
          }
          operand_type = numeric_common_operand_type(
            expr->binary.left, left_type, expr->binary.right, right_type);
        }

        if (operand_type == TYPE_INVALID) {
          fprintf(stderr, "no safe common integer type\n");
          exit(1);
        }
        if (expected != TYPE_BOOL) {
          fprintf(stderr, "cannot implicitly convert bool to integer\n");
          exit(1);
        }

        LLVMValueRef left = codegen_expr(cg, expr->binary.left, operand_type);
        LLVMValueRef right = codegen_expr(cg, expr->binary.right, operand_type);
        if (type_is_float(operand_type)) {
          LLVMRealPredicate predicate;
          switch (expr->binary.op) {
            case BIN_EQUAL:         predicate = LLVMRealOEQ; break;
            case BIN_NOT_EQUAL:     predicate = LLVMRealUNE; break;
            case BIN_LESS:          predicate = LLVMRealOLT; break;
            case BIN_LESS_EQUAL:    predicate = LLVMRealOLE; break;
            case BIN_GREATER:       predicate = LLVMRealOGT; break;
            case BIN_GREATER_EQUAL: predicate = LLVMRealOGE; break;
            default: fprintf(stderr, "invalid float comparison\n"); exit(1);
          }
          return LLVMBuildFCmp(cg->builder, predicate, left, right, "fcmp");
        }

        LLVMIntPredicate predicate;

        b8 unsigned_operands = type_is_unsigned(operand_type);
        switch (expr->binary.op) {
          case BIN_EQUAL:         predicate = LLVMIntEQ; break;
          case BIN_NOT_EQUAL:     predicate = LLVMIntNE; break;
          case BIN_LESS:          predicate = unsigned_operands ? LLVMIntULT : LLVMIntSLT; break;
          case BIN_LESS_EQUAL:    predicate = unsigned_operands ? LLVMIntULE : LLVMIntSLE; break;
          case BIN_GREATER:       predicate = unsigned_operands ? LLVMIntUGT : LLVMIntSGT; break;
          case BIN_GREATER_EQUAL: predicate = unsigned_operands ? LLVMIntUGE : LLVMIntSGE; break;
          default: fprintf(stderr, "invalid comparison\n"); exit(1);
        }

        return LLVMBuildICmp(cg->builder, predicate, left, right, "cmptmp");
      }

      if (!type_is_numeric(expected)) {
        fprintf(stderr, "cannot implicitly convert numeric expression to %s\n",
                type_name(expected));
        exit(1);
      }

      LLVMValueRef left = codegen_expr(cg, expr->binary.left, expected);
      LLVMValueRef right = codegen_expr(cg, expr->binary.right, expected);

      if (type_is_float(expected)) {
        switch (expr->binary.op) {
          case BIN_ADD: return LLVMBuildFAdd(cg->builder, left, right, "faddtmp");
          case BIN_SUB: return LLVMBuildFSub(cg->builder, left, right, "fsubtmp");
          case BIN_MUL: return LLVMBuildFMul(cg->builder, left, right, "fmultmp");
          case BIN_DIV: return LLVMBuildFDiv(cg->builder, left, right, "fdivtmp");
          default: fprintf(stderr, "floating-point operator not supported\n"); exit(1);
        }
      }

      switch (expr->binary.op) {
        case BIN_ADD:
          return LLVMBuildAdd(cg->builder, left, right, "addtmp");
        case BIN_SUB:
          return LLVMBuildSub(cg->builder, left, right, "subtmp");
        case BIN_MUL:
          return LLVMBuildMul(cg->builder, left, right, "multmp");
        case BIN_DIV:
          return codegen_divrem(cg, left, right, expected, FALSE);
        case BIN_MOD:
          return codegen_divrem(cg, left, right, expected, TRUE);
        default:
          fprintf(stderr, "unknown binary operator\n");
          exit(1);
      }
    }

    default:
      fprintf(stderr, "expr kind not supported: %d\n", expr->kind);
      exit(1);
  }
}

// Calls are resolved using declarations registered before function bodies.
// All arguments are evaluated left-to-right into the callee's expected types.
// Emit an LLVM aggregate value; storing it copies the struct into its destination.
internal LLVMValueRef codegen_union_first(struct Codegen* cg, struct StructField* field, LLVMValueRef value) {
  if (!field->is_pointer) {
    if (field->type == TYPE_BOOL)
      return LLVMBuildZExt(cg->builder, value, codegen_type(cg, TYPE_U8), "union.bool");
    if (field->type == TYPE_R32 || field->type == TYPE_R64)
      return LLVMBuildBitCast(cg->builder, value, codegen_type(cg,
        field->type == TYPE_R32 ? TYPE_U32 : TYPE_U64), "union.bits");
  }
  return value;
}

internal LLVMValueRef codegen_matrix_columns(struct Codegen* cg, struct CodegenStruct* def,
    enum BinaryOp op, LLVMValueRef a, LLVMValueRef b, unsigned scalar_side) {
  enum TypeKind column = def->definition->fields[0].type;
  LLVMValueRef result = LLVMGetUndef(def->llvm_type);
  for (unsigned c = 0; c < (unsigned)def->definition->field_count; c++) {
    LLVMValueRef x = scalar_side == 1 || (op == BIN_MUL && !scalar_side) ? a
      : LLVMBuildExtractValue(cg->builder, a, c, "matrix.left");
    LLVMValueRef y = scalar_side == 2 ? b : LLVMBuildExtractValue(cg->builder, b, c, "matrix.right");
    LLVMValueRef v = op == BIN_MUL && !scalar_side
      ? codegen_matrix_vector_values(cg, column, a, y, FALSE)
      : codegen_vector_binary(cg, column, op, x, y);
    result = LLVMBuildInsertValue(cg->builder, result, v, c, "matrix.result");
  }
  return result;
}

internal void codegen_matrix_update(struct Codegen* cg, LLVMValueRef address,
    const char* name, enum AssignOp op, struct Ast* rhs) {
  struct CodegenStruct* def = structs_find(cg, name);
  enum BinaryOp binary;
  if (!assign_binary_op(op, &binary)) { fprintf(stderr, "unsupported matrix update\n"); exit(1); }
  LLVMValueRef old = LLVMBuildLoad2(cg->builder, def->llvm_type, address, "matrix.old");
  b8 scalar = (op == ASSIGN_MUL && !rhs->matrix_update_operand) || op == ASSIGN_DIV;
  LLVMValueRef amount = scalar ? codegen_vector_operand(cg, rhs, def->definition->fields[0].type)
    : codegen_struct_expr(cg, rhs, name);
  LLVMValueRef result = codegen_matrix_columns(cg, def, binary, old, amount, scalar ? 2 : 0);
  LLVMBuildStore(cg->builder, result, address);
}

internal void codegen_struct_update(struct Codegen* cg, LLVMValueRef address,
    const char* name, enum AssignOp op, struct Ast* rhs, struct Ast* sig) {
  if (!sig) { codegen_matrix_update(cg, address, name, op, rhs); return; }
  struct CodegenStruct* def = structs_find(cg, name);
  LLVMValueRef args[2];
  args[0] = LLVMBuildLoad2(cg->builder, def->llvm_type, address, "custom.update.old");
  struct Parameter* p = &sig->function.parameters[1];
  args[1] = p->type == TYPE_STRUCT
    ? codegen_struct_expr(cg, rhs, structs_resolve(cg, p->struct_name, p->struct_tagged)->name)
    : codegen_expr(cg, rhs, p->type);
  struct Function* fn = functions_find(cg, sig->function_link_name ? sig->function_link_name : sig->function.name);
  LLVMValueRef result = LLVMBuildCall2(cg->builder, fn->llvm_type, fn->llvm_fn, args, 2, "custom.update");
  LLVMBuildStore(cg->builder, result, address);
}

internal LLVMValueRef codegen_alloca(struct Codegen* cg, LLVMTypeRef type, const char* name);
internal void codegen_array_value(struct Codegen* cg, LLVMValueRef dest,
    enum TypeKind type, const char* struct_name, i64 length, struct Ast* expr);

internal LLVMValueRef codegen_inline_array(struct Codegen* cg, enum TypeKind type,
    const char* name, i64 length, struct Ast* expr) {
  b8 pointers = shape_is_pointer_array(length);
  LLVMTypeRef element = pointers ? LLVMPointerTypeInContext(cg->context, 0)
    : codegen_declared_type(cg, type, name, TRUE);
  LLVMTypeRef array = codegen_shaped_array(element, length);
  if (expr->kind == AST_ARRAY_LITERAL) {
    LLVMValueRef value = LLVMGetUndef(array);
    for (int i = 0; i < expr->struct_literal.count; i++) {
      struct Ast* item = expr->struct_literal.values[i];
      LLVMValueRef member = shape_is_multi_array(length) ? codegen_inline_array(cg, type, name, shape_deref(length), item)
        : pointers ? codegen_pointer_expr(cg, item)
        : type == TYPE_STRUCT ? codegen_struct_expr(cg, item, name)
                                               : codegen_expr(cg, item, type);
      value = LLVMBuildInsertValue(cg->builder, value, member, (unsigned)i, "inline.array.init");
    }
    return value;
  }
  if (expr->kind == AST_IDENT || expr->kind == AST_FIELD || expr->kind == AST_INDEX) {
    struct PlaceType source = codegen_place_type(cg, expr);
    if (source.array_length > 0 && (!pointers || shape_is_pointer_array(source.array_length)))
      return LLVMBuildLoad2(cg->builder, array, codegen_pointer_expr(cg, expr), "inline.array.copy");
  }
  if (expr->kind == AST_CALL && expr->call.signature->function.return_shape > 0)
    return codegen_call(cg, expr);
  LLVMValueRef slot = codegen_alloca(cg, array, "inline.array.fill");
  codegen_array_value(cg, slot, type, name, length, expr);
  return LLVMBuildLoad2(cg->builder, array, slot, "inline.array.value");
}

internal LLVMValueRef codegen_struct_expr(struct Codegen* cg, struct Ast* expr,
                                          const char* struct_name) {
  struct CodegenStruct* expected = structs_find(cg, struct_name);
  if (!expected) { fprintf(stderr, "unknown struct type\n"); exit(1); }
  if (expr->kind == AST_SWITCH_EXPR) return codegen_switch(cg, expr, expected->llvm_type, struct_name);
  if (expr->kind == AST_BINARY && struct_is_native_matrix(expected->definition)) {
    unsigned side = expr->binary.matrix_scalar_side;
    enum TypeKind column = expected->definition->fields[0].type;
    LLVMValueRef a = side == 1 ? codegen_vector_operand(cg, expr->binary.left, column)
      : codegen_struct_expr(cg, expr->binary.left, struct_name);
    LLVMValueRef b = side == 2 ? codegen_vector_operand(cg, expr->binary.right, column)
      : codegen_struct_expr(cg, expr->binary.right, struct_name);
    return codegen_matrix_columns(cg, expected, expr->binary.op, a, b, side);
  }
  if (expr->kind == AST_STRUCT_LITERAL) {
    struct StructDef* def = expected->definition;
    int count = def->is_union ? 1 : def->field_count;
    if (expr->struct_literal.count != count) {
      fprintf(stderr, "struct initializer field count mismatch\n"); exit(1);
    }
    LLVMValueRef value = def->is_union ? LLVMConstNull(expected->llvm_type) : LLVMGetUndef(expected->llvm_type);
    for (int i = 0; i < count; i++) {
      struct StructField* field = &def->fields[i];
      LLVMValueRef member;
      if (field->is_pointer) {
        member = codegen_pointer_expr(cg, expr->struct_literal.values[i]);
      } else if (field->array_length > 0) {
        struct CodegenStruct* nested = field->type == TYPE_STRUCT
          ? structs_resolve(cg, field->struct_name, field->struct_tagged) : NULL;
        member = codegen_inline_array(cg, field->type, nested ? nested->name : NULL,
          field->array_length, expr->struct_literal.values[i]);
      } else if (field->type == TYPE_STRUCT) {
        struct CodegenStruct* nested = structs_resolve(cg,
          field->struct_name, field->struct_tagged);
        member = codegen_struct_expr(cg, expr->struct_literal.values[i], nested->name);
      } else {
        member = codegen_expr(cg, expr->struct_literal.values[i], field->type);
      }
      if (def->is_union) member = codegen_union_first(cg, field, member);
      value = LLVMBuildInsertValue(cg->builder, value, member,
        def->is_union ? 1U : codegen_field_index(def, (unsigned)i), "struct.init.value");
    }
    return value;
  }
  const char* actual_name = NULL;
  LLVMValueRef value;
  if (expr->kind == AST_IDENT || expr->kind == AST_INDEX || expr->kind == AST_FIELD) {
    struct PlaceType place = codegen_place_type(cg, expr);
    if (place.type != TYPE_STRUCT || place.array_length) {
      fprintf(stderr, "expected struct value\n"); exit(1);
    }
    actual_name = place.struct_name;
    struct CodegenStruct* def = structs_find(cg, actual_name);
    struct CodegenStruct* storage = codegen_soa_selection(cg, expr);
    if (storage && struct_is_split_view(storage->definition)) {
      value = codegen_soa_view_record(cg, storage, expr, NULL);
    } else if (storage) {
      LLVMValueRef base;
      LLVMValueRef index = codegen_soa_index(cg, expr, &storage, &base);
      value = codegen_record_gather(cg, storage, def, base, index);
    } else value = LLVMBuildLoad2(cg->builder, def->llvm_type,
      codegen_place_address(cg, expr), "struct.copy");
  } else if (expr->kind == AST_CALL) {
    struct Ast* fn = expr->call.signature;
    if (!fn || fn->function.return_type != TYPE_STRUCT) {
      fprintf(stderr, "expected struct value\n"); exit(1);
    }
    struct CodegenStruct* def = structs_resolve(cg,
      fn->function.return_struct_name,
      fn->function.return_struct_tagged);
    actual_name = def->name;
    value = codegen_call(cg, expr);
  } else {
    fprintf(stderr, "expected struct value\n"); exit(1);
  }
  if (strcmp(actual_name, struct_name) != 0) {
    fprintf(stderr, "incompatible struct types\n"); exit(1);
  }
  return value;
}

internal LLVMTypeRef codegen_signature(struct Codegen* cg, struct Ast* sig) {
  LLVMTypeRef small_args[32];
  int count = sig->function.parameter_count;
  struct CompilerArenaMark mark = compiler_arena_mark(cg->scratch);
  LLVMTypeRef* args = count <= 32 ? small_args :
    backend_alloc(cg->scratch, (size_t)count, sizeof(*args), FALSE);
  for (int i = 0; i < count; i++) {
    struct Parameter* param = &sig->function.parameters[i];
    args[i] = param->array_length ? LLVMPointerTypeInContext(cg->context, 0) :
      codegen_declared_type(cg, param->type, param->struct_name, param->struct_tagged);
  }
  LLVMTypeRef result = shape_is_pointer(sig->function.return_shape) ? LLVMPointerTypeInContext(cg->context, 0) :
    codegen_declared_type(cg, sig->function.return_type, sig->function.return_struct_name,
      sig->function.return_struct_tagged);
  if (sig->function.return_shape > 0) result = LLVMArrayType2(result, (u64)sig->function.return_shape);
  LLVMTypeRef signature = LLVMFunctionType(result, count ? args : NULL, (unsigned)count, false);
  if (count > 32) compiler_arena_rewind(cg->scratch, mark);
  return signature;
}

internal LLVMAtomicOrdering codegen_atomic_order(enum MemoryOrder order) {
  switch (order) {
    case ORDER_RELAXED: return LLVMAtomicOrderingMonotonic;
    case ORDER_ACQUIRE: return LLVMAtomicOrderingAcquire;
    case ORDER_RELEASE: return LLVMAtomicOrderingRelease;
    case ORDER_ACQ_REL: return LLVMAtomicOrderingAcquireRelease;
    case ORDER_SEQ_CST: return LLVMAtomicOrderingSequentiallyConsistent;
  }
  abort();
}

internal LLVMValueRef codegen_atomic(struct Codegen* cg, struct Ast* call) {
  enum AtomicOp op = call->call.atomic_op;
  LLVMAtomicOrdering order = codegen_atomic_order(call->call.atomic_order);
  if (op == ATOMIC_FENCE) return LLVMBuildFence(cg->builder, order, false, "");
  enum TypeKind type = call->call.atomic_type;
  LLVMTypeRef llvm_type = call->call.atomic_pointer ? LLVMPointerTypeInContext(cg->context, 0) : codegen_type(cg, type);
  unsigned align = call->call.atomic_pointer ? (unsigned)LLVMABISizeOfType(cg->target_data, llvm_type) : (unsigned)type_width(type) / 8;
  LLVMValueRef ptr = codegen_pointer_expr(cg, call->call.args[0]);
  if (op == ATOMIC_LOAD) {
    LLVMValueRef value = LLVMBuildLoad2(cg->builder, llvm_type, ptr, "atomic.load");
    LLVMSetAlignment(value, align);
    LLVMSetOrdering(value, order);
    return value;
  }
  LLVMValueRef value = call->call.atomic_pointer ? codegen_pointer_expr(cg, call->call.args[1]) : codegen_expr(cg, call->call.args[1], type);
  if (op == ATOMIC_STORE) {
    LLVMValueRef store = LLVMBuildStore(cg->builder, value, ptr);
    LLVMSetAlignment(store, align);
    LLVMSetOrdering(store, order);
    return store;
  }
  if (op == ATOMIC_COMPARE_EXCHANGE) {
    LLVMValueRef desired = call->call.atomic_pointer ? codegen_pointer_expr(cg, call->call.args[2]) : codegen_expr(cg, call->call.args[2], type);
    LLVMValueRef pair = LLVMBuildAtomicCmpXchg(cg->builder, ptr, value, desired,
      order, codegen_atomic_order(call->call.atomic_failure_order), false);
    LLVMSetWeak(pair, false);
    LLVMSetAlignment(pair, align);
    return LLVMBuildExtractValue(cg->builder, pair, 0, "atomic.observed");
  }
  LLVMAtomicRMWBinOp operation;
  switch (op) {
    case ATOMIC_EXCHANGE: operation = LLVMAtomicRMWBinOpXchg; break;
    case ATOMIC_ADD: operation = LLVMAtomicRMWBinOpAdd; break;
    case ATOMIC_SUB: operation = LLVMAtomicRMWBinOpSub; break;
    case ATOMIC_AND: operation = LLVMAtomicRMWBinOpAnd; break;
    case ATOMIC_OR: operation = LLVMAtomicRMWBinOpOr; break;
    case ATOMIC_XOR: operation = LLVMAtomicRMWBinOpXor; break;
    default: abort();
  }
  LLVMValueRef old = LLVMBuildAtomicRMW(cg->builder, operation, ptr, value, order, false);
  LLVMSetAlignment(old, align);
  return old;
}

// Pairwise adjacent lanes, without reassociation or fused multiply-add.
internal LLVMValueRef codegen_reduce_value(struct Codegen* cg, LLVMValueRef value,
    enum TypeKind element, unsigned lanes, enum VectorReduction op) {
  b8 real = type_is_float(element);
  while (lanes > 1) {
    unsigned half = lanes / 2;
    unsigned tail = lanes & 1;
    LLVMValueRef last = tail ? LLVMBuildExtractElement(cg->builder, value,
      LLVMConstInt(cg->i32, lanes - 1, false), "reduce.tail") : NULL;
    LLVMValueRef even[32], odd[32];
    for (unsigned i = 0; i < half; i++) {
      even[i] = LLVMConstInt(cg->i32, 2*i, false);
      odd[i] = LLVMConstInt(cg->i32, 2*i+1, false);
    }
    LLVMTypeRef vt = codegen_type(cg, type_vector(element, lanes));
    LLVMValueRef undef = LLVMGetUndef(vt);
    LLVMValueRef a = LLVMBuildShuffleVector(cg->builder, value, undef, LLVMConstVector(even, half), "reduce.even");
    LLVMValueRef b = LLVMBuildShuffleVector(cg->builder, value, undef, LLVMConstVector(odd, half), "reduce.odd");
    if (op == VECTOR_REDUCE_ADD)
      value = real ? LLVMBuildFAdd(cg->builder, a, b, "reduce.add") : LLVMBuildAdd(cg->builder, a, b, "reduce.add");
    else if (op == VECTOR_REDUCE_ANY)
      value = LLVMBuildOr(cg->builder, a, b, "reduce.any");
    else if (op == VECTOR_REDUCE_ALL)
      value = LLVMBuildAnd(cg->builder, a, b, "reduce.all");
    else {
      b8 min = op == VECTOR_REDUCE_MIN;
      if (real) {
        LLVMValueRef choose = LLVMBuildFCmp(cg->builder, min ? LLVMRealOLT : LLVMRealOGT, a, b, "reduce.compare");
        value = LLVMBuildSelect(cg->builder, choose, a, b, "reduce.extreme");
        // Equal non-NaN values have identical bits except for signed zero.
        // OR chooses -0 for min; AND chooses +0 for max.
        LLVMTypeRef bits = LLVMVectorType(codegen_type(cg, element == TYPE_R32 ? TYPE_U32 : TYPE_U64), half);
        LLVMValueRef ai = LLVMBuildBitCast(cg->builder, a, bits, "reduce.bits");
        LLVMValueRef bi = LLVMBuildBitCast(cg->builder, b, bits, "reduce.bits");
        LLVMValueRef tie = min ? LLVMBuildOr(cg->builder, ai, bi, "reduce.tie")
                               : LLVMBuildAnd(cg->builder, ai, bi, "reduce.tie");
        tie = LLVMBuildBitCast(cg->builder, tie, LLVMVectorType(codegen_type(cg, element), half), "reduce.equal");
        LLVMValueRef equal = LLVMBuildFCmp(cg->builder, LLVMRealOEQ, a, b, "reduce.equal.test");
        value = LLVMBuildSelect(cg->builder, equal, tie, value, "reduce.signed.zero");
        // The ordered comparison already selects b when b is NaN.
        // Explicitly propagate a NaN in a as well.
        LLVMValueRef nan = LLVMBuildFCmp(cg->builder, LLVMRealUNE, a, a, "reduce.nan");
        value = LLVMBuildSelect(cg->builder, nan, a, value, "reduce.propagate.nan");
      } else {
        LLVMIntPredicate pred = type_is_unsigned(element)
          ? (min ? LLVMIntULT : LLVMIntUGT) : (min ? LLVMIntSLT : LLVMIntSGT);
        LLVMValueRef choose = LLVMBuildICmp(cg->builder, pred, a, b, "reduce.compare");
        value = LLVMBuildSelect(cg->builder, choose, a, b, "reduce.extreme");
      }
    }
    if (tail) {
      // Carry the unpaired lane forward unchanged; do not pad with an
      // arithmetic identity (which could change signed zero or NaN behavior).
      LLVMValueRef indices[33];
      for (unsigned i = 0; i < half; i++)
        indices[i] = LLVMConstInt(cg->i32, i, false);
      indices[half] = LLVMGetUndef(cg->i32);
      value = LLVMBuildShuffleVector(cg->builder, value, LLVMGetUndef(LLVMTypeOf(value)),
        LLVMConstVector(indices, half + 1), "reduce.carry");
      value = LLVMBuildInsertElement(cg->builder, value, last,
        LLVMConstInt(cg->i32, half, false), "reduce.append");
    }
    lanes = half + tail;
  }
  LLVMValueRef result = LLVMBuildExtractElement(cg->builder, value, LLVMConstInt(cg->i32, 0, false), "reduce.result");
  return element == TYPE_BOOL ? LLVMBuildTrunc(cg->builder, result, cg->i1, "reduce.bool") : result;
}

internal LLVMValueRef codegen_unary_math(struct Codegen* cg, const char* name,
    LLVMTypeRef type, LLVMValueRef value, b8 overloaded) {
  unsigned id = LLVMLookupIntrinsicID(name, strlen(name));
  LLVMValueRef fn = LLVMGetIntrinsicDeclaration(cg->mod, id, overloaded ? &type : NULL, overloaded ? 1 : 0);
  LLVMTypeRef fn_type = LLVMFunctionType(type, &type, 1, false);
  return LLVMBuildCall2(cg->builder, fn_type, fn, &value, 1, "math.result");
}

internal LLVMValueRef codegen_geometry_splat(struct Codegen* cg, LLVMTypeRef type,
    unsigned lanes, LLVMValueRef scalar) {
  LLVMValueRef seed = LLVMBuildInsertElement(cg->builder, LLVMGetUndef(type), scalar,
    LLVMConstInt(cg->i32, 0, false), "geometry.seed");
  return LLVMBuildShuffleVector(cg->builder, seed, LLVMGetUndef(type),
    LLVMConstNull(LLVMVectorType(cg->i32, lanes)), "geometry.splat");
}

internal LLVMValueRef codegen_surface_math(struct Codegen* cg, struct Ast* call,
    enum TypeKind source, LLVMValueRef a, LLVMValueRef b) {
  enum VectorReduction op = call->call.vector_reduction;
  enum TypeKind e = type_vector_element(source);
  unsigned lanes = type_vector_lanes(source);
  LLVMTypeRef vt = LLVMTypeOf(a), et = codegen_type(cg, e);
  if (op == VECTOR_LERP) {
    LLVMValueRef t = codegen_vector_operand(cg, call->call.args[2], source);
    LLVMValueRef delta = LLVMBuildFSub(cg->builder, b, a, "lerp.delta");
    LLVMValueRef weighted = LLVMBuildFMul(cg->builder, delta, t, "lerp.weighted");
    return LLVMBuildFAdd(cg->builder, a, weighted, "lerp.result");
  }
  LLVMValueRef eta = op == VECTOR_REFRACT ? codegen_expr(cg, call->call.args[2], e) : NULL;
  LLVMValueRef product = LLVMBuildFMul(cg->builder, a, b, "surface.product");
  LLVMValueRef d = codegen_reduce_value(cg, product, e, lanes, VECTOR_REDUCE_ADD);
  if (op == VECTOR_REFLECT) {
    LLVMValueRef scale = LLVMBuildFMul(cg->builder, LLVMConstReal(et, 2.0), d, "reflect.scale");
    LLVMValueRef weighted = LLVMBuildFMul(cg->builder, codegen_geometry_splat(cg, vt, lanes, scale), b, "reflect.normal");
    return LLVMBuildFSub(cg->builder, a, weighted, "reflect.result");
  }
  LLVMValueRef one = LLVMConstReal(et, 1.0), zero = LLVMConstNull(et);
  LLVMValueRef eta2 = LLVMBuildFMul(cg->builder, eta, eta, "refract.eta2");
  LLVMValueRef d2 = LLVMBuildFMul(cg->builder, d, d, "refract.dot2");
  LLVMValueRef remainder = LLVMBuildFSub(cg->builder, one, d2, "refract.remainder");
  LLVMValueRef weighted = LLVMBuildFMul(cg->builder, eta2, remainder, "refract.weighted");
  LLVMValueRef k = LLVMBuildFSub(cg->builder, one, weighted, "refract.k");
  // Ordered comparison preserves NaN propagation. Avoid sqrt of negative k.
  LLVMValueRef tir = LLVMBuildFCmp(cg->builder, LLVMRealOLT, k, zero, "refract.tir");
  LLVMValueRef safe_k = LLVMBuildSelect(cg->builder, tir, zero, k, "refract.safe_k");
  LLVMValueRef root = codegen_unary_math(cg, "llvm.sqrt", et, safe_k, TRUE);
  LLVMValueRef ed = LLVMBuildFMul(cg->builder, eta, d, "refract.eta_dot");
  LLVMValueRef scale = LLVMBuildFAdd(cg->builder, ed, root, "refract.scale");
  LLVMValueRef left = LLVMBuildFMul(cg->builder, codegen_geometry_splat(cg, vt, lanes, eta), a, "refract.incident");
  LLVMValueRef right = LLVMBuildFMul(cg->builder, codegen_geometry_splat(cg, vt, lanes, scale), b, "refract.normal");
  LLVMValueRef result = LLVMBuildFSub(cg->builder, left, right, "refract.result");
  return LLVMBuildSelect(cg->builder, tir, LLVMConstNull(vt), result, "refract.select");
}

internal LLVMValueRef codegen_vector_reduction(struct Codegen* cg, struct Ast* call) {
  enum VectorReduction op = call->call.vector_reduction;
  enum TypeKind source = infer_expr_type(cg, call->call.args[0]);
  enum TypeKind element = type_vector_element(source);
  unsigned lanes = type_vector_lanes(source);
  LLVMValueRef a = codegen_expr(cg, call->call.args[0], source), b = NULL;
  if (op == VECTOR_REDUCE_DOT || op == VECTOR_DISTANCE || op >= VECTOR_CROSS)
    b = codegen_expr(cg, call->call.args[1], source);
  if (op >= VECTOR_REFLECT) return codegen_surface_math(cg, call, source, a, b);
  if (op == VECTOR_CROSS) {
    LLVMValueRef j[3], k[3];
    for (unsigned i = 0; i < 3; i++) {
      j[i] = LLVMConstInt(cg->i32, (i + 1) % 3, false);
      k[i] = LLVMConstInt(cg->i32, (i + 2) % 3, false);
    }
    LLVMValueRef jm = LLVMConstVector(j, 3), km = LLVMConstVector(k, 3);
    LLVMValueRef undef = LLVMGetUndef(LLVMTypeOf(a));
    LLVMValueRef aj = LLVMBuildShuffleVector(cg->builder, a, undef, jm, "cross.aj");
    LLVMValueRef ak = LLVMBuildShuffleVector(cg->builder, a, undef, km, "cross.ak");
    LLVMValueRef bj = LLVMBuildShuffleVector(cg->builder, b, undef, jm, "cross.bj");
    LLVMValueRef bk = LLVMBuildShuffleVector(cg->builder, b, undef, km, "cross.bk");
    LLVMValueRef left = LLVMBuildFMul(cg->builder, aj, bk, "cross.left");
    LLVMValueRef right = LLVMBuildFMul(cg->builder, ak, bj, "cross.right");
    return LLVMBuildFSub(cg->builder, left, right, "cross.result");
  }
  if (op == VECTOR_REDUCE_DOT) {
    LLVMValueRef product = type_is_float(element) ? LLVMBuildFMul(cg->builder, a, b, "dot.mul")
      : LLVMBuildMul(cg->builder, a, b, "dot.mul");
    return codegen_reduce_value(cg, product, element, lanes, VECTOR_REDUCE_ADD);
  }
  if (op >= VECTOR_LENGTH_SQUARED) {
    LLVMValueRef v = op == VECTOR_DISTANCE ? LLVMBuildFSub(cg->builder, a, b, "distance.delta") : a;
    LLVMValueRef squares = LLVMBuildFMul(cg->builder, v, v, "length.squares");
    LLVMValueRef sum = codegen_reduce_value(cg, squares, element, lanes, VECTOR_REDUCE_ADD);
    if (op == VECTOR_LENGTH_SQUARED) return sum;
    LLVMValueRef length = codegen_unary_math(cg, "llvm.sqrt", codegen_type(cg, element), sum, TRUE);
    if (op != VECTOR_NORMALIZE) return length;
    LLVMValueRef splat = LLVMBuildInsertElement(cg->builder, LLVMGetUndef(LLVMTypeOf(a)), length,
      LLVMConstInt(cg->i32, 0, false), "normalize.length");
    splat = LLVMBuildShuffleVector(cg->builder, splat, LLVMGetUndef(LLVMTypeOf(a)),
      LLVMConstNull(LLVMVectorType(cg->i32, lanes)), "normalize.splat");
    return LLVMBuildFDiv(cg->builder, a, splat, "normalize.result");
  }
  return codegen_reduce_value(cg, a, element, lanes, op);
}

// Match the reduction extrema contract, including NaNs and signed zeros.
internal LLVMValueRef codegen_limit_pair(struct Codegen* cg, enum TypeKind e,
    unsigned lanes, b8 min, LLVMValueRef a, LLVMValueRef b) {
  if (!type_is_float(e)) {
    LLVMIntPredicate pred = type_is_unsigned(e) ? (min ? LLVMIntULT : LLVMIntUGT)
      : (min ? LLVMIntSLT : LLVMIntSGT);
    return LLVMBuildSelect(cg->builder, LLVMBuildICmp(cg->builder, pred, a, b, "limit.compare"), a, b, "limit.extreme");
  }
  LLVMValueRef choose = LLVMBuildFCmp(cg->builder, min ? LLVMRealOLT : LLVMRealOGT, a, b, "limit.compare");
  LLVMValueRef value = LLVMBuildSelect(cg->builder, choose, a, b, "limit.extreme");
  LLVMTypeRef bits = codegen_type(cg, e == TYPE_R32 ? TYPE_U32 : TYPE_U64);
  if (lanes) bits = LLVMVectorType(bits, lanes);
  LLVMValueRef ai = LLVMBuildBitCast(cg->builder, a, bits, "limit.bits");
  LLVMValueRef bi = LLVMBuildBitCast(cg->builder, b, bits, "limit.bits");
  LLVMValueRef tie = min ? LLVMBuildOr(cg->builder, ai, bi, "limit.tie")
    : LLVMBuildAnd(cg->builder, ai, bi, "limit.tie");
  tie = LLVMBuildBitCast(cg->builder, tie, LLVMTypeOf(a), "limit.equal");
  value = LLVMBuildSelect(cg->builder, LLVMBuildFCmp(cg->builder, LLVMRealOEQ, a, b, "limit.equal.test"), tie, value, "limit.signed.zero");
  return LLVMBuildSelect(cg->builder, LLVMBuildFCmp(cg->builder, LLVMRealUNE, a, a, "limit.nan"), a, value, "limit.propagate.nan");
}

internal LLVMValueRef codegen_limits(struct Codegen* cg, struct Ast* call, enum TypeKind type) {
  enum MathIntrinsic op = call->call.math_intrinsic;
  unsigned lanes = type_is_vector(type) ? type_vector_lanes(type) : 0;
  enum TypeKind e = lanes ? type_vector_element(type) : type;
  LLVMValueRef args[3];
  for (int i = 0; i < call->call.arg_count; i++)
    args[i] = lanes ? codegen_vector_operand(cg, call->call.args[i], type)
                    : codegen_expr(cg, call->call.args[i], type);
  if (op == MATH_MIN || op == MATH_MAX)
    return codegen_limit_pair(cg, e, lanes, op == MATH_MIN, args[0], args[1]);
  if (op == MATH_SATURATE) {
    LLVMTypeRef et = codegen_type(cg, e);
    args[1] = LLVMConstNull(codegen_type(cg, type));
    args[2] = type_is_float(e) ? LLVMConstReal(et, 1.0) : LLVMConstInt(et, 1, false);
    if (lanes) args[2] = codegen_geometry_splat(cg, codegen_type(cg, type), lanes, args[2]);
  }
  LLVMValueRef lower = codegen_limit_pair(cg, e, lanes, FALSE, args[0], args[1]);
  return codegen_limit_pair(cg, e, lanes, TRUE, lower, args[2]);
}

// Use the baseline runtime C ABI for libm operations, even on targets where
// LLVM has no vector transcendental intrinsic. Arguments are evaluated once.
internal LLVMValueRef codegen_real_math(struct Codegen* cg, struct Ast* call, enum TypeKind type) {
  enum MathIntrinsic op = call->call.math_intrinsic;
  unsigned lanes = type_is_vector(type) ? type_vector_lanes(type) : 0;
  enum TypeKind e = lanes ? type_vector_element(type) : type;
  LLVMTypeRef et = codegen_type(cg, e), vt = codegen_type(cg, type);
  LLVMValueRef args[2];
  int count = call->call.arg_count;
  for (int i = 0; i < count; i++)
    args[i] = lanes ? codegen_vector_operand(cg, call->call.args[i], type)
                    : codegen_expr(cg, call->call.args[i], type);
  if (op == MATH_RADIANS || op == MATH_DEGREES) {
    LLVMValueRef factor = LLVMConstReal(et, op == MATH_RADIANS
      ? 0.017453292519943295769236907684886 : 57.295779513082320876798154814105);
    if (lanes) factor = codegen_geometry_splat(cg, vt, lanes, factor);
    return LLVMBuildFMul(cg->builder, args[0], factor, "angle.convert");
  }
  const char* name = NULL;
  switch (op) {
    case MATH_SIN: name = e == TYPE_R32 ? "rt_math_sin_f32" : "rt_math_sin_f64"; break;
    case MATH_COS: name = e == TYPE_R32 ? "rt_math_cos_f32" : "rt_math_cos_f64"; break;
    case MATH_TAN: name = e == TYPE_R32 ? "rt_math_tan_f32" : "rt_math_tan_f64"; break;
    case MATH_ASIN: name = e == TYPE_R32 ? "rt_math_asin_f32" : "rt_math_asin_f64"; break;
    case MATH_ACOS: name = e == TYPE_R32 ? "rt_math_acos_f32" : "rt_math_acos_f64"; break;
    case MATH_ATAN: name = e == TYPE_R32 ? "rt_math_atan_f32" : "rt_math_atan_f64"; break;
    case MATH_EXP: name = e == TYPE_R32 ? "rt_math_exp_f32" : "rt_math_exp_f64"; break;
    case MATH_EXP2: name = e == TYPE_R32 ? "rt_math_exp2_f32" : "rt_math_exp2_f64"; break;
    case MATH_LOG: name = e == TYPE_R32 ? "rt_math_log_f32" : "rt_math_log_f64"; break;
    case MATH_LOG2: name = e == TYPE_R32 ? "rt_math_log2_f32" : "rt_math_log2_f64"; break;
    case MATH_ATAN2: name = e == TYPE_R32 ? "rt_math_atan2_f32" : "rt_math_atan2_f64"; break;
    case MATH_POW: name = e == TYPE_R32 ? "rt_math_pow_f32" : "rt_math_pow_f64"; break;
    default: fprintf(stderr, "unsupported real math intrinsic\n"); exit(1);
  }
  LLVMTypeRef params[] = {et, et};
  LLVMTypeRef fn_type = LLVMFunctionType(et, params, count, false);
  LLVMValueRef fn = LLVMGetNamedFunction(cg->mod, name);
  if (!fn) fn = LLVMAddFunction(cg->mod, name, fn_type);
  if (!lanes) return LLVMBuildCall2(cg->builder, fn_type, fn, args, count, "real.math");
  LLVMValueRef result = LLVMGetUndef(vt);
  for (unsigned i = 0; i < lanes; i++) {
    LLVMValueRef index = LLVMConstInt(cg->i32, i, false), scalar[2];
    for (int j = 0; j < count; j++)
      scalar[j] = LLVMBuildExtractElement(cg->builder, args[j], index, "math.lane");
    LLVMValueRef value = LLVMBuildCall2(cg->builder, fn_type, fn, scalar, count, "real.math");
    result = LLVMBuildInsertElement(cg->builder, result, value, index, "math.result");
  }
  return result;
}

internal LLVMValueRef codegen_math(struct Codegen* cg, struct Ast* call) {
  enum MathIntrinsic op = call->call.math_intrinsic;
  enum TypeKind type = call->call.signature->function.return_type;
  if (op >= MATH_MIN && op <= MATH_SATURATE) return codegen_limits(cg, call, type);
  if (op >= MATH_SIN && op <= MATH_POW) return codegen_real_math(cg, call, type);
  enum TypeKind element = type_is_vector(type) ? type_vector_element(type) : type;
  LLVMTypeRef llvm_type = codegen_type(cg, type);
  LLVMValueRef value = codegen_expr(cg, call->call.args[0], type);
  if (op == MATH_CLZ || op == MATH_CTZ) {
    const char* name = op == MATH_CLZ ? "llvm.ctlz" : "llvm.cttz";
    unsigned id = LLVMLookupIntrinsicID(name, strlen(name));
    LLVMValueRef fn = LLVMGetIntrinsicDeclaration(cg->mod, id, &llvm_type, 1);
    LLVMTypeRef params[] = {llvm_type, cg->i1};
    LLVMValueRef args[] = {value, LLVMConstInt(cg->i1, 0, false)};
    LLVMTypeRef fn_type = LLVMFunctionType(llvm_type, params, 2, false);
    return LLVMBuildCall2(cg->builder, fn_type, fn, args, 2, "bit.count");
  }
  if (op == MATH_POPCOUNT || op == MATH_BITREVERSE || op == MATH_BSWAP) {
    if (op == MATH_BSWAP && type_width(element) == 8) return value;
    const char* name = op == MATH_POPCOUNT ? "llvm.ctpop" :
      op == MATH_BITREVERSE ? "llvm.bitreverse" : "llvm.bswap";
    return codegen_unary_math(cg, name, llvm_type, value, TRUE);
  }
  if (op == MATH_ROTATE_LEFT || op == MATH_ROTATE_RIGHT) {
    struct Ast* count = call->call.args[1];
    enum TypeKind count_type = infer_expr_type(cg, count);
    LLVMValueRef amount = codegen_expr(cg, count, count_type);
    unsigned lanes = type_is_vector(type) ? type_vector_lanes(type) : 0;
    // Funnel shifts reduce counts modulo the element width. Because all
    // integer widths are powers of two, narrowing preserves that remainder.
    if (type_is_vector(count_type)) {
      amount = codegen_numeric_cast(cg, amount, type_vector_element(count_type), element, lanes);
    } else {
      amount = codegen_numeric_cast(cg, amount, count_type, element, 0);
      if (lanes) {
        LLVMValueRef seed = LLVMBuildInsertElement(cg->builder, LLVMGetUndef(llvm_type),
          amount, LLVMConstInt(cg->i32, 0, false), "rotate.seed");
        amount = LLVMBuildShuffleVector(cg->builder, seed, LLVMGetUndef(llvm_type),
          LLVMConstNull(LLVMVectorType(cg->i32, lanes)), "rotate.broadcast");
      }
    }
    const char* name = op == MATH_ROTATE_LEFT ? "llvm.fshl" : "llvm.fshr";
    unsigned id = LLVMLookupIntrinsicID(name, strlen(name));
    LLVMValueRef fn = LLVMGetIntrinsicDeclaration(cg->mod, id, &llvm_type, 1);
    LLVMTypeRef params[] = {llvm_type, llvm_type, llvm_type};
    LLVMValueRef args[] = {value, value, amount};
    LLVMTypeRef fn_type = LLVMFunctionType(llvm_type, params, 3, false);
    return LLVMBuildCall2(cg->builder, fn_type, fn, args, 3, "rotate.result");
  }
  if (op == MATH_SATURATING_ADD || op == MATH_SATURATING_SUB) {
    const char* name = op == MATH_SATURATING_ADD
      ? (type_is_unsigned(element) ? "llvm.uadd.sat" : "llvm.sadd.sat")
      : (type_is_unsigned(element) ? "llvm.usub.sat" : "llvm.ssub.sat");
    LLVMValueRef args[] = {value, codegen_expr(cg, call->call.args[1], type)};
    unsigned id = LLVMLookupIntrinsicID(name, strlen(name));
    LLVMValueRef fn = LLVMGetIntrinsicDeclaration(cg->mod, id, &llvm_type, 1);
    LLVMTypeRef params[] = {llvm_type, llvm_type};
    LLVMTypeRef fn_type = LLVMFunctionType(llvm_type, params, 2, false);
    return LLVMBuildCall2(cg->builder, fn_type, fn, args, 2, "saturating.result");
  }
  if (op == MATH_ABS && type_is_integer(element)) {
    if (type_is_unsigned(element)) return value;
    LLVMValueRef negative = LLVMBuildICmp(cg->builder, LLVMIntSLT, value, LLVMConstNull(llvm_type), "abs.negative");
    return LLVMBuildSelect(cg->builder, negative, LLVMBuildNeg(cg->builder, value, "abs.negate"), value, "abs.result");
  }
  if (op == MATH_RECIPROCAL_APPROX || op == MATH_RSQRT_APPROX) {
    const char* triple = LLVMGetTarget(cg->mod);
    unsigned lanes = type_is_vector(type) ? type_vector_lanes(type) : 1;
    // SSE is mandatory for the x86-64 profiles; never require AVX for estimates.
    if (strncmp(triple, "x86_64-", 7) == 0 || strncmp(triple, "x86_64h-", 8) == 0) {
      LLVMTypeRef packed = codegen_type(cg, type_vector(TYPE_R32, 4));
      const char* name = op == MATH_RECIPROCAL_APPROX ? "llvm.x86.sse.rcp.ps" : "llvm.x86.sse.rsqrt.ps";
      if (lanes == 4) return codegen_unary_math(cg, name, packed, value, FALSE);
      LLVMValueRef result = LLVMGetUndef(llvm_type);
      for (unsigned base = 0; base < lanes; base += 4) {
        LLVMValueRef chunk = LLVMConstNull(packed);
        for (unsigned i = 0; i < 4 && base+i < lanes; i++) {
          LLVMValueRef lane = lanes == 1 ? value : LLVMBuildExtractElement(cg->builder, value,
            LLVMConstInt(cg->i32, base+i, false), "estimate.input");
          chunk = LLVMBuildInsertElement(cg->builder, chunk, lane, LLVMConstInt(cg->i32, i, false), "estimate.pack");
        }
        chunk = codegen_unary_math(cg, name, packed, chunk, FALSE);
        for (unsigned i = 0; i < 4 && base+i < lanes; i++) {
          LLVMValueRef lane = LLVMBuildExtractElement(cg->builder, chunk, LLVMConstInt(cg->i32, i, false), "estimate.output");
          if (lanes == 1) return lane;
          result = LLVMBuildInsertElement(cg->builder, result, lane, LLVMConstInt(cg->i32, base+i, false), "estimate.result");
        }
      }
      return result;
    }
    // Portable fallback: no approximation instruction is assumed.
    if (op == MATH_RSQRT_APPROX) value = codegen_unary_math(cg, "llvm.sqrt", llvm_type, value, TRUE);
    LLVMValueRef one = LLVMConstReal(codegen_type(cg, TYPE_R32), 1.0);
    if (lanes > 1) {
      LLVMValueRef ones[64];
      for (unsigned i = 0; i < lanes; i++) ones[i] = one;
      one = LLVMConstVector(ones, lanes);
    }
    return LLVMBuildFDiv(cg->builder, one, value, "estimate.fallback");
  }
  const char* name = op == MATH_SQRT ? "llvm.sqrt" : op == MATH_ABS ? "llvm.fabs" :
    op == MATH_FLOOR ? "llvm.floor" : op == MATH_CEIL ? "llvm.ceil" :
    op == MATH_TRUNC ? "llvm.trunc" : "llvm.round";
  return codegen_unary_math(cg, name, llvm_type, value, TRUE);
}

// Masks have byte lanes in Ultima storage, but x86 k registers contain
// one bit per lane. Use at least 16 bits for AVX512F's KMOVW; the wider
// types require AVX512BW. Native x86-64 is little-endian (lane 0 = bit 0).
internal LLVMTypeRef codegen_asm_type(struct Codegen* cg, enum TypeKind type) {
  if (!type_is_mask(type)) return codegen_type(cg, type);
  unsigned lanes = type_vector_lanes(type);
  return LLVMIntTypeInContext(cg->context, lanes < 16 ? 16 : lanes);
}

internal LLVMValueRef codegen_asm_pack(struct Codegen* cg, LLVMValueRef value, enum TypeKind type) {
  if (!type_is_mask(type)) return value;
  unsigned lanes = type_vector_lanes(type);
  LLVMValueRef bits = LLVMBuildTrunc(cg->builder, value, LLVMVectorType(cg->i1, lanes), "asm.mask.bits");
  LLVMValueRef packed = LLVMBuildBitCast(cg->builder, bits, LLVMIntTypeInContext(cg->context, lanes), "asm.mask.pack");
  return lanes < 16 ? LLVMBuildZExt(cg->builder, packed, codegen_asm_type(cg, type), "asm.mask.extend") : packed;
}

internal LLVMValueRef codegen_asm_unpack(struct Codegen* cg, LLVMValueRef value, enum TypeKind type) {
  if (!type_is_mask(type)) return value;
  unsigned lanes = type_vector_lanes(type);
  if (lanes < 16) value = LLVMBuildTrunc(cg->builder, value, LLVMIntTypeInContext(cg->context, lanes), "asm.mask.low");
  LLVMValueRef bits = LLVMBuildBitCast(cg->builder, value, LLVMVectorType(cg->i1, lanes), "asm.mask.unpack");
  return LLVMBuildZExt(cg->builder, bits, codegen_type(cg, type), "asm.mask.bytes");
}

// The semantic pass has checked the flattened lane count. Use SSA values,
// not temporary storage, and evaluate arguments once in source order.
internal LLVMValueRef codegen_vector_constructor(struct Codegen* cg, struct Ast* call) {
  enum TypeKind target = call->call.signature->function.return_type;
  enum TypeKind element = type_vector_element(target);
  unsigned lanes = type_vector_lanes(target), at = 0;
  LLVMTypeRef llvm_type = codegen_type(cg, target);
  LLVMValueRef result = LLVMGetUndef(llvm_type);
  for (int i = 0; i < call->call.arg_count; i++) {
    struct Ast* arg = call->call.args[i];
    enum TypeKind source = infer_expr_type(cg, arg);
    LLVMValueRef value = codegen_expr(cg, arg, source);
    if (type_is_vector(source)) {
      unsigned width = type_vector_lanes(source);
      // Full-width conversion can use the native vector cast directly.
      if (call->call.arg_count == 1 && width == lanes)
        return codegen_numeric_cast(cg, value, type_vector_element(source), element, lanes);
      for (unsigned j = 0; j < width && at < lanes; j++, at++) {
        LLVMValueRef lane = LLVMBuildExtractElement(cg->builder, value,
          LLVMConstInt(cg->i32, j, false), "constructor.extract");
        lane = codegen_numeric_cast(cg, lane, type_vector_element(source), element, 0);
        result = LLVMBuildInsertElement(cg->builder, result, lane,
          LLVMConstInt(cg->i32, at, false), "constructor.insert");
      }
    } else {
      value = codegen_numeric_cast(cg, value, source, element, 0);
      result = LLVMBuildInsertElement(cg->builder, result, value,
        LLVMConstInt(cg->i32, at++, false), "constructor.insert");
      if (call->call.arg_count == 1)
        return LLVMBuildShuffleVector(cg->builder, result, LLVMGetUndef(llvm_type),
          LLVMConstNull(LLVMVectorType(cg->i32, lanes)), "constructor.splat");
    }
  }
  return result;
}

// Reuse the precision-specific runtime wrappers used by sin() and cos().
internal LLVMValueRef codegen_rotation_trig(struct Codegen* cg, enum TypeKind element,
    LLVMValueRef angle, b8 sine) {
  const char* name = element == TYPE_R32 ? (sine ? "rt_math_sin_f32" : "rt_math_cos_f32") :
    (sine ? "rt_math_sin_f64" : "rt_math_cos_f64");
  LLVMTypeRef type = codegen_type(cg, element);
  LLVMTypeRef fn_type = LLVMFunctionType(type, &type, 1, false);
  LLVMValueRef fn = LLVMGetNamedFunction(cg->mod, name);
  if (!fn) fn = LLVMAddFunction(cg->mod, name, fn_type);
  return LLVMBuildCall2(cg->builder, fn_type, fn, &angle, 1, "rotation.trig");
}

internal void codegen_matrix_rotation(struct Codegen* cg, struct Ast* call,
    enum TypeKind element, LLVMValueRef* out) {
  enum MatrixConstruction kind = call->call.matrix_constructor;
  LLVMValueRef axis = NULL;
  if (kind == MATRIX_CONSTRUCT_ROTATE)
    axis = codegen_expr(cg, call->call.args[0], type_vector(element, 3));
  LLVMValueRef angle = codegen_expr(cg, call->call.args[kind == MATRIX_CONSTRUCT_ROTATE ? 1 : 0], element);
  LLVMValueRef si = codegen_rotation_trig(cg, element, angle, TRUE);
  LLVMValueRef co = codegen_rotation_trig(cg, element, angle, FALSE);
  LLVMTypeRef scalar = codegen_type(cg, element);
  LLVMValueRef one = LLVMConstReal(scalar, 1.0);
  for (unsigned c = 0; c < 4; c++) for (unsigned r = 0; r < 4; r++)
    out[c*4+r] = c == r ? one : LLVMConstNull(scalar);
  if (kind != MATRIX_CONSTRUCT_ROTATE) {
    unsigned a = (unsigned)(kind - MATRIX_CONSTRUCT_ROTATE_X);
    unsigned i = (a+1)%3, j = (a+2)%3;
    out[i*4+i] = out[j*4+j] = co;
    out[i*4+j] = si;
    out[j*4+i] = LLVMBuildFNeg(cg->builder, si, "rotation.neg");
    return;
  }
  LLVMValueRef x = LLVMBuildExtractElement(cg->builder, axis, LLVMConstInt(cg->i32, 0, false), "rotation.x");
  LLVMValueRef y = LLVMBuildExtractElement(cg->builder, axis, LLVMConstInt(cg->i32, 1, false), "rotation.y");
  LLVMValueRef z = LLVMBuildExtractElement(cg->builder, axis, LLVMConstInt(cg->i32, 2, false), "rotation.z");
#define ROT_MUL LLVMBuildFMul
#define ROT_ADD LLVMBuildFAdd
#define ROT_SUB LLVMBuildFSub
#define ROT_OP(t, op, a, b) LLVMValueRef t = ROT_##op(cg->builder, a, b, "rotation." #op);
#define ROT_STORE(i, t) out[i] = t;
  ULTIMA_ROTATION(ROT_OP, ROT_STORE)
#undef ROT_STORE
#undef ROT_OP
#undef ROT_SUB
#undef ROT_ADD
#undef ROT_MUL
}

internal void codegen_matrix_camera(struct Codegen* cg, struct Ast* call,
    enum TypeKind element, LLVMValueRef* out) {
  enum TypeKind vector = type_vector(element, 3);
  LLVMValueRef eye = codegen_expr(cg, call->call.args[0], vector);
  LLVMValueRef target = codegen_expr(cg, call->call.args[1], vector);
  LLVMValueRef up = codegen_expr(cg, call->call.args[2], vector);
  b8 rh = call->call.matrix_constructor == MATRIX_CONSTRUCT_LOOK_AT_RH;
  LLVMValueRef a = rh ? eye : target, b = rh ? target : eye;
  LLVMTypeRef scalar = codegen_type(cg, element);
#define CAMERA_LANE(v, i) LLVMBuildExtractElement(cg->builder, v, LLVMConstInt(cg->i32, i, false), "camera.lane")
  LLVMValueRef ax = CAMERA_LANE(a, 0), ay = CAMERA_LANE(a, 1), az = CAMERA_LANE(a, 2);
  LLVMValueRef bx = CAMERA_LANE(b, 0), by = CAMERA_LANE(b, 1), bz = CAMERA_LANE(b, 2);
  LLVMValueRef ex = CAMERA_LANE(eye, 0), ey = CAMERA_LANE(eye, 1), ez = CAMERA_LANE(eye, 2);
  LLVMValueRef ux = CAMERA_LANE(up, 0), uy = CAMERA_LANE(up, 1), uz = CAMERA_LANE(up, 2);
#undef CAMERA_LANE
  for (unsigned i = 0; i < 16; i++) out[i] = LLVMConstNull(scalar);
  out[15] = LLVMConstReal(scalar, 1.0);
#define CAMERA_ADD LLVMBuildFAdd
#define CAMERA_SUB LLVMBuildFSub
#define CAMERA_MUL LLVMBuildFMul
#define CAMERA_DIV LLVMBuildFDiv
#define CAMERA_OP(t, op, a, b) LLVMValueRef t = CAMERA_##op(cg->builder, a, b, "camera." #op);
#define CAMERA_ROOT(t, a) LLVMValueRef t = codegen_unary_math(cg, "llvm.sqrt", scalar, a, TRUE);
#define CAMERA_NEG(t, a) LLVMValueRef t = LLVMBuildFNeg(cg->builder, a, "camera.offset");
#define CAMERA_STORE(i, t) out[i] = t;
  ULTIMA_CAMERA(CAMERA_OP, CAMERA_ROOT, CAMERA_NEG, CAMERA_STORE)
#undef CAMERA_STORE
#undef CAMERA_NEG
#undef CAMERA_ROOT
#undef CAMERA_OP
#undef CAMERA_DIV
#undef CAMERA_MUL
#undef CAMERA_SUB
#undef CAMERA_ADD
}

internal void codegen_matrix_perspective(struct Codegen* cg, struct Ast* call,
    enum TypeKind element, LLVMValueRef* out) {
  unsigned mode = (unsigned)(call->call.matrix_constructor - MATRIX_CONSTRUCT_PERSPECTIVE_RH_ZO);
  b8 rh = !(mode & 1), infinite = mode >= 6;
  LLVMTypeRef scalar = codegen_type(cg, element);
  LLVMValueRef args[4] = {NULL};
  for (int i = 0; i < call->call.arg_count; i++) args[i] = codegen_expr(cg, call->call.args[i], element);
  LLVMValueRef fov = args[0], aspect = args[1], near_plane = args[2], far_plane = args[3];
  LLVMValueRef one = LLVMConstReal(scalar, 1.0), half = LLVMConstReal(scalar, 0.5);
  for (unsigned i = 0; i < 16; i++) out[i] = LLVMConstNull(scalar);
  out[11] = LLVMConstReal(scalar, rh ? -1.0 : 1.0);
  const char* name = element == TYPE_R32 ? "rt_math_tan_f32" : "rt_math_tan_f64";
  LLVMTypeRef fn_type = LLVMFunctionType(scalar, &scalar, 1, false);
  LLVMValueRef fn = LLVMGetNamedFunction(cg->mod, name);
  if (!fn) fn = LLVMAddFunction(cg->mod, name, fn_type);
#define PROJ_MUL LLVMBuildFMul
#define PROJ_DIV LLVMBuildFDiv
#define PROJ_ADD LLVMBuildFAdd
#define PROJ_SUB LLVMBuildFSub
#define PROJ_OP(t, op, a, b) LLVMValueRef t = PROJ_##op(cg->builder, a, b, "projection." #op);
#define PROJ_TAN(t, a) LLVMValueRef t = LLVMBuildCall2(cg->builder, fn_type, fn, &a, 1, "projection.tan");
#define PROJ_STORE(i, t) out[i] = t;
#define PROJ_SIGN(t, a) LLVMValueRef t = rh ? LLVMBuildFNeg(cg->builder, a, "projection.sign") : a;
  ULTIMA_PERSPECTIVE_XY(PROJ_OP, PROJ_TAN, PROJ_STORE)
  if (infinite) {
    out[14] = near_plane;
  } else {
    LLVMValueRef far_depth = LLVMConstReal(scalar, mode >= 4 ? 0.0 : 1.0);
    double d = mode >= 4 ? -1.0 : mode >= 2 ? 2.0 : 1.0;
    LLVMValueRef delta = LLVMConstReal(scalar, d), neg_delta = LLVMConstReal(scalar, -d);
    ULTIMA_PERSPECTIVE_FINITE(PROJ_OP, PROJ_STORE, PROJ_SIGN)
  }
#undef PROJ_SIGN
#undef PROJ_STORE
#undef PROJ_TAN
#undef PROJ_OP
#undef PROJ_SUB
#undef PROJ_ADD
#undef PROJ_DIV
#undef PROJ_MUL
}

// Construct the same nominal LLVM aggregate used by ordinary matrix storage.
internal LLVMValueRef codegen_matrix_constructor(struct Codegen* cg, struct Ast* call) {
  struct CodegenStruct* target = structs_find(cg, call->call.signature->function.return_struct_name);
  unsigned n = (unsigned)target->definition->field_count;
  enum TypeKind column = target->definition->fields[0].type;
  enum TypeKind element = type_vector_element(column);
  LLVMTypeRef scalar_type = codegen_type(cg, element);
  LLVMTypeRef column_type = codegen_type(cg, column);
  LLVMValueRef lanes[16];
  if (matrix_is_perspective(call->call.matrix_constructor)) {
    codegen_matrix_perspective(cg, call, element, lanes);
  } else if (call->call.matrix_constructor == MATRIX_CONSTRUCT_LOOK_AT_RH ||
      call->call.matrix_constructor == MATRIX_CONSTRUCT_LOOK_AT_LH) {
    codegen_matrix_camera(cg, call, element, lanes);
  } else if (call->call.matrix_constructor >= MATRIX_CONSTRUCT_ROTATE_X &&
      call->call.matrix_constructor <= MATRIX_CONSTRUCT_ROTATE) {
    codegen_matrix_rotation(cg, call, element, lanes);
  } else if (call->call.matrix_constructor == MATRIX_CONSTRUCT_TRANSLATE ||
      call->call.matrix_constructor == MATRIX_CONSTRUCT_SCALE) {
    LLVMValueRef value = codegen_expr(cg, call->call.args[0], type_vector(element, 3));
    for (unsigned c = 0; c < 4; c++) for (unsigned r = 0; r < 4; r++)
      lanes[c*4+r] = LLVMConstReal(scalar_type, c == r ? 1.0 : 0.0);
    for (unsigned i = 0; i < 3; i++)
      lanes[call->call.matrix_constructor == MATRIX_CONSTRUCT_TRANSLATE ? 12+i : 5*i] =
        LLVMBuildExtractElement(cg->builder, value, LLVMConstInt(cg->i32, i, false), "transform.lane");
  } else if (call->call.matrix_source) {
    struct CodegenStruct* source = structs_find(cg, call->call.matrix_source);
    unsigned m = (unsigned)source->definition->field_count;
    enum TypeKind from = type_vector_element(source->definition->fields[0].type);
    LLVMValueRef value = codegen_struct_expr(cg, call->call.args[0], source->name);
    for (unsigned c = 0; c < n; c++) {
      LLVMValueRef src = c < m ? LLVMBuildExtractValue(cg->builder, value, c, "matrix.column") : NULL;
      for (unsigned row = 0; row < n; row++) {
        if (src && row < m) {
          LLVMValueRef lane = LLVMBuildExtractElement(cg->builder, src,
            LLVMConstInt(cg->i32, row, false), "matrix.extract");
          lanes[c*n+row] = codegen_numeric_cast(cg, lane, from, element, 0);
        } else lanes[c*n+row] = LLVMConstReal(scalar_type, c == row ? 1.0 : 0.0);
      }
    }
  } else {
    unsigned at = 0;
    for (int i = 0; i < call->call.arg_count; i++) {
      struct Ast* arg = call->call.args[i];
      enum TypeKind from = infer_expr_type(cg, arg);
      LLVMValueRef value = codegen_expr(cg, arg, from);
      if (type_is_vector(from)) {
        for (unsigned j = 0; j < type_vector_lanes(from); j++) {
          LLVMValueRef lane = LLVMBuildExtractElement(cg->builder, value,
            LLVMConstInt(cg->i32, j, false), "matrix.extract");
          lanes[at++] = codegen_numeric_cast(cg, lane, type_vector_element(from), element, 0);
        }
      } else {
        value = codegen_numeric_cast(cg, value, from, element, 0);
        if (call->call.arg_count == 1) {
          for (unsigned c = 0; c < n; c++) for (unsigned row = 0; row < n; row++)
            lanes[c*n+row] = c == row ? value : LLVMConstNull(scalar_type);
        } else lanes[at++] = value;
      }
    }
  }
  LLVMValueRef result = LLVMGetUndef(target->llvm_type);
  for (unsigned c = 0; c < n; c++) {
    LLVMValueRef value = LLVMGetUndef(column_type);
    for (unsigned row = 0; row < n; row++)
      value = LLVMBuildInsertElement(cg->builder, value, lanes[c*n+row],
        LLVMConstInt(cg->i32, row, false), "matrix.insert.lane");
    result = LLVMBuildInsertValue(cg->builder, result, value, c, "matrix.insert.column");
  }
  return result;
}

internal LLVMValueRef codegen_matrix_transpose(struct Codegen* cg, struct Ast* call) {
  const char* name = call->call.signature->function.return_struct_name;
  struct CodegenStruct* def = structs_find(cg, name);
  unsigned n = (unsigned)def->definition->field_count;
  LLVMTypeRef column_type = codegen_type(cg, def->definition->fields[0].type);
  LLVMValueRef input = codegen_struct_expr(cg, call->call.args[0], name);
  LLVMValueRef columns[4];
  for (unsigned c = 0; c < n; c++)
    columns[c] = LLVMBuildExtractValue(cg->builder, input, c, "transpose.column");
  LLVMValueRef result = LLVMGetUndef(def->llvm_type);
  for (unsigned c = 0; c < n; c++) {
    LLVMValueRef value = LLVMGetUndef(column_type);
    for (unsigned r = 0; r < n; r++) {
      LLVMValueRef lane = LLVMBuildExtractElement(cg->builder, columns[r],
        LLVMConstInt(cg->i32, c, false), "transpose.extract");
      value = LLVMBuildInsertElement(cg->builder, value, lane,
        LLVMConstInt(cg->i32, r, false), "transpose.insert");
    }
    result = LLVMBuildInsertValue(cg->builder, result, value, c, "transpose.result");
  }
  return result;
}

internal LLVMValueRef codegen_matrix_determinant(struct Codegen* cg, struct Ast* call) {
  const char* name = call->call.matrix_source;
  struct CodegenStruct* def = structs_find(cg, name);
  unsigned n = (unsigned)def->definition->field_count;
  LLVMValueRef input = codegen_struct_expr(cg, call->call.args[0], name);
  LLVMValueRef v[16], result = NULL;
  for (unsigned c = 0; c < n; c++) {
    LLVMValueRef col = LLVMBuildExtractValue(cg->builder, input, c, "det.column");
    for (unsigned r = 0; r < n; r++)
      v[c*n+r] = LLVMBuildExtractElement(cg->builder, col,
        LLVMConstInt(cg->i32, r, false), "det.lane");
  }
#define DET_MUL LLVMBuildFMul
#define DET_ADD LLVMBuildFAdd
#define DET_SUB LLVMBuildFSub
#define DET_OP(t, op, a, b) LLVMValueRef t = DET_##op(cg->builder, a, b, "det." #op);
#define DET_FINISH(t) result = t;
  switch (n) {
    case 2: { ULTIMA_DET2(DET_OP, DET_FINISH) break; }
    case 3: { ULTIMA_DET3(DET_OP, DET_FINISH) break; }
    case 4: { ULTIMA_DET4(DET_OP, DET_FINISH) break; }
    default: fprintf(stderr, "invalid native matrix determinant dimension\n"); exit(1);
  }
#undef DET_FINISH
#undef DET_OP
#undef DET_SUB
#undef DET_ADD
#undef DET_MUL
  return result;
}

// Test IEEE exponent bits instead of relying on floating-point comparison
// semantics for NaNs. Native matrix elements are f32 or f64.
internal LLVMValueRef codegen_inverse_finite(struct Codegen* cg, LLVMValueRef value, b8 wide) {
  LLVMTypeRef bits_type = wide ? cg->i64 : cg->i32;
  LLVMValueRef mask = LLVMConstInt(bits_type, wide ? 0x7ff0000000000000ULL : 0x7f800000ULL, false);
  LLVMValueRef bits = LLVMBuildBitCast(cg->builder, value, bits_type, "inverse.bits");
  return LLVMBuildICmp(cg->builder, LLVMIntNE,
    LLVMBuildAnd(cg->builder, bits, mask, "inverse.exponent"), mask, "inverse.finite");
}

internal LLVMValueRef codegen_matrix_inverse(struct Codegen* cg, struct Ast* call) {
  b8 checked = call->call.arg_count == 2;
  const char* name = checked ? call->call.matrix_source : call->call.signature->function.return_struct_name;
  struct CodegenStruct* def = structs_find(cg, name);
  unsigned n = (unsigned)def->definition->field_count;
  LLVMTypeRef column_type = codegen_type(cg, def->definition->fields[0].type);
  LLVMValueRef input = codegen_struct_expr(cg, call->call.args[0], name);
  // Evaluate the matrix and the destination expression once in source order.
  LLVMValueRef dest = checked ? codegen_pointer_expr(cg, call->call.args[1]) : NULL;
  LLVMValueRef valid = checked ? LLVMBuildICmp(cg->builder, LLVMIntNE, dest,
    LLVMConstNull(LLVMTypeOf(dest)), "inverse.nonnull") : NULL;
  b8 wide = type_vector_element(def->definition->fields[0].type) == TYPE_R64;
  LLVMValueRef v[16], adj[16], det = NULL;
  for (unsigned c = 0; c < n; c++) {
    LLVMValueRef col = LLVMBuildExtractValue(cg->builder, input, c, "inverse.column");
    for (unsigned r = 0; r < n; r++) {
      v[c*n+r] = LLVMBuildExtractElement(cg->builder, col,
        LLVMConstInt(cg->i32, r, false), "inverse.lane");
      if (checked) valid = LLVMBuildAnd(cg->builder, valid,
        codegen_inverse_finite(cg, v[c*n+r], wide), "inverse.input.valid");
    }
  }
#define INV_MUL LLVMBuildFMul
#define INV_ADD LLVMBuildFAdd
#define INV_SUB LLVMBuildFSub
#define INV_OP(t, op, a, b) LLVMValueRef t = INV_##op(cg->builder, a, b, "inverse." #op);
#define INV_NEG(t, a) LLVMValueRef t = LLVMBuildFNeg(cg->builder, a, "inverse.neg");
#define INV_STORE(i, t) adj[i] = t;
#define INV_FINISH(t) det = t;
  switch (n) {
    case 2: { ULTIMA_DET2(INV_OP, INV_FINISH) ULTIMA_ADJ2(INV_OP, INV_NEG, INV_STORE) break; }
    case 3: { ULTIMA_DET3(INV_OP, INV_FINISH) ULTIMA_ADJ3(INV_OP, INV_NEG, INV_STORE) break; }
    case 4: { ULTIMA_DET4(INV_OP, INV_FINISH) ULTIMA_ADJ4(INV_OP, INV_NEG, INV_STORE) break; }
    default: fprintf(stderr, "invalid native matrix inverse dimension\n"); exit(1);
  }
#undef INV_FINISH
#undef INV_STORE
#undef INV_NEG
#undef INV_OP
#undef INV_SUB
#undef INV_ADD
#undef INV_MUL
  if (checked) {
    valid = LLVMBuildAnd(cg->builder, valid, codegen_inverse_finite(cg, det, wide), "inverse.det.finite");
    LLVMTypeRef bits_type = wide ? cg->i64 : cg->i32;
    LLVMValueRef bits = LLVMBuildBitCast(cg->builder, det, bits_type, "inverse.det.bits");
    LLVMValueRef magnitude = LLVMBuildAnd(cg->builder, bits,
      LLVMConstInt(bits_type, wide ? 0x7fffffffffffffffULL : 0x7fffffffULL, false), "inverse.det.magnitude");
    valid = LLVMBuildAnd(cg->builder, valid, LLVMBuildICmp(cg->builder, LLVMIntNE,
      magnitude, LLVMConstNull(bits_type), "inverse.det.nonzero"), "inverse.valid");
    // Avoid a division by zero or a non-finite determinant on failure.
    det = LLVMBuildSelect(cg->builder, valid, det, LLVMConstReal(LLVMTypeOf(det), 1.0), "inverse.safe.det");
  }
  LLVMValueRef divisor = LLVMGetUndef(column_type);
  for (unsigned r = 0; r < n; r++)
    divisor = LLVMBuildInsertElement(cg->builder, divisor, det,
      LLVMConstInt(cg->i32, r, false), "inverse.divisor");
  LLVMValueRef result = LLVMGetUndef(def->llvm_type);
  for (unsigned c = 0; c < n; c++) {
    LLVMValueRef col = LLVMGetUndef(column_type);
    for (unsigned r = 0; r < n; r++)
      col = LLVMBuildInsertElement(cg->builder, col, adj[c*n+r],
        LLVMConstInt(cg->i32, r, false), "inverse.adjugate");
    col = LLVMBuildFDiv(cg->builder, col, divisor, "inverse.divide");
    if (checked) for (unsigned r = 0; r < n; r++) {
      LLVMValueRef lane = LLVMBuildExtractElement(cg->builder, col,
        LLVMConstInt(cg->i32, r, false), "inverse.result.lane");
      valid = LLVMBuildAnd(cg->builder, valid, codegen_inverse_finite(cg, lane, wide), "inverse.result.valid");
    }
    result = LLVMBuildInsertValue(cg->builder, result, col, c, "inverse.result");
  }
  if (checked) {
    LLVMValueRef fn = LLVMGetBasicBlockParent(LLVMGetInsertBlock(cg->builder));
    LLVMBasicBlockRef store = LLVMAppendBasicBlockInContext(cg->context, fn, "inverse.success");
    LLVMBasicBlockRef end = LLVMAppendBasicBlockInContext(cg->context, fn, "inverse.end");
    LLVMBuildCondBr(cg->builder, valid, store, end);
    LLVMPositionBuilderAtEnd(cg->builder, store);
    LLVMBuildStore(cg->builder, result, dest);
    LLVMBuildBr(cg->builder, end);
    LLVMPositionBuilderAtEnd(cg->builder, end);
    return valid;
  }
  return result;
}

// All operands are evaluated before any descriptor store. Failed binding
// has no side effects on the descriptor and never accesses backing memory.
internal LLVMValueRef codegen_view_bind(struct Codegen* cg, struct Ast* call) {
  struct Ast* target = call->call.args[0];
  struct PlaceType place = codegen_pointer_type(cg, target);
  struct CodegenStruct* view = structs_find(cg, place.struct_name);
  LLVMValueRef dest = codegen_pointer_expr(cg, target);
  struct Ast* source = call->call.args[1];
  LLVMValueRef data = codegen_pointer_expr(cg, source);
  LLVMValueRef available = codegen_expr(cg, call->call.args[2], TYPE_USIZE);
  LLVMValueRef length = codegen_expr(cg, call->call.args[3], TYPE_USIZE);
  LLVMTypeRef usize_type = codegen_type(cg, TYPE_USIZE);
  b8 split = struct_is_split_view(view->definition);
  struct CodegenStruct* record = split ? structs_find(cg, split_view_record_tag(view->definition)) : NULL;
  struct StructField* field = &view->definition->fields[0];
  LLVMTypeRef element = split ? codegen_type(cg, TYPE_U8) : codegen_declared_type(cg, field->type, field->struct_name, TRUE);
  u64 stride = LLVMABISizeOfType(cg->target_data, element);
  u64 alignment = split ? codegen_split_view_alignment(cg, view, record) : LLVMABIAlignmentOfType(cg->target_data, element);
  LLVMValueRef zero = LLVMConstNull(usize_type);
  LLVMValueRef address = LLVMBuildPtrToInt(cg->builder, data, usize_type, "bind.address");
  LLVMValueRef aligned = LLVMBuildICmp(cg->builder, LLVMIntEQ,
    LLVMBuildAnd(cg->builder, address, LLVMConstInt(usize_type, alignment - 1, false), "bind.alignment.bits"), zero, "bind.aligned");
  LLVMValueRef nonnull = LLVMBuildICmp(cg->builder, LLVMIntNE, address, zero, "bind.nonnull");
  LLVMValueRef empty = LLVMBuildAnd(cg->builder,
    LLVMBuildICmp(cg->builder, LLVMIntEQ, length, zero, "bind.empty.extent"),
    LLVMBuildICmp(cg->builder, LLVMIntEQ, available, zero, "bind.empty.span"), "bind.empty");
  LLVMValueRef valid = LLVMBuildAnd(cg->builder, aligned,
    LLVMBuildOr(cg->builder, nonnull, empty, "bind.pointer.present"), "bind.pointer.valid");
  // A caller-supplied descriptor pointer may be null or malformed. Do not
  // form descriptor field addresses or write until its numeric range is valid.
  u64 dest_align = LLVMABIAlignmentOfType(cg->target_data, view->llvm_type);
  u64 dest_size = LLVMABISizeOfType(cg->target_data, view->llvm_type);
  LLVMValueRef dest_address = LLVMBuildPtrToInt(cg->builder, dest, usize_type, "bind.dest.address");
  LLVMValueRef dest_nonnull = LLVMBuildICmp(cg->builder, LLVMIntNE, dest_address, zero, "bind.dest.nonnull");
  LLVMValueRef dest_aligned = LLVMBuildICmp(cg->builder, LLVMIntEQ,
    LLVMBuildAnd(cg->builder, dest_address, LLVMConstInt(usize_type, dest_align - 1, false), "bind.dest.bits"),
    zero, "bind.dest.aligned");
  LLVMValueRef dest_fits = LLVMBuildICmp(cg->builder, LLVMIntULE, dest_address,
    LLVMConstInt(usize_type, UINTPTR_MAX - dest_size, false), "bind.dest.fits");
  valid = LLVMBuildAnd(cg->builder, valid,
    LLVMBuildAnd(cg->builder, dest_nonnull,
      LLVMBuildAnd(cg->builder, dest_aligned, dest_fits, "bind.dest.range.valid"), "bind.dest.valid"),
    "bind.all.pointers.valid");
  LLVMValueRef fits, bytes;
  if (split) bytes = codegen_split_view_size(cg, view, record, length, -1, NULL, &fits, NULL);
  else {
    fits = LLVMBuildICmp(cg->builder, LLVMIntULE, length,
      LLVMConstInt(usize_type, stride ? (u64)PTRDIFF_MAX / stride : 0, false), "bind.extent.fits");
    bytes = LLVMBuildMul(cg->builder, length, LLVMConstInt(usize_type, stride, false), "bind.bytes");
  }
  valid = LLVMBuildAnd(cg->builder, valid, fits, "bind.extent.valid");
  valid = LLVMBuildAnd(cg->builder, valid,
    LLVMBuildICmp(cg->builder, LLVMIntULE, bytes, available, "bind.bytes.fit"), "bind.size.valid");
  LLVMValueRef remaining = LLVMBuildSub(cg->builder,
    LLVMConstInt(usize_type, UINTPTR_MAX, false), address, "bind.address.remaining");
  valid = LLVMBuildAnd(cg->builder, valid,
    LLVMBuildICmp(cg->builder, LLVMIntULE, available, remaining, "bind.range.fits"), "bind.range.valid");
  // For a direct bounded array argument, do not accept an advertised span
  // larger than the array. A raw pointer carries no such provenance.
  if (source->kind != AST_NULL) {
    struct PlaceType src = codegen_pointer_type(cg, source);
    if (src.array_length > 0) {
      u64 bound = (u64)src.array_length;
      u64 max_bytes = stride && bound <= (u64)UINTPTR_MAX / stride ? bound * stride : UINTPTR_MAX;
      valid = LLVMBuildAnd(cg->builder, valid,
        LLVMBuildICmp(cg->builder, LLVMIntULE, available,
          LLVMConstInt(usize_type, max_bytes, false), "bind.array.fits"), "bind.array.valid");
    }
  }
  LLVMValueRef fn = LLVMGetBasicBlockParent(LLVMGetInsertBlock(cg->builder));
  LLVMBasicBlockRef store = LLVMAppendBasicBlockInContext(cg->context, fn, "bind.success");
  LLVMBasicBlockRef end = LLVMAppendBasicBlockInContext(cg->context, fn, "bind.end");
  LLVMBuildCondBr(cg->builder, valid, store, end);
  LLVMPositionBuilderAtEnd(cg->builder, store);
  LLVMBuildStore(cg->builder, data,
    LLVMBuildStructGEP2(cg->builder, view->llvm_type, dest, 0, "bind.data.slot"));
  LLVMBuildStore(cg->builder, length,
    LLVMBuildStructGEP2(cg->builder, view->llvm_type, dest, 1, "bind.length.slot"));
  if (split) LLVMBuildStore(cg->builder, length,
    LLVMBuildStructGEP2(cg->builder, view->llvm_type, dest, 2, "bind.extent.slot"));
  LLVMBuildBr(cg->builder, end);
  LLVMPositionBuilderAtEnd(cg->builder, end);
  return valid;
}

// Compiler-side snapshot of a view. LLVM values describe runtime data;
// columns is compiler scratch storage, never a backing allocation.
struct ViewCopyLayout {
  struct CodegenStruct* view;
  struct CodegenStruct* record;
  struct CodegenStruct* block;
  LLVMTypeRef element;
  LLVMValueRef data, length, extent, address, bytes, end, valid, stride;
  LLVMValueRef* columns;
};

internal struct ViewCopyLayout codegen_view_copy_snapshot(struct Codegen* cg, struct Ast* arg) {
  struct ViewCopyLayout l = {0};
  struct PlaceType place = codegen_place_type(cg, arg);
  l.view = structs_find(cg, place.struct_name);
  struct StructDef* def = l.view->definition;
  LLVMTypeRef t = codegen_type(cg, TYPE_USIZE);
  LLVMValueRef zero = LLVMConstNull(t);
  LLVMValueRef descriptor = codegen_struct_expr(cg, arg, place.struct_name);
  l.data = LLVMBuildExtractValue(cg->builder, descriptor, 0, "copy.data");
  l.length = LLVMBuildExtractValue(cg->builder, descriptor, 1, "copy.length");
  l.extent = l.length;
  u64 alignment;
  if (struct_is_split_view(def)) {
    l.extent = LLVMBuildExtractValue(cg->builder, descriptor, 2, "copy.extent");
    l.record = structs_find(cg, split_view_record_tag(def));
    if (struct_is_component_view(def)) l.block = structs_find(cg, def->view_block_tag);
    else l.columns = backend_alloc(cg->scratch, l.record->definition->field_count,
      sizeof(*l.columns), FALSE);
    l.bytes = codegen_split_view_size(cg, l.view, l.record, l.extent,
      -1, l.columns, &l.valid, &l.stride);
    alignment = codegen_split_view_alignment(cg, l.view, l.record);
    l.valid = LLVMBuildAnd(cg->builder, l.valid, LLVMBuildICmp(cg->builder,
      LLVMIntULE, l.length, l.extent, "copy.length.fits"), "copy.extent.valid");
  } else {
    struct StructField* f = &def->fields[0];
    l.element = codegen_declared_type(cg, f->type, f->struct_name, TRUE);
    u64 stride = LLVMABISizeOfType(cg->target_data, l.element);
    alignment = LLVMABIAlignmentOfType(cg->target_data, l.element);
    l.valid = LLVMBuildICmp(cg->builder, LLVMIntULE, l.length,
      LLVMConstInt(t, stride ? (u64)PTRDIFF_MAX / stride : 0, false), "copy.extent.fits");
    l.bytes = LLVMBuildMul(cg->builder, l.length, LLVMConstInt(t, stride, false), "copy.bytes");
  }
  l.address = LLVMBuildPtrToInt(cg->builder, l.data, t, "copy.address");
  LLVMValueRef present = LLVMBuildOr(cg->builder,
    LLVMBuildICmp(cg->builder, LLVMIntNE, l.address, zero, "copy.nonnull"),
    LLVMBuildICmp(cg->builder, LLVMIntEQ, l.extent, zero, "copy.empty.extent"), "copy.present");
  LLVMValueRef aligned = LLVMBuildICmp(cg->builder, LLVMIntEQ,
    LLVMBuildAnd(cg->builder, l.address, LLVMConstInt(t, alignment - 1, false), "copy.align.bits"),
    zero, "copy.aligned");
  LLVMValueRef remaining = LLVMBuildSub(cg->builder, LLVMConstInt(t, UINTPTR_MAX, false),
    l.address, "copy.remaining");
  LLVMValueRef fits = LLVMBuildICmp(cg->builder, LLVMIntULE, l.bytes, remaining, "copy.range.fits");
  l.valid = LLVMBuildAnd(cg->builder, l.valid, present, "copy.pointer.valid");
  l.valid = LLVMBuildAnd(cg->builder, l.valid, aligned, "copy.alignment.valid");
  l.valid = LLVMBuildAnd(cg->builder, l.valid, fits, "copy.range.valid");
  l.end = LLVMBuildAdd(cg->builder, l.address, l.bytes, "copy.end.address");
  return l;
}

// Transfer one logical record. A nonnull value selects scatter; otherwise
// gather. The caller has already validated both complete physical ranges.
internal LLVMValueRef codegen_view_copy_record(struct Codegen* cg, struct ViewCopyLayout* l,
    LLVMValueRef index, LLVMValueRef value) {
  if (!struct_is_split_view(l->view->definition)) {
    LLVMValueRef addr = LLVMBuildGEP2(cg->builder, l->element, l->data, &index, 1, "copy.aos.element");
    if (value) LLVMBuildStore(cg->builder, value, addr);
    else value = LLVMBuildLoad2(cg->builder, l->element, addr, "copy.aos.value");
    return value;
  }
  LLVMValueRef base = l->data;
  LLVMTypeRef t = LLVMTypeOf(index);
  unsigned width = l->view->definition->view_block_width;
  if (width) {
    LLVMValueRef block = LLVMBuildUDiv(cg->builder, index, LLVMConstInt(t, width, false), "copy.block");
    LLVMValueRef offset = LLVMBuildMul(cg->builder, block, l->stride, "copy.block.offset");
    base = LLVMBuildGEP2(cg->builder, codegen_type(cg, TYPE_U8), base, &offset, 1, "copy.block.base");
    index = LLVMBuildAnd(cg->builder, index, LLVMConstInt(t, width - 1, false), "copy.lane");
  }
  if (l->block) {
    if (value) codegen_record_scatter(cg, l->block, l->record, base, index, value);
    else value = codegen_record_gather(cg, l->block, l->record, base, index);
    return value;
  }
  b8 writing = value != NULL;
  if (!writing) value = LLVMGetUndef(l->record->llvm_type);
  for (unsigned i = 0; i < (unsigned)l->record->definition->field_count; i++) {
    enum TypeKind type = l->record->definition->fields[i].type;
    LLVMValueRef addr = codegen_soa_view_element(cg, type, base, l->columns[i], index);
    if (writing) LLVMBuildStore(cg->builder,
      LLVMBuildExtractValue(cg->builder, value, i, "copy.field"), addr);
    else value = LLVMBuildInsertValue(cg->builder, value,
      LLVMBuildLoad2(cg->builder, codegen_type(cg, type), addr, "copy.field"), i, "copy.record");
  }
  return value;
}

internal LLVMValueRef codegen_view_copy(struct Codegen* cg, struct Ast* call) {
  struct CompilerArenaMark mark = compiler_arena_mark(cg->scratch);
  struct ViewCopyLayout dst = codegen_view_copy_snapshot(cg, call->call.args[0]);
  struct ViewCopyLayout src = codegen_view_copy_snapshot(cg, call->call.args[1]);
  LLVMTypeRef t = LLVMTypeOf(dst.length);
  LLVMValueRef zero = LLVMConstNull(t);
  LLVMValueRef empty = LLVMBuildICmp(cg->builder, LLVMIntEQ, dst.length, zero, "copy.empty");
  LLVMValueRef equal = LLVMBuildICmp(cg->builder, LLVMIntEQ, dst.length, src.length, "copy.length.equal");
  LLVMValueRef disjoint = LLVMBuildOr(cg->builder,
    LLVMBuildICmp(cg->builder, LLVMIntULE, dst.end, src.address, "copy.before"),
    LLVMBuildICmp(cg->builder, LLVMIntULE, src.end, dst.address, "copy.after"), "copy.disjoint");
  LLVMValueRef same = LLVMConstNull(cg->i1);
  if (dst.view == src.view) same = LLVMBuildAnd(cg->builder,
    LLVMBuildICmp(cg->builder, LLVMIntEQ, dst.address, src.address, "copy.same.address"),
    LLVMBuildICmp(cg->builder, LLVMIntEQ, dst.extent, src.extent, "copy.same.extent"), "copy.same.layout");
  LLVMValueRef noop = LLVMBuildOr(cg->builder, empty, same, "copy.noop");
  LLVMValueRef valid = LLVMBuildAnd(cg->builder, dst.valid, src.valid, "copy.descriptors.valid");
  valid = LLVMBuildAnd(cg->builder, valid, equal, "copy.length.valid");
  valid = LLVMBuildAnd(cg->builder, valid,
    LLVMBuildOr(cg->builder, disjoint, noop, "copy.alias.valid"), "copy.valid");
  LLVMValueRef transfer = LLVMBuildAnd(cg->builder, valid, LLVMBuildNot(cg->builder, noop, "copy.not.noop"), "copy.transfer");
  LLVMBasicBlockRef entry = LLVMGetInsertBlock(cg->builder);
  LLVMValueRef fn = LLVMGetBasicBlockParent(entry);
  LLVMBasicBlockRef loop = LLVMAppendBasicBlockInContext(cg->context, fn, "copy.loop");
  LLVMBasicBlockRef end = LLVMAppendBasicBlockInContext(cg->context, fn, "copy.end");
  LLVMBuildCondBr(cg->builder, transfer, loop, end);
  LLVMPositionBuilderAtEnd(cg->builder, loop);
  LLVMValueRef index = LLVMBuildPhi(cg->builder, t, "copy.index");
  LLVMAddIncoming(index, &zero, &entry, 1);
  LLVMValueRef value = codegen_view_copy_record(cg, &src, index, NULL);
  codegen_view_copy_record(cg, &dst, index, value);
  LLVMValueRef next = LLVMBuildAdd(cg->builder, index, LLVMConstInt(t, 1, false), "copy.next");
  LLVMValueRef done = LLVMBuildICmp(cg->builder, LLVMIntEQ, next, dst.length, "copy.done");
  LLVMBuildCondBr(cg->builder, done, end, loop);
  LLVMAddIncoming(index, &next, &loop, 1);
  LLVMPositionBuilderAtEnd(cg->builder, end);
  compiler_arena_rewind(cg->scratch, mark);
  return valid;
}

internal LLVMValueRef codegen_call(struct Codegen* cg, struct Ast* call) {
  if (call->call.view_copy) return codegen_view_copy(cg, call);
  if (call->call.view_bind) return codegen_view_bind(cg, call);
  if (call->call.matrix_inverse) return codegen_matrix_inverse(cg, call);
  if (call->call.matrix_determinant) return codegen_matrix_determinant(cg, call);
  if (call->call.matrix_transpose) return codegen_matrix_transpose(cg, call);
  if (call->call.matrix_constructor) return codegen_matrix_constructor(cg, call);
  if (call->call.vector_constructor) return codegen_vector_constructor(cg, call);
  if (call->call.asm_type) {
    int outputs = call->call.assembly->output_count;
    int count = call->call.arg_count - 2 - outputs;
    LLVMValueRef destinations[8];
    LLVMTypeRef output_types[8], register_types[8];
    int register_count = 0;
    LLVMTypeRef params[48], memory_types[48] = {0};
    LLVMValueRef args[48];
    unsigned param_count = 0;
    LLVMTypeRef ptr_type = LLVMPointerTypeInContext(cg->context, 0);
    for (int i = 0; i < outputs; i++) {
      destinations[i] = codegen_pointer_expr(cg, call->call.args[i+2]);
      output_types[i] = codegen_type(cg, call->call.assembly->output_types[i]);
      if (call->call.assembly->memory_outputs & (1u << i)) {
        params[param_count] = ptr_type;
        memory_types[param_count] = output_types[i];
        args[param_count++] = destinations[i];
      } else register_types[register_count++] = codegen_asm_type(cg, call->call.assembly->output_types[i]);
    }
    for (int i = 0; i < count; i++) {
      enum TypeKind type = call->call.assembly->arg_types[i];
      struct Ast* arg = call->call.args[i+2+outputs];
      if (call->call.assembly->memory_inputs & (1u << i)) {
        params[param_count] = ptr_type;
        memory_types[param_count] = codegen_type(cg, type);
        args[param_count++] = codegen_place_address(cg, arg);
      } else if (type == TYPE_INVALID) {
        params[param_count] = ptr_type;
        args[param_count++] = arg->kind == AST_NULL ? LLVMConstNull(ptr_type) : codegen_pointer_expr(cg, arg);
      } else {
        params[param_count] = codegen_asm_type(cg, type);
        args[param_count++] = codegen_asm_pack(cg, codegen_expr(cg, arg, type), type);
      }
    }
    for (int i = 0; i < outputs; i++) if (call->call.assembly->readwrite_outputs & (1u << i)) {
      params[param_count] = ptr_type;
      memory_types[param_count] = output_types[i];
      args[param_count++] = destinations[i];
    }
    LLVMTypeRef return_type = register_count > 1 ? LLVMStructTypeInContext(cg->context, register_types, (unsigned)register_count, false)
      : register_count == 1 ? register_types[0] : codegen_asm_type(cg, call->call.asm_type);
    LLVMTypeRef signature = LLVMFunctionType(return_type, params, param_count, false);
    char* text = call->call.args[0]->string_value;
    char* constraints = call->call.assembly->constraints;
    LLVMValueRef block = LLVMGetInlineAsm(signature, text, strlen(text), constraints,
      strlen(constraints), !call->call.asm_pure, false, target_native_arch() == NATIVE_ARCH_ARM64 ? LLVMInlineAsmDialectATT : LLVMInlineAsmDialectIntel, false);
    LLVMValueRef result = LLVMBuildCall2(cg->builder, signature, block, args, param_count,
      call->call.asm_type == TYPE_VOID && !register_count ? "" : "asm.result");
    unsigned elementtype = LLVMGetEnumAttributeKindForName("elementtype", sizeof("elementtype") - 1);
    for (unsigned i = 0; i < param_count; i++) if (memory_types[i])
      LLVMAddCallSiteAttribute(result, i + 1, LLVMCreateTypeAttribute(cg->context, elementtype, memory_types[i]));
    // LLVM 19 can discard a volatile tied-register asm with a dead result
    // during machine DCE even when the IR call retains sideeffect. Keep its
    // results live with an empty side-effecting register use. No memory
    // operand or machine instruction is introduced by the use itself.
    if (cg->optimizing && !call->call.asm_pure && (register_count || call->call.asm_type != TYPE_VOID)) {
      LLVMTypeRef keep_types[8];
      LLVMValueRef keep_values[8];
      char keep_constraints[256];
      size_t used = 0;
      unsigned kept = 0;
      const char* constraint = constraints;
      int total = outputs ? outputs : 1;
      for (int i = 0; i < total; i++) {
        size_t length = strcspn(constraint, ",");
        if (!(outputs && (call->call.assembly->memory_outputs & (1u << i)))) {
          const char* input = constraint + 1; // strip '=' and early-clobber
          if (*input == '&') input++;
          size_t n = length - (size_t)(input - constraint);
          if (kept) keep_constraints[used++] = ',';
          memcpy(keep_constraints + used, input, n);
          used += n;
          keep_types[kept] = outputs ? register_types[kept] : return_type;
          keep_values[kept] = register_count > 1 ? LLVMBuildExtractValue(cg->builder, result, kept, "asm.keep") : result;
          kept++;
        }
        constraint += length + (constraint[length] == ',');
      }
      keep_constraints[used] = 0;
      LLVMTypeRef keep_signature = LLVMFunctionType(LLVMVoidTypeInContext(cg->context), keep_types, kept, false);
      char empty[] = "";
      LLVMValueRef keep = LLVMGetInlineAsm(keep_signature, empty, 0, keep_constraints, used,
        true, false, target_native_arch() == NATIVE_ARCH_ARM64 ? LLVMInlineAsmDialectATT : LLVMInlineAsmDialectIntel, false);
      LLVMBuildCall2(cg->builder, keep_signature, keep, keep_values, kept, "");
    }
    unsigned reg = 0;
    for (int i = 0; i < outputs; i++) {
      if (call->call.assembly->memory_outputs & (1u << i)) continue;
      LLVMValueRef value = register_count == 1 ? result : LLVMBuildExtractValue(cg->builder, result, reg, "asm.output");
      reg++;
      LLVMValueRef store = LLVMBuildStore(cg->builder, codegen_asm_unpack(cg, value, call->call.assembly->output_types[i]), destinations[i]);
      LLVMSetAlignment(store, 1);
    }
    return codegen_asm_unpack(cg, result, call->call.asm_type);
  }
  if (call->call.cpu_supports) {
    LLVMValueRef feature = codegen_expr(cg, call->call.args[0], TYPE_CPU_FEATURE);
    LLVMValueRef arg = LLVMBuildZExt(cg->builder, feature, cg->i32, "cpu.feature");
    LLVMValueRef result = LLVMBuildCall2(cg->builder, cg->cpu_supports_type,
      cg->cpu_supports_fn, &arg, 1, "cpu.supports");
    return LLVMBuildICmp(cg->builder, LLVMIntNE, result, LLVMConstInt(cg->i32, 0, false), "cpu.available");
  }
  if (call->call.math_intrinsic) return codegen_math(cg, call);
  if (call->call.atomic_op) return codegen_atomic(cg, call);
  if (call->call.fused_multiply_add) {
    enum TypeKind type = call->call.signature->function.return_type;
    LLVMTypeRef llvm_type = codegen_type(cg, type);
    LLVMValueRef args[3];
    for (int i = 0; i < 3; i++)
      args[i] = codegen_expr(cg, call->call.args[i], type);
    unsigned id = LLVMLookupIntrinsicID("llvm.fma", sizeof("llvm.fma") - 1);
    LLVMValueRef fn = LLVMGetIntrinsicDeclaration(cg->mod, id, &llvm_type, 1);
    LLVMTypeRef params[] = {llvm_type, llvm_type, llvm_type};
    LLVMTypeRef fn_type = LLVMFunctionType(llvm_type, params, 3, false);
    return LLVMBuildCall2(cg->builder, fn_type, fn, args, 3, "fused.multiply.add");
  }
  if (call->call.vector_reduction) return codegen_vector_reduction(cg, call);
  if (call->call.vector_memory_alignment) {
    enum TypeKind type = call->call.vector_memory_type;
    LLVMValueRef ptr = codegen_pointer_expr(cg, call->call.args[0]);
    LLVMValueRef access;
    b8 compress = strcmp(call->call.callee, "vector_compress_store") == 0;
    b8 expand = strcmp(call->call.callee, "vector_expand_load") == 0;
    if (compress || expand) {
      unsigned lanes = type_vector_lanes(type);
      LLVMTypeRef vec = codegen_type(cg, type);
      // Evaluate address, optional value, then mask exactly once.
      LLVMValueRef value = compress ? codegen_expr(cg, call->call.args[1], type) : LLVMConstNull(vec);
      LLVMValueRef mask = codegen_expr(cg, call->call.args[compress ? 2 : 1], type_mask(lanes));
      LLVMValueRef bits = LLVMBuildTrunc(cg->builder, mask, LLVMVectorType(cg->i1, lanes), "compact.memory.bits");
      LLVMTypeRef packed = LLVMIntTypeInContext(cg->context, lanes);
      LLVMValueRef packed_mask = LLVMBuildBitCast(cg->builder, bits, packed, "compact.memory.packed");
      const char* pop_name = "llvm.ctpop";
      LLVMValueRef pop = LLVMGetIntrinsicDeclaration(cg->mod,
        LLVMLookupIntrinsicID(pop_name, strlen(pop_name)), &packed, 1);
      LLVMValueRef count = LLVMBuildCall2(cg->builder, LLVMGlobalGetValueType(pop),
        pop, &packed_mask, 1, "compact.memory.count");
      i64 bound = codegen_pointer_type(cg, call->call.args[0]).array_length;
      if (bound > 0 && (u64)bound < lanes) {
        // A dense prefix of popcount(mask) elements is accessed, not the
        // original active lane positions. Validate before the first access.
        LLVMValueRef invalid = LLVMBuildICmp(cg->builder, LLVMIntUGT, count,
          LLVMConstInt(packed, (u64)bound, false), "compact.memory.invalid");
        codegen_index_guard(cg, LLVMBuildSelect(cg->builder, invalid,
          LLVMConstInt(cg->i64, (u64)bound, false), LLVMConstNull(cg->i64),
          "compact.memory.checked"), (u64)bound);
      }
      const char* intrinsic = compress ? "llvm.masked.compressstore" : "llvm.masked.expandload";
      LLVMValueRef fn = LLVMGetIntrinsicDeclaration(cg->mod,
        LLVMLookupIntrinsicID(intrinsic, strlen(intrinsic)), &vec, 1);
      LLVMValueRef args[3];
      if (compress) { args[0] = value; args[1] = ptr; args[2] = bits; }
      else { args[0] = ptr; args[1] = bits; args[2] = value; }
      access = LLVMBuildCall2(cg->builder, LLVMGlobalGetValueType(fn), fn,
        args, 3, compress ? "" : "vector.expand.load");
      unsigned align = LLVMGetEnumAttributeKindForName("align", 5);
      LLVMAddCallSiteAttribute(access, compress ? 2 : 1,
        LLVMCreateEnumAttribute(cg->context, align, 1));
      if (!compress) return access;
      LLVMTypeRef usize_type = codegen_type(cg, TYPE_USIZE);
      if (lanes == LLVMGetIntTypeWidth(usize_type)) return count;
      return lanes < LLVMGetIntTypeWidth(usize_type)
        ? LLVMBuildZExt(cg->builder, count, usize_type, "compress.store.count")
        : LLVMBuildTrunc(cg->builder, count, usize_type, "compress.store.count");
    }
    b8 store = call->call.signature->function.return_type == TYPE_VOID;
    b8 masked_indexed = strcmp(call->call.callee, "vector_gather_masked") == 0 ||
                        strcmp(call->call.callee, "vector_scatter_masked") == 0;
    if (masked_indexed || strcmp(call->call.callee, "vector_gather") == 0 ||
        strcmp(call->call.callee, "vector_scatter") == 0) {
      unsigned lanes = type_vector_lanes(type);
      LLVMTypeRef vec = codegen_type(cg, type);
      LLVMTypeRef element = codegen_type(cg, type_vector_element(type));
      enum TypeKind index_type = infer_expr_type(cg, call->call.args[1]);
      enum TypeKind index_element = type_vector_element(index_type);
      LLVMValueRef indices = codegen_expr(cg, call->call.args[1], index_type);
      // All arguments are evaluated in source order before any indexed access.
      LLVMValueRef value = store ? codegen_expr(cg, call->call.args[2], type) : NULL;
      LLVMTypeRef bits_type = LLVMVectorType(cg->i1, lanes);
      LLVMValueRef bits = LLVMConstAllOnes(bits_type);
      if (masked_indexed) {
        LLVMValueRef mask = codegen_expr(cg, call->call.args[store ? 3 : 2], type_mask(lanes));
        bits = LLVMBuildTrunc(cg->builder, mask, bits_type, "indexed.memory.mask");
      }
      LLVMTypeRef wide_type = LLVMVectorType(cg->i64, lanes);
      if (type_width(index_element) < 64)
        indices = type_is_signed(index_element)
          ? LLVMBuildSExt(cg->builder, indices, wide_type, "indexed.memory.signed")
          : LLVMBuildZExt(cg->builder, indices, wide_type, "indexed.memory.unsigned");
      // Reject negative and unrepresentable offsets even for raw pointers.
      // Sign-extended negatives fail the unsigned comparison. Known bounds
      // are checked for every active lane before a gather or the first scatter store.
      u64 stride = LLVMABISizeOfType(cg->target_data, element);
      u64 limit = (u64)PTRDIFF_MAX / stride;
      i64 bound = codegen_pointer_type(cg, call->call.args[0]).array_length;
      if (bound > 0 && (u64)bound < limit) limit = (u64)bound;
      LLVMValueRef limits[64];
      for (unsigned i = 0; i < lanes; i++) limits[i] = LLVMConstInt(cg->i64, limit, false);
      LLVMValueRef invalid_lanes = LLVMBuildICmp(cg->builder, LLVMIntUGE, indices,
        LLVMConstVector(limits, lanes), "indexed.memory.invalid.lanes");
      if (masked_indexed)
        invalid_lanes = LLVMBuildAnd(cg->builder, invalid_lanes, bits, "indexed.memory.active.invalid");
      LLVMTypeRef packed = LLVMIntTypeInContext(cg->context, lanes);
      LLVMValueRef invalid = LLVMBuildICmp(cg->builder, LLVMIntNE,
        LLVMBuildBitCast(cg->builder, invalid_lanes, packed, "indexed.memory.packed"),
        LLVMConstNull(packed), "indexed.memory.invalid");
      codegen_index_guard(cg, LLVMBuildSelect(cg->builder, invalid,
        LLVMConstInt(cg->i64, limit, false), LLVMConstNull(cg->i64),
        "indexed.memory.checked"), limit);
      if (store) {
        // Deliberately ordered stores: for duplicate indices the highest
        // numbered lane wins. Do not promise unordered hardware scatter.
        LLVMValueRef last = NULL;
        for (unsigned i = 0; i < lanes; i++) {
          LLVMValueRef lane = LLVMConstInt(cg->i32, i, false);
          LLVMBasicBlockRef next = NULL;
          if (masked_indexed) {
            LLVMValueRef fn = LLVMGetBasicBlockParent(LLVMGetInsertBlock(cg->builder));
            LLVMBasicBlockRef active = LLVMAppendBasicBlockInContext(cg->context, fn, "scatter.active");
            next = LLVMAppendBasicBlockInContext(cg->context, fn, "scatter.next");
            LLVMValueRef enabled = LLVMBuildExtractElement(cg->builder, bits, lane, "scatter.enabled");
            LLVMBuildCondBr(cg->builder, enabled, active, next);
            LLVMPositionBuilderAtEnd(cg->builder, active);
          }
          LLVMValueRef index = LLVMBuildExtractElement(cg->builder, indices, lane, "scatter.index");
          LLVMValueRef dest = LLVMBuildGEP2(cg->builder, element, ptr, &index, 1, "scatter.address");
          LLVMValueRef scalar = LLVMBuildExtractElement(cg->builder, value, lane, "scatter.value");
          last = LLVMBuildStore(cg->builder, scalar, dest);
          LLVMSetAlignment(last, 1);
          if (masked_indexed) {
            LLVMBuildBr(cg->builder, next);
            LLVMPositionBuilderAtEnd(cg->builder, next);
          }
        }
        return masked_indexed ? NULL : last; // void statement; conditional stores produce no SSA result
      }
      // Do not form offsets from arbitrary inactive indices. Non-inbounds
      // GEP permits a null base with an empty mask; no load then occurs.
      if (masked_indexed)
        indices = LLVMBuildSelect(cg->builder, bits, indices, LLVMConstNull(wide_type), "gather.active.indices");
      // A vector of scalar element pointers, not a vector-sized GEP stride.
      LLVMValueRef pointers = LLVMBuildGEP2(cg->builder, element, ptr, &indices, 1, "gather.addresses");
      const char* intrinsic = "llvm.masked.gather";
      LLVMTypeRef overloads[] = {vec, LLVMTypeOf(pointers)};
      LLVMValueRef fn = LLVMGetIntrinsicDeclaration(cg->mod,
        LLVMLookupIntrinsicID(intrinsic, strlen(intrinsic)), overloads, 2);
      LLVMValueRef args[4]; unsigned n = 0;
      args[n++] = pointers;
      if (LLVMCountParams(fn) == 4) args[n++] = LLVMConstInt(cg->i32, 1, false);
      args[n++] = bits;
      args[n++] = LLVMConstNull(vec);
      LLVMValueRef gathered = LLVMBuildCall2(cg->builder, LLVMGlobalGetValueType(fn),
        fn, args, n, "vector.gather");
      if (LLVMCountParams(fn) == 3) {
        unsigned align = LLVMGetEnumAttributeKindForName("align", 5);
        LLVMAddCallSiteAttribute(gathered, 1,
          LLVMCreateEnumAttribute(cg->context, align, 1));
      }
      return gathered;
    }
    if (strcmp(call->call.callee, "vector_load_masked") == 0 ||
        strcmp(call->call.callee, "vector_store_masked") == 0) {
      unsigned lanes = type_vector_lanes(type);
      LLVMTypeRef vec = codegen_type(cg, type);
      LLVMValueRef value = store ? codegen_expr(cg, call->call.args[1], type) : LLVMConstNull(vec);
      LLVMValueRef mask = codegen_expr(cg, call->call.args[store ? 2 : 1], type_mask(lanes));
      LLVMValueRef bits = LLVMBuildTrunc(cg->builder, mask, LLVMVectorType(cg->i1, lanes), "masked.memory.bits");
      // Check every active lane of a known bounded array before any memory access.
      // Raw pointers and unsized arrays retain their existing caller guarantees.
      i64 bound = codegen_pointer_type(cg, call->call.args[0]).array_length;
      if (bound > 0 && (u64)bound < lanes) {
        LLVMValueRef outside[64];
        for (unsigned i = 0; i < lanes; i++)
          outside[i] = LLVMConstInt(cg->i1, i >= (u64)bound, false);
        LLVMValueRef invalid_bits = LLVMBuildAnd(cg->builder, bits,
          LLVMConstVector(outside, lanes), "masked.memory.outside");
        LLVMTypeRef packed = LLVMIntTypeInContext(cg->context, lanes);
        LLVMValueRef invalid = LLVMBuildICmp(cg->builder, LLVMIntNE,
          LLVMBuildBitCast(cg->builder, invalid_bits, packed, "masked.memory.packed"),
          LLVMConstNull(packed), "masked.memory.invalid");
        // The bound itself is a representative invalid lane for diagnostics.
        codegen_index_guard(cg, LLVMBuildSelect(cg->builder, invalid,
          LLVMConstInt(cg->i64, (u64)bound, false), LLVMConstNull(cg->i64),
          "masked.memory.checked"), (u64)bound);
      }
      // LLVM masked memory intrinsics guarantee that inactive lanes do not
      // access memory. Older LLVM versions encode alignment as an immediate;
      // newer versions encode it as an attribute on the pointer argument.
      const char* intrinsic = store ? "llvm.masked.store" : "llvm.masked.load";
      LLVMTypeRef overloads[] = {vec, LLVMTypeOf(ptr)};
      LLVMValueRef fn = LLVMGetIntrinsicDeclaration(cg->mod,
        LLVMLookupIntrinsicID(intrinsic, strlen(intrinsic)), overloads, 2);
      LLVMTypeRef signature = LLVMGlobalGetValueType(fn);
      LLVMValueRef args[4]; unsigned n = 0;
      if (store) args[n++] = value;
      args[n++] = ptr;
      if (LLVMCountParams(fn) == 4) args[n++] = LLVMConstInt(cg->i32, 1, false);
      args[n++] = bits;
      if (!store) args[n++] = value;
      access = LLVMBuildCall2(cg->builder, signature, fn, args, n,
        store ? "" : "vector.masked.load");
      if (LLVMCountParams(fn) == 3) {
        unsigned align = LLVMGetEnumAttributeKindForName("align", 5);
        LLVMAddCallSiteAttribute(access, store ? 2 : 1,
          LLVMCreateEnumAttribute(cg->context, align, 1));
      }
      return access;
    }
    if (store) {
      LLVMValueRef value = codegen_expr(cg, call->call.args[1], type);
      access = LLVMBuildStore(cg->builder, value, ptr);
    } else {
      access = LLVMBuildLoad2(cg->builder, codegen_type(cg, type), ptr, "vector.load");
    }
    LLVMSetAlignment(access, call->call.vector_memory_alignment);
    return access;
  }
  if (call->call.vector_shuffle_sources) {
    unsigned sources = call->call.vector_shuffle_sources;
    enum TypeKind source = infer_expr_type(cg, call->call.args[0]);
    LLVMValueRef first = codegen_expr(cg, call->call.args[0], source);
    LLVMValueRef second = sources == 2 ? codegen_expr(cg, call->call.args[1], source)
      : LLVMGetUndef(codegen_type(cg, source));
    unsigned lanes = (unsigned)call->call.arg_count - sources;
    LLVMValueRef indices[64];
    for (unsigned i = 0; i < lanes; i++)
      indices[i] = LLVMConstInt(cg->i32, call->call.args[sources + i]->comptime.bits, false);
    return LLVMBuildShuffleVector(cg->builder, first, second, LLVMConstVector(indices, lanes), "vector.shuffle");
  }
  if (call->call.tail_mask) {
    enum TypeKind result = call->call.signature->function.return_type;
    unsigned lanes = type_vector_lanes(result);
    LLVMTypeRef count_type = codegen_type(cg, TYPE_USIZE);
    LLVMTypeRef count_vector = LLVMVectorType(count_type, lanes);
    LLVMValueRef remaining = codegen_expr(cg, call->call.args[1], TYPE_USIZE);
    LLVMValueRef counts = codegen_geometry_splat(cg, count_vector, lanes, remaining);
    LLVMValueRef indices[64];
    for (unsigned i = 0; i < lanes; i++) indices[i] = LLVMConstInt(count_type, i, false);
    LLVMValueRef bits = LLVMBuildICmp(cg->builder, LLVMIntULT,
      LLVMConstVector(indices, lanes), counts, "tail.mask.bits");
    return LLVMBuildZExt(cg->builder, bits, codegen_type(cg, result), "tail.mask");
  }
  if (call->call.vector_compaction) {
    enum TypeKind type = call->call.signature->function.return_type;
    unsigned lanes = type_vector_lanes(type);
    LLVMTypeRef vec = codegen_type(cg, type);
    LLVMValueRef input = codegen_expr(cg, call->call.args[0], type);
    LLVMValueRef mask = codegen_expr(cg, call->call.args[1], type_mask(lanes));
    LLVMValueRef bits = LLVMBuildTrunc(cg->builder, mask, LLVMVectorType(cg->i1, lanes), "compaction.mask");
    LLVMValueRef result = LLVMConstNull(vec);
    LLVMValueRef pos = LLVMConstInt(cg->i32, 0, false);
    // At iteration i, pos <= i < lanes, so every dynamic index is valid,
    // including when the mask is all true. No stack buffer or memory access.
    for (unsigned i = 0; i < lanes; i++) {
      LLVMValueRef lane = LLVMConstInt(cg->i32, i, false);
      LLVMValueRef active = LLVMBuildExtractElement(cg->builder, bits, lane, "compaction.active");
      if (call->call.vector_compaction == 1) {
        LLVMValueRef value = LLVMBuildExtractElement(cg->builder, input, lane, "compress.value");
        LLVMValueRef next = LLVMBuildInsertElement(cg->builder, result, value, pos, "compress.insert");
        result = LLVMBuildSelect(cg->builder, active, next, result, "compress.select");
      } else {
        LLVMValueRef value = LLVMBuildExtractElement(cg->builder, input, pos, "expand.value");
        LLVMValueRef zero = LLVMConstNull(LLVMGetElementType(vec));
        value = LLVMBuildSelect(cg->builder, active, value, zero, "expand.select");
        result = LLVMBuildInsertElement(cg->builder, result, value, lane, "expand.insert");
      }
      pos = LLVMBuildAdd(cg->builder, pos, LLVMBuildZExt(cg->builder, active, cg->i32, "compaction.step"), "compaction.position");
    }
    return result;
  }
  if (call->call.vector_select) {
    enum TypeKind type = call->call.signature->function.return_type;
    unsigned lanes = type_vector_lanes(type);
    LLVMValueRef mask = codegen_expr(cg, call->call.args[0], type_mask(lanes));
    LLVMValueRef yes = codegen_expr(cg, call->call.args[1], type);
    LLVMValueRef no = codegen_expr(cg, call->call.args[2], type);
    LLVMValueRef bits = LLVMBuildTrunc(cg->builder, mask, LLVMVectorType(cg->i1, lanes), "mask.bits");
    return LLVMBuildSelect(cg->builder, bits, yes, no, "vector.select");
  }
  struct Ast* sig = call->call.signature;
  LLVMTypeRef fn_type;
  LLVMValueRef target;
  if (call->call.indirect) {
    target = codegen_expr(cg, call->call.indirect, call->call.callback_type);
    fn_type = codegen_signature(cg, sig);
  } else {
    struct Function* fn = functions_find(cg, sig->function_link_name ? sig->function_link_name : call->call.callee);
    target = fn->llvm_fn;
    fn_type = fn->llvm_type;
  }
  int count = call->call.arg_count;
  LLVMValueRef small_args[32];
  struct CompilerArenaMark mark = compiler_arena_mark(cg->scratch);
  LLVMValueRef* args = count <= 32 ? small_args :
    backend_alloc(cg->scratch, (size_t)count, sizeof(*args), FALSE);
  for (int step = 0; step < count; step++) {
    int i = call->call.reverse_operator ? count - 1 - step : step;
    struct Parameter* param = &sig->function.parameters[i];
    if (param->array_length) {
      args[i] = codegen_pointer_expr(cg, call->call.args[i]);
    } else if (param->type == TYPE_STRUCT) {
      struct CodegenStruct* def = structs_resolve(cg,
        param->struct_name, param->struct_tagged);
      args[i] = codegen_struct_expr(cg, call->call.args[i], def->name);
    } else {
      args[i] = codegen_expr(cg, call->call.args[i], param->type);
    }
  }
  LLVMValueRef value = LLVMBuildCall2(cg->builder, fn_type, target,
    count ? args : NULL, (unsigned)count,
    sig->function.return_type == TYPE_VOID && !sig->function.return_shape ? "" : "calltmp");
  if (count > 32) compiler_arena_rewind(cg->scratch, mark);
  return value;
}

// Allocate fixed-size local storage in the function entry block.
// Allocas inside a loop body would otherwise consume more stack each iteration.
internal LLVMValueRef codegen_alloca(struct Codegen* cg, LLVMTypeRef type,
                                     const char* name) {
  LLVMBasicBlockRef current = LLVMGetInsertBlock(cg->builder);
  LLVMValueRef fn = LLVMGetBasicBlockParent(current);
  LLVMBasicBlockRef entry = LLVMGetEntryBasicBlock(fn);

  LLVMBuilderRef builder = LLVMCreateBuilderInContext(cg->context);
  LLVMValueRef first = LLVMGetFirstInstruction(entry);
  if (first)
    LLVMPositionBuilderBefore(builder, first);
  else
    LLVMPositionBuilderAtEnd(builder, entry);

  LLVMValueRef slot = LLVMBuildAlloca(builder, type, name);
  LLVMDisposeBuilder(builder);
  return slot;
}

internal LLVMValueRef codegen_local_alloca(struct Codegen* cg, LLVMTypeRef type,
                                           const char* name, u32 requested) {
  LLVMValueRef slot = codegen_alloca(cg, type, name);
  if (requested > LLVMABIAlignmentOfType(cg->target_data, type))
    LLVMSetAlignment(slot, requested);
  return slot;
}

internal LLVMValueRef codegen_storage_constant(struct Codegen* cg, struct Ast* value,
    enum TypeKind type, struct CodegenStruct* def, i64 shape) {
  if (shape_is_pointer(shape)) {
    if (value->kind == AST_UNARY)
      return locals_find(cg, value->unary.operand->name)->alloca;
    return LLVMConstNull(LLVMPointerTypeInContext(cg->context, 0));
  }
  if (shape > 0) {
    b8 pointers = shape_is_pointer_array(shape);
    i64 child = shape_deref(shape);
    LLVMTypeRef element = pointers ? LLVMPointerTypeInContext(cg->context, 0) : def ? def->llvm_type : codegen_type(cg, type);
    if (child > 0) element = codegen_shaped_array(element, child);
    shape = shape_array_count(shape);
    LLVMTypeRef array = LLVMArrayType2(element, (u64)shape);
    LLVMValueRef fill = value->kind == AST_ARRAY_LITERAL ? NULL :
      codegen_storage_constant(cg, value, type, def, child);
    if (fill && LLVMIsNull(fill)) return LLVMConstNull(array);
    if ((u64)shape > SIZE_MAX / sizeof(LLVMValueRef)) {
      fprintf(stderr, "constant inline array initializer exceeds compiler addressable range\n"); exit(1);
    }
    struct CompilerArenaMark mark = compiler_arena_mark(cg->scratch);
    LLVMValueRef* elements = backend_alloc(cg->scratch, (size_t)shape, sizeof(*elements), FALSE);
    for (i64 i = 0; i < shape; i++) elements[i] = fill ? fill :
      codegen_storage_constant(cg, value->struct_literal.values[i], type, def, child);
    LLVMValueRef result = LLVMConstArray2(element, elements, (u64)shape);
    compiler_arena_rewind(cg->scratch, mark);
    return result;
  }
  if (def) {
    if (def->definition->is_union) {
      struct StructField* field = &def->definition->fields[0];
      LLVMValueRef member = codegen_storage_constant(cg, value->struct_literal.values[0],
        field->type, NULL, shape_pointer(field->is_pointer));
      member = codegen_union_first(cg, field, member);
      LLVMValueRef storage[3] = {LLVMConstNull(def->union_anchor), member, LLVMConstNull(def->union_tail)};
      return LLVMConstNamedStruct(def->llvm_type, storage, 3);
    }
    int count = def->definition->field_count;
    struct CompilerArenaMark mark = compiler_arena_mark(cg->scratch);
    unsigned physical_count = LLVMCountStructElementTypes(def->llvm_type);
    LLVMValueRef* members = backend_alloc(cg->scratch, physical_count, sizeof(*members), FALSE);
    if (physical_count != (unsigned)count)
      for (unsigned i = 0; i < physical_count; i++)
        members[i] = LLVMConstNull(LLVMStructGetTypeAtIndex(def->llvm_type, i));
    for (int i = 0; i < count; i++) {
      struct StructField* field = &def->definition->fields[i];
      struct CodegenStruct* nested = field->type == TYPE_STRUCT
        ? structs_resolve(cg, field->struct_name, field->struct_tagged) : NULL;
      members[codegen_field_index(def->definition, (unsigned)i)] = codegen_storage_constant(cg, value->struct_literal.values[i],
        field->type, nested, field->array_length ? field->array_length : shape_pointer(field->is_pointer));
    }
    LLVMValueRef constant = LLVMConstNamedStruct(def->llvm_type, members, physical_count);
    compiler_arena_rewind(cg->scratch, mark);
    return constant;
  }
  if (type_is_vector(type)) {
    LLVMValueRef lanes[64];
    for (int i = 0; i < value->struct_literal.count; i++) {
      lanes[i] = codegen_storage_constant(cg, value->struct_literal.values[i], type_vector_element(type), NULL, 0);
      if (type_is_mask(type)) lanes[i] = LLVMConstInt(codegen_type(cg, TYPE_U8), LLVMConstIntGetZExtValue(lanes[i]), false);
    }
    return LLVMConstVector(lanes, type_vector_lanes(type));
  }
  if (type == TYPE_STR) {
    LLVMValueRef bytes = LLVMConstStringInContext2(cg->context, value->string_value,
      strlen(value->string_value), false);
    LLVMValueRef string = LLVMAddGlobal(cg->mod, LLVMTypeOf(bytes), "$storage.string");
    LLVMSetLinkage(string, LLVMPrivateLinkage);
    LLVMSetGlobalConstant(string, true);
    LLVMSetInitializer(string, bytes);
    return string;
  }
  return codegen_expr(cg, value, type);
}

internal void codegen_persistent(struct Codegen* cg, struct Ast* stmt) {
  enum TypeKind type;
  const char* name;
  i64 shape = 0;
  struct CodegenStruct* def = NULL;
  struct Ast* value = NULL;
  struct Ast aggregate = {0};
  if (stmt->kind == AST_VAR_DECL) {
    type = stmt->var_decl.type;
    name = stmt->var_decl.name;
    value = stmt->var_decl.value;
  } else if (stmt->kind == AST_STRUCT_VAR_DECL) {
    type = TYPE_STRUCT;
    name = stmt->struct_var.name;
    def = structs_resolve(cg, stmt->struct_var.struct_name, stmt->struct_var.tagged);
    value = stmt->struct_var.value;
    if (!value) {
      aggregate.kind = AST_STRUCT_LITERAL;
      aggregate.struct_literal.values = stmt->struct_var.values;
      aggregate.struct_literal.count = stmt->struct_var.value_count;
      value = &aggregate;
    }
  } else {
    type = stmt->array_decl.type;
    name = stmt->array_decl.name;
    shape = stmt->array_decl.length;
    value = stmt->array_decl.initializer;
    if (type == TYPE_STRUCT)
      def = structs_resolve(cg, stmt->array_decl.struct_name, stmt->array_decl.tagged);
  }
  b8 pointers = shape_is_pointer_array(shape);
  i64 count = shape_array_count(shape);
  LLVMTypeRef element = (shape_is_pointer(shape) || pointers) ? LLVMPointerTypeInContext(cg->context, 0)
    : def ? def->llvm_type : codegen_type(cg, type);
  LLVMTypeRef storage_type = shape > 0 ? codegen_shaped_array(element, shape) : element;
  LLVMValueRef initializer;
  if (shape_is_multi_array(shape)) {
    initializer = codegen_storage_constant(cg, value, type, def, shape);
  } else if (shape > 0) {
    b8 literal = value && value->kind == AST_ARRAY_LITERAL;
    LLVMValueRef fill = value && !literal ? codegen_storage_constant(cg, value, type, def, pointers ? ARRAY_RAW_POINTER : 0) : NULL;
    if (fill && LLVMIsNull(fill)) {
      initializer = LLVMConstNull(storage_type);
    } else {
      if ((u64)count > SIZE_MAX / sizeof(LLVMValueRef)) {
        fprintf(stderr, "constant array initializer exceeds compiler addressable range\n"); exit(1);
      }
      struct CompilerArenaMark mark = compiler_arena_mark(cg->scratch);
      LLVMValueRef* values = backend_alloc(cg->scratch, (size_t)count, sizeof(*values), FALSE);
      for (i64 i = 0; i < count; i++)
        values[i] = fill ? fill : codegen_storage_constant(cg, (literal ? value->struct_literal.values[i] : stmt->array_decl.values[i]), type, def, pointers ? ARRAY_RAW_POINTER : 0);
      initializer = LLVMConstArray2(element, values, (u64)count);
      compiler_arena_rewind(cg->scratch, mark);
    }
  } else {
    initializer = codegen_storage_constant(cg, value, type, def, shape);
  }
  // LLVM uniquifies this private symbol for each declaration, including shadowed locals.
  // Use an assembler-safe name for direct Intel memory operands.
  LLVMValueRef slot = LLVMAddGlobal(cg->mod, storage_type, ".ultima.storage");
  LLVMSetLinkage(slot, LLVMInternalLinkage);
  LLVMSetInitializer(slot, initializer);
  if (stmt->thread_local_storage) LLVMSetThreadLocal(slot, 1);
  unsigned align = LLVMABIAlignmentOfType(cg->target_data, storage_type);
  if (stmt->explicit_alignment > align) {
    align = stmt->explicit_alignment;
    LLVMSetAlignment(slot, align);
  }
  if (cg->debug.builder && align <= UINT32_MAX / 8)
    compiler_debug_storage(&cg->debug, slot, name,
      codegen_debug_type(cg, type, def ? def->name : NULL, TRUE, shape, FALSE),
      stmt->span, cg->debug.function_scope, align * 8);
  locals_put(cg, name, slot, type);
  struct Local* local = locals_at(cg, cg->locals_count - 1);
  local->array_length = shape;
  local->borrowed = shape_is_pointer(shape);
  local->struct_name = def ? def->name : NULL;
}

internal LLVMValueRef codegen_const_storage(struct Codegen* cg, struct Local* local) {
  if (local->alloca) return local->alloca;
  struct Ast* stmt = local->const_decl;
  enum TypeKind type = stmt->var_decl.type;
  i64 length = stmt->var_decl.length;
  struct CodegenStruct* def = type == TYPE_STRUCT ? structs_find(cg, stmt->var_decl.struct_name) : NULL;
  LLVMTypeRef element = def ? def->llvm_type : codegen_type(cg, type);
  LLVMTypeRef storage = length > 0 ? LLVMArrayType2(element, (u64)length) : element;
  struct Ast* expr = stmt->var_decl.value;
  LLVMValueRef initializer;
  if (length > 0) {
    struct CompilerArenaMark mark = compiler_arena_mark(cg->scratch);
    LLVMValueRef* values = backend_alloc(cg->scratch, (size_t)length, sizeof(*values), FALSE);
    for (i64 i = 0; i < length; i++)
      values[i] = codegen_storage_constant(cg, expr->struct_literal.values[i], type, def, 0);
    initializer = LLVMConstArray2(element, values, (u64)length);
    compiler_arena_rewind(cg->scratch, mark);
  } else initializer = codegen_storage_constant(cg, expr, type, def, 0);
  LLVMValueRef slot = LLVMAddGlobal(cg->mod, storage, "$const.aggregate");
  LLVMSetLinkage(slot, LLVMPrivateLinkage);
  LLVMSetGlobalConstant(slot, true);
  LLVMSetInitializer(slot, initializer);
  local->alloca = slot;
  return slot;
}

internal void codegen_const_decl(struct Codegen* cg, struct Ast* stmt) {
  if (!stmt->var_decl.constant_data) {
    struct Ast* value = stmt->var_decl.value;
    if (cg->debug.builder && value && value->kind == AST_COMPTIME_VALUE) {
      enum TypeKind type = stmt->var_decl.type;
      compiler_debug_constant(&cg->debug, cg->builder, stmt->var_decl.name, type,
        codegen_debug_type(cg, type, NULL, FALSE, ARRAY_SCALAR, FALSE),
        value->comptime.bits, stmt->span);
    }
    return;
  }
  locals_put(cg, stmt->var_decl.name, NULL, stmt->var_decl.type);
  struct Local* local = locals_at(cg, cg->locals_count - 1);
  local->array_length = stmt->var_decl.length;
  local->struct_name = stmt->var_decl.struct_name;
  local->const_decl = stmt;
}

internal void codegen_stmt_impl(struct Codegen* cg, struct Ast* stmt);
internal void codegen_stmt(struct Codegen* cg, struct Ast* stmt) {
  if (!cg->debug.builder) { codegen_stmt_impl(cg, stmt); return; }
  LLVMMetadataRef previous = LLVMGetCurrentDebugLocation2(cg->builder);
  compiler_debug_location(&cg->debug, cg->builder, stmt->span);
  codegen_stmt_impl(cg, stmt);
  LLVMSetCurrentDebugLocation2(cg->builder, previous);
}

// Emit a cleanup edge without mutating the lexical registration stack. Other
// CFG paths still need the same registrations. No runtime stack is required.
internal void codegen_emit_defers(struct Codegen* cg, struct CodegenDefer* stop) {
  size_t old_visible = cg->cleanup_visible_plus_one;
  LLVMMetadataRef old_scope = cg->debug.scope;
  for (struct CodegenDefer* d = cg->defers; d != stop; d = d->previous) {
    cg->cleanup_visible_plus_one = (size_t)d->visible_count + 1;
    cg->debug.scope = d->debug_scope;
    codegen_stmt(cg, d->action);
  }
  cg->debug.scope = old_scope;
  cg->cleanup_visible_plus_one = old_visible;
}

// Each block has a local symbol scope. The storage instructions remain in
// their LLVM basic blocks, but local names are invisible outside the block.
internal void codegen_block(struct Codegen* cg, struct Ast* block) {
  struct CodegenDefer* cleanup_stop = cg->defers;
  int previous_count = cg->locals_count;
  int previous_scope_start = cg->scope_start;
  cg->scope_start = previous_count;
  LLVMMetadataRef old_location = NULL, old_scope = NULL;
  if (cg->debug.builder) {
    old_location = LLVMGetCurrentDebugLocation2(cg->builder);
    old_scope = compiler_debug_enter_scope(&cg->debug, cg->builder, block->span);
  }

  for (int i = 0; i < block->block.count; i++) {
    if (LLVMGetBasicBlockTerminator(LLVMGetInsertBlock(cg->builder)))
      break;

    codegen_stmt(cg, block->block.statements[i]);
  }

  if (!LLVMGetBasicBlockTerminator(LLVMGetInsertBlock(cg->builder)))
    codegen_emit_defers(cg, cleanup_stop);
  cg->defers = cleanup_stop;
  locals_restore(cg, previous_count);
  cg->scope_start = previous_scope_start;
  if (cg->debug.builder) {
    cg->debug.scope = old_scope;
    LLVMSetCurrentDebugLocation2(cg->builder, old_location);
  }
}

// A bare if/while body also has its own lexical scope. Braced bodies already
// handle their own scope; an extra boundary here is harmless and consistent.
internal void codegen_scoped_stmt(struct Codegen* cg, struct Ast* stmt) {
  struct CodegenDefer* cleanup_stop = cg->defers;
  int previous_count = cg->locals_count;
  int previous_scope_start = cg->scope_start;
  cg->scope_start = previous_count;
  LLVMMetadataRef old_location = NULL, old_scope = NULL;
  if (cg->debug.builder) {
    old_location = LLVMGetCurrentDebugLocation2(cg->builder);
    old_scope = compiler_debug_enter_scope(&cg->debug, cg->builder, stmt->span);
  }

  codegen_stmt(cg, stmt);

  if (!LLVMGetBasicBlockTerminator(LLVMGetInsertBlock(cg->builder)))
    codegen_emit_defers(cg, cleanup_stop);
  cg->defers = cleanup_stop;
  locals_restore(cg, previous_count);
  cg->scope_start = previous_scope_start;
  if (cg->debug.builder) {
    cg->debug.scope = old_scope;
    LLVMSetCurrentDebugLocation2(cg->builder, old_location);
  }
}

// Copy complete array storage, or evaluate the fill expression once and
// broadcast it in a loop. Do not unroll large arrays into thousands of stores.
internal void codegen_array_value(struct Codegen* cg, LLVMValueRef dest,
    enum TypeKind type, const char* struct_name, i64 length, struct Ast* expr) {
  b8 pointers = shape_is_pointer_array(length);
  i64 count = shape_array_count(length);
  LLVMTypeRef element = pointers ? LLVMPointerTypeInContext(cg->context, 0)
    : codegen_declared_type(cg, type, struct_name, TRUE);
  if (!pointers && expr->kind == AST_CALL && expr->call.signature->function.return_shape > 0) {
    LLVMBuildStore(cg->builder, codegen_call(cg, expr), dest);
    return;
  }
  if ((pointers || shape_is_multi_array(length)) && expr->kind == AST_ARRAY_LITERAL) {
    LLVMBuildStore(cg->builder, codegen_inline_array(cg, type, struct_name, length, expr), dest);
    return;
  }
  if (expr->kind == AST_ARRAY_LITERAL) {
    struct CompilerArenaMark mark = compiler_arena_mark(cg->scratch);
    LLVMValueRef* values = backend_alloc(cg->scratch, (size_t)length, sizeof(*values), FALSE);
    struct CodegenStruct* def = type == TYPE_STRUCT ? structs_find(cg, struct_name) : NULL;
    for (i64 i = 0; i < length; i++) values[i] = codegen_storage_constant(cg, expr->struct_literal.values[i], type, def, 0);
    LLVMBuildStore(cg->builder, LLVMConstArray2(element, values, (u64)count), dest);
    compiler_arena_rewind(cg->scratch, mark);
    return;
  }
  if (expr->kind == AST_IDENT) {
    struct Local* source = locals_find(cg, expr->name);
    if (source && source->array_length && (!pointers || shape_is_pointer_array(source->array_length))) {
      LLVMValueRef bytes = LLVMSizeOf(codegen_shaped_array(element, length));
      LLVMBuildMemMove(cg->builder, dest, 1, codegen_array_base(cg, source), 1, bytes);
      return;
    }
  }
  if (expr->kind == AST_FIELD || expr->kind == AST_INDEX) {
    struct PlaceType source = codegen_place_type(cg, expr);
    if (source.array_length > 0 && (!pointers || shape_is_pointer_array(source.array_length))) {
      LLVMValueRef bytes = LLVMSizeOf(codegen_shaped_array(element, length));
      LLVMBuildMemMove(cg->builder, dest, 1, codegen_pointer_expr(cg, expr), 1, bytes);
      return;
    }
  }
  count = shape_array_total(length);
  LLVMValueRef value = pointers ? codegen_pointer_expr(cg, expr) : type == TYPE_STRUCT
    ? codegen_struct_expr(cg, expr, struct_name) : codegen_expr(cg, expr, type);
  LLVMBasicBlockRef entry = LLVMGetInsertBlock(cg->builder);
  LLVMValueRef fn = LLVMGetBasicBlockParent(entry);
  LLVMBasicBlockRef loop = LLVMAppendBasicBlockInContext(cg->context, fn, "array.fill");
  LLVMBasicBlockRef end = LLVMAppendBasicBlockInContext(cg->context, fn, "array.fill.end");
  LLVMBuildBr(cg->builder, loop);
  LLVMPositionBuilderAtEnd(cg->builder, loop);
  LLVMValueRef index = LLVMBuildPhi(cg->builder, cg->i64, "fill.index");
  LLVMValueRef zero = LLVMConstInt(cg->i64, 0, false);
  LLVMAddIncoming(index, &zero, &entry, 1);
  LLVMValueRef address = LLVMBuildGEP2(cg->builder, element, dest, &index, 1, "fill.element");
  LLVMBuildStore(cg->builder, value, address);
  LLVMValueRef next = LLVMBuildAdd(cg->builder, index, LLVMConstInt(cg->i64, 1, false), "fill.next");
  LLVMValueRef done = LLVMBuildICmp(cg->builder, LLVMIntEQ, next,
    LLVMConstInt(cg->i64, (u64)count, false), "fill.done");
  LLVMBuildCondBr(cg->builder, done, end, loop);
  LLVMAddIncoming(index, &next, &loop, 1);
  LLVMPositionBuilderAtEnd(cg->builder, end);
}

// Gather a logical record from either split representation, using the
// caller's bounded loop index (no redundant dynamic bounds checks).
internal LLVMValueRef codegen_split_read(struct Codegen* cg, struct CodegenStruct* storage,
    struct CodegenStruct* record, LLVMValueRef base, LLVMValueRef index) {
  struct CodegenStruct* columns = storage;
  LLVMValueRef lane = index;
  if (struct_is_native_aosoa(storage->definition) || struct_is_component_aosoa(storage->definition)) {
    columns = structs_find(cg, storage->definition->fields[0].struct_name);
    base = codegen_aosoa_block(cg, storage, columns, base, index, &lane);
  }
  return codegen_record_gather(cg, columns, record, base, lane);
}

// Initialize a split layout from an AoS array, another split layout, or a
// single evaluated record. Emit a bounded loop rather than unrolled IR.
internal void codegen_soa_initialize(struct Codegen* cg, struct CodegenStruct* storage,
    LLVMValueRef dest, struct Ast* init, u8 mode) {
  b8 components = struct_is_component_aosoa(storage->definition);
  b8 blocked = struct_is_native_aosoa(storage->definition) || components;
  const char* name = components ? component_aosoa_record_tag(storage->definition)
    : blocked ? aosoa_record_tag(storage->definition) : soa_record_tag(storage->definition);
  struct CodegenStruct* record = structs_find(cg, name);
  i64 length = blocked ? storage->definition->aosoa_count : storage->definition->fields[0].array_length;
  struct CodegenStruct* columns = blocked ? structs_find(cg, storage->definition->fields[0].struct_name) : storage;
  LLVMValueRef source = NULL, value = NULL;
  struct CodegenStruct* source_layout = NULL;
  if (mode == SPLIT_INIT_LAYOUT) {
    struct Local* local = locals_find(cg, init->name);
    source_layout = structs_find(cg, local->struct_name);
    source = codegen_array_base(cg, local);
  } else if (mode == SPLIT_INIT_ARRAY) {
    if (init->kind == AST_IDENT) source = codegen_array_base(cg, locals_find(cg, init->name));
    else {
      // Folded constant arrays need backing storage for indexed loads.
      source = codegen_local_alloca(cg, LLVMArrayType2(record->llvm_type, (u64)length), "soa.source", 0);
      codegen_array_value(cg, source, TYPE_STRUCT, name, length, init);
    }
  } else value = codegen_struct_expr(cg, init, name);
  // The final physical block may contain unused lanes. They start at zero;
  // the bounded scatter below writes only logical records.
  if (blocked) LLVMBuildStore(cg->builder, LLVMConstNull(storage->llvm_type), dest);
  LLVMBasicBlockRef entry = LLVMGetInsertBlock(cg->builder);
  LLVMValueRef fn = LLVMGetBasicBlockParent(entry);
  LLVMBasicBlockRef loop = LLVMAppendBasicBlockInContext(cg->context, fn, "soa.init");
  LLVMBasicBlockRef end = LLVMAppendBasicBlockInContext(cg->context, fn, "soa.init.end");
  LLVMBuildBr(cg->builder, loop);
  LLVMPositionBuilderAtEnd(cg->builder, loop);
  LLVMValueRef index = LLVMBuildPhi(cg->builder, cg->i64, "soa.init.index");
  LLVMValueRef zero = LLVMConstInt(cg->i64, 0, false);
  LLVMAddIncoming(index, &zero, &entry, 1);
  if (mode == SPLIT_INIT_LAYOUT) {
    value = codegen_split_read(cg, source_layout, record, source, index);
  } else if (mode == SPLIT_INIT_ARRAY) {
    LLVMValueRef item = LLVMBuildGEP2(cg->builder, record->llvm_type, source, &index, 1, "soa.source.item");
    value = LLVMBuildLoad2(cg->builder, record->llvm_type, item, "soa.source.record");
  }
  LLVMValueRef block_base = dest, lane = index;
  if (blocked) block_base = codegen_aosoa_block(cg, storage, columns, dest, index, &lane);
  codegen_record_scatter(cg, columns, record, block_base, lane, value);
  LLVMValueRef next = LLVMBuildAdd(cg->builder, index, LLVMConstInt(cg->i64, 1, false), "soa.init.next");
  LLVMValueRef done = LLVMBuildICmp(cg->builder, LLVMIntEQ, next,
    LLVMConstInt(cg->i64, (u64)length, false), "soa.init.done");
  LLVMBuildCondBr(cg->builder, done, end, loop);
  LLVMAddIncoming(index, &next, &loop, 1);
  LLVMPositionBuilderAtEnd(cg->builder, end);
}

// Gather a fixed SoA collection into independent, contiguous AoS records.
internal void codegen_soa_to_aos(struct Codegen* cg, LLVMValueRef dest,
    struct CodegenStruct* record, i64 length, struct Ast* init) {
  struct Local* source = locals_find(cg, init->name);
  struct CodegenStruct* storage = structs_find(cg, source->struct_name);
  LLVMValueRef base = codegen_array_base(cg, source);
  LLVMBasicBlockRef entry = LLVMGetInsertBlock(cg->builder);
  LLVMValueRef fn = LLVMGetBasicBlockParent(entry);
  LLVMBasicBlockRef loop = LLVMAppendBasicBlockInContext(cg->context, fn, "soa.gather");
  LLVMBasicBlockRef end = LLVMAppendBasicBlockInContext(cg->context, fn, "soa.gather.end");
  LLVMBuildBr(cg->builder, loop);
  LLVMPositionBuilderAtEnd(cg->builder, loop);
  LLVMValueRef index = LLVMBuildPhi(cg->builder, cg->i64, "soa.gather.index");
  LLVMValueRef zero = LLVMConstInt(cg->i64, 0, false);
  LLVMAddIncoming(index, &zero, &entry, 1);
  LLVMValueRef value = codegen_split_read(cg, storage, record, base, index);
  LLVMValueRef item = LLVMBuildGEP2(cg->builder, record->llvm_type, dest, &index, 1, "soa.gather.item");
  LLVMBuildStore(cg->builder, value, item);
  LLVMValueRef next = LLVMBuildAdd(cg->builder, index, LLVMConstInt(cg->i64, 1, false), "soa.gather.next");
  LLVMValueRef done = LLVMBuildICmp(cg->builder, LLVMIntEQ, next,
    LLVMConstInt(cg->i64, (u64)length, false), "soa.gather.done");
  LLVMBuildCondBr(cg->builder, done, end, loop);
  LLVMAddIncoming(index, &next, &loop, 1);
  LLVMPositionBuilderAtEnd(cg->builder, end);
}

// LLVM loop IDs are self-referential metadata nodes, attached to the backedge.
internal LLVMMetadataRef codegen_loop_property(struct Codegen* cg, const char* name,
    LLVMTypeRef type, u32 value) {
  LLVMMetadataRef operands[2] = {LLVMMDStringInContext2(cg->context, name, strlen(name)), NULL};
  if (type) operands[1] = LLVMValueAsMetadata(LLVMConstInt(type, value, false));
  return LLVMMDNodeInContext2(cg->context, operands, type ? 2 : 1);
}

internal void codegen_loop_metadata(struct Codegen* cg, struct Ast* loop, LLVMValueRef branch) {
  if (!loop->loop_unroll && !loop->loop_vectorize) return;
  LLVMMetadataRef operands[4];
  unsigned count = 1;
  operands[0] = LLVMTemporaryMDNode(cg->context, NULL, 0);
  if (loop->loop_unroll == 1)
    operands[count++] = codegen_loop_property(cg, "llvm.loop.unroll.disable", NULL, 0);
  else if (loop->loop_unroll)
    operands[count++] = codegen_loop_property(cg, "llvm.loop.unroll.count", cg->i32, loop->loop_unroll);
  if (loop->loop_vectorize) {
    operands[count++] = codegen_loop_property(cg, "llvm.loop.vectorize.enable", cg->i1, loop->loop_vectorize != 1);
    if (loop->loop_vectorize != 1)
      operands[count++] = codegen_loop_property(cg, "llvm.loop.vectorize.width", cg->i32, loop->loop_vectorize);
  }
  LLVMMetadataRef id = LLVMMDNodeInContext2(cg->context, operands, count);
  LLVMMetadataReplaceAllUsesWith(operands[0], id);
  unsigned kind = LLVMGetMDKindIDInContext(cg->context, "llvm.loop", 9);
  LLVMSetMetadata(branch, kind, LLVMMetadataAsValue(cg->context, id));
}

internal void codegen_loop_backedge(struct Codegen* cg, struct Ast* loop, LLVMBasicBlockRef target) {
  codegen_loop_metadata(cg, loop, LLVMBuildBr(cg->builder, target));
}

internal LLVMValueRef codegen_switch(struct Codegen* cg, struct Ast* stmt, LLVMTypeRef result_type, const char* result_name) {
  b8 expression = stmt->kind == AST_SWITCH_EXPR;
  LLVMValueRef phi = NULL;
  LLVMValueRef selector = codegen_expr(cg, stmt->switch_stmt.selector, stmt->switch_stmt.type);
  LLVMValueRef fn = LLVMGetBasicBlockParent(LLVMGetInsertBlock(cg->builder));
  LLVMBasicBlockRef selector_end = LLVMGetInsertBlock(cg->builder);
  LLVMBasicBlockRef end = LLVMAppendBasicBlockInContext(cg->context, fn, "switch.end");
  if (expression) {
    LLVMPositionBuilderAtEnd(cg->builder, end);
    phi = LLVMBuildPhi(cg->builder, result_type, "switch.value");
    // Restore the selector's final block (it may itself contain control flow).
    LLVMPositionBuilderAtEnd(cg->builder, selector_end);
  }
  LLVMBasicBlockRef default_block = end;
  struct Ast* list = stmt->switch_stmt.cases;
  unsigned count = 0;
  b8 has_ranges = FALSE;
  for (int i = 0; i < list->block.count; i++) {
    struct Ast* arm = list->block.statements[i];
    if (!arm->switch_case.label_count)
      default_block = LLVMAppendBasicBlockInContext(cg->context, fn, "switch.default");
    for (int k = 0; k < arm->switch_case.label_count; k++) {
      if (arm->switch_case.labels[k].upper) has_ranges = TRUE;
      else count++;
    }
  }
  // Unnamed enum representations are legal. Exhaustive declared-member
  // coverage must not turn an unmatched value into undefined behavior.
  LLVMBasicBlockRef invalid_enum = NULL;
  if (stmt->switch_stmt.enum_exhaustive && default_block == end) {
    invalid_enum = LLVMAppendBasicBlockInContext(cg->context, fn, "switch.enum.invalid");
    default_block = invalid_enum;
  }
  // Check intervals with two comparisons each, then use a native switch
  // for singleton values. No expansion proportional to interval length.
  LLVMBasicBlockRef range_test = LLVMGetInsertBlock(cg->builder);
  LLVMBasicBlockRef singleton_dispatch = range_test;
  if (has_ranges) {
    singleton_dispatch = LLVMAppendBasicBlockInContext(cg->context, fn, "switch.singletons");
    LLVMPositionBuilderAtEnd(cg->builder, singleton_dispatch);
  }
  LLVMValueRef dispatch = LLVMBuildSwitch(cg->builder, selector, default_block, count);
  b8 signed_selector = type_is_signed(type_representation(stmt->switch_stmt.type));
  LLVMBasicBlockRef previous_break = cg->loop_break;
  struct CodegenDefer* previous_break_cleanup = cg->break_cleanup_stop;
  if (!expression) { cg->break_cleanup_stop = cg->defers; cg->loop_break = end; }
  // Keep at most one successor block ready; each body is emitted once.
  LLVMBasicBlockRef block = list->block.count && list->block.statements[0]->switch_case.label_count
    ? LLVMAppendBasicBlockInContext(cg->context, fn, "switch.case") : default_block;
  for (int i = 0; i < list->block.count; i++) {
    struct Ast* arm = list->block.statements[i];
    LLVMBasicBlockRef next_block = end;
    if (i + 1 < list->block.count)
      next_block = list->block.statements[i + 1]->switch_case.label_count
        ? LLVMAppendBasicBlockInContext(cg->context, fn, "switch.case") : default_block;
    if (arm->switch_case.label_count) {
      for (int k = 0; k < arm->switch_case.label_count; k++) {
        struct AstSwitchLabel* entry = &arm->switch_case.labels[k];
        LLVMValueRef lower = LLVMConstInt(LLVMTypeOf(selector), entry->bits, false);
        if (!entry->upper) {
          LLVMAddCase(dispatch, lower, block);
          continue;
        }
        LLVMValueRef upper = LLVMConstInt(LLVMTypeOf(selector), entry->upper_bits, false);
        LLVMBasicBlockRef next = LLVMAppendBasicBlockInContext(cg->context, fn, "switch.range.next");
        LLVMPositionBuilderAtEnd(cg->builder, range_test);
        LLVMValueRef ge = LLVMBuildICmp(cg->builder, signed_selector ? LLVMIntSGE : LLVMIntUGE, selector, lower, "switch.range.ge");
        LLVMValueRef le = LLVMBuildICmp(cg->builder, signed_selector ? LLVMIntSLE : LLVMIntULE, selector, upper, "switch.range.le");
        LLVMValueRef inside = LLVMBuildAnd(cg->builder, ge, le, "switch.range.inside");
        LLVMBuildCondBr(cg->builder, inside, block, next);
        range_test = next;
      }
    }
    LLVMPositionBuilderAtEnd(cg->builder, block);
    if (expression) {
      LLVMValueRef value = result_name
        ? codegen_struct_expr(cg, arm->switch_case.body, result_name)
        : codegen_expr(cg, arm->switch_case.body, stmt->switch_stmt.result_type);
      LLVMBasicBlockRef predecessor = LLVMGetInsertBlock(cg->builder);
      LLVMBuildBr(cg->builder, end);
      LLVMAddIncoming(phi, &value, &predecessor, 1);
    } else {
      codegen_scoped_stmt(cg, arm->switch_case.body);
      if (!LLVMGetBasicBlockTerminator(LLVMGetInsertBlock(cg->builder)))
        LLVMBuildBr(cg->builder, arm->switch_case.fallthrough ? next_block : end);
    }
    block = next_block;
  }
  if (has_ranges) {
    LLVMPositionBuilderAtEnd(cg->builder, range_test);
    LLVMBuildBr(cg->builder, singleton_dispatch);
  }
  if (invalid_enum) {
    LLVMPositionBuilderAtEnd(cg->builder, invalid_enum);
    LLVMValueRef reason = LLVMConstInt(cg->i32, 5, false);
    LLVMBuildCall2(cg->builder, cg->arithmetic_error_type, cg->arithmetic_error_fn, &reason, 1, "");
    LLVMBuildUnreachable(cg->builder);
  }
  cg->loop_break = previous_break;
  cg->break_cleanup_stop = previous_break_cleanup;
  LLVMPositionBuilderAtEnd(cg->builder, end);
  if (!expression && !LLVMGetFirstUse(LLVMBasicBlockAsValue(end))) LLVMBuildUnreachable(cg->builder);
  return phi;
}

internal void codegen_stmt_impl(struct Codegen* cg, struct Ast* stmt) {
  if (stmt->kind == AST_CONST_DECL) { codegen_const_decl(cg, stmt); return; }
  if ((stmt->kind == AST_VAR_DECL || stmt->kind == AST_ARRAY_DECL ||
       stmt->kind == AST_STRUCT_VAR_DECL) && stmt->persistent_storage) {
    codegen_persistent(cg, stmt);
    return;
  }
  switch (stmt->kind) {
    case AST_VAR_DECL: {
      enum TypeKind type = stmt->var_decl.type;
      LLVMTypeRef llvm_type = codegen_type(cg, type);
      LLVMValueRef value = stmt->uninitialized_storage ? NULL : codegen_expr(cg, stmt->var_decl.value, type);
      LLVMValueRef slot = codegen_local_alloca(cg, llvm_type, stmt->var_decl.name, stmt->explicit_alignment);
      if (value) LLVMBuildStore(cg->builder, value, slot);
      locals_put(cg, stmt->var_decl.name, slot, type);
      if (cg->debug.builder)
        compiler_debug_typed_variable(&cg->debug, cg->builder, slot, stmt->var_decl.name,
          codegen_debug_type(cg, type, NULL, FALSE, ARRAY_SCALAR, FALSE), stmt->span, 0);
    } break;

    case AST_STRUCT_VAR_DECL: {
      struct CodegenStruct* def = structs_resolve(cg,
        stmt->struct_var.struct_name, stmt->struct_var.tagged);
      if (!def) { fprintf(stderr, "unknown struct type\n"); exit(1); }
      LLVMValueRef slot = codegen_local_alloca(cg, def->llvm_type, stmt->struct_var.name, stmt->explicit_alignment);
      LLVMValueRef value;
      if (stmt->uninitialized_storage) {
        value = NULL; // Do not touch the automatic storage, including padding.
      } else if (struct_is_component_aosoa(def->definition) && stmt->struct_var.value &&
          stmt->struct_var.split_initializer == SPLIT_INIT_PHYSICAL) {
        value = codegen_struct_expr(cg, stmt->struct_var.value, def->name);
      } else if (struct_is_component_aosoa(def->definition) ||
          struct_is_native_aosoa(def->definition) || struct_is_native_soa(def->definition)) {
        if (stmt->struct_var.value) {
          codegen_soa_initialize(cg, def, slot, stmt->struct_var.value, stmt->struct_var.split_initializer);
          value = NULL;
        } else value = LLVMConstNull(def->llvm_type);
      } else if (stmt->struct_var.value) {
        value = codegen_struct_expr(cg, stmt->struct_var.value, def->name);
      } else {
        struct Ast aggregate = {0};
        aggregate.kind = AST_STRUCT_LITERAL;
        aggregate.struct_literal.values = stmt->struct_var.values;
        aggregate.struct_literal.count = stmt->struct_var.value_count;
        value = codegen_struct_expr(cg, &aggregate, def->name);
      }
      if (value) LLVMBuildStore(cg->builder, value, slot);
      locals_put(cg, stmt->struct_var.name, slot, TYPE_STRUCT);
      locals_at(cg, cg->locals_count - 1)->struct_name = def->name;
      if (cg->debug.builder)
        compiler_debug_typed_variable(&cg->debug, cg->builder, slot, stmt->struct_var.name,
          def->debug_type, stmt->span, 0);
    } break;

    case AST_FIELD_ASSIGN: {
      struct Ast target = {0};
      target.kind = AST_FIELD;
      target.span = stmt->span;
      target.field.base = stmt->field_assign.base;
      target.field.field = stmt->field_assign.field;
      target.field.ordinal = stmt->field_assign.ordinal;
      struct PlaceType field = codegen_place_type(cg, &target);
      if (target.field.ordinal == AST_FIELD_SWIZZLE_ORDINAL) {
        codegen_swizzle_update(cg, &target, field.type, stmt->field_assign.op, stmt->field_assign.value);
        break;
      }
      LLVMValueRef address = codegen_place_address(cg, &target);
      if (stmt->field_assign.op != ASSIGN_SET) {
        if (shape_is_pointer(field.array_length))
          codegen_pointer_update(cg, address, field.type, field.struct_name, field.array_length, stmt->field_assign.op, stmt->field_assign.value);
        else if (field.type == TYPE_STRUCT)
          codegen_struct_update(cg, address, field.struct_name, stmt->field_assign.op, stmt->field_assign.value, stmt->field_assign.custom_update);
        else if (type_is_vector(field.type))
          codegen_vector_update(cg, address, field.type, stmt->field_assign.op, stmt->field_assign.value);
        else
          codegen_component_update(cg, address, field.type, stmt->field_assign.op, stmt->field_assign.value);
        break;
      }
      LLVMValueRef value = field.array_length > 0
        ? codegen_inline_array(cg, field.type, field.struct_name, field.array_length, stmt->field_assign.value)
        : shape_is_pointer(field.array_length)
        ? codegen_pointer_expr(cg, stmt->field_assign.value)
        : field.type == TYPE_STRUCT
        ? codegen_struct_expr(cg, stmt->field_assign.value, field.struct_name)
        : codegen_expr(cg, stmt->field_assign.value, field.type);
      LLVMBuildStore(cg->builder, value, address);
    } break;

    case AST_ARRAY_DECL: {
      enum TypeKind element = stmt->array_decl.type;
      i64 length = stmt->array_decl.length;
      struct CodegenStruct* def = element == TYPE_STRUCT
        ? structs_resolve(cg, stmt->array_decl.struct_name, stmt->array_decl.tagged)
        : NULL;
      LLVMTypeRef element_type = shape_is_pointer_array(length) ? LLVMPointerTypeInContext(cg->context, 0)
        : def ? def->llvm_type : codegen_type(cg, element);
      LLVMValueRef slot;
      if (shape_is_pointer(length)) {
        LLVMValueRef value = stmt->uninitialized_storage ? NULL : codegen_pointer_expr(cg, stmt->array_decl.initializer);
        slot = codegen_local_alloca(cg, LLVMPointerTypeInContext(cg->context, 0), stmt->array_decl.name, stmt->explicit_alignment);
        if (value) LLVMBuildStore(cg->builder, value, slot);
      } else {
        LLVMTypeRef array_type = codegen_shaped_array(element_type, length);
        slot = codegen_local_alloca(cg, array_type, stmt->array_decl.name, stmt->explicit_alignment);
        if (stmt->uninitialized_storage) {
          // No initializer stores or memset.
        } else if (stmt->array_decl.soa_initializer) {
          codegen_soa_to_aos(cg, slot, def, length, stmt->array_decl.initializer);
        } else if (stmt->array_decl.initializer) {
          codegen_array_value(cg, slot, element, def ? def->name : NULL,
                              length, stmt->array_decl.initializer);
        } else {
          for (int i = 0; i < stmt->array_decl.value_count; i++) {
            LLVMValueRef value = shape_is_pointer_array(length) ? codegen_pointer_expr(cg, stmt->array_decl.values[i])
              : def ? codegen_struct_expr(cg, stmt->array_decl.values[i], def->name)
              : codegen_expr(cg, stmt->array_decl.values[i], element);
            LLVMValueRef offset = LLVMConstInt(cg->i64, (u64)i, false);
            LLVMValueRef address = LLVMBuildGEP2(cg->builder, element_type,
              slot, &offset, 1, "array.initializer.element");
            LLVMBuildStore(cg->builder, value, address);
          }
        }
      }
      locals_put(cg, stmt->array_decl.name, slot, element);
      locals_at(cg, cg->locals_count - 1)->array_length = length;
      locals_at(cg, cg->locals_count - 1)->borrowed = shape_is_pointer(length);
      if (def) locals_at(cg, cg->locals_count - 1)->struct_name = def->name;
      if (cg->debug.builder)
        compiler_debug_typed_variable(&cg->debug, cg->builder, slot, stmt->array_decl.name,
          codegen_debug_type(cg, element, stmt->array_decl.struct_name,
            stmt->array_decl.tagged, length, FALSE), stmt->span, 0);
    } break;

    case AST_INDEX_ASSIGN: {
      struct Ast target = {0};
      target.kind = AST_INDEX;
      target.span = stmt->span;
      target.index.base = stmt->index_assign.base;
      target.index.offset = stmt->index_assign.offset;
      target.index.explicit_deref = stmt->index_assign.explicit_deref;
      struct PlaceType element = codegen_place_type(cg, &target);
      if (ast_is_split_vector(&target)) {
        LLVMValueRef addresses[4], result;
        enum TypeKind type = element.type;
        codegen_split_vector_addresses(cg, &target, addresses);
        if (stmt->index_assign.op == ASSIGN_SET)
          result = codegen_expr(cg, stmt->index_assign.value, type);
        else {
          enum BinaryOp binary;
          if (!assign_binary_op(stmt->index_assign.op, &binary)) abort();
          LLVMValueRef old = codegen_split_vector_gather(cg, type, addresses);
          if (binary_is_shift(binary))
            result = codegen_vector_shift(cg, old, stmt->index_assign.value, type, binary == BIN_SHIFT_RIGHT);
          else {
            LLVMValueRef rhs = codegen_vector_operand(cg, stmt->index_assign.value, type);
            result = codegen_vector_binary(cg, type, binary, old, rhs);
          }
        }
        for (unsigned i = 0; i < type_vector_lanes(type); i++) {
          LLVMValueRef lane = LLVMBuildExtractElement(cg->builder, result, LLVMConstInt(cg->i32, i, false), "split.scatter");
          LLVMBuildStore(cg->builder, lane, addresses[i]);
        }
        break;
      }
      struct CodegenStruct* storage = codegen_soa_selection(cg, &target);
      if (storage && struct_is_split_view(storage->definition)) {
        codegen_soa_view_record(cg, storage, &target, stmt->index_assign.value);
        break;
      }
      if (storage) {
        LLVMValueRef base;
        LLVMValueRef index = codegen_soa_index(cg, &target, &storage, &base);
        LLVMValueRef record = codegen_struct_expr(cg, stmt->index_assign.value, element.struct_name);
        codegen_record_scatter(cg, storage, structs_find(cg, element.struct_name), base, index, record);
        break;
      }
      LLVMValueRef address = codegen_place_address(cg, &target);
      if (stmt->index_assign.op != ASSIGN_SET) {
        if (shape_is_pointer(element.array_length))
          codegen_pointer_update(cg, address, element.type, element.struct_name, element.array_length, stmt->index_assign.op, stmt->index_assign.value);
        else if (element.type == TYPE_STRUCT)
          codegen_struct_update(cg, address, element.struct_name, stmt->index_assign.op, stmt->index_assign.value, stmt->index_assign.custom_update);
        else if (type_is_vector(element.type))
          codegen_vector_update(cg, address, element.type, stmt->index_assign.op, stmt->index_assign.value);
        else
          codegen_component_update(cg, address, element.type, stmt->index_assign.op, stmt->index_assign.value);
        break;
      }
      LLVMValueRef value = element.array_length > 0
        ? codegen_inline_array(cg, element.type, element.struct_name, element.array_length, stmt->index_assign.value)
        : shape_is_pointer(element.array_length)
        ? codegen_pointer_expr(cg, stmt->index_assign.value)
        : element.type == TYPE_STRUCT
        ? codegen_struct_expr(cg, stmt->index_assign.value, element.struct_name)
        : codegen_expr(cg, stmt->index_assign.value, element.type);
      if (codegen_mask_lane(cg, &target))
        value = LLVMBuildZExt(cg->builder, value, codegen_type(cg, TYPE_U8), "mask.lane");
      LLVMBuildStore(cg->builder, value, address);
    } break;

    case AST_ASSIGN: {
      struct Local* local = locals_find(cg, stmt->assign.name);
      if (!local) {
        fprintf(stderr, "unknown identifier: %s\n", stmt->assign.name);
        exit(1);
      }
      if (shape_is_pointer(local->array_length)) {
        LLVMValueRef result;
        if (stmt->assign.op == ASSIGN_SET) {
          result = codegen_pointer_expr(cg, stmt->assign.value);
        } else {
          LLVMValueRef base = codegen_array_base(cg, local);
          LLVMValueRef offset = stmt->assign.value
            ? codegen_integer_offset(cg, stmt->assign.value)
            : LLVMConstInt(cg->i64, 1, false);
          if (stmt->assign.op == ASSIGN_SUB || stmt->assign.op == ASSIGN_DEC)
            offset = LLVMBuildNeg(cg->builder, offset, "pointer.negate");
          result = LLVMBuildGEP2(cg->builder, codegen_pointer_element(cg, local->type, local->struct_name, local->array_length), base, &offset, 1, "pointer.update");
        }
        LLVMBuildStore(cg->builder, result, local->alloca);
        break;
      }
      if (stmt->assign.layout == LAYOUT_ASSIGN_SCATTER || stmt->assign.layout == LAYOUT_ASSIGN_SPLIT) {
        codegen_soa_initialize(cg, structs_find(cg, local->struct_name),
          local->alloca, stmt->assign.value,
          stmt->assign.layout == LAYOUT_ASSIGN_SPLIT ? SPLIT_INIT_LAYOUT : SPLIT_INIT_ARRAY);
        break;
      }
      if (stmt->assign.layout == LAYOUT_ASSIGN_GATHER) {
        codegen_soa_to_aos(cg, codegen_array_base(cg, local),
          structs_find(cg, local->struct_name), local->array_length, stmt->assign.value);
        break;
      }
      if (local->array_length) {
        LLVMValueRef dest = codegen_array_base(cg, local);
        codegen_array_value(cg, dest, local->type, local->struct_name,
                            local->array_length, stmt->assign.value);
        break;
      }
      if (local->type == TYPE_STRUCT) {
        if (stmt->assign.op != ASSIGN_SET) {
          codegen_struct_update(cg, local->alloca, local->struct_name, stmt->assign.op, stmt->assign.value, stmt->assign.custom_update);
          break;
        }
        LLVMValueRef value = codegen_struct_expr(cg, stmt->assign.value,
                                                   local->struct_name);
        LLVMBuildStore(cg->builder, value, local->alloca);
        break;
      }

      // Ordinary assignment supports bool. Arithmetic updates require numeric types.
      if (stmt->assign.op == ASSIGN_SET) {
        LLVMValueRef value = codegen_expr(cg, stmt->assign.value, local->type);
        LLVMBuildStore(cg->builder, value, local->alloca);
        break;
      }

      if (type_is_vector(local->type)) {
        codegen_vector_update(cg, local->alloca, local->type, stmt->assign.op, stmt->assign.value);
        break;
      }
      if (!type_is_numeric(local->type)) {
        fprintf(stderr, "update requires integer variable: %s\n", local->name);
        exit(1);
      }

      LLVMTypeRef type = codegen_type(cg, local->type);
      LLVMValueRef old_value = LLVMBuildLoad2(cg->builder, type, local->alloca, local->name);
      if (assign_is_shift(stmt->assign.op)) {
        LLVMValueRef result = codegen_shift(cg, old_value, stmt->assign.value, local->type,
                                           stmt->assign.op == ASSIGN_SHIFT_RIGHT);
        LLVMBuildStore(cg->builder, result, local->alloca);
        break;
      }
      LLVMValueRef amount = stmt->assign.value
        ? codegen_expr(cg, stmt->assign.value, local->type)
        : type_is_float(local->type)
          ? LLVMConstReal(type, 1.0) : LLVMConstInt(type, 1, false);
      LLVMValueRef result;

      if (type_is_float(local->type)) {
        switch (stmt->assign.op) {
          case ASSIGN_ADD: case ASSIGN_INC:
            result = LLVMBuildFAdd(cg->builder, old_value, amount, "faddtmp"); break;
          case ASSIGN_SUB: case ASSIGN_DEC:
            result = LLVMBuildFSub(cg->builder, old_value, amount, "fsubtmp"); break;
          case ASSIGN_MUL:
            result = LLVMBuildFMul(cg->builder, old_value, amount, "fmultmp"); break;
          case ASSIGN_DIV:
            result = LLVMBuildFDiv(cg->builder, old_value, amount, "fdivtmp"); break;
          default:
            fprintf(stderr, "remainder requires integer operands\n"); exit(1);
        }
        LLVMBuildStore(cg->builder, result, local->alloca);
        break;
      }

      if (stmt->assign.op == ASSIGN_ADD || stmt->assign.op == ASSIGN_INC)
        result = LLVMBuildAdd(cg->builder, old_value, amount, "addtmp");
      else if (stmt->assign.op == ASSIGN_SUB || stmt->assign.op == ASSIGN_DEC)
        result = LLVMBuildSub(cg->builder, old_value, amount, "subtmp");
      else if (stmt->assign.op == ASSIGN_MUL)
        result = LLVMBuildMul(cg->builder, old_value, amount, "multmp");
      else if (stmt->assign.op == ASSIGN_BIT_AND)
        result = LLVMBuildAnd(cg->builder, old_value, amount, "bit.and");
      else if (stmt->assign.op == ASSIGN_BIT_OR)
        result = LLVMBuildOr(cg->builder, old_value, amount, "bit.or");
      else if (stmt->assign.op == ASSIGN_BIT_XOR)
        result = LLVMBuildXor(cg->builder, old_value, amount, "bit.xor");
      else if (stmt->assign.op == ASSIGN_DIV || stmt->assign.op == ASSIGN_MOD)
        result = codegen_divrem(cg, old_value, amount, local->type,
                                stmt->assign.op == ASSIGN_MOD);
      else {
        fprintf(stderr, "unknown assignment operator\n");
        exit(1);
      }

      LLVMBuildStore(cg->builder, result, local->alloca);
    } break;

    case AST_CALL: {
      if (stmt->call.indirect || strcmp(stmt->call.callee, "print") != 0) {
        codegen_call(cg, stmt);
        break;
      }

      if (stmt->call.arg_count != 1) {
        fprintf(stderr, "print expects one argument\n");
        exit(1);
      }

      struct Ast* arg = stmt->call.args[0];
      enum TypeKind type = infer_expr_type(cg, arg);
      LLVMValueRef value = codegen_expr(cg, arg, type);
      type = type_representation(type);
      LLVMValueRef fn;
      LLVMTypeRef fn_type;

      if (type == TYPE_CHAR) {
        value = LLVMBuildZExt(cg->builder, value, cg->i32, "chararg");
        fn = cg->print_char_fn;
        fn_type = cg->print_char_type;
      } else if (type == TYPE_STR) {
        fn = cg->print_str_fn;
        fn_type = cg->print_str_type;
      } else if (type == TYPE_BOOL) {
        value = LLVMBuildZExt(cg->builder, value, cg->i32, "boolarg");
        fn = cg->print_bool_fn;
        fn_type = cg->print_bool_type;
      } else if (type == TYPE_R32) {
        fn = cg->print_r32_fn;
        fn_type = cg->print_r32_type;
      } else if (type == TYPE_R64) {
        fn = cg->print_r64_fn;
        fn_type = cg->print_r64_type;
      } else if (type == TYPE_U64) {
        fn = cg->print_u64_fn;
        fn_type = cg->print_u64_type;
      } else if (type == TYPE_I64 || type == TYPE_U32) {
        if (type == TYPE_U32)
          value = LLVMBuildZExt(cg->builder, value, cg->i64, "print.u32");
        fn = cg->print_i64_fn;
        fn_type = cg->print_i64_type;
      } else {
        if (type_width(type) < 32)
          value = type_is_signed(type)
            ? LLVMBuildSExt(cg->builder, value, cg->i32, "print.signed")
            : LLVMBuildZExt(cg->builder, value, cg->i32, "print.unsigned");
        fn = cg->print_i32_fn;
        fn_type = cg->print_i32_type;
      }

      LLVMBuildCall2(cg->builder, fn_type, fn, &value, 1, "");
    } break;

    case AST_DEFER: {
      struct CodegenDefer* d = backend_alloc(cg->scratch, 1, sizeof(*d), FALSE);
      *d = (struct CodegenDefer){stmt->escape_stmt.body, cg->locals_count, cg->debug.scope, cg->defers};
      cg->defers = d;
    } break;

    case AST_RETURN: {
      if (cg->current_return_type == TYPE_VOID && !cg->current_return_shape) {
        codegen_emit_defers(cg, NULL);
        LLVMBuildRetVoid(cg->builder);
      } else {
        LLVMValueRef value;
        if (cg->current_return_shape > 0) {
          LLVMTypeRef element = codegen_declared_type(cg, cg->current_return_type, cg->current_return_struct_name, TRUE);
          LLVMTypeRef array = LLVMArrayType2(element, (u64)cg->current_return_shape);
          struct Ast* result = stmt->return_value;
          struct Local* source = result->kind == AST_IDENT ? locals_find(cg, result->name) : NULL;
          if (result->kind == AST_CALL && result->call.signature->function.return_shape > 0) {
            value = codegen_call(cg, result);
          } else if (source && source->array_length > 0) {
            value = LLVMBuildLoad2(cg->builder, array, codegen_array_base(cg, source), "array.return.value");
          } else {
            LLVMValueRef slot = codegen_local_alloca(cg, array, "array.return", 0);
            codegen_array_value(cg, slot, cg->current_return_type, cg->current_return_struct_name, cg->current_return_shape, result);
            value = LLVMBuildLoad2(cg->builder, array, slot, "array.return.value");
          }
        } else value = cg->current_return_shape
          ? codegen_pointer_expr(cg, stmt->return_value)
          : cg->current_return_type == TYPE_STRUCT
          ? codegen_struct_expr(cg, stmt->return_value, cg->current_return_struct_name)
          : codegen_expr(cg, stmt->return_value, cg->current_return_type);
        codegen_emit_defers(cg, NULL);
        LLVMBuildRet(cg->builder, value);
      }
    } break;

    case AST_BLOCK:
      codegen_block(cg, stmt);
      break;

    case AST_SWITCH:
      codegen_switch(cg, stmt, NULL, NULL);
      break;

    case AST_WHILE: {
      LLVMValueRef fn = LLVMGetBasicBlockParent(LLVMGetInsertBlock(cg->builder));
      LLVMBasicBlockRef condition_block = LLVMAppendBasicBlockInContext(cg->context, fn, "while.condition");
      LLVMBasicBlockRef body_block = LLVMAppendBasicBlockInContext(cg->context, fn, "while.body");
      LLVMBasicBlockRef end_block = LLVMAppendBasicBlockInContext(cg->context, fn, "while.end");

      // Nested loops override the targets only while generating their body.
      LLVMBasicBlockRef previous_continue = cg->loop_continue;
      struct CodegenDefer* previous_continue_cleanup = cg->continue_cleanup_stop;
      cg->continue_cleanup_stop = cg->defers;
      LLVMBasicBlockRef previous_break = cg->loop_break;
      struct CodegenDefer* previous_break_cleanup = cg->break_cleanup_stop;
      cg->break_cleanup_stop = cg->defers;
      b8 post_test = stmt->while_stmt.post_test;
      // Pre-test annotated loops need a latch; post-test loops already have
      // a single conditional backedge, and continue goes to the condition.
      LLVMBasicBlockRef latch = !post_test && (stmt->loop_unroll || stmt->loop_vectorize)
        ? LLVMAppendBasicBlockInContext(cg->context, fn, "while.latch") : condition_block;
      cg->loop_continue = latch;
      cg->loop_break = end_block;

      // Do-while enters its body unconditionally; ordinary while tests first.
      LLVMBuildBr(cg->builder, post_test ? body_block : condition_block);

      LLVMPositionBuilderAtEnd(cg->builder, condition_block);
      LLVMValueRef condition = codegen_expr(cg, stmt->while_stmt.condition, TYPE_BOOL);
      LLVMValueRef branch = LLVMBuildCondBr(cg->builder, condition, body_block, end_block);
      if (post_test) codegen_loop_metadata(cg, stmt, branch);

      LLVMPositionBuilderAtEnd(cg->builder, body_block);
      codegen_scoped_stmt(cg, stmt->while_stmt.body);

      // A break, continue, or return already terminated the current block.
      if (!LLVMGetBasicBlockTerminator(LLVMGetInsertBlock(cg->builder)))
        LLVMBuildBr(cg->builder, latch);
      if (latch != condition_block) {
        LLVMPositionBuilderAtEnd(cg->builder, latch);
        codegen_loop_backedge(cg, stmt, condition_block);
      }

      cg->loop_continue = previous_continue;
      cg->continue_cleanup_stop = previous_continue_cleanup;
      cg->loop_break = previous_break;
      cg->break_cleanup_stop = previous_break_cleanup;
      LLVMPositionBuilderAtEnd(cg->builder, end_block);
    } break;

    case AST_FOR: {
      int previous_count = cg->locals_count;
      int previous_scope_start = cg->scope_start;
      cg->scope_start = previous_count;
      LLVMMetadataRef old_location = NULL, old_scope = NULL;
      if (cg->debug.builder) {
        old_location = LLVMGetCurrentDebugLocation2(cg->builder);
        old_scope = compiler_debug_enter_scope(&cg->debug, cg->builder, stmt->span);
      }

      // The initializer executes once before checking the condition.
      if (stmt->for_stmt.initializer)
        codegen_stmt(cg, stmt->for_stmt.initializer);

      LLVMValueRef fn = LLVMGetBasicBlockParent(LLVMGetInsertBlock(cg->builder));
      LLVMBasicBlockRef condition_block = LLVMAppendBasicBlockInContext(cg->context, fn, "for.condition");
      LLVMBasicBlockRef body_block = LLVMAppendBasicBlockInContext(cg->context, fn, "for.body");
      LLVMBasicBlockRef increment_block = LLVMAppendBasicBlockInContext(
        cg->context, fn, "for.increment");
      LLVMBasicBlockRef end_block = LLVMAppendBasicBlockInContext(cg->context, fn, "for.end");

      LLVMBasicBlockRef previous_continue = cg->loop_continue;
      struct CodegenDefer* previous_continue_cleanup = cg->continue_cleanup_stop;
      cg->continue_cleanup_stop = cg->defers;
      LLVMBasicBlockRef previous_break = cg->loop_break;
      struct CodegenDefer* previous_break_cleanup = cg->break_cleanup_stop;
      cg->break_cleanup_stop = cg->defers;
      cg->loop_continue = increment_block;
      cg->loop_break = end_block;

      LLVMBuildBr(cg->builder, condition_block);
      LLVMPositionBuilderAtEnd(cg->builder, condition_block);

      if (stmt->for_stmt.condition) {
        LLVMValueRef condition = codegen_expr(cg, stmt->for_stmt.condition, TYPE_BOOL);
        LLVMBuildCondBr(cg->builder, condition, body_block, end_block);
      } else {
        LLVMBuildBr(cg->builder, body_block);
      }

      LLVMPositionBuilderAtEnd(cg->builder, body_block);
      codegen_scoped_stmt(cg, stmt->for_stmt.body);

      if (!LLVMGetBasicBlockTerminator(LLVMGetInsertBlock(cg->builder)))
        LLVMBuildBr(cg->builder, increment_block);

      // Continue branches here, ensuring the increment is not skipped.
      LLVMPositionBuilderAtEnd(cg->builder, increment_block);
      if (stmt->for_stmt.increment)
        codegen_stmt(cg, stmt->for_stmt.increment);
      codegen_loop_backedge(cg, stmt, condition_block);

      cg->loop_continue = previous_continue;
      cg->continue_cleanup_stop = previous_continue_cleanup;
      cg->loop_break = previous_break;
      cg->break_cleanup_stop = previous_break_cleanup;
      locals_restore(cg, previous_count);
      cg->scope_start = previous_scope_start;
      if (cg->debug.builder) {
        cg->debug.scope = old_scope;
        LLVMSetCurrentDebugLocation2(cg->builder, old_location);
      }
      LLVMPositionBuilderAtEnd(cg->builder, end_block);
    } break;

    case AST_LOOP_LABEL: {
      LLVMValueRef fn = LLVMGetBasicBlockParent(LLVMGetInsertBlock(cg->builder));
      LLVMBasicBlockRef end = LLVMAppendBasicBlockInContext(cg->context, fn, "escape.end");
      struct CodegenEscapeScope scope = {stmt->escape_stmt.name, end, cg->escape_scope, cg->defers};
      cg->escape_scope = &scope;
      codegen_stmt(cg, stmt->escape_stmt.body);
      cg->escape_scope = scope.previous;
      if (!LLVMGetBasicBlockTerminator(LLVMGetInsertBlock(cg->builder))) LLVMBuildBr(cg->builder, end);
      LLVMPositionBuilderAtEnd(cg->builder, end);
      if (!LLVMGetFirstUse(LLVMBasicBlockAsValue(end))) LLVMBuildUnreachable(cg->builder);
    } break;

    case AST_ESCAPE: {
      struct CodegenEscapeScope* scope = cg->escape_scope;
      while (scope && strcmp(scope->name, stmt->escape_stmt.name) != 0) scope = scope->previous;
      if (!scope) { fprintf(stderr, "invalid escape target\n"); exit(1); }
      codegen_emit_defers(cg, scope->cleanup_stop);
      LLVMBuildBr(cg->builder, scope->end);
    } break;

    case AST_BREAK:
      if (!cg->loop_break) {
        fprintf(stderr, "break outside loop\n");
        exit(1);
      }
      codegen_emit_defers(cg, cg->break_cleanup_stop);
      LLVMBuildBr(cg->builder, cg->loop_break);
      break;

    case AST_CONTINUE:
      if (!cg->loop_continue) {
        fprintf(stderr, "continue outside loop\n");
        exit(1);
      }
      codegen_emit_defers(cg, cg->continue_cleanup_stop);
      LLVMBuildBr(cg->builder, cg->loop_continue);
      break;

    case AST_IF: {
      // A condition must already have the bool (LLVM i1) type.
      LLVMValueRef condition = codegen_expr(cg, stmt->if_stmt.condition, TYPE_BOOL);
      LLVMValueRef fn = LLVMGetBasicBlockParent(LLVMGetInsertBlock(cg->builder));

      LLVMBasicBlockRef then_block = LLVMAppendBasicBlockInContext(cg->context, fn, "if.then");
      LLVMBasicBlockRef else_block = LLVMAppendBasicBlockInContext(cg->context, fn,
        stmt->if_stmt.else_branch ? "if.else" : "if.end");
      LLVMBuildCondBr(cg->builder, condition, then_block, else_block);

      LLVMPositionBuilderAtEnd(cg->builder, then_block);
      codegen_scoped_stmt(cg, stmt->if_stmt.then_branch);
      LLVMBasicBlockRef then_end = LLVMGetInsertBlock(cg->builder);
      b8 then_open = LLVMGetBasicBlockTerminator(then_end) == NULL;

      if (!stmt->if_stmt.else_branch) {
        if (then_open)
          LLVMBuildBr(cg->builder, else_block);
        LLVMPositionBuilderAtEnd(cg->builder, else_block);
        break;
      }

      LLVMPositionBuilderAtEnd(cg->builder, else_block);
      codegen_scoped_stmt(cg, stmt->if_stmt.else_branch);
      LLVMBasicBlockRef else_end = LLVMGetInsertBlock(cg->builder);
      b8 else_open = LLVMGetBasicBlockTerminator(else_end) == NULL;

      if (then_open || else_open) {
        LLVMBasicBlockRef merge_block = LLVMAppendBasicBlockInContext(cg->context, fn, "if.end");

        if (then_open) {
          LLVMPositionBuilderAtEnd(cg->builder, then_end);
          LLVMBuildBr(cg->builder, merge_block);
        }

        if (else_open) {
          LLVMPositionBuilderAtEnd(cg->builder, else_end);
          LLVMBuildBr(cg->builder, merge_block);
        }

        LLVMPositionBuilderAtEnd(cg->builder, merge_block);
      }
      // If both branches returned, leave the insertion point terminated.
    } break;

    default:
      fprintf(stderr, "stmt kind not supported: %d\n", stmt->kind);
      exit(1);
  }
}

internal unsigned fn_attr_kind(const char* name) {
  return LLVMGetEnumAttributeKindForName(name, strlen(name));
}

internal void fn_attr_set(LLVMContextRef ctx, LLVMValueRef fn, const char* name, b8 enable) {
  unsigned kind = fn_attr_kind(name);
  if (enable) LLVMAddAttributeAtIndex(fn, LLVMAttributeFunctionIndex,
    LLVMCreateEnumAttribute(ctx, kind, 0));
  else LLVMRemoveEnumAttributeAtIndex(fn, LLVMAttributeFunctionIndex, kind);
}

internal b8 fn_attr_has(LLVMValueRef fn, const char* name) {
  return LLVMGetEnumAttributeAtIndex(fn, LLVMAttributeFunctionIndex, fn_attr_kind(name)) != NULL;
}

internal LLVMValueRef declare_native_function(struct Codegen* cg, struct Ast* fn,
                                               LLVMTypeRef fn_type, b8 opaque_naked) {
  LLVMValueRef llvm_fn = LLVMAddFunction(cg->mod,
    fn->function_link_name ? fn->function_link_name : fn->function.name, fn_type);
  if ((fn->function.is_internal || fn->function_link_name) && !opaque_naked) LLVMSetLinkage(llvm_fn, LLVMInternalLinkage);
  if (fn->function.naked && !opaque_naked) {
    LLVMAddAttributeAtIndex(llvm_fn, LLVMAttributeFunctionIndex,
      LLVMCreateEnumAttribute(cg->context, LLVMGetEnumAttributeKindForName("naked", 5), 0));
    LLVMAddAttributeAtIndex(llvm_fn, LLVMAttributeFunctionIndex,
      LLVMCreateEnumAttribute(cg->context, LLVMGetEnumAttributeKindForName("noinline", 8), 0));
  }
  if (fn->function.inline_policy == 1) fn_attr_set(cg->context, llvm_fn, "alwaysinline", TRUE);
  if (fn->function.inline_policy == 2 || fn->function.optimize_policy)
    fn_attr_set(cg->context, llvm_fn, "noinline", TRUE);
  // Explicit-level bodies are initially shielded from the general pipeline.
  if (fn->function.optimize_policy) fn_attr_set(cg->context, llvm_fn, "optnone", TRUE);
  // Ultima names do not imply C library semantics.
  if (cg->optimizing) LLVMAddAttributeAtIndex(llvm_fn, LLVMAttributeFunctionIndex,
    LLVMCreateStringAttribute(cg->context, "no-builtins", 11, "", 0));
  if (fn->function.cpu_features || cg->lto) {
    char* base = LLVMGetTargetMachineFeatureString(cg->target_machine);
    char* cpu = LLVMGetTargetMachineCPU(cg->target_machine);
    const char* extra = fn->function.cpu_features ? fn->function.cpu_features : "";
    size_t length = strlen(base) + strlen(extra) + 2;
    struct CompilerArenaMark mark = compiler_arena_mark(cg->scratch);
    char* features = backend_alloc(cg->scratch, length, 1, FALSE);
    snprintf(features, length, "%s%s%s", base, *base && *extra ? "," : "", extra);
    // Bitcode can be optimized on a different target machine by LLD. Pin
    // even unspecialized functions to the selected baseline CPU and features.
    const char* selected_cpu = *cpu ? cpu : (cg->lto ?
      (target_native_arch() == NATIVE_ARCH_X64 ? "x86-64" : "generic") : "");
    if (*selected_cpu) LLVMAddAttributeAtIndex(llvm_fn, LLVMAttributeFunctionIndex,
      LLVMCreateStringAttribute(cg->context, "target-cpu", 10, selected_cpu, (unsigned)strlen(selected_cpu)));
    LLVMAddAttributeAtIndex(llvm_fn, LLVMAttributeFunctionIndex,
      LLVMCreateStringAttribute(cg->context, "target-features", 15, features, (unsigned)strlen(features)));
    // Preserve explicit dispatch boundaries even if IR optimization is added later.
    if (fn->function.cpu_features) LLVMAddAttributeAtIndex(llvm_fn, LLVMAttributeFunctionIndex,
      LLVMCreateEnumAttribute(cg->context, LLVMGetEnumAttributeKindForName("noinline", 8), 0));
    compiler_arena_rewind(cg->scratch, mark);
    LLVMDisposeMessage(cpu);
    LLVMDisposeMessage(base);
  }
  return llvm_fn;
}

// First register every function so later declarations and recursion work.
internal void declare_functions(struct Codegen* cg, struct Ast* program, b8 optimize) {
  size_t count = 0;
  for (struct Ast* fn = program; fn; fn = fn->function.next) {
    if (fn->function.merged_declaration) continue;
    if (count == INT_MAX) { fprintf(stderr, "function record count exceeds addressable index range\n"); exit(1); }
    count++;
  }
  if (!count) return;
  cg->functions = backend_alloc(cg->scratch, count, sizeof(*cg->functions), TRUE);
  cg->function_slots_capacity = backend_index_capacity(count);
  if (cg->function_slots_capacity)
    cg->function_slots = backend_alloc(cg->scratch, cg->function_slots_capacity, sizeof(*cg->function_slots), TRUE);
  for (struct Ast* fn = program; fn; fn = fn->function.next) {
    if (fn->function.merged_declaration) continue;
    if (fn->kind != AST_FUNCTION ||
        (fn->function.body && fn->function.body->kind != AST_BLOCK)) {
      fprintf(stderr, "expected function declaration\n");
      exit(1);
    }
    const char* symbol = fn->function_link_name ? fn->function_link_name : fn->function.name;
    if (strcmp(fn->function.name, "print") == 0 ||
        functions_find(cg, symbol)) {
      fprintf(stderr, "duplicate function: %s\n", fn->function.name);
      exit(1);
    }

    if (strcmp(fn->function.name, "main") == 0) {
      if (fn->function.return_type != TYPE_I64 || fn->function.return_shape || fn->function.parameter_count != 0) {
        fprintf(stderr, "main must be i64 main()\n");
        exit(1);
      }
    }

    LLVMTypeRef fn_type = codegen_signature(cg, fn);
    LLVMValueRef llvm_fn = declare_native_function(cg, fn, fn_type, optimize && fn->function.naked);

    struct Function* registered = &cg->functions[cg->function_count++];
    registered->name = symbol;
    registered->ast = fn;
    registered->return_type = fn->function.return_type;
    registered->llvm_type = fn_type;
    registered->llvm_fn = llvm_fn;
    backend_index_append(cg->function_slots, cg->function_slots_capacity, cg->functions, sizeof(cg->functions[0]),
      offsetof(struct Function, name), cg->function_count);
  }

}

internal void codegen_function(struct Codegen* cg, struct Function* fn) {
  struct Ast* ast = fn->ast;
  locals_restore(cg, cg->global_count);
  cg->scope_start = cg->global_count;
  cg->loop_continue = NULL;
  cg->loop_break = NULL;
  cg->escape_scope = NULL;
  cg->defers = cg->break_cleanup_stop = cg->continue_cleanup_stop = NULL;
  cg->cleanup_visible_plus_one = 0;
  cg->current_return_type = fn->return_type;
  cg->current_return_shape = ast->function.return_shape;
  cg->current_return_struct_name = NULL;
  if (fn->return_type == TYPE_STRUCT) {
    struct CodegenStruct* def = structs_resolve(cg,
      ast->function.return_struct_name, ast->function.return_struct_tagged);
    cg->current_return_struct_name = def->name;
  }

  LLVMBasicBlockRef entry = LLVMAppendBasicBlockInContext(cg->context, fn->llvm_fn, "entry");
  LLVMPositionBuilderAtEnd(cg->builder, entry);

  if (ast->function.naked) {
    if (cg->debug.builder) LLVMSetCurrentDebugLocation2(cg->builder, NULL);
    // Do not materialize formal parameters, returns, or any stack slots.
    // The programmer owns the complete native ABI and control flow.
    struct Ast* call = ast->function.body->block.statements[0];
    char* text = call->call.args[0]->string_value;
    char constraints[] = "";
    LLVMTypeRef signature = LLVMFunctionType(LLVMVoidTypeInContext(cg->context), NULL, 0, false);
    LLVMValueRef block = LLVMGetInlineAsm(signature, text, strlen(text), constraints,
      0, true, false, target_native_arch() == NATIVE_ARCH_ARM64 ? LLVMInlineAsmDialectATT : LLVMInlineAsmDialectIntel, false);
    LLVMBuildCall2(cg->builder, signature, block, NULL, 0, "");
    LLVMBuildUnreachable(cg->builder);
    return;
  }

  if (cg->debug.builder) {
    // Describe supported signatures, including aggregate and pointer returns.
    // Borrowed parameters have pointer storage even when a bound is specified.
    unsigned count = (unsigned)ast->function.parameter_count + 1;
    LLVMMetadataRef small[33];
    struct CompilerArenaMark mark = compiler_arena_mark(cg->scratch);
    LLVMMetadataRef* types = count <= 33 ? small : compiler_arena_alloc(cg->scratch,
      (size_t)count * sizeof(*types), FALSE);
    types[0] = codegen_debug_type(cg, fn->return_type, ast->function.return_struct_name,
      ast->function.return_struct_tagged, ast->function.return_shape, FALSE);
    b8 complete = types[0] || (fn->return_type == TYPE_VOID && !ast->function.return_shape);
    for (unsigned i = 1; i < count && complete; i++) {
      struct Parameter* param = &ast->function.parameters[i - 1];
      types[i] = codegen_debug_type(cg, param->type, param->struct_name,
        param->struct_tagged, param->array_length, TRUE);
      if (!types[i]) complete = FALSE;
    }
    compiler_debug_function(&cg->debug, cg->builder, fn->llvm_fn, ast->function.name,
      ast->span, ast->function.is_internal, complete ? types : NULL, complete ? count : 0);
    compiler_arena_rewind(cg->scratch, mark);
  }

  // Store the incoming LLVM parameters in ordinary Ultima local variables.
  for (int i = 0; i < ast->function.parameter_count; i++) {
    struct Parameter* param = &ast->function.parameters[i];
    LLVMValueRef value = LLVMGetParam(fn->llvm_fn, (unsigned)i);
    LLVMTypeRef param_type = param->array_length ? LLVMPointerTypeInContext(cg->context, 0)
      : codegen_declared_type(cg, param->type, param->struct_name, param->struct_tagged);
    LLVMValueRef slot = codegen_alloca(cg, param_type, param->name);
    LLVMBuildStore(cg->builder, value, slot);
    if (cg->debug.builder)
      compiler_debug_typed_variable(&cg->debug, cg->builder, slot, param->name,
        codegen_debug_type(cg, param->type, param->struct_name, param->struct_tagged,
          param->array_length, TRUE), param->span, (unsigned)i + 1);
    locals_put(cg, param->name, slot, param->type);
    locals_at(cg, cg->locals_count - 1)->array_length = param->array_length;
    locals_at(cg, cg->locals_count - 1)->borrowed = param->array_length != 0;
    if (param->type == TYPE_STRUCT) {
      struct CodegenStruct* def = structs_resolve(cg,
        param->struct_name, param->struct_tagged);
      locals_at(cg, cg->locals_count - 1)->struct_name = def->name;
    }
  }

  // Parameters and top-level locals share a scope, so same-name declarations fail.
  struct Ast* block = ast->function.body;
  for (int i = 0; i < block->block.count; i++) {
    if (LLVMGetBasicBlockTerminator(LLVMGetInsertBlock(cg->builder)))
      break;
    codegen_stmt(cg, block->block.statements[i]);
  }

  if (!LLVMGetBasicBlockTerminator(LLVMGetInsertBlock(cg->builder))) {
    codegen_emit_defers(cg, NULL);
    // Void functions may fall off the end; main keeps its implicit return 0.
    if (fn->return_type == TYPE_VOID && !ast->function.return_shape) {
      LLVMBuildRetVoid(cg->builder);
      return;
    }
    if (strcmp(ast->function.name, "main") != 0) {
      fprintf(stderr, "missing return in function: %s\n", ast->function.name);
      exit(1);
    }
    LLVMBuildRet(cg->builder, LLVMConstInt(cg->i64, 0, false));
  }
}

// LLVM's default pipelines include target-aware analyses, but no fast-math flags
// are enabled. Run only for explicitly selected optimized levels.
internal void optimize_llvm(LLVMModuleRef mod, LLVMTargetMachineRef machine, const char* pipeline) {
  verify_llvm(mod);
  LLVMPassBuilderOptionsRef options = LLVMCreatePassBuilderOptions();
  LLVMErrorRef error = LLVMRunPasses(mod, pipeline, machine, options);
  LLVMDisposePassBuilderOptions(options);
  if (error) {
    char* message = LLVMGetErrorMessage(error);
    fprintf(stderr, "LLVM optimization failed: %s\n", message);
    LLVMDisposeErrorMessage(message);
    exit(1);
  }
  verify_llvm(mod);
}

// LLVM 19's C API exposes module pipelines, not a per-function pass runner.
// Function-only pipelines skip optnone bodies. Temporarily shield all other
// definitions, retaining their original inlining/optimization attributes.
// No module or CGSCC passes run in these local pipelines.
internal void optimize_local_level(struct Codegen* cg, unsigned policy) {
  const char* pipelines[] = {
    NULL, NULL,
    "function(sroa,early-cse,instcombine,simplifycfg)",
    "function(sroa,early-cse,instcombine,simplifycfg,gvn,dse,adce,instcombine,simplifycfg)",
    "function(sroa,early-cse,instcombine,simplifycfg,gvn,dse,adce,loop-simplify,lcssa,loop-vectorize,slp-vectorizer,loop-unroll,instcombine,simplifycfg)"
  };
  if (!cg->function_count) return;
  struct CompilerArenaMark mark = compiler_arena_mark(cg->scratch);
  LLVMValueRef* selected = backend_alloc(cg->scratch, (size_t)cg->function_count, sizeof(*selected), FALSE);
  unsigned selected_count = 0;
  for (int i = 0; i < cg->function_count; i++) {
    struct Function* f = &cg->functions[i];
    if (f->ast->function.optimize_policy != policy) continue;
    LLVMValueRef value = LLVMGetNamedFunction(cg->mod, f->name);
    if (value && LLVMCountBasicBlocks(value)) selected[selected_count++] = value;
  }
  if (!selected_count) { compiler_arena_rewind(cg->scratch, mark); return; }
  struct Guard { LLVMValueRef fn; b8 optnone, noinline, alwaysinline, selected; };
  unsigned count = 0;
  for (LLVMValueRef f = LLVMGetFirstFunction(cg->mod); f; f = LLVMGetNextFunction(f))
    if (LLVMCountBasicBlocks(f)) count++;
  struct Guard* guards = backend_alloc(cg->scratch, count, sizeof(*guards), TRUE);
  unsigned index = 0;
  for (LLVMValueRef f = LLVMGetFirstFunction(cg->mod); f; f = LLVMGetNextFunction(f)) {
    if (!LLVMCountBasicBlocks(f)) continue;
    struct Guard* g = &guards[index++];
    g->fn = f;
    g->optnone = fn_attr_has(f, "optnone");
    g->noinline = fn_attr_has(f, "noinline");
    g->alwaysinline = fn_attr_has(f, "alwaysinline");
    for (unsigned j = 0; j < selected_count; j++) if (selected[j] == f) g->selected = TRUE;
    if (g->selected) fn_attr_set(cg->context, f, "optnone", FALSE);
    else {
      if (g->alwaysinline) fn_attr_set(cg->context, f, "alwaysinline", FALSE);
      if (!g->noinline) fn_attr_set(cg->context, f, "noinline", TRUE);
      if (!g->optnone) fn_attr_set(cg->context, f, "optnone", TRUE);
    }
  }
  optimize_llvm(cg->mod, cg->target_machine, pipelines[policy]);
  for (unsigned i = 0; i < count; i++) {
    struct Guard* g = &guards[i];
    fn_attr_set(cg->context, g->fn, "optnone", g->optnone);
    fn_attr_set(cg->context, g->fn, "noinline", g->noinline);
    fn_attr_set(cg->context, g->fn, "alwaysinline", g->alwaysinline);
  }
  compiler_arena_rewind(cg->scratch, mark);
}

internal void codegen_module_from_ast(struct Codegen* layout, struct Ast* program, const char* pipeline,
    const char* debug_path, const char* debug_directory, b8 external_opt) {
  double ir_started = profile_begin();
  struct Codegen cg = *layout;
  b8 requested_inline = FALSE, requested_local = FALSE;
  for (struct Ast* fn = program; fn; fn = fn->function.next) {
    if (fn->function.inline_policy == 1) requested_inline = TRUE;
    if (fn->function.optimize_policy > 1) requested_local = TRUE;
  }
  cg.optimizing = external_opt || pipeline != NULL || requested_inline || requested_local;
  LLVMContextRef context = cg.context;
  LLVMModuleRef mod = cg.mod;
  cg.builder = LLVMCreateBuilderInContext(context);
  if (debug_path) {
#ifdef _WIN32
    b8 codeview = TRUE;
#else
    b8 codeview = FALSE;
#endif
    compiler_debug_begin(&cg.debug, mod, context, debug_path, debug_directory, cg.optimizing, codeview);
    codegen_debug_composites(&cg, program->function.program);
  }

  LLVMTypeRef cpu_supports_args[] = {cg.i32};
  cg.cpu_supports_type = LLVMFunctionType(cg.i32, cpu_supports_args, 1, false);
  cg.cpu_supports_fn = LLVMAddFunction(mod, "rt_cpu_supports", cg.cpu_supports_type);

  LLVMTypeRef print_i32_args[] = {cg.i32};
  cg.print_i32_type = LLVMFunctionType(
    LLVMVoidTypeInContext(context), print_i32_args, 1, false);
  cg.print_i32_fn = LLVMAddFunction(mod, "rt_print_i32", cg.print_i32_type);

  LLVMTypeRef print_i64_args[] = {cg.i64};
  cg.print_i64_type = LLVMFunctionType(
    LLVMVoidTypeInContext(context), print_i64_args, 1, false);
  cg.print_i64_fn = LLVMAddFunction(mod, "rt_print_i64", cg.print_i64_type);

  LLVMTypeRef print_u64_args[] = {cg.i64};
  cg.print_u64_type = LLVMFunctionType(
    LLVMVoidTypeInContext(context), print_u64_args, 1, false);
  cg.print_u64_fn = LLVMAddFunction(mod, "rt_print_u64", cg.print_u64_type);

  LLVMTypeRef print_char_args[] = {cg.i32};
  cg.print_char_type = LLVMFunctionType(
    LLVMVoidTypeInContext(context), print_char_args, 1, false);
  cg.print_char_fn = LLVMAddFunction(mod, "rt_print_char", cg.print_char_type);

  LLVMTypeRef print_str_args[] = {LLVMPointerTypeInContext(context, 0)};
  cg.print_str_type = LLVMFunctionType(
    LLVMVoidTypeInContext(context), print_str_args, 1, false);
  cg.print_str_fn = LLVMAddFunction(mod, "rt_print_str", cg.print_str_type);

  LLVMTypeRef print_bool_args[] = {cg.i32};
  cg.print_bool_type = LLVMFunctionType(
    LLVMVoidTypeInContext(context), print_bool_args, 1, false);
  cg.print_bool_fn = LLVMAddFunction(mod, "rt_print_bool", cg.print_bool_type);

  LLVMTypeRef print_r32_args[] = {LLVMFloatTypeInContext(context)};
  cg.print_r32_type = LLVMFunctionType(
    LLVMVoidTypeInContext(context), print_r32_args, 1, false);
  cg.print_r32_fn = LLVMAddFunction(mod, "rt_print_r32", cg.print_r32_type);

  LLVMTypeRef print_r64_args[] = {LLVMDoubleTypeInContext(context)};
  cg.print_r64_type = LLVMFunctionType(
    LLVMVoidTypeInContext(context), print_r64_args, 1, false);
  cg.print_r64_fn = LLVMAddFunction(mod, "rt_print_r64", cg.print_r64_type);

  LLVMTypeRef arithmetic_error_args[] = {cg.i32};
  cg.arithmetic_error_type = LLVMFunctionType(
    LLVMVoidTypeInContext(context), arithmetic_error_args, 1, false);
  cg.arithmetic_error_fn = LLVMAddFunction(mod, "rt_arithmetic_error",
                                            cg.arithmetic_error_type);

  LLVMTypeRef bounds_args[2] = {cg.i64, cg.i64};
  cg.bounds_error_type = LLVMFunctionType(
    LLVMVoidTypeInContext(context), bounds_args, 2, false);
  cg.bounds_error_fn = LLVMAddFunction(mod, "rt_bounds_error", cg.bounds_error_type);

  declare_functions(&cg, program, cg.optimizing);
  for (struct Ast* decl = program->function.program->globals; decl; decl = decl->storage_next)
    if (decl->kind == AST_CONST_DECL) codegen_const_decl(&cg, decl);
    else codegen_persistent(&cg, decl);
  cg.global_count = cg.locals_count;

  for (int i = 0; i < cg.function_count; i++)
    if (cg.functions[i].ast->function.body && !(cg.optimizing && cg.functions[i].ast->function.naked))
      codegen_function(&cg, &cg.functions[i]);

  // Finalize debug metadata before verifier/optimizer passes. Naked bodies
  // emitted after IPO intentionally carry no source debug metadata.
  compiler_debug_finish(&cg.debug, cg.builder);
  profile_end(PROF_IR, ir_started);
  if (cg.optimizing) {
    double opt_started = profile_begin();
    // Naked bodies contain an IR unreachable after handwritten assembly. Optimizing
    // them as ordinary IR would allow LLVM to infer noreturn and erase callers.
    // Keep their declarations opaque, including internal ones, until IPO is done.
    if (pipeline) optimize_llvm(mod, cg.target_machine, pipeline);
    else if (requested_inline && !external_opt) optimize_llvm(mod, cg.target_machine, "always-inline");
    if (requested_local) {
      for (unsigned policy = 2; policy <= 4; policy++) optimize_local_level(&cg, policy);
      // Positive overrides are now optimized; remove their temporary shields
      // before machine-code generation. Keep their explicit noinline boundary.
      for (int i = 0; i < cg.function_count; i++) {
        struct Function* f = &cg.functions[i];
        if (f->ast->function.optimize_policy <= 1) continue;
        LLVMValueRef value = LLVMGetNamedFunction(mod, f->name);
        if (value) fn_attr_set(context, value, "optnone", FALSE);
      }
    }
    profile_end(PROF_OPT, opt_started);
    ir_started = profile_begin();
    for (int i = 0; i < cg.function_count; i++) {
      struct Function* fn = &cg.functions[i];
      if (!fn->ast->function.naked || !fn->ast->function.body) continue;
      fn->llvm_fn = LLVMGetNamedFunction(mod, fn->name);
      if (!fn->llvm_fn) {
        fn->llvm_fn = declare_native_function(&cg, fn->ast, fn->llvm_type, FALSE);
      } else {
        if (fn->ast->function.is_internal) LLVMSetLinkage(fn->llvm_fn, LLVMInternalLinkage);
        LLVMAddAttributeAtIndex(fn->llvm_fn, LLVMAttributeFunctionIndex,
          LLVMCreateEnumAttribute(context, LLVMGetEnumAttributeKindForName("naked", 5), 0));
        LLVMAddAttributeAtIndex(fn->llvm_fn, LLVMAttributeFunctionIndex,
          LLVMCreateEnumAttribute(context, LLVMGetEnumAttributeKindForName("noinline", 8), 0));
      }
      codegen_function(&cg, fn);
    }
    profile_end(PROF_IR, ir_started);
  }

  LLVMDisposeBuilder(cg.builder);
}

enum OptimizationLevel { OPT_LEGACY, OPT_O0, OPT_O1, OPT_O2, OPT_O3, OPT_OS, OPT_OZ, OPT_DEV };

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

internal const char* optimization_pipeline(enum OptimizationLevel level) {
  switch (level) {
    case OPT_DEV: return "always-inline,function(sroa,early-cse,instcombine,simplifycfg)";
    case OPT_O1: return "default<O1>";
    case OPT_O2: return "default<O2>";
    case OPT_O3: return "default<O3>";
    case OPT_OS: return "default<Os>";
    case OPT_OZ: return "default<Oz>";
    default: return NULL;
  }
}

internal LLVMCodeGenOptLevel optimization_codegen(enum OptimizationLevel level) {
  switch (level) {
    case OPT_O0: return LLVMCodeGenLevelNone;
    case OPT_DEV: case OPT_O1: return LLVMCodeGenLevelLess;
    case OPT_O3: return LLVMCodeGenLevelAggressive;
    default: return LLVMCodeGenLevelDefault;
  }
}

struct TargetOptions {
  enum OptimizationLevel optimization;
  b8 lto, thin_lto, debug, pgo;
  const char* profile;
  const char* cpu;
  const char* features;
};

internal unsigned target_options_asm_width(const struct TargetOptions* options) {
  unsigned width = 128;
  if (options->cpu) {
    if (!strcmp(options->cpu, "x86-64-v3")) width = 256;
    else if (!strcmp(options->cpu, "x86-64-v4")) width = 512 | TARGET_ASM_BW;
    else if (!strcmp(options->cpu, "native")) {
      char* features = LLVMGetHostCPUFeatures();
      width = target_asm_width(width, features);
      if (features) LLVMDisposeMessage(features);
    }
  }
  return target_asm_width(width, options->features);
}

internal b8 target_options_supported(const struct TargetOptions* options) {
  if (!options->cpu && !options->features) return TRUE;
  char* triple = LLVMGetDefaultTargetTriple();
  b8 x64 = strncmp(triple, "x86_64-", 7) == 0 || strncmp(triple, "x86_64h-", 8) == 0;
  b8 arm64 = strncmp(triple, "aarch64-", 8) == 0 || strncmp(triple, "arm64-", 6) == 0 ||
             strncmp(triple, "arm64e-", 7) == 0;
  LLVMDisposeMessage(triple);
  const char* cpu = options->cpu;
  if (cpu && strcmp(cpu, "generic") != 0 && strcmp(cpu, "native") != 0) {
    if (!x64 || (strcmp(cpu, "x86-64") != 0 && strcmp(cpu, "x86-64-v2") != 0 &&
                 strcmp(cpu, "x86-64-v3") != 0 && strcmp(cpu, "x86-64-v4") != 0)) {
      fprintf(stderr, "Unsupported --cpu profile for native target: %s\n", cpu);
      return FALSE;
    }
  }
  if (!options->features) return TRUE;
  const char* bad = target_unsupported_feature(options->features, x64, arm64);
  if (bad) {
    fprintf(stderr, "Unsupported --features flag for native target: %.*s\n", (int)strcspn(bad, ","), bad);
    return FALSE;
  }
  return TRUE;
}

static inline LLVMTargetMachineRef create_target_machine(LLVMModuleRef mod,
                                                         const struct TargetOptions* options, struct CompilerArena* scratch) {
  struct CompilerArenaMark mark = compiler_arena_mark(scratch);
  char* error = NULL;
  char* triple = LLVMGetDefaultTargetTriple();

  LLVMTargetRef target;
  if (LLVMGetTargetFromTriple(triple, &target, &error)) {
    fprintf(stderr, "Target error: %s\n", error);
    LLVMDisposeMessage(error);
    exit(1);
  }

  // Position-independent objects are needed for global string data when
  // linking with the default PIE toolchain on Unix-like systems.
#ifdef _WIN32
  LLVMRelocMode reloc = LLVMRelocDefault;
#else
  LLVMRelocMode reloc = LLVMRelocPIC;
#endif
  const char* cpu = options->cpu ? options->cpu : "";
  const char* features = options->features ? options->features : "";
  char* host_cpu = NULL;
  char* host_features = NULL;
  char* combined_features = NULL;
  if (strcmp(cpu, "generic") == 0) cpu = "";
  if (strcmp(cpu, "native") == 0) {
    host_cpu = LLVMGetHostCPUName();
    host_features = LLVMGetHostCPUFeatures();
    if (!host_cpu || !*host_cpu || !host_features) {
      fprintf(stderr, "Unable to detect native CPU or features\n");
      exit(1);
    }
    cpu = host_cpu;
    if (*host_features && *features) {
      size_t length = strlen(host_features) + strlen(features) + 2;
      combined_features = backend_alloc(scratch, length, 1, FALSE);
      snprintf(combined_features, length, "%s,%s", host_features, features);
      features = combined_features;
    } else if (*host_features) {
      features = host_features;
    }
  }
  LLVMTargetMachineRef tm = LLVMCreateTargetMachine(target, triple, cpu, features,
                                                   optimization_codegen(options->optimization), reloc, LLVMCodeModelDefault);
  compiler_arena_rewind(scratch, mark);
  if (host_cpu) LLVMDisposeMessage(host_cpu);
  if (host_features) LLVMDisposeMessage(host_features);
  if (!tm) {
    fprintf(stderr, "Unable to create LLVM target machine\n");
    exit(1);
  }
  LLVMSetTarget(mod, triple);

  LLVMDisposeMessage(triple);
  return tm;
}

struct NativeCompilation {
  struct TargetOptions options;
  struct Codegen layout;
  LLVMTargetMachineRef machine;
  struct CompilerArenaMark storage_mark;
};

internal void native_prepare(struct NativeCompilation* native, struct StructDef* structs) {
  if (native->machine) return;
  double started = profile_begin();
  static b8 initialized;
  if (!initialized) {
    LLVMInitializeNativeTarget();
    LLVMInitializeNativeAsmPrinter();
    LLVMInitializeNativeAsmParser();
    initialized = TRUE;
  }
  struct Codegen* cg = &native->layout;
  native->storage_mark = compiler_arena_mark(cg->scratch);
  cg->context = LLVMContextCreate();
  cg->mod = LLVMModuleCreateWithNameInContext("ultima_module", cg->context);
  native->machine = create_target_machine(cg->mod, &native->options, cg->scratch);
  cg->target_machine = native->machine;
  cg->target_data = LLVMCreateTargetDataLayout(native->machine);
  LLVMSetModuleDataLayout(cg->mod, cg->target_data);
  cg->i1 = LLVMInt1TypeInContext(cg->context);
  cg->i32 = LLVMInt32TypeInContext(cg->context);
  cg->i64 = LLVMInt64TypeInContext(cg->context);
  declare_structs(cg, structs);
  profile_end(PROF_TARGET, started);
}

internal u64 native_query(void* context, struct StructDef* structs, struct Ast* query) {
  struct NativeCompilation* native = context;
  native_prepare(native, structs);
  return native_layout_amount(&native->layout, query);
}

internal void native_dispose(struct NativeCompilation* native) {
  if (!native->machine) return;
  LLVMDisposeTargetData(native->layout.target_data);
  LLVMDisposeTargetMachine(native->machine);
  LLVMDisposeModule(native->layout.mod);
  LLVMContextDispose(native->layout.context);
  compiler_arena_rewind(native->layout.scratch, native->storage_mark);
}

struct NativeConditionContext {
  struct CompilerArena* backend_scratch;
  struct TargetOptions options;
  struct SemanticScratch scratch;
};

internal b8 native_select_condition(void* context, struct Ast* prefix, struct Ast* condition, b8* selected) {
  // A prefix may not yet contain the final unit's structures; never cache its LLVM types in the final module.
  struct NativeCompilation native = {0};
  struct NativeConditionContext* selection = context;
  native.options = selection->options;
  native.layout.scratch = selection->backend_scratch;
  b8 valid = semantic_select_file_condition_with_scratch(prefix, condition, native_query, &native, selected, &selection->scratch);
  native_dispose(&native);
  return valid;
}

static inline b8 emit_object_file(LLVMTargetMachineRef tm, LLVMModuleRef mod, char* obj_path) {
  char* error = NULL;
  if (LLVMTargetMachineEmitToFile(tm, mod, obj_path, LLVMObjectFile, &error)) {
    fprintf(stderr, "Emit error: %s\n", error);
    LLVMDisposeMessage(error);
    return FALSE;
  }
  return TRUE;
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
  char small[1024];
  if (_getcwd(small, sizeof(small))) { printf("CWD: %s\n", small); return; }
  if (errno == ERANGE) {
    struct CompilerArenaMark mark = compiler_arena_mark(arena);
    size_t capacity = sizeof(small);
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

#ifdef _WIN32
// The CRT spawn functions concatenate arguments into a Windows command line.
// Quote each argument and escape backslashes before quotes and closing quotes.
internal char* quote_windows_argument(struct CompilerArena* arena, const char* arg) {
  size_t length = strlen(arg);
  if (length > (SIZE_MAX - 3) / 2) { fprintf(stderr, "Linker argument too long\n"); exit(1); }
  char* result = backend_alloc(arena, length * 2 + 3, 1, FALSE);
  char* out = result;
  *out++ = '"';
  while (*arg) {
    size_t slashes = 0;
    while (*arg == '\\') { slashes++; arg++; }
    size_t count = (*arg == '"' || !*arg) ? slashes * 2 : slashes;
    while (count--) *out++ = '\\';
    if (*arg == '"') *out++ = '\\';
    if (*arg) *out++ = *arg++;
  }
  *out++ = '"';
  *out = 0;
  return result;
}
#endif

internal b8 valid_library_name(const char* name) {
  if (!*name || *name == '-') return FALSE;
  for (; *name; name++) {
    char c = *name;
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
          (c >= '0' && c <= '9') || c == '_' || c == '-' ||
          c == '.' || c == '+')) return FALSE;
  }
  return TRUE;
}

internal void link_executable(const char* clang_path, const char* obj_path,
                              const char* runtime_input, const char* out_exe,
                              const char** inputs, int input_count, struct CompilerArena* arena, b8 debug, const char* pdb, const char* directory, b8 pgo, b8 instrument) {
  struct CompilerArenaMark mark = compiler_arena_mark(arena);
  const char* staged_exe = out_exe;
  const char* staged_pdb = NULL;
  const char* backup = NULL;
  const char* pdb_option = NULL;
  if (pdb) {
    if (directory) {
      staged_exe = compiler_pdb_join(arena,directory,"result.exe");
      staged_pdb = compiler_pdb_stage_path(arena,directory,pdb);
      backup = compiler_pdb_join(arena,directory,"previous-pdb.backup");
      if(staged_pdb)pdb_option=compiler_pdb_option(arena,staged_pdb);
    }
    if (!directory || !staged_exe || !staged_pdb || !backup || !pdb_option) {
      if(directory){remove(obj_path);compiler_pdb_cleanup(directory,staged_exe==out_exe?NULL:staged_exe,staged_pdb);}
      fprintf(stderr,"Cannot stage debug link\n");exit(1);
    }
  }
  const char** args = backend_alloc(arena, (size_t)input_count + 18, sizeof(*args), TRUE);
  int count = 0;
  args[count++] = clang_path;
  if (pgo) args[count++] = "--no-default-config";
  if (instrument) args[count++] = "-fprofile-generate";
  if (debug) args[count++] = "-g";
  if (pdb) {
    args[count++]="-fuse-ld=lld";
    args[count++]="-Xlinker";args[count++]="/DEBUG:FULL";
    args[count++]="-Xlinker";args[count++]=pdb_option;
    args[count++]="-Xlinker";args[count++]="/PDBALTPATH:%_PDB%";
  }
  args[count++] = obj_path;
  args[count++] = runtime_input;
  for (int i = 0; i < input_count; i++) args[count++] = inputs[i];
#ifndef _WIN32
  // Precise runtime math and LLVM FMA fallbacks require the system math library.
  args[count++] = "-lm";
#endif
  args[count++] = "-o";
  args[count++] = staged_exe;
  printf("Link:");
  for (int i = 0; i < count; i++) printf(" [%s]", args[i]);
  printf("\n");
  fflush(stdout);
#ifdef _WIN32
  const char** quoted = backend_alloc(arena, (size_t)count + 1, sizeof(*quoted), TRUE);
  for (int i = 0; i < count; i++) quoted[i] = quote_windows_argument(arena, args[i]);
  intptr_t rc = _spawnv(_P_WAIT, clang_path, quoted);
#else
  // Pass arguments directly rather than constructing a shell command.
  int rc = -1;
  pid_t pid = fork();
  if (pid == 0) {
    execv(clang_path, (char* const*)args);
    perror("could not start linker");
    _exit(127);
  } else if (pid > 0) {
    int status;
    pid_t waited;
    do { waited = waitpid(pid, &status, 0); } while (waited < 0 && errno == EINTR);
    if (waited == pid && WIFEXITED(status)) rc = WEXITSTATUS(status);
  }
#endif
  if(pdb) {
    if(rc==0&&!compiler_pdb_publish(staged_exe,staged_pdb,out_exe,pdb,backup)) {
      fprintf(stderr,"Cannot publish executable and PDB: %s\n",out_exe);rc=1;
    }
    remove(obj_path);
    compiler_pdb_cleanup(directory,staged_exe,staged_pdb);
  }
  compiler_arena_rewind(arena, mark);
  if (rc != 0) {
    fprintf(stderr, "link failed (code=%d)\n", (int)rc);
    exit(1);
  }
}

struct DependencyList {
  struct CompilerArena* arena;
  char** paths;
  size_t count;
  size_t capacity;
};

internal void dependency_add(void* context, const char* path) {
  struct DependencyList* deps = context;
  for (size_t i = 0; i < deps->count; i++)
    if (strcmp(deps->paths[i], path) == 0) return;
  if (deps->count == deps->capacity) {
    if (deps->capacity > SIZE_MAX / 2) { fprintf(stderr, "Too many dependencies\n"); exit(1); }
    size_t capacity = deps->capacity ? deps->capacity * 2 : 16;
    char** paths = backend_alloc(deps->arena, capacity, sizeof(*paths), FALSE);
    if (deps->count) memcpy(paths, deps->paths, deps->count * sizeof(*paths));
    deps->paths = paths;
    deps->capacity = capacity;
  }
  char* copy = backend_alloc(deps->arena, strlen(path) + 1, 1, FALSE);
  strcpy(copy, path);
  deps->paths[deps->count++] = copy;
}

internal b8 dependency_same_file(const char* a, const char* b) {
  if (strcmp(a, b) == 0) return TRUE;
#ifdef _WIN32
  HANDLE first = CreateFileA(a, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                             NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
  HANDLE second = CreateFileA(b, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
  BY_HANDLE_FILE_INFORMATION x, y;
  b8 same = first != INVALID_HANDLE_VALUE && second != INVALID_HANDLE_VALUE &&
    GetFileInformationByHandle(first, &x) && GetFileInformationByHandle(second, &y) &&
    x.dwVolumeSerialNumber == y.dwVolumeSerialNumber &&
    x.nFileIndexHigh == y.nFileIndexHigh && x.nFileIndexLow == y.nFileIndexLow;
  if (first != INVALID_HANDLE_VALUE) CloseHandle(first);
  if (second != INVALID_HANDLE_VALUE) CloseHandle(second);
  return same;
#else
  struct stat x, y;
  return stat(a, &x) == 0 && stat(b, &y) == 0 && x.st_dev == y.st_dev && x.st_ino == y.st_ino;
#endif
}

internal b8 dependency_validate(const struct DependencyList* deps, const char* path, const char* object) {
  if (path && dependency_same_file(path, object)) {
    fprintf(stderr, "Dependency file must not overwrite object output: %s\n", path);
    return FALSE;
  }
  for (size_t i = 0; i < deps->count; i++) {
    if (path && dependency_same_file(path, deps->paths[i])) {
      fprintf(stderr, "Dependency file must not overwrite source: %s\n", path);
      return FALSE;
    }
    if (dependency_same_file(object, deps->paths[i])) {
      fprintf(stderr, "Object output must not overwrite source: %s\n", object);
      return FALSE;
    }
  }
  return TRUE;
}

internal b8 dependency_path_supported(const char* path) {
  if (!*path || path[strlen(path)-1] == ' ') return FALSE;
  for (size_t i = 0; path[i]; i++) {
    unsigned char c = (unsigned char)path[i];
    if (c < 32 || c == 127 || c == ';' || c == '|' || c == '%' ||
        c == '*' || c == '?' || c == '[' || c == ']' || c == '~' || c == '=') return FALSE;
#ifdef _WIN32
    if (c == ':' && !(i == 1 && ((path[0] >= 'A' && path[0] <= 'Z') ||
                                  (path[0] >= 'a' && path[0] <= 'z')))) return FALSE;
#else
    if (c == '\\' || c == ':') return FALSE;
#endif
  }
  return TRUE;
}

internal b8 dependency_write_path(FILE* out, const char* path) {
  for (; *path; path++) {
    char c = *path;
#ifdef _WIN32
    if (c == '\\') c = '/';
#endif
    if ((c == ' ' || c == '#') && fputc('\\', out) == EOF) return FALSE;
    if (c == '$' && fputc('$', out) == EOF) return FALSE;
    if (fputc(c, out) == EOF) return FALSE;
  }
  return TRUE;
}

internal b8 dependency_validate_paths(const struct DependencyList* deps, const char* object) {
  if (!dependency_path_supported(object)) {
    fprintf(stderr, "Unsupported dependency output path: %s\n", object);
    return FALSE;
  }
  for (size_t i = 0; i < deps->count; i++) {
    if (!dependency_path_supported(deps->paths[i])) {
      fprintf(stderr, "Unsupported dependency source path: %s\n", deps->paths[i]);
      return FALSE;
    }
  }
  return TRUE;
}

internal b8 dependency_write(const struct DependencyList* deps, const char* path, const char* object) {
  // Recheck after object creation: a previously absent path may alias the output.
  if (!dependency_validate(deps, path, object)) return FALSE;
  size_t length = strlen(path);
  if (length > SIZE_MAX - 64) return FALSE;
  struct CompilerArenaMark mark = compiler_arena_mark(deps->arena);
  char* temp = backend_alloc(deps->arena, length + 64, 1, FALSE);
#ifdef _WIN32
  unsigned long pid = GetCurrentProcessId();
#else
  unsigned long pid = (unsigned long)getpid();
#endif
  FILE* out = NULL;
  for (unsigned attempt = 0; attempt < 100; attempt++) {
    snprintf(temp, length + 64, "%s.tmp.%lu.%u", path, pid, attempt);
    out = fopen(temp, "wbx");
    if (out || errno != EEXIST) break;
  }
  if (!out) {
    fprintf(stderr, "Cannot create dependency file: %s\n", path);
    compiler_arena_rewind(deps->arena, mark);
    return FALSE;
  }
  b8 ok = dependency_write_path(out, object) && fputc(':', out) != EOF;
  for (size_t i = 0; ok && i < deps->count; i++)
    ok = fputc(' ', out) != EOF && dependency_write_path(out, deps->paths[i]);
  if (ok) ok = fputc('\n', out) != EOF;
  if (fclose(out) != 0) ok = FALSE;
  if (ok) {
#ifdef _WIN32
    ok = MoveFileExA(temp, path, MOVEFILE_REPLACE_EXISTING) != 0;
#else
    ok = rename(temp, path) == 0;
#endif
  }
  if (!ok) {
    fprintf(stderr, "Cannot write dependency file: %s\n", path);
    remove(temp);
  }
  compiler_arena_rewind(deps->arena, mark);
  return ok;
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
internal b8 prepare_object_cache(struct ObjectCache* cache, const struct TargetOptions* options) {
  if (!cache->valid) return FALSE;
  struct CompilerArenaMark mark=compiler_arena_mark(cache->arena);
  char* cwd=object_cache_cwd(cache->arena);
  // Capture actual native CPU capabilities when explicitly requested, not
  // merely the string "native", which is different on different hosts.
  char* triple=LLVMGetDefaultTargetTriple();
  b8 host=options->cpu && !strcmp(options->cpu,"native");
  char* cpu=host?LLVMGetHostCPUName():NULL;
  char* features=host?LLVMGetHostCPUFeatures():NULL;
  // prepare allocates the persistent entry name, so do not rewind on success.
  b8 ok=(!host||(cpu&&*cpu&&features)) && object_cache_prepare(cache,cwd,triple,
    options->cpu,options->features,cpu,features,
    (unsigned)options->optimization | (options->thin_lto ? 0x200u : options->lto ? 0x100u : 0u) | (options->debug ? 0x400u : 0u),
    (options->thin_lto || options->pgo) ? ULTIMA_CLANG_PATH : NULL,
    (const void*)prepare_object_cache,(const void*)LLVMGetDefaultTargetTriple);
  if(triple) LLVMDisposeMessage(triple);
  if(cpu) LLVMDisposeMessage(cpu);
  if(features) LLVMDisposeMessage(features);
  if(!ok) { cache->valid=FALSE; compiler_arena_rewind(cache->arena,mark); }
  return ok;
}
internal void report_object_cache(b8 stats) {
  if (stats && object_cache_status)
    fprintf(stderr, "Object cache: %s%s\n", object_cache_status, object_cache_stored?", stored":"");
}

internal int compile_main(int argc, char** argv, struct CompilerArena* driver, struct CompilerArena* backend) {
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
      if (!link_inputs) link_inputs = backend_alloc(driver, (size_t)argc, sizeof(*link_inputs), FALSE);
      link_inputs[link_count++] = path;
    } else if (strcmp(argv[i], "--library") == 0 && i + 1 < argc) {
      const char* name = argv[++i];
      if (!valid_library_name(name)) {
        fprintf(stderr, "Invalid --library name: %s\n", name);
        return 2;
      }
      if (!link_inputs) link_inputs = backend_alloc(driver, (size_t)argc, sizeof(*link_inputs), FALSE);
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
       dependency_same_file(out_exe,argv[0])||dependency_same_file(pdb,ULTIMA_CLANG_PATH)||
       dependency_same_file(out_exe,ULTIMA_CLANG_PATH)) {
      fprintf(stderr,"Unsafe debug executable or PDB output: %s\n",out_exe);return 1;
    }
    for(int i=0;i<link_count;i++)if(dependency_same_file(pdb,link_inputs[i])||dependency_same_file(out_exe,link_inputs[i])) {
      fprintf(stderr,"Debug output aliases link input: %s\n",link_inputs[i]);return 1;
    }
  }
#endif
  // Protect the shared build artifact (and its source) from accidental output
  // aliases, including existing hard links and symbolic links.
  const char* runtime_object = ULTIMA_RUNTIME_OBJECT_PATH;
  const char* runtime_path = (!runtime_source && *runtime_object) ? runtime_object : ULTIMA_RUNTIME_PATH;
  if (!check_only) {
    const char* outputs[] = {out_exe, depfile, (object_only || pdb) ? NULL : "main.obj", pdb};
    for (size_t i = 0; i < sizeof(outputs)/sizeof(outputs[0]); i++) {
      if (target_options.pgo && outputs[i] &&
          ((target_options.profile && dependency_same_file(outputs[i],target_options.profile)) ||
           dependency_same_file(outputs[i],input_file) || dependency_same_file(outputs[i],argv[0]) ||
           dependency_same_file(outputs[i],ULTIMA_CLANG_PATH))) {
        fprintf(stderr,"PGO output aliases a protected input: %s\n",outputs[i]);return 1;
      }
      if(target_options.pgo && outputs[i]) {
        for(int j=0;j<link_count;j++)if(dependency_same_file(outputs[i],link_inputs[j])) {
          fprintf(stderr,"PGO output aliases link input: %s\n",outputs[i]);return 1;
        }
      }
      if (outputs[i] && ((*runtime_object && dependency_same_file(outputs[i], runtime_object)) ||
                         dependency_same_file(outputs[i], ULTIMA_RUNTIME_PATH))) {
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
  if (compile_profile.mode) source_storage.stats = &source_arena_stats;
  char* source = read_file(input_file, &source_storage, &object_cache);
  profile_end(PROF_READ, started);
  diagnostic_set_source(source_path ? source_path : input_file, source);

  if (object_cache_directory) {
    double lookup_started=profile_begin();
    object_cache_status="bypass";
    if (prepare_object_cache(&object_cache,&target_options)) {
      object_cache_status="miss";
      // Refuse existing aliases of the cache bundle, including hard links.
      if ((target_options.profile && dependency_same_file(target_options.profile,object_cache.entry)) ||
          dependency_same_file(out_exe,object_cache.entry) ||
          (depfile && dependency_same_file(depfile,object_cache.entry))) {
        fprintf(stderr,"Output must not overwrite an object cache entry\n");
        compiler_arena_dispose(&source_storage);
        return 1;
      }
      struct CompilerArena cache_read={0};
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
          object_cache_status="hit";
          if (compile_profile.mode) object_cache_lookup_ms=(profile_clock()-lookup_started)*1000;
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
    if (compile_profile.mode) object_cache_lookup_ms=(profile_clock()-lookup_started)*1000;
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
    parser.nodes.stats = &parser_arena_stats;
    parser.strings.arena.stats = &string_arena_stats;
    parser.tokens.stats = &token_arena_stats;
    parser.temporary.stats = &temporary_arena_stats;
    parser.arrays.stats = &array_arena_stats;
    parser.builders.stats = &builder_arena_stats;
  }
  parser.input_path = input_file;
  parser.allow_empty_unit = object_only;
  parser.condition = native_select_condition;
  struct NativeConditionContext selection = {.options = target_options, .backend_scratch = backend};
  if (compile_profile.mode) {
    selection.scratch.prefix.stats = &prefix_arena_stats;
    selection.scratch.comptime.stats = &comptime_arena_stats;
    selection.scratch.frames.stats = &frame_arena_stats;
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
    object_cache_status="bypass";
  }
  if (compile_profile.mode) {
    identifier_requests = parser.strings.requests;
    identifier_unique = parser.strings.count;
    identifier_input_bytes = parser.strings.input_bytes;
    identifier_unique_bytes = parser.strings.unique_bytes;
  }
  profile_end(PROF_PARSE, started);
  if (cache_stats)
    fprintf(stderr, "Header token cache: %zu hits, %zu misses, %zu writes\n",
            parser.cache_stats.hits, parser.cache_stats.misses, parser.cache_stats.writes);

  // Initialize the target lazily if semantic evaluation needs its layout.
  struct NativeCompilation native = {0};
  native.options = target_options;
  native.layout.scratch = backend;
  started = profile_begin();
  struct CompilerArena semantic_storage = {0};
  if (compile_profile.mode) semantic_storage.stats = &semantic_arena_stats;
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
  LLVMModuleRef mod = native.layout.mod;
  // External PGO code generation also needs explicit target attributes.
  native.layout.lto = target_options.lto || target_options.pgo;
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
    char* identity = backend_alloc(driver, length, 1, FALSE);
    snprintf(identity, length, "%s/%s", cwd, input_file);
    LLVMSetModuleIdentifier(mod, identity, length - 1);
    LLVMSetSourceFileName(mod, identity, length - 1);
  }
  const char* pipeline = target_options.pgo ? NULL : target_options.thin_lto ?
    (target_options.optimization == OPT_O3 ? "thinlto-pre-link<O3>" : "thinlto-pre-link<O2>") : target_options.lto ?
    (target_options.optimization == OPT_O3 ? "lto-pre-link<O3>" : "lto-pre-link<O2>") :
    optimization_pipeline(target_options.optimization);
  const char* debug_directory = target_options.debug ? object_cache_cwd(driver) : NULL;
  if (target_options.debug && !debug_directory) {
    fprintf(stderr, "Cannot determine working directory for debug information\n");
    native_dispose(&native);
    compiler_arena_dispose(&semantic_storage);
    parser_dispose(&parser);
    return 1;
  }
  codegen_module_from_ast(&native.layout, program, pipeline,
    target_options.debug ? input_file : NULL, debug_directory, target_options.pgo);

  print_working_directory(driver);

  started = profile_begin();
  verify_llvm(mod);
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
  if(target_options.pgo) {
    LLVMMemoryBufferRef bitcode=LLVMWriteBitcodeToMemoryBuffer(mod);
    b8 written=bitcode&&compiler_pgo_write(driver,ULTIMA_CLANG_PATH,LLVMGetTarget(mod),
      LLVMGetBufferStart(bitcode),LLVMGetBufferSize(bitcode),obj_path,
      target_options.optimization==OPT_O3?"-O3":"-O2",target_options.profile,
      target_options.lto ? (target_options.thin_lto ? "-flto=thin" : "-flto=full") : NULL);
    if(bitcode)LLVMDisposeMemoryBuffer(bitcode);
    if(!written) {
      fprintf(stderr,"Cannot emit PGO object: %s\n",obj_path);
      if(debug_stage){remove(obj_path);compiler_pdb_cleanup(debug_stage,NULL,NULL);}
      native_dispose(&native);compiler_arena_dispose(&semantic_storage);parser_dispose(&parser);return 1;
    }
  } else if (target_options.lto) {
    b8 written;
    if (target_options.thin_lto) {
      LLVMMemoryBufferRef bitcode = LLVMWriteBitcodeToMemoryBuffer(mod);
      written = bitcode && compiler_thinlto_write(driver, ULTIMA_CLANG_PATH,
        LLVMGetTarget(mod),
        LLVMGetBufferStart(bitcode), LLVMGetBufferSize(bitcode), obj_path);
      if (bitcode) LLVMDisposeMemoryBuffer(bitcode);
    } else written = LLVMWriteBitcodeToFile(mod, obj_path) == 0;
    if (!written) {
      fprintf(stderr, "Cannot write %sLTO bitcode: %s\n", target_options.thin_lto ? "Thin" : "", obj_path);
      native_dispose(&native);
      compiler_arena_dispose(&semantic_storage);
      parser_dispose(&parser);
      return 1;
    }
  } else if(!emit_object_file(native.machine, mod, obj_path)) {
    if(debug_stage) {remove(obj_path);compiler_pdb_cleanup(debug_stage,NULL,NULL);}
    native_dispose(&native);compiler_arena_dispose(&semantic_storage);parser_dispose(&parser);return 1;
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
        object_cache_stored=object_cache_store(&object_cache,out_exe,&cache_write);
        compiler_arena_dispose(&cache_write);
        if (compile_profile.mode) object_cache_store_ms=(profile_clock()-store_started)*1000;
      }
    }
    if (object_cache_directory && !object_cache.valid) object_cache_status="bypass";
    compiler_arena_dispose(driver);
    if (!ok) return 1;
    report_object_cache(object_cache_stats);
    printf("Built object: %s\n", out_exe);
    profile_report("object");
    return 0;
  }

  // Link step to turn obj in exe
  started = profile_begin();
  link_executable(ULTIMA_CLANG_PATH, obj_path, runtime_path, out_exe,
                  link_inputs, link_count, driver, target_options.debug, pdb, debug_stage,
                  target_options.pgo, target_options.pgo && !target_options.profile);
  profile_end(PROF_LINK, started);
  printf("Built: %s\n", out_exe);
  if(pdb)printf("Debug symbols: %s\n",pdb);
  compiler_arena_dispose(driver);
  profile_report("executable");

  return 0;
}

internal int compile_request(int argc, char** argv) {
  // A worker can execute multiple requests. None of these counters or source
  // pointers may survive into the next compilation.
  memset(&compile_profile, 0, sizeof(compile_profile));
  struct CompilerArenaStats* stats[] = {
    &parser_arena_stats, &prefix_arena_stats, &comptime_arena_stats,
    &semantic_arena_stats, &frame_arena_stats, &string_arena_stats,
    &source_arena_stats, &token_arena_stats, &temporary_arena_stats,
    &array_arena_stats, &builder_arena_stats, &backend_arena_stats, &driver_arena_stats
  };
  for (size_t i=0;i<sizeof(stats)/sizeof(stats[0]);i++) memset(stats[i],0,sizeof(*stats[i]));
  identifier_requests=identifier_unique=identifier_input_bytes=identifier_unique_bytes=0;
  object_cache_status=NULL;object_cache_stored=FALSE;
  object_cache_lookup_ms=object_cache_store_ms=0;
  semantic_set_profile_observer(NULL);
  diagnostic_set_format(DIAGNOSTIC_FORMAT_TEXT);
  diagnostic_set_source(NULL,NULL);
  // Both arenas have explicit ownership, including early argument/semantic
  // rejection. Fatal diagnostics that exit the process are unchanged.
  struct CompilerArena driver = {0}, backend = {0};
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "--profile-compile") || !strcmp(argv[i], "--profile-compile=json")) {
      driver.stats = &driver_arena_stats;
      backend.stats = &backend_arena_stats;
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

int main(int argc, char** argv) {
#if defined(__linux__) || defined(_WIN32)
  if(argc>1&&!strcmp(argv[1],"--worker-ipc"))return compiler_worker_ipc_run(argc,argv,compile_request);
#endif
  if(argc>1&&!strcmp(argv[1],"--worker-live"))return compiler_worker_live_run(argc,argv,compile_request);
  if (argc>1 && !strcmp(argv[1],"--worker-batch"))
    return compiler_worker_run(argc,argv,compile_request);
  return compile_request(argc,argv);
}
