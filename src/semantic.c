#include <limits.h>
#include <math.h>
#include <stddef.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "semantic.h"
#include "matrix_determinant.h"
#include "matrix_inverse.h"
#include "matrix_rotation.h"
#include "matrix_camera.h"
#include "matrix_perspective.h"
#include "integer.h"
#include "numeric.h"
#include "target_options.h"

internal SemanticProfileObserver profile_observer;
void semantic_set_profile_observer(SemanticProfileObserver observer) {
  profile_observer = observer;
}

// Semantic analysis resolves types and lowers source-level member access.
// It does not depend on LLVM.
// Keep this phase separate so the editor can eventually reuse it.
struct SemanticFunction {
  const char* name;
  struct Ast* declaration;
  struct SemanticFunction* overload_next;
};

void semantic_scratch_dispose(struct SemanticScratch* scratch) {
  compiler_arena_dispose(&scratch->prefix);
  compiler_arena_dispose(&scratch->comptime);
  compiler_arena_dispose(&scratch->frames);
}

struct SemanticLocal {
  const char* name;
  enum TypeKind type;
  i64 array_length;
  const char* struct_name;
  b8 borrowed;
  b8 persistent;
  u64 ct_bits;
  b8 immutable;
  u64* ct_data;
  struct Ast* const_value;
  b8 thread_local_storage;
  b8 file_scope;
  u32 previous; // One-based shadow link in the private lexical index.
};

internal void* prefix_copy(struct CompilerArena* allocations, const void* source, size_t size);

// Separate namespaces preserve existing tag/alias and value lookup rules.
// Keys borrow immutable compilation strings; values are stable declaration or
// root-binding addresses. No pointer-only identity assumption is required.
struct SemanticNameEntry {
  const char* name;
  void* value;
  u64 hash;
};
struct SemanticNameIndex {
  struct SemanticNameEntry* entries;
  size_t count, capacity;
};
struct SemanticSymbols {
  struct SemanticNameIndex functions, globals, tags, aliases, enums, callbacks;
  struct CallbackType** callback_types;
  size_t callback_count;
};
#define SEM_NAME_INDEX_THRESHOLD 8

internal b8 sem_name_equal(const char* a, const char* b) {
  return a == b || strcmp(a, b) == 0;
}

internal u64 sem_name_hash(const char* name) {
  u64 hash = UINT64_C(14695981039346656037);
  for (; *name; name++) {
    hash ^= (unsigned char)*name;
    hash *= UINT64_C(1099511628211);
  }
  return hash;
}

internal struct SemanticNameEntry* sem_name_slot(struct SemanticNameIndex* index,
                                                   const char* name, u64 hash) {
  size_t i = (size_t)hash & (index->capacity - 1);
  for (;;) {
    struct SemanticNameEntry* e = &index->entries[i];
    if (!e->name || (e->hash == hash && sem_name_equal(e->name, name))) return e;
    i = (i + 1) & (index->capacity - 1);
  }
}

internal void* sem_name_get(struct SemanticNameIndex* index, const char* name) {
  return sem_name_slot(index, name, sem_name_hash(name))->value;
}

// Keep the first declaration for duplicate type names, just as the original
// list search did. Function prototype merging updates the canonical record
// in place, so its index entry never needs replacing.
internal b8 sem_name_insert(struct CompilerArena* storage, struct SemanticNameIndex* index,
                            const char* name, void* value) {
  u64 hash = sem_name_hash(name);
  if (index->capacity && sem_name_slot(index, name, hash)->name) return TRUE;
  if (!index->capacity || index->count >= index->capacity - index->capacity / 4) {
    if (index->capacity > SIZE_MAX / 2) return FALSE;
    size_t capacity = index->capacity ? index->capacity * 2 : 16;
    if (capacity > SIZE_MAX / sizeof(struct SemanticNameEntry)) return FALSE;
    struct SemanticNameEntry* entries = compiler_arena_alloc(storage, capacity * sizeof(*entries), TRUE);
    if (!entries) return FALSE;
    struct SemanticNameIndex old = *index;
    index->entries = entries;
    index->capacity = capacity;
    for (size_t i = 0; i < old.capacity; i++) {
      struct SemanticNameEntry* e = &old.entries[i];
      if (e->name) *sem_name_slot(index, e->name, e->hash) = *e;
    }
  }
  *sem_name_slot(index, name, hash) = (struct SemanticNameEntry){name, value, hash};
  index->count++;
  return TRUE;
}

// One-based binding ordinals remain valid as record chunks and indexes grow.
struct SemanticLocalIndex {
  size_t capacity;
  u32 slots[];
};

// A pointer hit is only a fast path for immutable compilation names. Misses
// always use the ordinary content-based lexical/global lookup.
struct SemanticBindingCacheEntry {
  const char* name;
  struct SemanticLocal* binding;
};
#define SEM_BINDING_CACHE_SIZE 8

struct SemanticEscapeScope {
  struct Ast* label;
  struct SemanticEscapeScope* previous;
};

struct Semantic {
  struct SemanticSymbols* symbols;
  struct CompilerArena* storage;
  struct StructDef* struct_defs;
  struct TypeAlias* type_aliases;
  struct CallbackType* callbacks;
  struct EnumDef* enums;
  SemanticLayoutQuery layout_query;
  void* layout_context;
  struct SemanticFunction* functions;
  int function_count;
  b8 has_custom_operators;
  b8 has_custom_index;
  b8 has_index_setter;
  b8 has_symmetric_operators;
  // The root owns the file-scope bindings and ordinary analysis locals.
  // Child frames see only the file-scope prefix, never caller locals.
  struct SemanticLocal* root_locals;
  b8 isolated;
  b8 collecting_globals;
  int locals_count;
  int global_count;
  int scope_start;
  int loop_depth, switch_depth;
  struct SemanticEscapeScope* escape_scope;
  struct Ast* ct_escape_target;
  enum TypeKind return_type;
  const char* return_struct_name;
  i64 return_shape;
  struct SourceSpan active_span;
  struct StructDef* method_owner;
  b8 specialized_body;
  unsigned asm_width;
  b8 ct_frame;
  unsigned ct_depth;
  u64* ct_steps;
  struct CompilerArena* ct_allocations;
  struct CompilerArena* ct_scratch;
  struct CompilerArena* frame_scratch;
  u64* ct_result;
  // Keep small calls in one allocation; grow in stable-address chunks.
  struct SemanticLocalIndex* local_index;
  struct SemanticBindingCacheEntry binding_cache[SEM_BINDING_CACHE_SIZE];
  struct SemanticLocal** local_chunks;
  size_t local_chunk_capacity;
  struct SemanticLocal* inline_chunks[4];
  struct SemanticLocal inline_locals[8];
};

internal struct SemanticLocal* sem_local_at(struct Semantic* sem, int index) {
  if (index < sem->global_count || (!sem->isolated && sem->collecting_globals))
    return sem->root_locals + index;
  unsigned slot = (unsigned)(index - sem->global_count);
  if (slot < 8) return sem->inline_locals + slot;
  return sem->local_chunks[slot / 8 - 1] + slot % 8;
}

internal struct CompilerArena* sem_local_arena(struct Semantic* sem) {
  return sem->isolated ? sem->frame_scratch : sem->storage;
}

// Allocate a new chunk only when first entering it. The directory can move,
// but records never do; inactive records are reused across lexical scopes.
internal struct SemanticLocal* sem_new_local(struct Semantic* sem) {
  if (!sem->isolated && sem->collecting_globals)
    return sem->root_locals + sem->locals_count;
  unsigned slot = (unsigned)(sem->locals_count - sem->global_count);
  if (slot < 8) return sem->inline_locals + slot;
  size_t chunk = slot / 8 - 1;
  if (!sem->local_chunks) {
    sem->local_chunks = sem->inline_chunks;
    sem->local_chunk_capacity = 4;
    memset(sem->inline_chunks, 0, sizeof(sem->inline_chunks));
  }
  if (chunk >= sem->local_chunk_capacity) {
    size_t capacity = sem->local_chunk_capacity;
    while (chunk >= capacity) {
      if (capacity > SIZE_MAX / 2) return NULL;
      capacity *= 2;
    }
    if (capacity > SIZE_MAX / sizeof(*sem->local_chunks)) return NULL;
    struct SemanticLocal** chunks = compiler_arena_alloc(sem_local_arena(sem), capacity * sizeof(*chunks), TRUE);
    if (!chunks) return NULL;
    memcpy(chunks, sem->local_chunks, sem->local_chunk_capacity * sizeof(*chunks));
    sem->local_chunks = chunks;
    sem->local_chunk_capacity = capacity;
  }
  if (!sem->local_chunks[chunk]) {
    sem->local_chunks[chunk] = compiler_arena_alloc(sem_local_arena(sem), 8 * sizeof(struct SemanticLocal), FALSE);
    if (!sem->local_chunks[chunk]) return NULL;
  }
  return sem_local_at(sem, sem->locals_count);
}

internal void sem_init_child(struct Semantic* child, const struct Semantic* parent) {
  // Only copy the small shared-state/control prefix, never private storage.
  memcpy(child, parent, offsetof(struct Semantic, local_index));
  child->local_index = NULL;
  memset(child->binding_cache, 0, sizeof(child->binding_cache));
  child->local_chunks = NULL;
  child->local_chunk_capacity = 0;
  child->isolated = TRUE;
  child->collecting_globals = FALSE;
  child->locals_count = child->scope_start = child->global_count;
  child->method_owner = NULL;
  child->escape_scope = NULL;
  child->ct_escape_target = NULL;
}

// All indexed bindings are lexical locals, never file-scope entries.
internal size_t sem_local_slot(struct Semantic* sem, const char* name) {
  size_t mask = sem->local_index->capacity - 1;
  size_t slot = (size_t)sem_name_hash(name) & mask;
  for (;;) {
    u32 entry = sem->local_index->slots[slot];
    if (!entry || sem_name_equal(sem_local_at(sem, (int)entry - 1)->name, name)) return slot;
    slot = (slot + 1) & mask;
  }
}

internal int sem_lexical_index(struct Semantic* sem, const char* name) {
  if (sem->local_index && sem->locals_count - sem->global_count >= SEM_NAME_INDEX_THRESHOLD)
    return (int)sem->local_index->slots[sem_local_slot(sem, name)] - 1;
  for (int i = sem->locals_count - 1; i >= sem->global_count; i--)
    if (sem_name_equal(sem_local_at(sem, i)->name, name)) return i;
  return -1;
}

internal void sem_index_local(struct Semantic* sem, int index) {
  struct SemanticLocal* local = sem_local_at(sem, index);
  size_t slot = sem_local_slot(sem, local->name);
  local->previous = sem->local_index->slots[slot];
  sem->local_index->slots[slot] = (u32)index + 1;
}

// Rebuild in declaration order so every shadow link is reconstructed.
internal b8 sem_grow_local_index(struct Semantic* sem) {
  size_t capacity = sem->local_index ? sem->local_index->capacity : 8;
  size_t count = (size_t)(sem->locals_count - sem->global_count);
  while (count > capacity / 2) {
    if (capacity > SIZE_MAX / 2) return FALSE;
    capacity *= 2;
  }
  if (capacity > (SIZE_MAX - sizeof(struct SemanticLocalIndex)) / sizeof(u32)) return FALSE;
  struct SemanticLocalIndex* index = compiler_arena_alloc(sem_local_arena(sem), sizeof(*index) + capacity * sizeof(u32), TRUE);
  if (!index) return FALSE;
  index->capacity = capacity;
  sem->local_index = index;
  for (int i = sem->global_count; i < sem->locals_count; i++) sem_index_local(sem, i);
  return TRUE;
}

// Restore shadows in reverse order; backward-shift deletion preserves probe chains.
internal void sem_restore_locals(struct Semantic* sem, int count) {
  if (sem->locals_count != count)
    memset(sem->binding_cache, 0, sizeof(sem->binding_cache));
  if (!sem->local_index) { sem->locals_count = count; return; }
  const size_t mask = sem->local_index->capacity - 1;
  while (sem->locals_count > count) {
    int index = --sem->locals_count;
    struct SemanticLocal* local = sem_local_at(sem, index);
    size_t hole = sem_local_slot(sem, local->name);
    u32 previous = local->previous;
    sem->local_index->slots[hole] = previous;
    if (previous) continue;
    for (size_t scan = (hole + 1) & mask; sem->local_index->slots[scan]; scan = (scan + 1) & mask) {
      u32 entry = sem->local_index->slots[scan];
      size_t home = (size_t)sem_name_hash(sem_local_at(sem, (int)entry - 1)->name) & mask;
      if (((hole - home) & mask) < ((scan - home) & mask)) {
        sem->local_index->slots[hole] = entry;
        sem->local_index->slots[scan] = 0;
        hole = scan;
      }
    }
  }
}

internal void* sem_alloc(struct Semantic* sem, size_t size) {
  return compiler_arena_alloc(sem->storage, size, TRUE);
}

internal b8 sem_fail(struct Semantic* sem, const char* message, ...) {
  va_list args;
  va_start(args, message);
  diagnostic_error_v(sem->active_span, message, args);
  va_end(args);
  return FALSE;
}

internal b8 sem_integer(enum TypeKind type) {
  return type_is_integer(type);
}

internal b8 sem_bad_integer_conversion(struct Semantic* sem,
                                      enum TypeKind from, enum TypeKind to) {
  return sem_fail(sem, "cannot implicitly convert %s to %s",
                  type_name(from), type_name(to));
}

// Statically obvious zero divisors are compile errors. Expressions that
// evaluate to zero at runtime are guarded by LLVM-generated checks.
internal b8 sem_zero_divisor(enum BinaryOp op, struct Ast* rhs) {
  return (op == BIN_DIV || op == BIN_MOD) &&
         rhs->kind == AST_INT && rhs->integer_magnitude == 0;
}

internal b8 sem_comparison(enum BinaryOp op) {
  return op == BIN_EQUAL || op == BIN_NOT_EQUAL ||
         op == BIN_LESS || op == BIN_LESS_EQUAL ||
         op == BIN_GREATER || op == BIN_GREATER_EQUAL;
}

internal struct SemanticLocal* sem_find_local_uncached(struct Semantic* sem,
                                                       const char* name) {
  int index = sem_lexical_index(sem, name);
  if (index >= 0) return sem_local_at(sem, index);
  // Child frames share only the visible file-scope prefix, never caller locals.
  if (sem->symbols->globals.capacity) return sem_name_get(&sem->symbols->globals, name);
  for (int i = sem->global_count - 1; i >= 0; i--)
    if (sem_name_equal(sem->root_locals[i].name, name)) return &sem->root_locals[i];
  return NULL;
}

internal struct SemanticLocal* sem_find_local(struct Semantic* sem,
                                              const char* name) {
  // The global table grows during initializers; do not cache that phase.
  if (sem->collecting_globals) return sem_find_local_uncached(sem, name);
  uintptr_t key = (uintptr_t)name;
  size_t slot = ((key >> 3) ^ (key >> 9)) & (SEM_BINDING_CACHE_SIZE - 1);
  struct SemanticBindingCacheEntry* entry = &sem->binding_cache[slot];
  if (entry->name == name) return entry->binding;
  struct SemanticLocal* binding = sem_find_local_uncached(sem, name);
  *entry = (struct SemanticBindingCacheEntry){name, binding};
  return binding;
}

internal struct SemanticFunction* sem_find_function(struct Semantic* sem,
                                                    const char* name) {
  if (sem->symbols->functions.capacity) return sem_name_get(&sem->symbols->functions, name);
  for (int i = 0; i < sem->function_count; i++) {
    if (sem_name_equal(sem->functions[i].name, name))
      return &sem->functions[i];
  }
  return NULL;
}

internal struct EnumDef* sem_enum_name(struct Semantic* sem, const char* name) {
  if (sem->symbols->enums.capacity) return sem_name_get(&sem->symbols->enums, name);
  for (struct EnumDef* def = sem->enums; def; def = def->next)
    if (sem_name_equal(def->name, name)) return def;
  return NULL;
}

internal b8 sem_add_local(struct Semantic* sem, const char* name,
                          enum TypeKind type) {
  if (atomic_op(name)) return sem_fail(sem, "reserved atomic intrinsic name: %s", name);
  if (sem_enum_name(sem, name)) return sem_fail(sem, "variable name conflicts with enum type: %s", name);
  for (struct TypeAlias* alias = sem->type_aliases; alias; alias = alias->next)
    if (!alias->shape && type_is_enum(alias->type) && sem_name_equal(alias->name, name))
      return sem_fail(sem, "variable name conflicts with enum type alias: %s", name);
  if (sem->scope_start < sem->global_count && sem->symbols->globals.capacity) {
    struct SemanticLocal* existing = sem_name_get(&sem->symbols->globals, name);
    if (existing && existing - sem->root_locals >= sem->scope_start)
      return sem_fail(sem, "duplicate variable: %s", name);
  }
  if (!sem->symbols->globals.capacity) {
    for (int i = sem->scope_start; i < sem->global_count; i++)
      if (sem_name_equal(sem->root_locals[i].name, name))
        return sem_fail(sem, "duplicate variable: %s", name);
  }
  int existing = sem_lexical_index(sem, name);
  if (existing >= 0 && existing >= sem->scope_start)
    return sem_fail(sem, "duplicate variable: %s", name);

  if (sem->locals_count == INT_MAX)
    return sem_fail(sem, "binding count exceeds addressable index range");

  struct SemanticLocal* local = sem_new_local(sem);
  if (!local) return sem_fail(sem, "out of memory creating semantic local");
  *local = (struct SemanticLocal){.name = name, .type = type};
  int index = sem->locals_count++;
  // Invalidate both positive and negative hits: a new binding may shadow
  // an outer local or global, including when its spelling was not interned.
  memset(sem->binding_cache, 0, sizeof(sem->binding_cache));
  size_t count = (size_t)(sem->locals_count - sem->global_count);
  if (sem->local_index && count <= sem->local_index->capacity / 2) sem_index_local(sem, index);
  else if (count >= SEM_NAME_INDEX_THRESHOLD) {
    if (!sem_grow_local_index(sem)) return sem_fail(sem, "out of memory indexing local names");
  }
  return TRUE;
}

internal b8 sem_add_array(struct Semantic* sem, const char* name,
                          enum TypeKind type, i64 length) {
  if (!sem_add_local(sem, name, type)) return FALSE;
  sem_local_at(sem, sem->locals_count - 1)->array_length = length;
  return TRUE;
}

internal struct TypeAlias* sem_type_alias(struct Semantic* sem, const char* name) {
  for (struct TypeAlias* alias = sem->type_aliases; alias; alias = alias->next)
    if (sem_name_equal(alias->name, name)) return alias;
  return NULL;
}

internal struct StructDef* sem_find_struct(struct Semantic* sem, const char* name) {
  if (sem->symbols->tags.capacity) return sem_name_get(&sem->symbols->tags, name);
  for (struct StructDef* def = sem->struct_defs; def; def = def->next)
    if (sem_name_equal(def->name, name)) return def;
  return NULL;
}

internal struct StructDef* sem_find_struct_alias(struct Semantic* sem, const char* name) {
  if (sem->symbols->aliases.capacity) return sem_name_get(&sem->symbols->aliases, name);
  for (struct StructDef* def = sem->struct_defs; def; def = def->next)
    if (def->alias && sem_name_equal(def->alias, name)) return def;
  return NULL;
}

internal struct StructDef* sem_resolve_struct(struct Semantic* sem,
    const char* name, b8 tagged) {
  struct StructDef* def = tagged ? sem_find_struct(sem, name)
                                 : sem_find_struct_alias(sem, name);
  if (!def) {
    struct StructDef* tag = !tagged ? sem_find_struct(sem, name) : NULL;
    if (tag && tag->is_union)
      sem_fail(sem, "union type requires 'union %s' unless aliased", name);
    else if (tag)
      sem_fail(sem, "struct type requires 'struct %s' unless aliased", name);
    else
      sem_fail(sem, "unknown struct type: %s", name);
    return NULL;
  }
  if ((tagged == AGGREGATE_UNION && !def->is_union) ||
      (tagged == AGGREGATE_STRUCT && def->is_union)) {
    sem_fail(sem, "aggregate tag does not match declaration: %s", name);
    return NULL;
  }
  return def;
}

internal b8 sem_check_struct_expr(struct Semantic* sem, struct Ast* expr,
                                  const char* expected_name);
internal b8 sem_check_expr(struct Semantic* sem, struct Ast* expr,
                           enum TypeKind expected);
internal b8 sem_infer_expr(struct Semantic* sem, struct Ast* expr,
                           enum TypeKind* result);

internal b8 sem_check_switch_expr(struct Semantic* sem, struct Ast* expr,
    enum TypeKind type, const char* name);
internal struct Ast* ct_switch_value(struct Semantic* sem, struct Ast* expr);

internal struct StructField* sem_find_field(struct StructDef* def, const char* name) {
  int i = compiler_member_find(def->field_index, def->fields, sizeof(*def->fields),
    (unsigned)def->field_count, name);
  return i < 0 ? NULL : &def->fields[i];
}

internal b8 sem_has_lexical_local(struct Semantic* sem, const char* name) {
  return sem_lexical_index(sem, name) >= 0;
}

// Prefer lexical locals, then instance fields, then file-scope variables.
internal void sem_lower_implicit_field(struct Semantic* sem, struct Ast* expr) {
  if (expr->kind != AST_IDENT || !sem->method_owner ||
      sem_has_lexical_local(sem, expr->name) || !sem_find_field(sem->method_owner, expr->name))
    return;
  char* field = expr->name;
  struct Ast* receiver = sem_alloc(sem, sizeof(struct Ast));
  if (!receiver) { fprintf(stderr, "out of memory lowering implicit field\n"); exit(1); }
  receiver->kind = AST_IDENT;
  receiver->span = expr->span;
  receiver->name = "$self";
  struct Ast* zero = sem_alloc(sem, sizeof(struct Ast));
  if (!zero) { fprintf(stderr, "out of memory lowering implicit field\n"); exit(1); }
  zero->kind = AST_INT;
  zero->span = expr->span;
  struct Ast* deref = sem_alloc(sem, sizeof(struct Ast));
  if (!deref) { fprintf(stderr, "out of memory lowering implicit field\n"); exit(1); }
  deref->kind = AST_INDEX;
  deref->span = expr->span;
  deref->index.base = receiver;
  deref->index.offset = zero;
  deref->index.arrow_deref = TRUE;
  expr->kind = AST_FIELD;
  struct SemanticLocal* self = sem_find_local(sem, "$self");
  expr->field.base = self && !self->array_length ? receiver : deref;
  expr->field.field = field;
  expr->field.ordinal = 0;
}

internal struct StructConstant* sem_find_constant(struct StructDef* def, const char* name) {
  int i = compiler_member_find(def->constant_index, def->constants, sizeof(*def->constants),
    (unsigned)def->constant_count, name);
  return i < 0 ? NULL : &def->constants[i];
}

internal void sem_lower_target(struct Semantic* sem, struct Ast* expr) {
  u64 os = 0;
  if (expr->kind == AST_FIELD && expr->field.base->kind == AST_IDENT &&
      strcmp(expr->field.base->name, "target") == 0 &&
      (!strcmp(expr->field.field, "os") || !strcmp(expr->field.field, "arch")) &&
      !sem_find_local(sem, "target") && !sem_find_struct_alias(sem, "target") &&
      (!sem->method_owner || !sem_find_field(sem->method_owner, "target"))) {
#ifdef _WIN32
    os = 1;
#elif defined(__linux__)
    os = 2;
#elif defined(__APPLE__)
    os = 3;
#else
    os = 4;
#endif
    if (!strcmp(expr->field.field, "arch")) os = target_native_arch();
  } else if (expr->kind == AST_IDENT) {
    // Most identifiers cannot be target constants. Recognize the spelling
    // before doing lexical/global/member lookups to preserve shadowing.
    const char* name = expr->name;
    if (name[0] == 'O') {
      if (strcmp(name, "OS_WINDOWS") == 0) os = 1;
      else if (strcmp(name, "OS_LINUX") == 0) os = 2;
      else if (strcmp(name, "OS_MACOS") == 0) os = 3;
      else if (strcmp(name, "OS_OTHER") == 0) os = 4;
    } else if (name[0] == 'A') {
      if (strcmp(name, "ARCH_X64") == 0) os = NATIVE_ARCH_X64;
      else if (strcmp(name, "ARCH_ARM64") == 0) os = NATIVE_ARCH_ARM64;
      else if (strcmp(name, "ARCH_OTHER") == 0) os = NATIVE_ARCH_OTHER;
    }
    if (os && (sem_find_local(sem, name) ||
        (sem->method_owner && sem_find_field(sem->method_owner, name)))) os = 0;
  }
  if (os) {
    expr->kind = AST_COMPTIME_VALUE;
    expr->comptime.type = TYPE_I32;
    expr->comptime.bits = os;
  }
}

// Named scalar constants become typed immediate values, not storage loads.
internal void sem_lower_scalar_constant(struct Semantic* sem, struct Ast* expr) {
  if (expr->kind != AST_IDENT) return;
  struct SemanticLocal* local = sem_find_local(sem, expr->name);
  if (!local || !local->immutable || local->array_length || local->type == TYPE_STRUCT || type_is_vector(local->type)) return;
  expr->kind = AST_COMPTIME_VALUE;
  expr->comptime.type = local->type;
  expr->comptime.bits = local->ct_bits;
}

// Type-level constants are immutable aggregate values, not lvalues. They
// occupy no instance storage and need neither a load nor a function call.
internal void sem_lower_constant(struct Semantic* sem, struct Ast* expr) {
  if (expr->kind != AST_FIELD || expr->field.base->kind != AST_IDENT) return;
  struct Ast* base = expr->field.base;
  sem_lower_implicit_field(sem, base);
  if (base->kind != AST_IDENT || sem_find_local(sem, base->name)) return;
  struct StructDef* def = sem_find_struct_alias(sem, base->name);
  struct TypeAlias* alias = sem_type_alias(sem, base->name);
  if (!def && alias && alias->type == TYPE_STRUCT && !alias->shape)
    def = sem_find_struct(sem, alias->struct_name);
  if (!def) return;
  struct StructConstant* constant = sem_find_constant(def, expr->field.field);
  if (!constant) return;
  struct SourceSpan span = expr->span;
  *expr = *constant->value;
  expr->span = span;
  expr->struct_literal.nominal_name = def->name;
}

internal b8 sem_resolve_place(struct Semantic* sem, struct Ast* expr,
    enum TypeKind* type, const char** struct_name, i64* array_length);
internal b8 sem_resolve_access(struct Semantic* sem, struct Ast* expr,
    enum TypeKind* type, const char** struct_name, i64* array_length, b8 read);
internal b8 sem_pointer_candidate(struct Semantic* sem, struct Ast* expr, b8* result);

// An aggregate constant may be read or copied, but never exposed as a mutable place.
internal struct SemanticLocal* sem_const_root(struct Semantic* sem, struct Ast* expr) {
  sem_lower_implicit_field(sem, expr);
  if (expr->kind == AST_INDEX) return sem_const_root(sem, expr->index.base);
  if (expr->kind == AST_FIELD) return sem_const_root(sem, expr->field.base);
  if (expr->kind != AST_IDENT) return NULL;
  struct SemanticLocal* local = sem_find_local(sem, expr->name);
  return local && local->immutable ? local : NULL;
}

internal b8 sem_check_call(struct Semantic* sem, struct Ast* call);
internal b8 sem_resolve_signature(struct Semantic* sem, struct Ast* fn);
internal b8 sem_lower_custom_operator(struct Semantic* sem, struct Ast* expr);
internal b8 sem_lower_custom_index(struct Semantic* sem, struct Ast* expr,
    const char* owner, b8 read, b8* handled, enum TypeKind* type, const char** name);
internal b8 sem_lower_index_setter(struct Semantic* sem, struct Ast* stmt,
    struct Ast* base, const char* name, b8* handled);

internal b8 sem_check_cast(struct Semantic* sem, struct Ast* expr);

internal struct CallbackType* sem_callback_type(struct Semantic* sem, enum TypeKind type) {
  if (!type_is_callback(type)) return NULL;
  if (sem->symbols->callback_types) {
    size_t ordinal = (size_t)(type - TYPE_CALLBACK_BASE);
    return ordinal < sem->symbols->callback_count ? sem->symbols->callback_types[ordinal] : NULL;
  }
  for (struct CallbackType* cb = sem->callbacks; cb; cb = cb->next)
    if (cb->type == type) return cb;
  return NULL;
}

internal struct CallbackType* sem_callback_name(struct Semantic* sem, const char* name) {
  if (sem->symbols->callbacks.capacity) return sem_name_get(&sem->symbols->callbacks, name);
  for (struct CallbackType* cb = sem->callbacks; cb; cb = cb->next)
    if (sem_name_equal(cb->name, name)) return cb;
  return NULL;
}


internal b8 sem_pointer_expr(struct Semantic* sem, struct Ast* expr,
    enum TypeKind* type, const char** name, i64* length) {
  sem->active_span = expr->span;
  if (expr->kind == AST_CAST) {
    if (!sem_check_cast(sem, expr)) return FALSE;
    *length = expr->type_expr.shape;
    if (!shape_is_pointer(*length)) return sem_fail(sem, "expected an array or pointer");
    *type = expr->type_expr.type;
    *name = NULL;
    if (*type == TYPE_STRUCT) {
      struct StructDef* def = sem_resolve_struct(sem, expr->type_expr.struct_name,
                                                expr->type_expr.tagged);
      if (!def) return FALSE;
      *name = def->name;
    }
    return TRUE;
  }
  if (expr->kind == AST_UNARY && expr->unary.op == UN_ADDRESS_OF) {
    sem_lower_implicit_field(sem, expr->unary.operand);
    struct SemanticLocal* local = sem_const_root(sem, expr->unary.operand);
    if (local) return sem_fail(sem, "constant has no address: %s", local->name);
    if (!sem_resolve_place(sem, expr->unary.operand, type, name, length)) return FALSE;
    if (expr->unary.operand->kind == AST_INDEX && expr->unary.operand->index.soa_source)
      return sem_fail(sem, "split SoA/AoSoA record has no contiguous address");
    if (ast_is_split_vector(expr->unary.operand))
      return sem_fail(sem, "split AoSoA vector has no contiguous address");
    if (expr->unary.operand->kind == AST_FIELD && expr->unary.operand->field.ordinal == AST_FIELD_SWIZZLE_ORDINAL)
      return sem_fail(sem, "cannot take the address of a vector swizzle");
    if (expr->unary.operand->kind == AST_INDEX && *type == TYPE_BOOL && !*length &&
        !ast_is_aosoa_column(expr->unary.operand->index.base)) {
      struct Ast* base = expr->unary.operand->index.base;
      if (base->kind == AST_IDENT || base->kind == AST_FIELD || base->kind == AST_INDEX) {
        enum TypeKind base_type;
        const char* base_name;
        i64 base_shape;
        if (!sem_resolve_place(sem, base, &base_type, &base_name, &base_shape)) return FALSE;
        if (!base_shape && type_is_mask(base_type)) return sem_fail(sem, "cannot take the address of a mask lane");
      }
    }
    if (*length > 0) {
      if (*length > INT32_MAX || ast_is_aosoa_column(expr->unary.operand))
        return sem_fail(sem, "address-of array requires a contiguous one-dimensional array");
      if (expr->unary.operand->kind == AST_IDENT) {
        struct SemanticLocal* source = sem_find_local(sem, expr->unary.operand->name);
        if (source && source->borrowed)
          return sem_fail(sem, "address-of array requires owned or selected inline storage");
      }
      *length = shape_array_pointer(*length);
      return TRUE;
    }
    if (shape_is_array_pointer(*length))
      return sem_fail(sem, "additional array pointer indirection is not supported");
    if (*length && !shape_is_pointer(*length))
      return sem_fail(sem, "address-of requires a single element or scalar");
    *length = shape_is_pointer(*length) ? *length - 1 : ARRAY_RAW_POINTER;
    return TRUE;
  }
  if (expr->kind == AST_BINARY &&
      (expr->binary.op == BIN_ADD || expr->binary.op == BIN_SUB)) {
    if (!sem_pointer_expr(sem, expr->binary.left, type, name, length)) return FALSE;
    if (!shape_is_pointer(*length)) return sem_fail(sem, "pointer arithmetic requires a raw pointer");
    if (*type == TYPE_VOID && *length == ARRAY_RAW_POINTER)
      return sem_fail(sem, "pointer arithmetic requires a complete pointed-to type");
    enum TypeKind offset;
    if (!sem_infer_expr(sem, expr->binary.right, &offset)) return FALSE;
    if (!type_is_integer(offset)) return sem_fail(sem, "pointer offset must be an integer");
    return sem_check_expr(sem, expr->binary.right, offset);
  }
  if (expr->kind == AST_CALL) {
    if (!sem_check_call(sem, expr)) return FALSE;
    struct Ast* fn = expr->call.signature;
    *length = fn->function.return_shape;
    if (!shape_is_pointer(*length)) return sem_fail(sem, "expected an array or pointer");
    *type = fn->function.return_type;
    *name = NULL;
    if (*type == TYPE_STRUCT) {
      struct StructDef* def = sem_resolve_struct(sem, fn->function.return_struct_name,
        fn->function.return_struct_tagged);
      if (!def) return FALSE;
      *name = def->name;
    }
    return TRUE;
  }
  if (expr->kind != AST_IDENT && expr->kind != AST_FIELD && expr->kind != AST_INDEX)
    return sem_fail(sem, "expected an array or pointer");
  if (!sem_resolve_place(sem, expr, type, name, length)) return FALSE;
  if (!*length) return sem_fail(sem, "expected an array or pointer");
  if (shape_is_pointer_array(*length))
    return sem_fail(sem, "pointer array requires explicit address of an element");
  if (shape_is_multi_array(*length))
    return sem_fail(sem, "multidimensional array requires selection of a one-dimensional row or element");
  if (sem_const_root(sem, expr)) return sem_fail(sem, "constant cannot be borrowed as mutable storage");
  return TRUE;
}

internal b8 sem_same_element(enum TypeKind a, const char* an,
                            enum TypeKind b, const char* bn) {
  return a == b && (a != TYPE_STRUCT || (an && bn && strcmp(an, bn) == 0));
}

internal b8 sem_check_pointer(struct Semantic* sem, struct Ast* expr,
    enum TypeKind type, const char* name, i64 bound) {
  if (expr->kind == AST_NULL) {
    if (shape_is_pointer(bound)) return TRUE;
    sem->active_span = expr->span;
    return sem_fail(sem, "null requires a raw pointer context");
  }
  if (sem_const_root(sem, expr)) return sem_fail(sem, "constant cannot be borrowed as mutable storage");
  enum TypeKind actual;
  const char* actual_name;
  i64 length;
  if (!sem_pointer_expr(sem, expr, &actual, &actual_name, &length)) return FALSE;
  if ((bound < ARRAY_RAW_POINTER && length != bound) ||
      (bound >= ARRAY_RAW_POINTER && length < ARRAY_RAW_POINTER) ||
      !sem_same_element(type, name, actual, actual_name))
    return sem_fail(sem, "incompatible pointer element types");
  if (bound > 0 && length < bound)
    return sem_fail(sem, "array argument does not provide the required bounds");
  return TRUE;
}

// An array assignment either copies a known, equal-sized array or broadcasts
// a scalar. An unsized borrowed parameter cannot be assigned as a whole.
internal b8 sem_fold_aggregate(struct Semantic* sem, struct Ast* expr, enum TypeKind type, const char* name, i64 length);

internal b8 sem_check_array_value(struct Semantic* sem, struct Ast* expr,
    enum TypeKind type, const char* name, i64 length) {
  if (length <= 0) return sem_fail(sem, "cannot assign an array with unknown bounds");
  if (shape_is_pointer_array(length)) {
    if (expr->kind == AST_ARRAY_LITERAL) {
      if (expr->struct_literal.count != shape_array_count(length))
        return sem_fail(sem, "pointer array initializer requires matching length");
      for (int i = 0; i < expr->struct_literal.count; i++)
        if (!sem_check_pointer(sem, expr->struct_literal.values[i], type, name, ARRAY_RAW_POINTER)) return FALSE;
      return TRUE;
    }
    if (expr->kind == AST_IDENT || expr->kind == AST_FIELD || expr->kind == AST_INDEX) {
      enum TypeKind actual; const char* actual_name; i64 shape;
      if (!sem_resolve_access(sem, expr, &actual, &actual_name, &shape, TRUE)) return FALSE;
      if (shape > 0 && shape_is_pointer_array(shape)) {
        if (shape != length || !sem_same_element(type, name, actual, actual_name))
          return sem_fail(sem, "pointer array copy requires matching element types and lengths");
        return TRUE;
      }
    }
    return sem_check_pointer(sem, expr, type, name, ARRAY_RAW_POINTER);
  }
  sem_lower_scalar_constant(sem, expr);
  sem_lower_constant(sem, expr);
  sem_lower_target(sem, expr);
  if (expr->kind == AST_COMPTIME && expr->comptime.operand->kind == AST_CALL) {
    struct Ast* call = expr->comptime.operand;
    if (!sem_check_call(sem, call)) return FALSE;
    if (call->call.signature->function.return_shape > 0)
      return sem_fold_aggregate(sem, expr, type, name, length);
  }
  if (expr->kind == AST_IDENT) {
    struct SemanticLocal* local = sem_find_local(sem, expr->name);
    if (local && local->immutable && local->array_length > 0) {
      if (local->array_length != length) return sem_fail(sem, "array copy requires matching known lengths");
      if (!sem_same_element(type, name, local->type, local->struct_name)) return sem_fail(sem, "incompatible array element types");
      struct SourceSpan span = expr->span;
      *expr = *local->const_value; expr->span = span;
    }
  }
  if (expr->kind == AST_ARRAY_LITERAL || (shape_is_multi_array(length) && expr->kind == AST_STRUCT_LITERAL && !expr->struct_literal.nominal_name && !type_is_vector(expr->struct_literal.vector_type))) {
    expr->kind = AST_ARRAY_LITERAL;
    if (expr->struct_literal.count != shape_array_count(length)) return sem_fail(sem, "array copy requires matching known lengths");
    for (int i = 0; i < expr->struct_literal.count; i++) {
      struct Ast* item = expr->struct_literal.values[i];
      if (shape_is_multi_array(length)) {
        if (item->kind == AST_STRUCT_LITERAL && !item->struct_literal.nominal_name && !type_is_vector(item->struct_literal.vector_type)) item->kind = AST_ARRAY_LITERAL;
        if (!sem_check_array_value(sem, item, type, name, shape_deref(length))) return FALSE;
      } else if (!(type == TYPE_STRUCT ? sem_check_struct_expr(sem, item, name)
                                      : sem_check_expr(sem, item, type))) return FALSE;
    }
    return TRUE;
  }
  if (expr->kind == AST_CALL) {
    if (!sem_check_call(sem, expr)) return FALSE;
    struct Ast* fn = expr->call.signature;
    if (fn->function.return_shape > 0) {
      const char* actual = NULL;
      if (fn->function.return_type == TYPE_STRUCT) {
        struct StructDef* def = sem_resolve_struct(sem, fn->function.return_struct_name, fn->function.return_struct_tagged);
        if (!def) return FALSE;
        actual = def->name;
      }
      if (fn->function.return_shape != length) return sem_fail(sem, "array copy requires matching known lengths");
      if (!sem_same_element(type, name, fn->function.return_type, actual)) return sem_fail(sem, "incompatible array element types");
      return TRUE;
    }
  }
  if (expr->kind == AST_IDENT) {
    struct SemanticLocal* source = sem_find_local(sem, expr->name);
    if (source && source->array_length) {
      if (source->array_length != length)
        return sem_fail(sem, "array copy requires matching known lengths");
      if (!sem_same_element(type, name, source->type, source->struct_name))
        return sem_fail(sem, "incompatible array element types");
      return TRUE;
    }
  }
  if (expr->kind == AST_FIELD || expr->kind == AST_INDEX) {
    enum TypeKind actual; const char* actual_name; i64 shape;
    if (!sem_resolve_access(sem, expr, &actual, &actual_name, &shape, TRUE)) return FALSE;
    if (shape) {
      if (shape != length) return sem_fail(sem, "array copy requires matching known lengths");
      if (!sem_same_element(type, name, actual, actual_name))
        return sem_fail(sem, "incompatible array element types");
      return TRUE;
    }
  }
  return type == TYPE_STRUCT ? sem_check_struct_expr(sem, expr, name)
                             : sem_check_expr(sem, expr, type);
}

internal b8 sem_matrix_argument(struct Semantic* sem, struct Ast* arg,
    enum TypeKind* type, const char** name);

// Temporary aggregate paths may be copied or read, but never borrowed.
internal b8 sem_temporary_aggregate_path(struct Ast* expr) {
  if (expr->kind == AST_FIELD)
    return expr->field.aggregate_source || sem_temporary_aggregate_path(expr->field.base);
  if (expr->kind == AST_INDEX) return sem_temporary_aggregate_path(expr->index.base);
  return FALSE;
}

// Resolve the type of a place or read-only selection, retaining nominal identity.
internal b8 sem_resolve_access_impl(struct Semantic* sem, struct Ast* expr,
    enum TypeKind* type, const char** struct_name, i64* array_length, b8 read,
    struct Ast* setter_stmt, b8* setter_handled) {
  sem->active_span = expr->span;
  *struct_name = NULL;
  *array_length = 0;
  sem_lower_implicit_field(sem, expr);
  if (expr->kind == AST_IDENT) {
    struct SemanticLocal* local = sem_find_local(sem, expr->name);
    if (!local) return sem_fail(sem, "unknown identifier: %s", expr->name);
    *type = local->type;
    *struct_name = local->struct_name;
    *array_length = local->array_length;
    return TRUE;
  }
  if (expr->kind == AST_INDEX) {
    expr->index.value_source = TYPE_INVALID;
    expr->index.matrix_source = NULL;
    expr->index.soa_source = NULL;
    enum TypeKind base_type;
    const char* base_struct;
    i64 length;
    struct Ast* base = expr->index.base;
    b8 value = FALSE;
    // The wrapper is an automatic named local. Resolve an indexed logical
    // field directly, without exposing a fictitious contiguous array value.
    struct StructDef* wrapper = NULL;
    if (base->kind == AST_FIELD && base->field.base->kind == AST_IDENT &&
        (base->field.aosoa_column || strcmp(base->field.field, "blocks") != 0)) {
      struct SemanticLocal* local = sem_find_local(sem, base->field.base->name);
      if (local && local->type == TYPE_STRUCT && !local->array_length)
        wrapper = sem_find_struct(sem, local->struct_name);
    }
    // Component-split logical selection is owner.field.component[index].
    // Physical blocks are still resolved by ordinary aggregate indexing.
    struct Ast* member = base;
    if (!wrapper && base->kind == AST_FIELD && base->field.base->kind == AST_FIELD &&
        base->field.base->field.base->kind == AST_IDENT &&
        (strcmp(base->field.base->field.field, "blocks") != 0 ||
         base->field.aosoa_column)) {
      struct Ast* candidate = base->field.base;
      struct SemanticLocal* local = sem_find_local(sem, candidate->field.base->name);
      struct StructDef* def = local && local->type == TYPE_STRUCT && !local->array_length
        ? sem_find_struct(sem, local->struct_name) : NULL;
      if (struct_is_component_aosoa(def)) {
        wrapper = def;
        member = candidate;
      }
    }
    // Nested logical paths are resolved against private physical groups, not
    // ordinary record values. Do not intercept explicit physical blocks.
    struct Ast* path[AOSOA_COLUMN_PATH_MAX];
    unsigned path_count = ast_aosoa_column_path(base, path);
    struct Ast* root = ast_aosoa_column_owner(base);
    if (path_count && root->kind == AST_IDENT &&
        (strcmp(path[path_count - 1]->field.field, "blocks") != 0 ||
         path[path_count - 1]->field.aosoa_column || base->field.aosoa_column)) {
      struct SemanticLocal* local = sem_find_local(sem, root->name);
      struct StructDef* def = local && local->type == TYPE_STRUCT && !local->array_length
        ? sem_find_struct(sem, local->struct_name) : NULL;
      if (struct_is_recursive_aosoa(def)) wrapper = def;
    }
    // Locate an embedded view boundary in an otherwise ordinary member chain.
    // Inspect nominal fields before resolving the prefix, so virtual columns
    // are never mistaken for actual members of the descriptor.
    if (path_count && (root->kind == AST_IDENT || root->kind == AST_FIELD || root->kind == AST_INDEX)) {
      struct StructDef* def = NULL;
      if (root->kind == AST_IDENT) {
        struct SemanticLocal* local = sem_find_local(sem, root->name);
        if (local && local->type == TYPE_STRUCT && !local->array_length)
          def = sem_find_struct(sem, local->struct_name);
      } else {
        enum TypeKind rt; const char* rn; i64 rs;
        if (!sem_resolve_access(sem, root, &rt, &rn, &rs, read)) return FALSE;
        if (rt == TYPE_STRUCT && !rs) def = sem_find_struct(sem, rn);
      }
      for (unsigned n = path_count; n > 0 && def && !struct_is_any_view(def) &&
           !struct_is_split_layout(def) && !struct_is_native_matrix(def); n--) {
        struct Ast* step = path[n - 1];
        struct StructField* field = sem_find_field(def, step->field.field);
        if (!field || field->type != TYPE_STRUCT || field->is_pointer || field->array_length) break;
        def = field->struct_tagged ? sem_find_struct(sem, field->struct_name)
                                   : sem_find_struct_alias(sem, field->struct_name);
        if (struct_is_any_view(def)) {
          enum TypeKind rt; const char* rn; i64 rs;
          if (!sem_resolve_access(sem, step, &rt, &rn, &rs, FALSE)) return FALSE;
          root = step;
          path_count = n - 1;
          wrapper = NULL;
          break;
        }
      }
      if ((path_count == 1 && struct_is_split_view(def)) ||
          (path_count && struct_is_component_view(def) &&
           (strcmp(path[path_count - 1]->field.field, "blocks") != 0 ||
            path[path_count - 1]->field.aosoa_column || base->field.aosoa_column))) wrapper = def;
    }
    if (struct_is_aosoa_view(wrapper) && path_count == 1 &&
        !base->field.aosoa_column && strcmp(base->field.field, "blocks") == 0) {
      if (expr->index.explicit_deref || expr->index.arrow_deref)
        return sem_fail(sem, "AoSoA view physical blocks require an index");
      base->field.ordinal = 0;
      base->field.value_source = TYPE_INVALID;
      base->field.split_vector = TYPE_INVALID;
      base_type = TYPE_STRUCT;
      base_struct = wrapper->view_block_tag;
      length = ARRAY_UNSIZED;
    } else if (struct_is_split_view(wrapper)) {
      if (struct_is_component_view(wrapper)) {
        b8 recursive = struct_is_recursive_component_view(wrapper);
        // The physical path resolver and runtime address calculation already
        // walk arbitrary nested groups. Recognize vector component groups
        // by their nominal generated tag, not by the number of struct fields.
        if (!path_count || (!recursive && path_count > 2) ||
            expr->index.explicit_deref || expr->index.arrow_deref)
          return sem_fail(sem, "component view requires an indexed scalar, vector or component");
        struct StructDef* group = sem_find_struct(sem, wrapper->view_block_tag);
        struct StructField* leaf = NULL;
        for (unsigned n = path_count; n > 0; n--) {
          struct Ast* step = path[n - 1];
          leaf = group ? sem_find_field(group, step->field.field) : NULL;
          if (!leaf) return sem_fail(sem, "unknown component view field: %s", step->field.field);
          step->field.ordinal = (unsigned)(leaf - group->fields) + 1;
          step->field.value_source = TYPE_INVALID;
          step->field.split_vector = TYPE_INVALID;
          step->field.aosoa_column = FALSE;
          group = leaf->type == TYPE_STRUCT && !leaf->array_length
            ? sem_find_struct(sem, leaf->struct_name) : NULL;
        }
        if (leaf && leaf->type == TYPE_STRUCT && !leaf->array_length && group &&
            strncmp(group->name, "$aocfield_", 10) == 0 &&
            group->field_count >= 2 && group->field_count <= 4) {
          base->field.split_vector = type_vector(group->fields[0].type,
            (unsigned)group->field_count);
        } else if (leaf && leaf->type == TYPE_STRUCT && recursive_group_record_tag(group)) {
          expr->index.soa_source = wrapper->name;
        } else if (!leaf || leaf->type == TYPE_STRUCT || leaf->array_length <= 0) {
          return sem_fail(sem, "component view logical indexing requires a scalar, vector or record");
        }
        base->field.aosoa_column = TRUE;
        // Preserve record-field disambiguation through repeated resolution.
        if (strcmp(path[path_count - 1]->field.field, "blocks") == 0)
          path[path_count - 1]->field.aosoa_column = TRUE;
        base_type = base->field.split_vector ? base->field.split_vector : leaf->type;
        base_struct = expr->index.soa_source ? recursive_group_record_tag(group) : NULL;
        length = ARRAY_UNSIZED;
      } else {
        if (path_count != 1 || expr->index.explicit_deref || expr->index.arrow_deref)
          return sem_fail(sem, "split view field requires a logical index");
        struct StructDef* record = sem_find_struct(sem, split_view_record_tag(wrapper));
        struct StructField* field = record ? sem_find_field(record, base->field.field) : NULL;
        if (!field) return sem_fail(sem, "unknown split view field: %s", base->field.field);
        base->field.ordinal = (unsigned)(field - record->fields) + 1;
        base->field.aosoa_column = TRUE;
        base->field.value_source = TYPE_INVALID;
        base->field.split_vector = TYPE_INVALID;
        base_type = field->type;
        base_struct = NULL;
        length = ARRAY_UNSIZED;
      }
    } else if (struct_is_recursive_aosoa(wrapper)) {
      if (!path_count || expr->index.explicit_deref || expr->index.arrow_deref)
        return sem_fail(sem, "recursive AoSoA logical column requires an index");
      struct StructDef* group = sem_find_struct(sem, wrapper->fields[0].struct_name);
      struct StructField* field = NULL;
      for (unsigned i = path_count; i > 0; i--) {
        struct Ast* step = path[i - 1];
        field = group ? sem_find_field(group, step->field.field) : NULL;
        if (!field) return sem_fail(sem, "unknown recursive AoSoA field: %s", step->field.field);
        step->field.ordinal = (unsigned)(field - group->fields) + 1;
        step->field.value_source = TYPE_INVALID;
        step->field.split_vector = TYPE_INVALID;
        step->field.aosoa_column = FALSE;
        group = field->type == TYPE_STRUCT && !field->array_length
          ? sem_find_struct(sem, field->struct_name) : NULL;
      }
      if (field && field->type == TYPE_STRUCT && !field->array_length && group &&
          strncmp(group->name, "$aocfield_", 10) == 0 &&
          group->field_count >= 2 && group->field_count <= 4) {
        base->field.split_vector = type_vector(group->fields[0].type,
          (unsigned)group->field_count);
      } else if (field && field->type == TYPE_STRUCT && recursive_group_record_tag(group)) {
        expr->index.soa_source = wrapper->name;
      } else if (!field || field->type == TYPE_STRUCT || field->array_length <= 0) {
        return sem_fail(sem, "recursive AoSoA logical indexing requires a scalar, vector or record");
      }
      base->field.aosoa_column = TRUE;
      // Keep the root disambiguation through subsequent semantic passes.
      if (strcmp(path[path_count - 1]->field.field, "blocks") == 0)
        path[path_count - 1]->field.aosoa_column = TRUE;
      base_type = base->field.split_vector ? base->field.split_vector : field->type;
      base_struct = expr->index.soa_source ? recursive_group_record_tag(group) : NULL;
      length = wrapper->aosoa_count;
    } else if (struct_is_native_aosoa(wrapper) || struct_is_component_aosoa(wrapper)) {
      if (expr->index.explicit_deref || expr->index.arrow_deref)
        return sem_fail(sem, "AoSoA logical column requires an index, not dereference");
      struct StructDef* block = sem_find_struct(sem, wrapper->fields[0].struct_name);
      struct StructField* field = block ? sem_find_field(block, member->field.field) : NULL;
      if (!field) return sem_fail(sem, "unknown AoSoA field: %s", member->field.field);
      member->field.ordinal = (unsigned)(field - block->fields) + 1;
      member->field.value_source = TYPE_INVALID;
      member->field.split_vector = TYPE_INVALID;
      base->field.split_vector = TYPE_INVALID;
      if (member != base) {
        struct StructDef* components = field->type == TYPE_STRUCT
          ? sem_find_struct(sem, field->struct_name) : NULL;
        struct StructField* component = components ? sem_find_field(components, base->field.field) : NULL;
        if (!component) return sem_fail(sem, "unknown AoSoA vector component: %s", base->field.field);
        base->field.ordinal = (unsigned)(component - components->fields) + 1;
        member->field.aosoa_column = FALSE;
        field = component;
      } else if (field->type == TYPE_STRUCT) {
        struct StructDef* components = sem_find_struct(sem, field->struct_name);
        if (!struct_is_component_aosoa(wrapper) || !components ||
            components->field_count < 2 || components->field_count > 4)
          return sem_fail(sem, "invalid component AoSoA vector column");
        base->field.split_vector = type_vector(components->fields[0].type,
          (unsigned)components->field_count);
      }
      base->field.aosoa_column = TRUE;
      base->field.value_source = TYPE_INVALID;
      base_type = base->field.split_vector ? base->field.split_vector : field->type;
      base_struct = NULL;
      length = wrapper->aosoa_count;
    } else if (base->kind == AST_IDENT || base->kind == AST_FIELD || base->kind == AST_INDEX) {
      if (!sem_resolve_access(sem, base, &base_type, &base_struct, &length, read)) return FALSE;
      value = base->kind == AST_CALL ||
        (base->kind == AST_FIELD && (base->field.value_source || base->field.ordinal == AST_FIELD_SWIZZLE_ORDINAL)) ||
        (base->kind == AST_INDEX && (base->index.value_source || base->index.matrix_source));
      // Dynamic indexing of a split vector is a value read, not an address.
      if (ast_is_split_vector(base)) value = TRUE;
      if (value && !read) return sem_fail(sem, "cannot index a vector value as a place");
    } else {
      b8 pointer = TRUE;
      if (read && !sem_pointer_candidate(sem, base, &pointer)) return FALSE;
      if (pointer || !read) {
        if (!sem_pointer_expr(sem, base, &base_type, &base_struct, &length)) return FALSE;
      } else {
        if (!sem_matrix_argument(sem, base, &base_type, &base_struct)) return FALSE;
        if (base_type == TYPE_STRUCT) {
          if (!base_struct || (!sem->has_custom_index && !struct_is_native_matrix(sem_find_struct(sem, base_struct))))
            return sem_fail(sem, "indexing a value requires a vector or native matrix");
          if (!sem_check_struct_expr(sem, base, base_struct)) return FALSE;
        } else if (!sem_check_expr(sem, base, base_type)) return FALSE;
        length = 0; value = TRUE;
      }
    }
    // Only a genuine bracket selection of an ordinary by-value record can
    // dispatch to a user operator. Native layouts and raw dereference stay built-in.
    if ((sem->has_custom_index || setter_stmt) && !length && base_type == TYPE_STRUCT && base_struct &&
        !expr->index.explicit_deref && !expr->index.arrow_deref) {
      if (setter_stmt) {
        if (!sem_lower_index_setter(sem, setter_stmt, base, base_struct, setter_handled)) return FALSE;
        if (*setter_handled) return TRUE;
      }
      struct StructDef* def = sem_find_struct(sem, base_struct);
      if (def && def->index_field) {
        // Forward to the actual inline array place. Existing array machinery
        // handles layout, addressability, constant evaluation and bounds.
        struct Ast* field = sem_alloc(sem, sizeof(*field));
        if (!field) return sem_fail(sem, "out of memory lowering @index field");
        memset(field, 0, sizeof(*field));
        field->kind = AST_FIELD;
        field->span = base->span;
        field->field.base = base;
        field->field.field = def->fields[def->index_field - 1].name;
        expr->index.base = field;
        return sem_resolve_access(sem, expr, type, struct_name, array_length, read);
      }
      b8 handled;
      if (!sem_lower_custom_index(sem, expr, base_struct, read, &handled, type, struct_name)) return FALSE;
      if (handled) return TRUE;
    }
    if (value && (expr->index.explicit_deref || expr->index.arrow_deref))
      return sem_fail(sem, "cannot dereference a temporary vector or matrix value");
    if (value) {
      if (length) return sem_fail(sem, "indexing a value requires a vector or native matrix");
      if (type_is_vector(base_type)) expr->index.value_source = base_type;
      else if (base_type == TYPE_STRUCT && base_struct &&
          struct_is_native_matrix(sem_find_struct(sem, base_struct)))
        expr->index.matrix_source = base_struct;
      else return sem_fail(sem, "indexing a value requires a vector or native matrix");
    }
    if (expr->index.arrow_deref && length != ARRAY_RAW_POINTER)
      return sem_fail(sem, "arrow requires a raw struct pointer");
    if (!length && base_type == TYPE_STRUCT && base_struct && !expr->index.explicit_deref) {
      struct StructDef* def = sem_find_struct(sem, base_struct);
      if (struct_is_native_matrix(def)) {
        length = def->field_count;
        base_type = def->fields[0].type;
        base_struct = NULL;
      } else if (struct_is_split_view(def)) {
        // A runtime split record is a value, not a contiguous address.
        if (base->kind != AST_IDENT && !(base->kind == AST_FIELD && base->field.view_owner))
          return sem_fail(sem, "split view record indexing requires an addressable view");
        expr->index.soa_source = def->name;
        length = ARRAY_UNSIZED;
        base_struct = split_view_record_tag(def);
      } else if (struct_is_native_view(def)) {
        if (expr->index.arrow_deref) return sem_fail(sem, "view requires explicit indexing");
        base_type = def->fields[0].type;
        base_struct = def->fields[0].struct_name;
        // Runtime length lives in the descriptor; this shape is only used to
        // resolve the resulting element. Backend detects the nominal view.
        length = ARRAY_UNSIZED;
      } else if (struct_is_native_soa(def)) {
        if (!def->field_count) return sem_fail(sem, "cannot index an empty SoA record");
        expr->index.soa_source = def->name;
        length = def->fields[0].array_length;
        base_struct = soa_record_tag(def);
      } else if (struct_is_native_aosoa(def)) {
        expr->index.soa_source = def->name;
        length = def->aosoa_count;
        base_struct = aosoa_record_tag(def);
      } else if (struct_is_component_aosoa(def)) {
        expr->index.soa_source = def->name;
        length = def->aosoa_count;
        base_struct = component_aosoa_record_tag(def);
      }
    }
    if (!length && type_is_vector(base_type)) {
      length = (i64)type_vector_lanes(base_type);
      base_type = type_vector_element(base_type);
    }
    if (!length) return sem_fail(sem, "indexing requires an array or matrix");
    if (shape_is_multi_array(length) && expr->index.explicit_deref)
      return sem_fail(sem, "multidimensional arrays require explicit indices");
    if (base_type == TYPE_VOID && length == ARRAY_RAW_POINTER)
      return sem_fail(sem, "cannot dereference void pointer; cast it first");
    enum TypeKind index_type;
    if (!sem_infer_expr(sem, expr->index.offset, &index_type)) return FALSE;
    if (!type_is_integer(index_type))
      return sem_fail(sem, "array index must be an integer");
    if (!sem_check_expr(sem, expr->index.offset, index_type)) return FALSE;
    if (length > 0 && expr->index.offset->kind == AST_INT &&
        ((expr->index.offset->integer_negative && expr->index.offset->integer_magnitude != 0) ||
         expr->index.offset->integer_magnitude >= (u64)shape_array_count(length))) {
      sem->active_span = expr->index.offset->span;
      return sem_fail(sem, "array index out of bounds");
    }
    *type = base_type;
    *struct_name = base_struct;
    *array_length = shape_deref(length);
    return TRUE;
  }
  if (expr->kind == AST_FIELD) {
    expr->field.aosoa_column = FALSE;
    expr->field.split_vector = TYPE_INVALID;
    expr->field.value_source = TYPE_INVALID;
    expr->field.aggregate_source = NULL;
    if (expr->field.base->kind == AST_IDENT && sem_enum_name(sem, expr->field.base->name))
      return sem_fail(sem, "unknown enum member: %s.%s", expr->field.base->name, expr->field.field);
    enum TypeKind base_type;
    const char* base_struct;
    i64 length;
    struct Ast* base = expr->field.base;
    b8 value = FALSE;
    if (base->kind == AST_IDENT || base->kind == AST_FIELD || base->kind == AST_INDEX) {
      if (!sem_resolve_access(sem, base, &base_type, &base_struct, &length, read)) return FALSE;
      value = (base->kind == AST_FIELD && (base->field.value_source || base->field.ordinal == AST_FIELD_SWIZZLE_ORDINAL)) ||
        (base->kind == AST_INDEX && (base->index.value_source || base->index.matrix_source));
      if (base->kind == AST_CALL) {
        // A custom index is a value call, not an addressable array element.
        if (!read) return sem_fail(sem, "custom indexing result is not addressable");
        if (base_type == TYPE_STRUCT) {
          struct StructDef* def = sem_find_struct(sem, base_struct);
          if (!def || struct_is_any_view(def) || struct_is_split_layout(def))
            return sem_fail(sem, "temporary field access requires an ordinary aggregate value");
          expr->field.aggregate_source = base_struct;
        } else value = TRUE;
      }
      // A named lane of a split vector is an ordinary scalar place. Rewrite
      // owner.field[index].y (including rgba aliases) to owner.field.y[index].
      if (ast_is_split_vector(base)) {
        int lane = type_vector_component(base_type, expr->field.field);
        if (lane >= 0) {
          static const char* names[] = {"x", "y", "z", "w"};
          struct Ast* column = sem_alloc(sem, sizeof(*column));
          if (!column) return sem_fail(sem, "out of memory lowering split vector component");
          memset(column, 0, sizeof(*column));
          column->kind = AST_FIELD;
          column->span = expr->span;
          column->field.base = base->index.base;
          column->field.field = (char*)names[lane];
          column->field.aosoa_column = TRUE;
          struct Ast* offset = base->index.offset;
          struct SourceSpan span = expr->span;
          memset(expr, 0, sizeof(*expr));
          expr->kind = AST_INDEX;
          expr->span = span;
          expr->index.base = column;
          expr->index.offset = offset;
          return sem_resolve_access(sem, expr, type, struct_name, array_length, read);
        }
      }
      if (base->kind == AST_INDEX && base->index.soa_source) {
        struct Ast* column = sem_alloc(sem, sizeof(*column));
        if (!column) return sem_fail(sem, "out of memory lowering SoA field access");
        memset(column, 0, sizeof(*column));
        column->kind = AST_FIELD;
        column->span = expr->span;
        column->field.base = base->index.base;
        column->field.field = expr->field.field;
        // A record may itself have a field named blocks. Disambiguate it
        // from the wrapper's physical blocks member before resolving again.
        struct StructDef* layout = sem_find_struct(sem, base->index.soa_source);
        column->field.aosoa_column = struct_is_native_aosoa(layout) ||
          struct_is_component_aosoa(layout) || struct_is_aosoa_view(layout);
        struct Ast* offset = base->index.offset;
        struct SourceSpan span = expr->span;
        memset(expr, 0, sizeof(*expr));
        expr->kind = AST_INDEX;
        expr->span = span;
        expr->index.base = column;
        expr->index.offset = offset;
        return sem_resolve_access(sem, expr, type, struct_name, array_length, read);
      }
      if (value && !read) return sem_fail(sem, "cannot select a component of a vector value as a place");
    } else {
      if (!read) return sem_fail(sem, "expected assignable variable, array element, or struct field");
      if (!sem_matrix_argument(sem, base, &base_type, &base_struct)) return FALSE;
      length = 0;
      if (base_type == TYPE_STRUCT && base_struct) {
        struct StructDef* def = sem_find_struct(sem, base_struct);
        if (!def || struct_is_any_view(def) || struct_is_native_soa(def) ||
            struct_is_native_aosoa(def) || struct_is_component_aosoa(def))
          return sem_fail(sem, "temporary field access requires an ordinary aggregate value");
        if (!sem_check_struct_expr(sem, base, base_struct)) return FALSE;
        expr->field.aggregate_source = base_struct;
      } else {
        if (!sem_check_expr(sem, base, base_type)) return FALSE;
        value = TRUE;
      }
    }
    if (value && (length || !type_is_vector(base_type))) return sem_fail(sem, "component selection requires a vector value");
    if (!length && type_is_vector(base_type)) {
      int lane = type_vector_component(base_type, expr->field.field);
      if (lane >= 0) {
        expr->field.ordinal = 0;
        if (value) expr->field.value_source = base_type;
        *type = type_vector_element(base_type);
        return TRUE;
      }
      unsigned lanes[4];
      unsigned count = type_vector_swizzle(base_type, expr->field.field, lanes);
      if (!count) return sem_fail(sem, "invalid named vector component or swizzle: %s", expr->field.field);
      expr->field.ordinal = AST_FIELD_SWIZZLE_ORDINAL;
      if (read) expr->field.value_source = base_type;
      *type = type_vector(type_vector_element(base_type), count);
      return TRUE;
    }
    if (length || base_type != TYPE_STRUCT)
      return sem_fail(sem, "field access requires a struct");
    struct StructDef* def = sem_find_struct(sem, base_struct);
    struct StructField* field = NULL;
    if (def) {
      unsigned ordinal = expr->field.ordinal;
      if (ordinal && ordinal <= (unsigned)def->field_count &&
          sem_name_equal(def->fields[ordinal - 1].name, expr->field.field))
        field = &def->fields[ordinal - 1];
      else field = sem_find_field(def, expr->field.field);
    }
    if (!field && (struct_is_native_aosoa(def) || struct_is_component_aosoa(def))) {
      struct StructDef* block = sem_find_struct(sem, def->fields[0].struct_name);
      if (block && sem_find_field(block, expr->field.field))
        return sem_fail(sem, "AoSoA logical column requires an index; borrow a physical block field instead");
    }
    if (!field && struct_is_aosoa_view(def) && strcmp(expr->field.field, "blocks") == 0)
      return sem_fail(sem, "AoSoA view physical blocks require an index");
    if (!field) return sem_fail(sem, "unknown struct field: %s", expr->field.field);
    expr->field.ordinal = (unsigned)(field - def->fields) + 1;
    *type = field->type;
    *array_length = field->array_length ? field->array_length : shape_pointer(field->is_pointer);
    if (field->type == TYPE_STRUCT) {
      struct StructDef* nested = sem_resolve_struct(sem, field->struct_name, field->struct_tagged);
      if (!nested) return FALSE;
      *struct_name = nested->name;
      expr->field.view_owner = struct_is_any_view(nested) && !*array_length;
      if (expr->field.view_owner && sem_temporary_aggregate_path(expr))
        return sem_fail(sem, "embedded view access requires an addressable descriptor");
    }
    return TRUE;
  }
  return sem_fail(sem, "expected assignable variable, array element, or struct field");
}

internal b8 sem_resolve_access(struct Semantic* sem, struct Ast* expr,
    enum TypeKind* type, const char** struct_name, i64* array_length, b8 read) {
  return sem_resolve_access_impl(sem, expr, type, struct_name, array_length, read, NULL, NULL);
}

internal b8 sem_resolve_place(struct Semantic* sem, struct Ast* expr,
    enum TypeKind* type, const char** struct_name, i64* array_length) {
  return sem_resolve_access(sem, expr, type, struct_name, array_length, FALSE);
}

internal b8 sem_check_struct_fields(struct Semantic* sem,
    struct StructDef* def, struct Ast** values, int count) {
  if (struct_is_native_soa(def))
    return sem_fail(sem, "SoA has no record literal; initialize its columns instead");
  if (struct_is_component_aosoa(def) || strncmp(def->name, "$aocblock_", 10) == 0 ||
      strncmp(def->name, "$aocfield_", 10) == 0 ||
      strncmp(def->name, "$aocnested_", 11) == 0)
    return sem_fail(sem, "component AoSoA has no record literal; initialize its physical columns instead");
  if (def->is_union && count != 1)
    return sem_fail(sem, "union initializer must initialize exactly the first member: %s", def->name);
  if (!def->is_union && count != def->field_count)
    return sem_fail(sem, "struct initializer field count mismatch: %s", def->name);
  for (int i = 0; i < count; i++) {
    struct StructField* field = &def->fields[i];
    if (field->is_pointer) {
      struct StructDef* nested = field->type == TYPE_STRUCT
        ? sem_resolve_struct(sem, field->struct_name, field->struct_tagged) : NULL;
      if (field->type == TYPE_STRUCT && !nested) return FALSE;
      if (!sem_check_pointer(sem, values[i], field->type,
            nested ? nested->name : NULL, shape_pointer(field->is_pointer))) return FALSE;
    } else if (field->array_length > 0) {
      struct StructDef* nested = field->type == TYPE_STRUCT
        ? sem_resolve_struct(sem, field->struct_name, field->struct_tagged) : NULL;
      if (field->type == TYPE_STRUCT && !nested) return FALSE;
      // Braces in an array-field context denote an explicit element list.
      if (values[i]->kind == AST_STRUCT_LITERAL && !values[i]->struct_literal.nominal_name &&
          !type_is_vector(values[i]->struct_literal.vector_type)) values[i]->kind = AST_ARRAY_LITERAL;
      if (!sem_check_array_value(sem, values[i], field->type,
            nested ? nested->name : NULL, field->array_length)) return FALSE;
    } else if (field->type == TYPE_STRUCT) {
      struct StructDef* nested = sem_resolve_struct(sem,
        field->struct_name, field->struct_tagged);
      if (!nested || !sem_check_struct_expr(sem, values[i], nested->name)) return FALSE;
    } else if (!sem_check_expr(sem, values[i], field->type)) {
      return FALSE;
    }
  }
  return TRUE;
}

// Value containment cannot form a cycle without pointers.
internal b8 sem_check_struct_layout(struct Semantic* sem, struct StructDef* def) {
  if (def->layout_state == 2) return TRUE;
  if (def->layout_state == 1)
    return sem_fail(sem, "recursive struct value layout: %s", def->name);
  def->layout_state = 1;
  for (int i = 0; i < def->field_count; i++) {
    struct StructField* field = &def->fields[i];
    if (field->type != TYPE_STRUCT) continue;
    sem->active_span = field->span;
    struct StructDef* nested = sem_resolve_struct(sem,
      field->struct_name, field->struct_tagged);
    if (!nested) return FALSE;
    if (!field->is_pointer && !shape_is_pointer_array(field->array_length) && !sem_check_struct_layout(sem, nested)) return FALSE;
  }
  def->layout_state = 2;
  return TRUE;
}

// Native storage sizing; account for padding and pointer-sized text fields.
internal u64 sem_element_size(struct Semantic* sem, enum TypeKind type,
                              const char* name, u64* align) {
  if (type == TYPE_STRUCT) {
    struct StructDef* def = sem_find_struct(sem, name);
    u64 size = 0, max_align = def->explicit_alignment ? def->explicit_alignment : 1;
    for (int i = 0; i < def->field_count; i++) {
      struct StructField* field = &def->fields[i];
      struct StructDef* nested = field->type == TYPE_STRUCT
        ? sem_resolve_struct(sem, field->struct_name, field->struct_tagged) : NULL;
      u64 a;
      u64 n;
      if (field->is_pointer || shape_is_pointer_array(field->array_length)) n = a = sizeof(void*);
      else n = sem_element_size(sem, field->type, nested ? nested->name : NULL, &a);
      if (field->array_length > 0) {
        if (n > (u64)INT64_MAX / (u64)shape_array_total(field->array_length)) { *align = a; return INT64_MAX; }
        n *= (u64)shape_array_total(field->array_length);
      }
      if (field->explicit_alignment > a) a = field->explicit_alignment;
      if (size > (u64)INT64_MAX - a || n > (u64)INT64_MAX - size - a) { *align = max_align; return INT64_MAX; }
      if (def->is_union) { if (n > size) size = n; }
      else size = (size + a - 1) / a * a + n;
      if (a > max_align) max_align = a;
    }
    *align = max_align;
    if (size > (u64)INT64_MAX - (max_align - 1)) return INT64_MAX;
    return (size + max_align - 1) / max_align * max_align;
  }
  if (type_is_vector(type)) {
    u64 element_align;
    u64 bytes = sem_element_size(sem, type_vector_element(type), NULL, &element_align) * type_vector_lanes(type);
    // Native fixed-vector allocation size rounds up to ABI alignment.
    // For three lanes, conservatively account for four lanes in array/struct
    // overflow checks. Exact layout queries still use LLVM target data.
    if (type_vector_lanes(type) == 3) bytes += bytes / 3;
    *align = bytes;
    return bytes;
  }
  type = type_representation(type);
  u64 size = (type == TYPE_STR || type_is_callback(type)) ? sizeof(void*) : type == TYPE_R64 ? 8 :
    type == TYPE_R32 ? 4 : type_is_integer(type) ? (u64)type_width(type) / 8 : 1;
  *align = size;
  return size;
}

internal b8 sem_check_array_size(struct Semantic* sem, enum TypeKind type,
                                  const char* name, i64 length) {
  if (shape_is_array_pointer(length)) {
    if (type == TYPE_VOID) return sem_fail(sem, "void cannot be an array element");
    length = shape_deref(length);
  }
  if (length <= 0) return TRUE;
  u64 align = 1;
  u64 size = shape_is_pointer_array(length) ? sizeof(void*) : sem_element_size(sem, type, name, &align);
  if (!size) size = 1;
  if ((u64)shape_array_total(length) > (u64)PTRDIFF_MAX / size)
    return sem_fail(sem, "array object size exceeds native addressable range");
  return TRUE;
}

internal b8 sem_atomic_order(struct Semantic* sem, struct Ast* expr, enum MemoryOrder* order) {
  if (!sem_check_expr(sem, expr, TYPE_MEMORY_ORDER)) return FALSE;
  sem->active_span = expr->span;
  if (expr->kind != AST_COMPTIME_VALUE || expr->comptime.bits > ORDER_SEQ_CST)
    return sem_fail(sem, "atomic memory order must be a valid compile-time memory_order constant");
  *order = (enum MemoryOrder)expr->comptime.bits;
  return TRUE;
}

internal b8 sem_check_atomic(struct Semantic* sem, struct Ast* call, enum AtomicOp op) {
  int count = op == ATOMIC_FENCE ? 1 : op == ATOMIC_LOAD ? 2 : op == ATOMIC_COMPARE_EXCHANGE ? 5 : 3;
  if (call->call.arg_count != count)
    return sem_fail(sem, "wrong number of arguments to %s", call->call.callee);
  enum TypeKind type = TYPE_VOID;
  const char* name = NULL;
  i64 value_shape = ARRAY_SCALAR;
  if (op != ATOMIC_FENCE) {
    i64 shape;
    if (!sem_pointer_expr(sem, call->call.args[0], &type, &name, &shape)) return FALSE;
    if (shape_is_array_pointer(shape))
      return sem_fail(sem, "atomic operation requires a scalar or pointer slot, not an array");
    if (shape < ARRAY_RAW_POINTER) {
      value_shape = shape_deref(shape);
      if (op != ATOMIC_LOAD && op != ATOMIC_STORE && op != ATOMIC_EXCHANGE &&
          op != ATOMIC_COMPARE_EXCHANGE)
        return sem_fail(sem, "atomic arithmetic and bitwise operations require integer storage");
      if (op != ATOMIC_LOAD && !sem_check_pointer(sem, call->call.args[1], type, name, value_shape)) return FALSE;
      if (op == ATOMIC_COMPARE_EXCHANGE && !sem_check_pointer(sem, call->call.args[2], type, name, value_shape)) return FALSE;
    } else {
      if (shape != ARRAY_RAW_POINTER || !type_is_integer(type))
        return sem_fail(sem, "atomic operation requires a raw pointer to an integer scalar or pointer value");
      if (op != ATOMIC_LOAD && !sem_check_expr(sem, call->call.args[1], type)) return FALSE;
      if (op == ATOMIC_COMPARE_EXCHANGE && !sem_check_expr(sem, call->call.args[2], type)) return FALSE;
    }
  }
  enum MemoryOrder order, failure = ORDER_RELAXED;
  if (!sem_atomic_order(sem, call->call.args[count - (op == ATOMIC_COMPARE_EXCHANGE ? 2 : 1)], &order)) return FALSE;
  if (op == ATOMIC_COMPARE_EXCHANGE && !sem_atomic_order(sem, call->call.args[4], &failure)) return FALSE;
  sem->active_span = call->span;
  if (op == ATOMIC_LOAD && (order == ORDER_RELEASE || order == ORDER_ACQ_REL))
    return sem_fail(sem, "invalid atomic load memory order");
  if (op == ATOMIC_STORE && (order == ORDER_ACQUIRE || order == ORDER_ACQ_REL))
    return sem_fail(sem, "invalid atomic store memory order");
  if (op == ATOMIC_FENCE && order == ORDER_RELAXED)
    return sem_fail(sem, "invalid atomic fence memory order");
  if (op == ATOMIC_COMPARE_EXCHANGE &&
      (failure == ORDER_RELEASE || failure == ORDER_ACQ_REL ||
       (failure == ORDER_ACQUIRE && order != ORDER_ACQUIRE && order != ORDER_ACQ_REL && order != ORDER_SEQ_CST) ||
       (failure == ORDER_SEQ_CST && order != ORDER_SEQ_CST)))
    return sem_fail(sem, "invalid compare-exchange failure memory order");
  if (!call->call.signature) {
    call->call.signature = sem_alloc(sem, sizeof(struct Ast));
    if (!call->call.signature) return sem_fail(sem, "out of memory resolving atomic intrinsic");
    call->call.signature->kind = AST_FUNCTION;
  }
  call->call.signature->function.return_type = op == ATOMIC_STORE || op == ATOMIC_FENCE ? TYPE_VOID : type;
  call->call.signature->function.return_shape = op == ATOMIC_STORE || op == ATOMIC_FENCE ? ARRAY_SCALAR : value_shape;
  call->call.signature->function.return_struct_name = value_shape && type == TYPE_STRUCT && op != ATOMIC_STORE ? (char*)name : NULL;
  call->call.signature->function.return_struct_tagged = call->call.signature->function.return_struct_name
    ? (sem_find_struct(sem, name)->is_union ? AGGREGATE_UNION : AGGREGATE_STRUCT) : AGGREGATE_ALIAS;
  call->call.atomic_pointer = shape_is_pointer(value_shape);
  call->call.atomic_op = op;
  call->call.atomic_type = type;
  call->call.atomic_order = order;
  call->call.atomic_failure_order = failure;
  return TRUE;
}

internal b8 sem_check_vector_select(struct Semantic* sem, struct Ast* call) {
  if (call->call.arg_count != 3) return sem_fail(sem, "select expects three arguments");
  enum TypeKind mask, yes, no;
  if (!sem_infer_expr(sem, call->call.args[0], &mask) ||
      !sem_infer_expr(sem, call->call.args[1], &yes) ||
      !sem_infer_expr(sem, call->call.args[2], &no)) return FALSE;
  if (!type_is_mask(mask)) return sem_fail(sem, "select requires a mask as its first argument");
  if (!type_is_vector(yes) || yes != no)
    return sem_fail(sem, "select requires identical vector or mask value types");
  if (type_vector_lanes(mask) != type_vector_lanes(yes))
    return sem_fail(sem, "select requires matching mask and value lane counts");
  if (!sem_check_expr(sem, call->call.args[0], mask) ||
      !sem_check_expr(sem, call->call.args[1], yes) ||
      !sem_check_expr(sem, call->call.args[2], no)) return FALSE;
  if (!call->call.signature) {
    call->call.signature = sem_alloc(sem, sizeof(struct Ast));
    if (!call->call.signature) return sem_fail(sem, "out of memory resolving select intrinsic");
    call->call.signature->kind = AST_FUNCTION;
  }
  call->call.signature->function.return_type = yes;
  call->call.signature->function.nodiscard = TRUE;
  call->call.vector_select = TRUE;
  return TRUE;
}

internal b8 sem_check_vector_compaction(struct Semantic* sem, struct Ast* call) {
  if (call->call.arg_count != 2)
    return sem_fail(sem, "%s expects a vector and a mask", call->call.callee);
  enum TypeKind vector, mask;
  if (!sem_infer_expr(sem, call->call.args[0], &vector) ||
      !sem_infer_expr(sem, call->call.args[1], &mask)) return FALSE;
  if (!type_is_vector(vector) || type_is_mask(vector) ||
      !type_is_mask(mask) || type_vector_lanes(vector) != type_vector_lanes(mask))
    return sem_fail(sem, "%s requires a numeric vector and matching mask", call->call.callee);
  if (!sem_check_expr(sem, call->call.args[0], vector) ||
      !sem_check_expr(sem, call->call.args[1], mask)) return FALSE;
  if (!call->call.signature) {
    call->call.signature = sem_alloc(sem, sizeof(struct Ast));
    if (!call->call.signature) return sem_fail(sem, "out of memory resolving vector compaction");
    call->call.signature->kind = AST_FUNCTION;
  }
  call->call.signature->function.return_type = vector;
  call->call.signature->function.nodiscard = TRUE;
  call->call.vector_compaction = strcmp(call->call.callee, "vector_compress") == 0 ? 1 : 2;
  return TRUE;
}

internal b8 sem_check_vector_shuffle(struct Semantic* sem, struct Ast* call);

internal b8 vector_memory_op(const char* name) {
  if (!name) return FALSE;
  return strcmp(name, "vector_load_aligned") == 0 ||
         strcmp(name, "vector_load_unaligned") == 0 ||
         strcmp(name, "vector_store_aligned") == 0 ||
         strcmp(name, "vector_store_unaligned") == 0 ||
         strcmp(name, "vector_load_masked") == 0 ||
         strcmp(name, "vector_store_masked") == 0 ||
         strcmp(name, "vector_compress_store") == 0 ||
         strcmp(name, "vector_expand_load") == 0 ||
         strcmp(name, "vector_gather") == 0 ||
         strcmp(name, "vector_scatter") == 0 ||
         strcmp(name, "vector_gather_masked") == 0 ||
         strcmp(name, "vector_scatter_masked") == 0;
}

internal b8 sem_check_vector_memory(struct Semantic* sem, struct Ast* call);

internal enum VectorReduction vector_reduction_op(const char* name) {
  if (!name) return VECTOR_REDUCE_NONE;
  if (strcmp(name, "reduce_add") == 0) return VECTOR_REDUCE_ADD;
  if (strcmp(name, "reduce_min") == 0) return VECTOR_REDUCE_MIN;
  if (strcmp(name, "reduce_max") == 0) return VECTOR_REDUCE_MAX;
  if (strcmp(name, "any") == 0) return VECTOR_REDUCE_ANY;
  if (strcmp(name, "all") == 0) return VECTOR_REDUCE_ALL;
  if (strcmp(name, "dot") == 0) return VECTOR_REDUCE_DOT;
  if (strcmp(name, "length_squared") == 0) return VECTOR_LENGTH_SQUARED;
  if (strcmp(name, "length") == 0) return VECTOR_LENGTH;
  if (strcmp(name, "distance") == 0) return VECTOR_DISTANCE;
  if (strcmp(name, "normalize") == 0) return VECTOR_NORMALIZE;
  if (strcmp(name, "cross") == 0) return VECTOR_CROSS;
  if (strcmp(name, "reflect") == 0) return VECTOR_REFLECT;
  if (strcmp(name, "refract") == 0) return VECTOR_REFRACT;
  if (strcmp(name, "lerp") == 0) return VECTOR_LERP;
  return VECTOR_REDUCE_NONE;
}

internal b8 sem_check_vector_reduction(struct Semantic* sem, struct Ast* call, enum VectorReduction op) {
  int count = (op == VECTOR_REFRACT || op == VECTOR_LERP) ? 3 :
    (op == VECTOR_REDUCE_DOT || op == VECTOR_DISTANCE || op == VECTOR_CROSS || op == VECTOR_REFLECT) ? 2 : 1;
  if (call->call.arg_count != count)
    return sem_fail(sem, "%s requires %d argument(s)", call->call.callee, count);
  enum TypeKind source;
  if (!sem_infer_expr(sem, call->call.args[0], &source)) return FALSE;
  b8 mask = op == VECTOR_REDUCE_ANY || op == VECTOR_REDUCE_ALL;
  if (mask ? !type_is_mask(source) : (!type_is_vector(source) || type_is_mask(source)))
    return sem_fail(sem, mask ? "mask reduction requires a mask" : "numeric reduction requires a numeric vector");
  if (op >= VECTOR_LENGTH_SQUARED && !type_is_float(type_vector_element(source)))
    return sem_fail(sem, "geometric intrinsic requires floating-point vectors");
  if (op == VECTOR_CROSS && type_vector_lanes(source) != 3)
    return sem_fail(sem, "cross requires three-lane floating-point vectors");
  if (count >= 2) {
    enum TypeKind second;
    if (!sem_infer_expr(sem, call->call.args[1], &second)) return FALSE;
    if (source != second) return sem_fail(sem, "%s requires identical numeric vector types", call->call.callee);
  }
  for (int i = 0; i < count && i < 2; i++)
    if (!sem_check_expr(sem, call->call.args[i], source)) return FALSE;
  if (count == 3) {
    struct Ast* arg = call->call.args[2];
    enum TypeKind factor;
    if (!sem_infer_expr(sem, arg, &factor)) return FALSE;
    if (op == VECTOR_LERP && factor == source) {
      if (!sem_check_expr(sem, arg, source)) return FALSE;
    } else {
      if (!type_is_numeric(factor))
        return sem_fail(sem, "%s requires a numeric scalar factor%s", call->call.callee,
                        op == VECTOR_LERP ? " or a matching vector" : "");
      if (!sem_check_expr(sem, arg, type_vector_element(source))) return FALSE;
    }
  }
  if (!call->call.signature) {
    call->call.signature = sem_alloc(sem, sizeof(struct Ast));
    if (!call->call.signature) return sem_fail(sem, "out of memory resolving vector reduction");
    call->call.signature->kind = AST_FUNCTION;
  }
  call->call.signature->function.return_type = (op >= VECTOR_NORMALIZE)
    ? source : type_vector_element(source);
  call->call.signature->function.nodiscard = TRUE;
  call->call.vector_reduction = op;
  return TRUE;
}

// The runtime calls the C math ABI. Internal language functions may shadow
// intrinsic names, but exporting a definition with one of these native
// symbols could interpose on runtime calls from unrelated source units.
internal b8 real_math_native_symbol(const char* name) {
  static const char* const symbols[] = {
    "sin", "sinf", "cos", "cosf", "tan", "tanf", "asin", "asinf", "acos", "acosf", "atan", "atanf",
    "atan2", "atan2f", "exp", "expf", "exp2", "exp2f", "log", "logf", "log2", "log2f", "pow", "powf"
  };
  for (unsigned i = 0; i < sizeof(symbols)/sizeof(symbols[0]); i++)
    if (strcmp(name, symbols[i]) == 0) return TRUE;
  return FALSE;
}

internal enum MathIntrinsic math_intrinsic_op(const char* name) {
  if (strcmp(name, "sqrt") == 0) return MATH_SQRT;
  if (strcmp(name, "abs") == 0) return MATH_ABS;
  if (strcmp(name, "floor") == 0) return MATH_FLOOR;
  if (strcmp(name, "ceil") == 0) return MATH_CEIL;
  if (strcmp(name, "trunc") == 0) return MATH_TRUNC;
  if (strcmp(name, "round") == 0) return MATH_ROUND;
  if (strcmp(name, "reciprocal_approx") == 0) return MATH_RECIPROCAL_APPROX;
  if (strcmp(name, "rsqrt_approx") == 0) return MATH_RSQRT_APPROX;
  if (strcmp(name, "saturating_add") == 0) return MATH_SATURATING_ADD;
  if (strcmp(name, "saturating_sub") == 0) return MATH_SATURATING_SUB;
  if (strcmp(name, "rotate_left") == 0) return MATH_ROTATE_LEFT;
  if (strcmp(name, "rotate_right") == 0) return MATH_ROTATE_RIGHT;
  if (strcmp(name, "popcount") == 0) return MATH_POPCOUNT;
  if (strcmp(name, "count_leading_zeros") == 0) return MATH_CLZ;
  if (strcmp(name, "count_trailing_zeros") == 0) return MATH_CTZ;
  if (strcmp(name, "reverse_bits") == 0) return MATH_BITREVERSE;
  if (strcmp(name, "byte_swap") == 0) return MATH_BSWAP;
  if (strcmp(name, "min") == 0) return MATH_MIN;
  if (strcmp(name, "max") == 0) return MATH_MAX;
  if (strcmp(name, "clamp") == 0) return MATH_CLAMP;
  if (strcmp(name, "saturate") == 0) return MATH_SATURATE;
  if (strcmp(name, "sin") == 0) return MATH_SIN;
  if (strcmp(name, "cos") == 0) return MATH_COS;
  if (strcmp(name, "tan") == 0) return MATH_TAN;
  if (strcmp(name, "asin") == 0) return MATH_ASIN;
  if (strcmp(name, "acos") == 0) return MATH_ACOS;
  if (strcmp(name, "atan") == 0) return MATH_ATAN;
  if (strcmp(name, "radians") == 0) return MATH_RADIANS;
  if (strcmp(name, "degrees") == 0) return MATH_DEGREES;
  if (strcmp(name, "exp") == 0) return MATH_EXP;
  if (strcmp(name, "exp2") == 0) return MATH_EXP2;
  if (strcmp(name, "log") == 0) return MATH_LOG;
  if (strcmp(name, "log2") == 0) return MATH_LOG2;
  if (strcmp(name, "atan2") == 0) return MATH_ATAN2;
  if (strcmp(name, "pow") == 0) return MATH_POW;
  return MATH_NONE;
}

internal b8 sem_check_saturating(struct Semantic* sem, struct Ast* call, enum MathIntrinsic op) {
  if (call->call.arg_count != 2) return sem_fail(sem, "saturating arithmetic requires 2 arguments");
  enum TypeKind types[2];
  for (int i = 0; i < 2; i++) {
    if (!sem_infer_expr(sem, call->call.args[i], &types[i])) return FALSE;
    enum TypeKind element = type_is_vector(types[i]) ? type_vector_element(types[i]) : types[i];
    if (!type_is_integer(element))
      return sem_fail(sem, "saturating arithmetic requires integer scalars or vectors");
  }
  enum TypeKind type = types[0];
  // A scalar integer literal may adopt the other scalar operand's type.
  if (type_is_integer(types[1]) && call->call.args[0]->kind == AST_INT &&
      call->call.args[1]->kind != AST_INT) type = types[1];
  for (int i = 0; i < 2; i++) {
    if (types[i] != type && !(type_is_integer(type) && call->call.args[i]->kind == AST_INT))
      return sem_fail(sem, "saturating arithmetic requires identical integer operand types");
    if (!sem_check_expr(sem, call->call.args[i], type)) return FALSE;
  }
  if (!call->call.signature) {
    call->call.signature = sem_alloc(sem, sizeof(struct Ast));
    if (!call->call.signature) return sem_fail(sem, "out of memory resolving saturating arithmetic");
    call->call.signature->kind = AST_FUNCTION;
  }
  call->call.signature->function.return_type = type;
  call->call.signature->function.nodiscard = TRUE;
  call->call.math_intrinsic = op;
  return TRUE;
}

internal b8 sem_check_rotate(struct Semantic* sem, struct Ast* call, enum MathIntrinsic op) {
  if (call->call.arg_count != 2) return sem_fail(sem, "rotation requires 2 arguments");
  enum TypeKind type, count;
  if (!sem_infer_expr(sem, call->call.args[0], &type) ||
      !sem_infer_expr(sem, call->call.args[1], &count)) return FALSE;
  enum TypeKind element = type_is_vector(type) ? type_vector_element(type) : type;
  enum TypeKind count_element = type_is_vector(count) ? type_vector_element(count) : count;
  if (!type_is_integer(element) || !type_is_integer(count_element))
    return sem_fail(sem, "rotation requires integer values and counts");
  if (type_is_vector(count) && (!type_is_vector(type) ||
      type_vector_lanes(type) != type_vector_lanes(count)))
    return sem_fail(sem, "rotation counts require matching lane counts");
  if (!sem_check_expr(sem, call->call.args[0], type) ||
      !sem_check_expr(sem, call->call.args[1], count)) return FALSE;
  if (!call->call.signature) {
    call->call.signature = sem_alloc(sem, sizeof(struct Ast));
    if (!call->call.signature) return sem_fail(sem, "out of memory resolving rotation");
    call->call.signature->kind = AST_FUNCTION;
  }
  call->call.signature->function.return_type = type;
  call->call.signature->function.nodiscard = TRUE;
  call->call.math_intrinsic = op;
  return TRUE;
}

// A vector fixes the result shape and element precision. Otherwise typed
// scalar arguments agree, with literals adopting that type when they fit.
internal b8 sem_check_limits(struct Semantic* sem, struct Ast* call, enum MathIntrinsic op) {
  int count = op == MATH_CLAMP ? 3 : op == MATH_SATURATE ? 1 : 2;
  if (call->call.arg_count != count)
    return sem_fail(sem, "%s requires %d argument(s)", call->call.callee, count);
  enum TypeKind types[3], vector = TYPE_INVALID, scalar = TYPE_INVALID;
  for (int i = 0; i < count; i++) {
    struct Ast* arg = call->call.args[i];
    if (!sem_infer_expr(sem, arg, types+i)) return FALSE;
    if (type_is_vector(types[i]) && !type_is_mask(types[i])) {
      if (vector != TYPE_INVALID && vector != types[i])
        return sem_fail(sem, "%s requires identical SIMD vector types", call->call.callee);
      vector = types[i];
    } else if (!type_is_numeric(types[i])) {
      return sem_fail(sem, "%s requires numeric scalars or vectors", call->call.callee);
    }
  }
  if (vector == TYPE_INVALID) {
    for (int i = 0; i < count; i++) {
      struct Ast* arg = call->call.args[i];
      if (arg->kind == AST_INT || arg->kind == AST_FLOAT) continue;
      if (scalar != TYPE_INVALID && scalar != types[i])
        return sem_fail(sem, "%s requires identical typed scalar operands", call->call.callee);
      scalar = types[i];
    }
    if (scalar == TYPE_INVALID) {
      // All-literal calls default to f64 if any operand is decimal;
      // otherwise find the common integer range.
      for (int i = 0; i < count; i++)
        if (type_is_float(types[i])) scalar = TYPE_R64;
      if (scalar == TYPE_INVALID) {
        scalar = types[0];
        for (int i = 1; i < count; i++) {
          scalar = type_common(scalar, types[i]);
          if (scalar == TYPE_INVALID)
            return sem_fail(sem, "%s has no common integer operand type", call->call.callee);
        }
      }
    }
  } else scalar = type_vector_element(vector);
  for (int i = 0; i < count; i++)
    if (!sem_check_expr(sem, call->call.args[i], type_is_vector(types[i]) ? vector : scalar)) return FALSE;
  if (!call->call.signature) {
    call->call.signature = sem_alloc(sem, sizeof(struct Ast));
    if (!call->call.signature) return sem_fail(sem, "out of memory resolving numeric limits");
    call->call.signature->kind = AST_FUNCTION;
  }
  call->call.signature->function.return_type = vector == TYPE_INVALID ? scalar : vector;
  call->call.signature->function.nodiscard = TRUE;
  call->call.math_intrinsic = op;
  return TRUE;
}

// Binary real intrinsics accept matching vector shapes and scalar splats.
internal b8 sem_check_real_pair(struct Semantic* sem, struct Ast* call, enum MathIntrinsic op) {
  if (call->call.arg_count != 2) return sem_fail(sem, "%s requires 2 arguments", call->call.callee);
  enum TypeKind types[2], vector = TYPE_INVALID, scalar = TYPE_INVALID;
  for (int i = 0; i < 2; i++) {
    struct Ast* arg = call->call.args[i];
    if (!sem_infer_expr(sem, arg, types+i)) return FALSE;
    enum TypeKind e = type_is_vector(types[i]) ? type_vector_element(types[i]) : types[i];
    if (!type_is_float(e)) return sem_fail(sem, "%s requires floating-point operands", call->call.callee);
    if (type_is_vector(types[i])) {
      if (vector != TYPE_INVALID && vector != types[i])
        return sem_fail(sem, "%s requires identical SIMD vector types", call->call.callee);
      vector = types[i];
    }
  }
  if (vector == TYPE_INVALID) {
    for (int i = 0; i < 2; i++) {
      if (call->call.args[i]->kind == AST_FLOAT) continue;
      if (scalar != TYPE_INVALID && scalar != types[i])
        return sem_fail(sem, "%s requires identical typed scalar operands", call->call.callee);
      scalar = types[i];
    }
    if (scalar == TYPE_INVALID) scalar = TYPE_R64;
  } else scalar = type_vector_element(vector);
  for (int i = 0; i < 2; i++)
    if (!sem_check_expr(sem, call->call.args[i], type_is_vector(types[i]) ? vector : scalar)) return FALSE;
  if (!call->call.signature) {
    call->call.signature = sem_alloc(sem, sizeof(struct Ast));
    if (!call->call.signature) return sem_fail(sem, "out of memory resolving real intrinsic");
    call->call.signature->kind = AST_FUNCTION;
  }
  call->call.signature->function.return_type = vector == TYPE_INVALID ? scalar : vector;
  call->call.signature->function.nodiscard = TRUE;
  call->call.math_intrinsic = op;
  return TRUE;
}

internal b8 sem_check_math(struct Semantic* sem, struct Ast* call, enum MathIntrinsic op) {
  if (call->call.math_intrinsic) return TRUE;
  if (op >= MATH_MIN && op <= MATH_SATURATE) return sem_check_limits(sem, call, op);
  if (op == MATH_ATAN2 || op == MATH_POW) return sem_check_real_pair(sem, call, op);
  if (op == MATH_ROTATE_LEFT || op == MATH_ROTATE_RIGHT)
    return sem_check_rotate(sem, call, op);
  if (op == MATH_SATURATING_ADD || op == MATH_SATURATING_SUB)
    return sem_check_saturating(sem, call, op);
  if (call->call.arg_count != 1) return sem_fail(sem, "math intrinsic requires 1 argument");
  enum TypeKind type;
  if (!sem_infer_expr(sem, call->call.args[0], &type)) return FALSE;
  enum TypeKind element = type_is_vector(type) ? type_vector_element(type) : type;
  if (op == MATH_POPCOUNT || op == MATH_CLZ || op == MATH_CTZ ||
      op == MATH_BITREVERSE || op == MATH_BSWAP) {
    if (!type_is_integer(element)) return sem_fail(sem, "bit intrinsic requires integer scalars or vectors");
  } else if (op == MATH_RECIPROCAL_APPROX || op == MATH_RSQRT_APPROX) {
    if (element != TYPE_R32) return sem_fail(sem, "approximate math requires f32 scalars or vectors");
  } else if (!type_is_float(element) && !(op == MATH_ABS && type_is_integer(element))) {
    return sem_fail(sem, "math intrinsic requires floating-point scalars or vectors (abs also accepts integers)");
  }
  if (!sem_check_expr(sem, call->call.args[0], type)) return FALSE;
  if (!call->call.signature) {
    call->call.signature = sem_alloc(sem, sizeof(struct Ast));
    if (!call->call.signature) return sem_fail(sem, "out of memory resolving math intrinsic");
    call->call.signature->kind = AST_FUNCTION;
  }
  call->call.signature->function.return_type = type;
  call->call.signature->function.nodiscard = TRUE;
  call->call.math_intrinsic = op;
  return TRUE;
}

internal b8 sem_check_fma(struct Semantic* sem, struct Ast* call) {
  if (call->call.fused_multiply_add) return TRUE;
  if (call->call.arg_count != 3) return sem_fail(sem, "fma requires 3 arguments");
  enum TypeKind types[3], type = TYPE_INVALID;
  for (int i = 0; i < 3; i++) {
    if (!sem_infer_expr(sem, call->call.args[i], &types[i])) return FALSE;
    if (!type_is_float(types[i]) &&
        !(type_is_vector(types[i]) && type_is_float(type_vector_element(types[i]))))
      return sem_fail(sem, "fma requires floating-point scalars or vectors");
    // Decimal literals adopt the precision of typed scalar operands.
    if (call->call.args[i]->kind != AST_FLOAT) {
      if (type != TYPE_INVALID && type != types[i])
        return sem_fail(sem, "fma requires identical floating-point operand types");
      type = types[i];
    }
  }
  if (type == TYPE_INVALID) type = TYPE_R64;
  for (int i = 0; i < 3; i++) {
    if (types[i] != type && !(type_is_float(type) && call->call.args[i]->kind == AST_FLOAT))
      return sem_fail(sem, "fma requires identical floating-point operand types");
    if (!sem_check_expr(sem, call->call.args[i], type)) return FALSE;
  }
  if (!call->call.signature) {
    call->call.signature = sem_alloc(sem, sizeof(struct Ast));
    if (!call->call.signature) return sem_fail(sem, "out of memory resolving fma");
    call->call.signature->kind = AST_FUNCTION;
  }
  call->call.signature->function.return_type = type;
  call->call.signature->function.nodiscard = TRUE;
  call->call.fused_multiply_add = TRUE;
  return TRUE;
}

internal b8 sem_check_cpu_supports(struct Semantic* sem, struct Ast* call) {
  if (call->call.cpu_supports) return TRUE;
  if (call->call.arg_count != 1) return sem_fail(sem, "cpu_supports requires 1 argument");
  if (!sem_check_expr(sem, call->call.args[0], TYPE_CPU_FEATURE)) return FALSE;
  if (!call->call.signature) {
    call->call.signature = sem_alloc(sem, sizeof(struct Ast));
    if (!call->call.signature) return sem_fail(sem, "out of memory resolving CPU feature query");
    call->call.signature->kind = AST_FUNCTION;
  }
  call->call.signature->function.return_type = TYPE_BOOL;
  call->call.signature->function.nodiscard = TRUE;
  call->call.cpu_supports = TRUE;
  return TRUE;
}

internal b8 sem_cpu_boundary_safe(struct Ast* fn) {
  if (fn->function.return_shape > 0 || (!fn->function.return_shape &&
      (type_is_vector(fn->function.return_type) || fn->function.return_type == TYPE_STRUCT))) return FALSE;
  for (int i = 0; i < fn->function.parameter_count; i++) {
    struct Parameter* p = &fn->function.parameters[i];
    if (!p->array_length && (type_is_vector(p->type) || p->type == TYPE_STRUCT)) return FALSE;
  }
  return TRUE;
}

// Initially expose only scalar ABI classes with unambiguous native register
// widths and raw pointers. Aggregate/vector ABI rules differ across targets.
internal b8 sem_naked_abi_type(enum TypeKind type, i64 shape) {
  return shape_is_pointer(shape) || (!shape && (type_is_float(type) ||
    (type_is_integer(type) && type_width(type) >= 32)));
}
internal b8 sem_pointer_candidate(struct Semantic* sem, struct Ast* expr, b8* result);

// Register aliases share a group, so fixed inputs, outputs and clobbers
// cannot accidentally overlap. Stack/frame pointers are not exposed.
internal int asm_register(const char* name, size_t len, unsigned* width) {
  static const char* const regs[][2] = {
    {"eax","rax"}, {"ebx","rbx"}, {"ecx","rcx"}, {"edx","rdx"},
    {"esi","rsi"}, {"edi","rdi"}, {"r8d","r8"}, {"r9d","r9"},
    {"r10d","r10"}, {"r11d","r11"}, {"r12d","r12"}, {"r13d","r13"},
    {"r14d","r14"}, {"r15d","r15"}
  };
  for (int i = 0; i < 14; i++) for (int j = 0; j < 2; j++) {
    if (strlen(regs[i][j]) == len && !strncmp(regs[i][j], name, len)) {
      *width = j ? 64 : 32;
      return i;
    }
  }
  // XMM, YMM and ZMM names alias the same physical register.
  static const char* const prefixes[] = {"xmm", "ymm", "zmm"};
  for (int i = 0; i < 16; i++) for (int j = 0; j < 3; j++) {
    char reg[8];
    snprintf(reg, sizeof(reg), "%s%d", prefixes[j], i);
    if (strlen(reg) == len && !strncmp(reg, name, len)) {
      *width = 128u << j;
      return 14 + i;
    }
  }
  if (len == 2 && name[0] == 'k' && name[1] >= '0' && name[1] <= '7') {
    *width = 0; // Mask register width is determined by operand type.
    return 30 + name[1] - '0';
  }
  return -1;
}

// AArch64 W/X and S/D/Q/V aliases share physical register groups.
// Exclude platform register x18 and frame/link/stack registers from bindings.
internal int asm_arm_register(const char* name, size_t len, unsigned* width) {
  if (len < 2 || len > 3) return -1;
  if (len == 3 && name[1] == '0') return -1;
  unsigned number = 0;
  for (size_t i = 1; i < len; i++) {
    if (name[i] < '0' || name[i] > '9') return -1;
    number = number * 10 + (unsigned)(name[i] - '0');
  }
  if (name[0] == 'w' || name[0] == 'x') {
    if (number >= 29 || number == 18) return -1;
    *width = name[0] == 'w' ? 32 : 64;
    return (int)number;
  }
  if (number >= 32) return -1;
  switch (name[0]) {
    case 's': *width = 32; break;
    case 'd': *width = 64; break;
    case 'q': *width = 128; break;
    case 'v': *width = 0; break; // vector width determined by operand
    default: return -1;
  }
  return 32 + (int)number;
}

internal unsigned asm_simd_width(enum TypeKind t) {
  if (type_is_float(t)) return 128;
  if (!type_is_vector(t) || type_is_mask(t)) return 0;
  enum TypeKind element = type_vector_element(t);
  unsigned width = type_is_float(element) ? (element == TYPE_R32 ? 32 : 64) : (unsigned)type_width(element);
  width *= type_vector_lanes(t);
  return width == 128 || width == 256 || width == 512 ||
    (target_native_arch() == NATIVE_ARCH_ARM64 && width == 64) ? width : 0;
}

internal b8 sem_asm_width(struct Semantic* sem, unsigned width) {
  if (target_native_arch() == NATIVE_ARCH_ARM64)
    return width <= 128 ? TRUE : sem_fail(sem, "asm ARM64 SIMD registers require 64- or 128-bit vectors");
  if (width <= (sem->asm_width & TARGET_ASM_WIDTH_MASK) || width <= 128) return TRUE;
  return sem_fail(sem, width == 512 ? "asm 512-bit registers require AVX512F enabled" :
                                      "asm 256-bit registers require AVX enabled");
}

internal b8 sem_asm_mask(struct Semantic* sem, enum TypeKind operand) {
  if (target_native_arch() == NATIVE_ARCH_ARM64) return sem_fail(sem, "asm k mask registers are x86-64 only");
  if (!type_is_mask(operand)) return sem_fail(sem, "asm k constraint requires a mask operand");
  if ((sem->asm_width & TARGET_ASM_WIDTH_MASK) < 512)
    return sem_fail(sem, "asm mask registers require AVX512F enabled");
  if (type_vector_lanes(operand) > 16 && !(sem->asm_width & TARGET_ASM_BW))
    return sem_fail(sem, "asm 32- and 64-lane mask registers require AVX512BW enabled");
  return TRUE;
}

internal b8 sem_comptime(struct Semantic* sem, struct Ast* expr, enum TypeKind* result);
internal u64 ct_convert(u64 bits, enum TypeKind from, enum TypeKind to);

internal b8 sem_check_asm(struct Semantic* sem, struct Ast* call) {
  if (sem->ct_frame) return sem_fail(sem, "inline assembly cannot execute at compile time");
  b8 arm = target_native_arch() == NATIVE_ARCH_ARM64;
  if (!arm && target_native_arch() != NATIVE_ARCH_X64)
    return sem_fail(sem, "inline assembly requires native x86-64 or ARM64");
  if (call->call.receiver || call->call.indirect)
    return sem_fail(sem, "asm is not a method or callback");
  if (call->call.assembly && call->call.assembly->constraints) return TRUE;
  call->call.assembly = sem_alloc(sem, sizeof(struct AstAssembly));
  if (!call->call.assembly) return sem_fail(sem, "out of memory resolving asm metadata");
  enum TypeKind result = call->call.asm_type;
  if (result != TYPE_VOID && !type_is_integer(result) && !asm_simd_width(result) && !type_is_mask(result))
    return sem_fail(sem, "asm result must be an integer, floating scalar, 128-, 256-, or 512-bit numeric vector, mask, or void");
  if (call->call.arg_count < 2 || call->call.args[0]->kind != AST_STRING ||
      call->call.args[1]->kind != AST_STRING)
    return sem_fail(sem, "asm requires literal instruction and constraint strings");
  const char* constraints = call->call.args[1]->string_value;
  int output_count = result != TYPE_VOID ? 1 : 0;
  enum TypeKind outputs[8] = {result};
  if (call->call.asm_outputs) {
    // Output constraints are the leading contiguous group; destinations
    // precede ordinary inputs in the source argument list.
    const char* p = constraints;
    while (*p == '=' || *p == '+') {
      if (output_count == 8) return sem_fail(sem, "asm_outputs supports at most eight outputs");
      size_t n = strcspn(p, ",");
      if (n == 2 && p[1] == 'm') {
        call->call.assembly->memory_outputs |= 1u << output_count;
        if (*p == '+') call->call.assembly->readwrite_outputs |= 1u << output_count;
      }
      output_count++;
      p += n;
      if (*p) p++;
    }
    if (!output_count) return sem_fail(sem, "asm_outputs requires at least one output constraint");
    if (call->call.arg_count - 2 < output_count) return sem_fail(sem, "asm constraint/input count mismatch");
    for (int i = 0; i < output_count; i++) {
      struct Ast* dest = call->call.args[i+2];
      const char* name;
      i64 shape;
      if (!sem_pointer_expr(sem, dest, &outputs[i], &name, &shape)) return FALSE;
      if (shape != ARRAY_RAW_POINTER || (!type_is_integer(outputs[i]) && !asm_simd_width(outputs[i]) && !type_is_mask(outputs[i])))
        return sem_fail(sem, "asm output destination must be a raw pointer to an integer, floating scalar, or 128-, 256-, or 512-bit numeric vector, or mask");
      if (type_is_mask(outputs[i]) && (call->call.assembly->memory_outputs & (1u << i)))
        return sem_fail(sem, "asm memory outputs do not support masks");
    }
  }
  int dest_count = call->call.asm_outputs ? output_count : 0;
  int argc = call->call.arg_count - 2 - dest_count;
  // The assembly metadata uses bit masks and bounded backend operand arrays.
  if (argc < 0 || argc > 30 - dest_count) return sem_fail(sem, "too many assembly operands");
  enum TypeKind* types = sem_alloc(sem, (size_t)(argc ? argc : 1) * sizeof(*types));
  if (!types) return sem_fail(sem, "out of memory resolving asm");
  // Classify memory operands before ordinary expression inference: an m
  // operand denotes the address of a place, not its loaded value.
  int constraint_index = 0;
  for (const char* p = constraints; *p;) {
    size_t n = strcspn(p, ",");
    if (*p == '~') break;
    int input = constraint_index++ - output_count;
    if (input >= 0 && input < argc && n == 1 && *p == 'm')
      call->call.assembly->memory_inputs |= 1u << input;
    p += n;
    if (*p) p++;
  }
  for (int i = 0; i < argc; i++) {
    struct Ast* arg = call->call.args[i+2+dest_count];
    if (call->call.assembly->memory_inputs & (1u << i)) {
      const char* name;
      i64 shape;
      if (arg->kind != AST_IDENT && arg->kind != AST_INDEX && arg->kind != AST_FIELD)
        return sem_fail(sem, "unsupported asm constraint operand: m requires an addressable place");
      if (sem_const_root(sem, arg)) return sem_fail(sem, "asm m cannot address constant storage");
      if (!sem_resolve_place(sem, arg, &types[i], &name, &shape)) return FALSE;
      if (arg->kind == AST_FIELD && arg->field.ordinal == AST_FIELD_SWIZZLE_ORDINAL)
        return sem_fail(sem, "asm m cannot address a vector swizzle");
      if (shape || (!type_is_integer(types[i]) && !asm_simd_width(types[i])))
        return sem_fail(sem, "asm m requires a numeric scalar or supported numeric vector place");
      continue;
    }
    b8 pointer;
    if (!sem_pointer_candidate(sem, arg, &pointer)) return FALSE;
    if (pointer) {
      enum TypeKind t; const char* name; i64 shape;
      if (arg->kind != AST_NULL && !sem_pointer_expr(sem, arg, &t, &name, &shape)) return FALSE;
      types[i] = TYPE_INVALID;
    } else {
      if (!sem_infer_expr(sem, arg, &types[i])) return FALSE;
      if (!type_is_integer(types[i]) && !asm_simd_width(types[i]) && !type_is_mask(types[i])) return sem_fail(sem, "asm inputs must be integer scalars, pointers, floating scalars, 128-, 256-, or 512-bit numeric vectors, or masks");
      if (!sem_check_expr(sem, arg, types[i])) return FALSE;
    }
  }
  sem->active_span = call->span;
  int operands = 0, inputs = 0;
  u64 used_regs = 0;
  b8 clobbers = FALSE;
  unsigned tied = 0;
  for (const char* p = constraints; *p;) {
    size_t n = strcspn(p, ",");
    const char* c = p;
    b8 output = operands < output_count && !clobbers;
    b8 clobber = n >= 2 && c[0] == '~';
    if (clobber) {
      clobbers = TRUE;
      c++; n--;
    } else if (clobbers) return sem_fail(sem, "asm register clobbers must follow operands");
    if (!clobber && output) {
      if (!n || (*c != '=' && !(*c == '+' && call->call.asm_outputs && n == 2 && c[1] == 'm'))) return sem_fail(sem, "asm requires one output constraint first");
      c++; n--;
      if (n && *c == '&') { c++; n--; }
    } else if (!clobber && inputs >= argc) return sem_fail(sem, "asm constraint/input count mismatch");
    enum TypeKind operand = clobber ? TYPE_VOID : output ? outputs[operands] : types[inputs];
    unsigned simd_width = asm_simd_width(operand);
    unsigned width = operand == TYPE_INVALID ? 64 : type_is_integer(operand) ? (unsigned)type_width(operand) : 0;
    if (!clobber && n == 1 && *c == 'm') {
      if (output && !(call->call.assembly->memory_outputs & (1u << operands)))
        return sem_fail(sem, "asm memory outputs require asm_outputs and a destination pointer");
    } else if (!clobber && n == 1 && *c == 'r') {
      if (!width) return sem_fail(sem, "asm r constraint requires an integer or pointer");
      if (arm && width != 32 && width != 64) return sem_fail(sem, "asm ARM64 r constraint requires a 32- or 64-bit integer or pointer");
    } else if (!clobber && !output && n == 1 && *c == 'i') {
      struct Ast* arg = call->call.args[inputs+2+dest_count];
      sem->active_span = arg->span;
      if (!type_is_integer(operand))
        return sem_fail(sem, "asm i constraint requires a compile-time integer scalar");
      struct Ast folded = {0};
      folded.kind = AST_COMPTIME;
      folded.span = arg->span;
      folded.comptime.operand = arg;
      enum TypeKind immediate_type;
      if (!sem_comptime(sem, &folded, &immediate_type)) return FALSE;
      if (!type_is_integer(immediate_type))
        return sem_fail(sem, "asm i constraint requires a compile-time integer scalar");
      // LLVM prints integer immediates as signed values. Extend narrow
      // operands according to their language type before printing, so e.g.
      // (u8)255 becomes 255 rather than -1 in a wider instruction.
      folded.comptime.bits = ct_convert(folded.comptime.bits, immediate_type, TYPE_U64);
      folded.comptime.type = TYPE_U64;
      types[inputs] = TYPE_U64;
      *arg = folded;
      sem->active_span = call->span;
    } else if (!clobber && n == 1 && *c == 'k') {
      if (!sem_asm_mask(sem, operand)) return FALSE;
    } else if (!clobber && n == 1 && *c == 'w' && arm) {
      if (!simd_width) return sem_fail(sem, "asm ARM64 w constraint requires a floating scalar or 64- or 128-bit numeric vector");
      if (!sem_asm_width(sem, simd_width)) return FALSE;
    } else if (!clobber && n == 1 && *c == 'x' && !arm) {
      if (!simd_width) return sem_fail(sem, "asm x constraint requires a floating scalar or 128-, 256-, or 512-bit numeric vector");
      if (!sem_asm_width(sem, simd_width)) return FALSE;
    } else if (!clobber && !output && n == 1 && *c >= '0' && *c <= '9') {
      unsigned index = (unsigned)(*c - '0');
      if (index >= (unsigned)output_count || (call->call.assembly->memory_outputs & (1u << index)) || (tied & (1u << index)) || operand == TYPE_INVALID ||
          (operand != outputs[index] && !(type_is_integer(operand) && type_is_integer(outputs[index]) && width == (unsigned)type_width(outputs[index]))))
        return sem_fail(sem, "asm tied input must match an output type or integer width and may only be specified once per output");
      tied |= 1u << index;
    } else if (n >= 3 && c[0] == '{' && c[n-1] == '}') {
      unsigned reg_width = 0;
      int reg = arm ? asm_arm_register(c+1, n-2, &reg_width) : asm_register(c+1, n-2, &reg_width);
      if (reg < 0) return sem_fail(sem, "unsupported asm register constraint");
      if (arm) {
        if (!clobber) {
          b8 matches;
          if (reg < 32) matches = reg_width == width;
          else if (c[1] == 'v') matches = type_is_vector(operand) && !type_is_mask(operand) && (simd_width == 64 || simd_width == 128);
          else if (c[1] == 's') matches = operand == TYPE_R32;
          else if (c[1] == 'd') matches = operand == TYPE_R64 || (type_is_vector(operand) && simd_width == 64);
          else matches = type_is_vector(operand) && simd_width == 128;
          if (!matches) return sem_fail(sem, "asm fixed register width mismatch");
        }
      } else if (reg >= 30) {
        if (!sem_asm_mask(sem, clobber ? type_mask(16) : operand)) return FALSE;
      } else {
        if (!clobber && (reg >= 14 ? simd_width != reg_width : reg_width != width)) return sem_fail(sem, "asm fixed register width mismatch");
        if (reg >= 14 && !sem_asm_width(sem, reg_width)) return FALSE;
      }
      if (used_regs & (1ULL << reg)) return sem_fail(sem, "overlapping asm fixed register or clobber");
      used_regs |= 1ULL << reg;
    } else return sem_fail(sem, "unsupported asm constraint");
    if (!clobber) { operands++; if (!output) inputs++; }
    p += strcspn(p, ",");
    if (*p && !*++p) return sem_fail(sem, "empty asm constraint");
  }
  if (inputs != argc || operands != argc + output_count)
    return sem_fail(sem, "asm constraint/input count mismatch");
  // Only register-result assembly can opt out of the sideeffect bit and
  // memory barrier. Explicit memory constraints and pointer inputs are
  // deliberately excluded in this first, narrow purity contract.
  if (call->call.asm_pure) {
    if (!output_count) return sem_fail(sem, "@pure asm requires at least one register output");
    if (call->call.assembly->memory_inputs || call->call.assembly->memory_outputs)
      return sem_fail(sem, "@pure asm does not support memory operands");
    for (int i = 0; i < argc; i++) if (types[i] == TYPE_INVALID)
      return sem_fail(sem, "@pure asm does not support pointer inputs");
  }
  // Flags remain conservatively clobbered even for pure arithmetic.
  const char* tail = arm ? (call->call.asm_pure ? "~{cc}" : "~{memory},~{cc}")
    : (call->call.asm_pure ? "~{flags},~{dirflag},~{fpsr}" : "~{memory},~{flags},~{dirflag},~{fpsr}");
  size_t length = strlen(constraints) * 4 + 8 * 3 + strlen(tail) + 4;
  char* combined = sem_alloc(sem, length);
  if (!combined) return sem_fail(sem, "out of memory resolving asm constraints");
  // LLVM indirect memory operands require *m and an elementtype attribute.
  // A read/write memory output is represented by =*m plus an additional
  // *m input at the end, preserving user-visible operand numbering.
  char* write = combined;
  const char* p = constraints;
  while (*p && *p != '~') {
    size_t n = strcspn(p, ",");
    if (n == 1 && *p == 'm') { memcpy(write, "*m", 2); write += 2; }
    else if (n == 2 && (p[0] == '=' || p[0] == '+') && p[1] == 'm') {
      memcpy(write, "=*m", 3); write += 3;
    } else if (p[n-1] == 'k' && (n == 1 || (n == 2 && p[0] == '=') ||
               (n == 3 && p[0] == '=' && p[1] == '&'))) {
      // LLVM's multi-character constraint ^Yk excludes k0 (unmasked).
      memcpy(write, p, n-1); write += n-1;
      memcpy(write, "^Yk", 3); write += 3;
    } else { memcpy(write, p, n); write += n; }
    *write++ = ',';
    p += n;
    if (*p) p++;
  }
  for (int i = 0; i < output_count; i++) if (call->call.assembly->readwrite_outputs & (1u << i)) {
    memcpy(write, "*m,", 3); write += 3;
  }
  if (*p) { size_t n = strlen(p); memcpy(write, p, n); write += n; *write++ = ','; }
  strcpy(write, tail);
  if (!call->call.signature) {
    call->call.signature = sem_alloc(sem, sizeof(struct Ast));
    if (!call->call.signature) return sem_fail(sem, "out of memory resolving asm");
    call->call.signature->kind = AST_FUNCTION;
  }
  call->call.signature->function.return_type = result;
  call->call.signature->function.nodiscard = result != TYPE_VOID;
  if (call->call.asm_outputs) {
    call->call.assembly->output_types = sem_alloc(sem, (size_t)output_count * sizeof(*outputs));
    if (!call->call.assembly->output_types) return sem_fail(sem, "out of memory resolving asm outputs");
    memcpy(call->call.assembly->output_types, outputs, (size_t)output_count * sizeof(*outputs));
    call->call.assembly->output_count = output_count;
  }
  call->call.assembly->arg_types = types;
  call->call.assembly->constraints = combined;
  return TRUE;
}

// Constructor spellings are contextual call fallbacks, like other intrinsics.
// Explicit nominal aliases and ordinary callable names take precedence.
internal enum TypeKind sem_vector_constructor_type(struct Semantic* sem, struct Ast* call) {
  if (call->call.receiver || call->call.indirect || !call->call.callee) return TYPE_INVALID;
  if (call->call.vector_constructor) return call->call.signature->function.return_type;
  const char* name = call->call.callee;
  struct TypeAlias* alias = sem_type_alias(sem, name);
  enum TypeKind type = alias ? (!alias->shape && type_is_vector(alias->type) && !type_is_mask(alias->type)
    ? alias->type : TYPE_INVALID) : type_game_vector_alias(name, strlen(name));
  if (type == TYPE_INVALID || sem_find_function(sem, name) || sem_find_local(sem, name) ||
      sem_find_struct_alias(sem, name) || sem_callback_name(sem, name) || sem_enum_name(sem, name) ||
      (sem->method_owner && sem_find_field(sem->method_owner, name))) return TYPE_INVALID;
  return type;
}

internal b8 sem_check_vector_constructor(struct Semantic* sem, struct Ast* call, enum TypeKind target) {
  unsigned lanes = type_vector_lanes(target), total = 0;
  int count = call->call.arg_count;
  if (count < 1 || count > (int)lanes)
    return sem_fail(sem, "vector constructor requires one to %u arguments", lanes);
  for (int i = 0; i < count; i++) {
    struct Ast* arg = call->call.args[i];
    enum TypeKind source;
    if (!sem_infer_expr(sem, arg, &source)) return FALSE;
    if (!(type_is_numeric(source) || (type_is_vector(source) && !type_is_mask(source))))
      return sem_fail(sem, "vector constructor requires numeric scalar or vector arguments");
    if (!sem_check_expr(sem, arg, source)) return FALSE;
    unsigned width = type_is_vector(source) ? type_vector_lanes(source) : 1;
    // One scalar splats; one wider vector keeps its leading lanes.
    total += count == 1 && (width == 1 || width >= lanes) ? lanes : width;
  }
  if (total != lanes)
    return sem_fail(sem, "vector constructor requires exactly %u lanes (or one scalar or wider vector)", lanes);
  if (!call->call.signature) {
    call->call.signature = sem_alloc(sem, sizeof(struct Ast));
    if (!call->call.signature) return sem_fail(sem, "out of memory resolving vector constructor");
    call->call.signature->kind = AST_FUNCTION;
  }
  call->call.signature->function.return_type = target;
  call->call.signature->function.nodiscard = TRUE;
  call->call.vector_constructor = TRUE;
  return TRUE;
}

// Only compiler-synthesized matrix tags can use native constructors.
internal struct StructDef* sem_matrix_constructor_type(struct Semantic* sem, struct Ast* call) {
  if (call->call.receiver || call->call.indirect || !call->call.callee) return NULL;
  const char* name = call->call.callee;
  // Avoid symbol-table work on unrelated calls.
  const char* spelling = name[0] == 'd' ? name + 1 : name;
  if (strncmp(spelling, "mat", 3) != 0 || spelling[3] < '2' || spelling[3] > '4' || spelling[4])
    return NULL;
  if (sem_find_function(sem, name) || sem_find_local(sem, name) ||
      (sem->method_owner && sem_find_field(sem->method_owner, name))) return NULL;
  struct StructDef* def = sem_find_struct_alias(sem, name);
  return def && def->name[0] == '$' ? def : NULL;
}

internal b8 sem_infer_binary_values(struct Semantic* sem, struct Ast* expr,
    enum TypeKind left, enum TypeKind right, enum TypeKind* result);

internal b8 sem_pointer_binary(struct Semantic* sem, struct Ast* expr, b8* handled,
                               enum TypeKind* result);

internal b8 sem_custom_operator(struct Ast* fn) {
  return fn && fn->function.method_owner && fn->function.method_name &&
    strncmp(fn->function.method_name, "$operator_", 10) == 0;
}

// Lower a custom subscript after resolving its base's nominal type. Value
// results are calls; writable results are dereferences of pointer calls.
// Existing call machinery handles conversions and argument evaluation order.
internal b8 sem_lower_custom_index(struct Semantic* sem, struct Ast* expr,
    const char* name, b8 read, b8* handled, enum TypeKind* type, const char** result_name) {
  *handled = FALSE;
  struct StructDef* owner = sem_find_struct(sem, name);
  if (!owner) return TRUE;
  const char* op = "$operator_index";
  struct Ast* target = owner->method_index ? sem_name_get(owner->method_index, op) : NULL;
  if (!owner->method_index) {
    for (int i = 0; i < sem->function_count; i++) {
      struct Ast* candidate = sem->functions[i].declaration;
      if (sem_custom_operator(candidate) && sem_name_equal(candidate->function.method_owner, name) &&
          sem_name_equal(candidate->function.method_name, op)) { target = candidate; break; }
    }
  }
  if (!sem_custom_operator(target)) return TRUE;
  b8 writable = target->function.return_shape == ARRAY_RAW_POINTER;
  if (!read && !writable) return sem_fail(sem, "custom indexing result is not addressable");
  enum TypeKind index_type;
  if (!sem_infer_expr(sem, expr->index.offset, &index_type)) return FALSE;
  if (!type_is_integer(index_type)) return sem_fail(sem, "custom index must be an integer");
  struct Ast** args = sem_alloc(sem, 2 * sizeof(*args));
  if (!args) return sem_fail(sem, "out of memory lowering custom index");
  args[0] = expr->index.base; args[1] = expr->index.offset;
  struct SourceSpan span = expr->span;
  struct Ast* call = expr;
  if (writable) {
    // Use the same explicit address-of checks as a mutable method. In
    // particular, a temporary or split record cannot supply this receiver.
    struct Ast* address = sem_alloc(sem, sizeof(*address));
    call = sem_alloc(sem, sizeof(*call));
    if (!address || !call) return sem_fail(sem, "out of memory lowering writable index");
    memset(address, 0, sizeof(*address));
    address->kind = AST_UNARY;
    address->span = args[0]->span;
    address->unary.op = UN_ADDRESS_OF;
    address->unary.operand = args[0];
    args[0] = address;
  }
  memset(call, 0, sizeof(*call));
  call->span = span;
  call->kind = AST_CALL;
  call->call.callee = target->function.name;
  call->call.args = args;
  call->call.arg_count = 2;
  if (!sem_check_call(sem, call)) return FALSE;
  struct Ast* sig = call->call.signature;
  if (writable) {
    // Rewrite to *(operator(&receiver, index)). All later place operations
    // (including nested fields and address-of) see a normal raw dereference.
    struct Ast* zero = sem_alloc(sem, sizeof(*zero));
    if (!zero) return sem_fail(sem, "out of memory lowering writable index");
    memset(zero, 0, sizeof(*zero));
    zero->kind = AST_INT;
    zero->span = span;
    memset(expr, 0, sizeof(*expr));
    expr->kind = AST_INDEX;
    expr->span = span;
    expr->index.base = call;
    expr->index.offset = zero;
    expr->index.explicit_deref = TRUE;
  }
  *type = sig->function.return_type;
  *result_name = NULL;
  if (*type == TYPE_STRUCT) {
    struct StructDef* def = sem_resolve_struct(sem, sig->function.return_struct_name, sig->function.return_struct_tagged);
    if (!def) return FALSE;
    *result_name = def->name;
  }
  *handled = TRUE;
  return TRUE;
}

// Find an operator owner without imposing a numeric context on its value.
internal b8 sem_operator_owner(struct Semantic* sem, struct Ast* left, const char** result) {
  *result = NULL;
  sem_lower_implicit_field(sem, left);
  sem_lower_constant(sem, left);
  sem_lower_scalar_constant(sem, left);
  sem_lower_target(sem, left);
  if (!sem_lower_custom_operator(sem, left)) return FALSE;
  enum TypeKind type = TYPE_INVALID;
  const char* name = NULL;
  i64 shape = 0;
  if (left->kind == AST_IDENT) {
    struct SemanticLocal* local = sem_find_local(sem, left->name);
    if (!local || local->type != TYPE_STRUCT || local->array_length) return TRUE;
    type = local->type; name = local->struct_name;
  } else if (left->kind == AST_FIELD || left->kind == AST_INDEX) {
    if (!sem_resolve_access(sem, left, &type, &name, &shape, TRUE)) return FALSE;
  } else if (left->kind == AST_CALL) {
    if (!sem_check_call(sem, left)) return FALSE;
    struct Ast* sig = left->call.signature;
    if (!sig || sig->function.return_type != TYPE_STRUCT || sig->function.return_shape) return TRUE;
    struct StructDef* def = sem_resolve_struct(sem, sig->function.return_struct_name, sig->function.return_struct_tagged);
    if (!def) return FALSE;
    type = TYPE_STRUCT; name = def->name;
  } else if (left->kind == AST_STRUCT_LITERAL && left->struct_literal.nominal_name) {
    type = TYPE_STRUCT; name = left->struct_literal.nominal_name;
  }
  if (type == TYPE_STRUCT && !shape && name) *result = name;
  return TRUE;
}


internal struct Ast* sem_operator_member(struct Semantic* sem, const char* name, const char* op) {
  if (!name) return NULL;
  struct StructDef* owner = sem_find_struct(sem, name);
  if (!owner) return NULL;
  struct Ast* target = owner->method_index ? sem_name_get(owner->method_index, op) : NULL;
  if (!owner->method_index) {
    for (int i = 0; i < sem->function_count; i++) {
      struct Ast* candidate = sem->functions[i].declaration;
      if (sem_custom_operator(candidate) && sem_name_equal(candidate->function.method_owner, name) &&
          sem_name_equal(candidate->function.method_name, op)) { target = candidate; break; }
    }
  }
  return sem_custom_operator(target) ? target : NULL;
}


// A setter is an explicit write action, not an addressable element. Only
// direct bracket assignment dispatches to it. Reuse ordinary call checking
// for the mutable receiver, index conversion and contextual value typing.
internal b8 sem_lower_index_setter(struct Semantic* sem, struct Ast* stmt,
    struct Ast* base, const char* name, b8* handled) {
  *handled = FALSE;
  struct Ast* setter = sem_operator_member(sem, name, "$operator_index_set");
  if (!setter) return TRUE;
  if (stmt->index_assign.op != ASSIGN_SET)
    return sem_fail(sem, "custom indexing setter supports only direct '=' assignment");
  if (sem->ct_frame) return sem_fail(sem, "custom indexing setter is runtime-only");
  enum TypeKind index_type;
  if (!sem_infer_expr(sem, stmt->index_assign.offset, &index_type)) return FALSE;
  if (!type_is_integer(index_type)) return sem_fail(sem, "custom index must be an integer");
  struct Ast** args = sem_alloc(sem, 3 * sizeof(*args));
  struct Ast* address = sem_alloc(sem, sizeof(*address));
  if (!args || !address) return sem_fail(sem, "out of memory lowering indexing setter");
  memset(address, 0, sizeof(*address));
  address->kind = AST_UNARY;
  address->span = base->span;
  address->unary.op = UN_ADDRESS_OF;
  address->unary.operand = base;
  args[0] = address;
  args[1] = stmt->index_assign.offset;
  args[2] = stmt->index_assign.value;
  struct SourceSpan span = stmt->span;
  memset(stmt, 0, sizeof(*stmt));
  stmt->kind = AST_CALL;
  stmt->span = span;
  stmt->call.callee = setter->function.name;
  stmt->call.args = args;
  stmt->call.arg_count = 3;
  *handled = TRUE;
  return sem_check_call(sem, stmt);
}

// Rewrite user-defined operators to ordinary direct calls. Builtin operations
// stay in their existing contextual type-checking path.
internal b8 sem_lower_custom_operator(struct Semantic* sem, struct Ast* expr) {
  if (!sem->has_custom_operators) return TRUE;
  if (expr->kind == AST_INDEX && sem->has_custom_index) {
    enum TypeKind type; const char* name; i64 shape;
    return sem_resolve_access(sem, expr, &type, &name, &shape, TRUE);
  }
  if (expr->kind != AST_BINARY && expr->kind != AST_UNARY) return TRUE;
  b8 unary = expr->kind == AST_UNARY;
  const char* op;
  if (unary) {
    switch (expr->unary.op) {
      case UN_NEGATE: op = "$operator_neg"; break;
      case UN_LOGICAL_NOT: op = "$operator_not"; break;
      case UN_BIT_NOT: op = "$operator_bit_not"; break;
      default: return TRUE;
    }
  } else switch (expr->binary.op) {
    case BIN_ADD: op = "$operator_add"; break;
    case BIN_SUB: op = "$operator_sub"; break;
    case BIN_MUL: op = "$operator_mul"; break;
    case BIN_DIV: op = "$operator_div"; break;
    case BIN_EQUAL: op = "$operator_eq"; break;
    case BIN_NOT_EQUAL: op = "$operator_ne"; break;
    case BIN_LESS: op = "$operator_lt"; break;
    case BIN_LESS_EQUAL: op = "$operator_le"; break;
    case BIN_GREATER: op = "$operator_gt"; break;
    case BIN_GREATER_EQUAL: op = "$operator_ge"; break;
    default: return TRUE;
  }
  struct Ast* left = unary ? expr->unary.operand : expr->binary.left;
  struct Ast* right = unary ? NULL : expr->binary.right;
  const char* name;
  if (!sem_operator_owner(sem, left, &name)) return FALSE;
  struct Ast* target = sem_operator_member(sem, name, op);
  b8 reverse = FALSE;
  // Only explicit symmetric scalar signatures participate in reverse dispatch.
  // Keep the original left-operand dispatch and native operators otherwise.
  if (!target && !name && !unary && sem->has_symmetric_operators &&
      (expr->binary.op == BIN_ADD || expr->binary.op == BIN_MUL)) {
    const char* right_name;
    if (!sem_operator_owner(sem, right, &right_name)) return FALSE;
    struct Ast* candidate = sem_operator_member(sem, right_name, op);
    if (candidate) {
      struct SemanticFunction* group = sem_find_function(sem, candidate->function.name);
      for (struct SemanticFunction* f = group; f; f = f->overload_next)
        if (f->declaration->function.symmetric) { target = candidate; reverse = TRUE; break; }
    }
  }
  if (!target) return TRUE;
  int count = unary ? 1 : 2;
  struct Ast** args = sem_alloc(sem, count * sizeof(*args));
  if (!args) return sem_fail(sem, "out of memory lowering custom operator");
  args[0] = reverse ? right : left;
  if (!unary) args[1] = reverse ? left : right;
  struct SourceSpan span = expr->span;
  memset(expr, 0, sizeof(*expr));
  expr->span = span;
  expr->kind = AST_CALL;
  expr->call.callee = target->function.name;
  expr->call.args = args;
  expr->call.arg_count = count;
  expr->call.reverse_operator = reverse;
  return sem_check_call(sem, expr);
}

// Unlike ordinary numeric inference, matrix arguments may be nominal values.
internal b8 sem_matrix_binary(struct Semantic* sem, struct Ast* expr,
    enum TypeKind* type, const char** name);

internal b8 sem_matrix_argument(struct Semantic* sem, struct Ast* arg,
    enum TypeKind* type, const char** name) {
  *name = NULL;
  sem_lower_implicit_field(sem, arg);
  sem_lower_constant(sem, arg);
  sem_lower_scalar_constant(sem, arg);
  sem_lower_target(sem, arg);
  if (!sem_lower_custom_operator(sem, arg)) return FALSE;
  if (arg->kind == AST_IDENT || arg->kind == AST_FIELD || arg->kind == AST_INDEX) {
    i64 shape;
    if (!sem_resolve_access(sem, arg, type, name, &shape, TRUE)) return FALSE;
    if (shape) return sem_fail(sem, "matrix constructor requires values, not arrays or pointers");
    return TRUE;
  }
  if (arg->kind == AST_STRUCT_LITERAL && arg->struct_literal.nominal_name &&
      !type_is_vector(arg->struct_literal.vector_type)) {
    *type = TYPE_STRUCT; *name = arg->struct_literal.nominal_name;
    return TRUE;
  }
  if (arg->kind == AST_BINARY && (arg->binary.op == BIN_ADD || arg->binary.op == BIN_SUB ||
      arg->binary.op == BIN_MUL || arg->binary.op == BIN_DIV)) {
    b8 handled;
    if (!sem_pointer_binary(sem, arg, &handled, type)) return FALSE;
    if (handled) return TRUE;
    return sem_matrix_binary(sem, arg, type, name);
  } else if (!sem_infer_expr(sem, arg, type)) return FALSE;
  if (*type == TYPE_STRUCT && arg->kind == AST_CALL) {
    struct Ast* sig = arg->call.signature;
    struct StructDef* def = sem_resolve_struct(sem, sig->function.return_struct_name,
      sig->function.return_struct_tagged);
    if (!def) return FALSE;
    *name = def->name;
  }
  return TRUE;
}

// Resolve arithmetic in a nominal aggregate context. Scalar subexpressions
// continue to use the normal numeric rules, and custom structs are not matrices.
internal b8 sem_matrix_binary(struct Semantic* sem, struct Ast* expr,
    enum TypeKind* type, const char** name) {
  enum TypeKind a, b;
  const char* an; const char* bn;
  struct Ast* left = expr->binary.left; struct Ast* right = expr->binary.right;
  *name = NULL;
  if (!sem_matrix_argument(sem, left, &a, &an) || !sem_matrix_argument(sem, right, &b, &bn)) return FALSE;
  expr->binary.matrix_product_name = NULL;
  if (a != TYPE_STRUCT && b != TYPE_STRUCT) return sem_infer_binary_values(sem, expr, a, b, type);
  const char* nominal = a == TYPE_STRUCT ? an : bn;
  struct StructDef* def = nominal ? sem_find_struct(sem, nominal) : NULL;
  if (!struct_is_native_matrix(def)) return sem_fail(sem, "matrix arithmetic requires native matrices");
  enum BinaryOp op = expr->binary.op;
  if (op == BIN_MUL && ((a == TYPE_STRUCT && type_is_vector(b)) ||
                        (b == TYPE_STRUCT && type_is_vector(a)))) {
    b8 matrix_right = b == TYPE_STRUCT;
    enum TypeKind column = def->fields[0].type;
    if ((matrix_right ? a : b) != column)
      return sem_fail(sem, "matrix-vector multiplication requires matching dimensions and precision");
    struct Ast* matrix = matrix_right ? right : left;
    // Nested matrix arithmetic was checked by sem_matrix_argument above.
    if (matrix->kind != AST_BINARY && !sem_check_struct_expr(sem, matrix, def->name)) return FALSE;
    expr->binary.matrix_product_name = def->name;
    expr->binary.matrix_product_right = matrix_right;
    *type = column;
    return TRUE;
  }
  if (op == BIN_ADD || op == BIN_SUB) {
    if (a != TYPE_STRUCT || b != TYPE_STRUCT || !an || !bn || strcmp(an, bn))
      return sem_fail(sem, "matrix addition and subtraction require identical types");
    expr->binary.matrix_scalar_side = 0;
  } else if (op == BIN_MUL || op == BIN_DIV) {
    if (a == TYPE_STRUCT && b == TYPE_STRUCT) {
      if (op != BIN_MUL || !an || !bn || strcmp(an, bn))
        return sem_fail(sem, "matrix multiplication requires identical types and '*' (matrix division is unsupported)");
      expr->binary.matrix_scalar_side = 0;
      *type = TYPE_STRUCT; *name = def->name;
      return TRUE;
    }
    if (op == BIN_DIV && a != TYPE_STRUCT)
      return sem_fail(sem, "matrix division requires a matrix on the left");
    b8 scalar_left = a != TYPE_STRUCT;
    if (!type_is_numeric(scalar_left ? a : b)) return sem_fail(sem, "matrix scaling requires a numeric scalar");
    if (!sem_check_expr(sem, scalar_left ? left : right, type_vector_element(def->fields[0].type))) return FALSE;
    expr->binary.matrix_scalar_side = scalar_left ? 1 : 2;
  } else return sem_fail(sem, "unsupported matrix operator");
  *type = TYPE_STRUCT; *name = def->name;
  return TRUE;
}

internal b8 sem_matrix_update(struct Semantic* sem, const char* name,
    enum AssignOp op, struct Ast* rhs) {
  struct StructDef* def = sem_find_struct(sem, name);
  if (!struct_is_native_matrix(def)) return sem_fail(sem, "compound assignment requires numeric type or native matrix");
  if (op == ASSIGN_ADD || op == ASSIGN_SUB) return sem_check_struct_expr(sem, rhs, name);
  if (op == ASSIGN_MUL) {
    enum TypeKind type;
    const char* actual;
    if (!sem_matrix_argument(sem, rhs, &type, &actual)) return FALSE;
    if (type == TYPE_STRUCT) {
      if (!actual || strcmp(actual, name))
        return sem_fail(sem, "matrix multiplication requires identical types");
      if (!sem_check_struct_expr(sem, rhs, name)) return FALSE;
      rhs->matrix_update_operand = TRUE;
      return TRUE;
    }
  }
  if (!rhs) return sem_fail(sem, "unsupported matrix compound operator");
  rhs->matrix_update_operand = FALSE;
  if (op == ASSIGN_MUL || op == ASSIGN_DIV)
    return sem_check_expr(sem, rhs, type_vector_element(def->fields[0].type));
  return sem_fail(sem, "unsupported matrix compound operator");
}

// Resolve the same binary overload as an ordinary expression, but keep the
// destination place separate so runtime/CT lowering can select it once.
internal b8 sem_struct_update(struct Semantic* sem, const char* name,
    enum AssignOp op, struct Ast* rhs, struct Ast* place, struct Ast** selected) {
  *selected = NULL;
  struct StructDef* owner = sem_find_struct(sem, name);
  if (struct_is_native_matrix(owner)) return sem_matrix_update(sem, name, op, rhs);
  const char* member;
  switch (op) {
    case ASSIGN_ADD: member = "$operator_add"; break;
    case ASSIGN_SUB: member = "$operator_sub"; break;
    case ASSIGN_MUL: member = "$operator_mul"; break;
    case ASSIGN_DIV: member = "$operator_div"; break;
    default: return sem_fail(sem, "unsupported custom compound operator");
  }
  if (place->kind == AST_INDEX && place->index.soa_source)
    return sem_fail(sem, "custom compound assignment requires a contiguous record place");
  struct Ast* target = owner && owner->method_index ? sem_name_get(owner->method_index, member) : NULL;
  if (owner && !owner->method_index) {
    for (int i = 0; i < sem->function_count; i++) {
      struct Ast* candidate = sem->functions[i].declaration;
      if (sem_custom_operator(candidate) && sem_name_equal(candidate->function.method_owner, name) &&
          sem_name_equal(candidate->function.method_name, member)) { target = candidate; break; }
    }
  }
  if (!sem_custom_operator(target))
    return sem_fail(sem, "compound assignment requires a matching binary operator");
  struct Ast* args[2] = {place, rhs};
  struct Ast call = {0};
  call.kind = AST_CALL; call.span = place->span;
  call.call.callee = target->function.name; call.call.args = args; call.call.arg_count = 2;
  if (!sem_check_call(sem, &call)) return FALSE;
  struct Ast* sig = call.call.signature;
  struct StructDef* result = sig->function.return_type == TYPE_STRUCT && !sig->function.return_shape
    ? sem_resolve_struct(sem, sig->function.return_struct_name, sig->function.return_struct_tagged) : NULL;
  if (result != owner) return sem_fail(sem, "custom compound operator must return destination type");
  *selected = sig;
  return TRUE;
}

internal b8 sem_check_matrix_constructor(struct Semantic* sem, struct Ast* call,
    struct StructDef* target) {
  unsigned n = (unsigned)target->field_count, total = 0;
  int count = call->call.arg_count;
  if (count < 1 || count > (int)(n*n))
    return sem_fail(sem, "matrix constructor requires one to %u arguments", n*n);
  call->call.matrix_source = NULL;
  for (int i = 0; i < count; i++) {
    struct Ast* arg = call->call.args[i];
    enum TypeKind source;
    const char* name;
    if (!sem_matrix_argument(sem, arg, &source, &name)) return FALSE;
    if (source == TYPE_STRUCT) {
      struct StructDef* def = name ? sem_find_struct(sem, name) : NULL;
      if (count != 1 || !def || def->name[0] != '$')
        return sem_fail(sem, "matrix constructor requires one native matrix or numeric arguments");
      if (!sem_check_struct_expr(sem, arg, def->name)) return FALSE;
      call->call.matrix_source = def->name;
      total = n*n;
    } else {
      if (!(type_is_numeric(source) || (type_is_vector(source) && !type_is_mask(source))))
        return sem_fail(sem, "matrix constructor requires numeric scalar or vector arguments");
      if (!sem_check_expr(sem, arg, source)) return FALSE;
      total += count == 1 && type_is_numeric(source) ? n*n :
        type_is_vector(source) ? type_vector_lanes(source) : 1;
    }
  }
  if (total != n*n)
    return sem_fail(sem, "matrix constructor requires exactly %u components (or one scalar or matrix)", n*n);
  if (!call->call.signature) {
    call->call.signature = sem_alloc(sem, sizeof(struct Ast));
    if (!call->call.signature) return sem_fail(sem, "out of memory resolving matrix constructor");
    call->call.signature->kind = AST_FUNCTION;
  }
  call->call.signature->function.return_type = TYPE_STRUCT;
  call->call.signature->function.return_struct_name = target->name;
  call->call.signature->function.return_struct_tagged = TRUE;
  call->call.signature->function.nodiscard = TRUE;
  call->call.matrix_constructor = MATRIX_CONSTRUCT_COMPONENTS;
  return TRUE;
}

internal enum MatrixConstruction sem_matrix_transform_kind(struct Semantic* sem, struct Ast* call) {
  const char* name = call->call.callee;
  if (call->call.receiver || call->call.indirect || !name) return MATRIX_CONSTRUCT_NONE;
  enum MatrixConstruction kind = strcmp(name, "translate") == 0 ? MATRIX_CONSTRUCT_TRANSLATE :
    strcmp(name, "scale") == 0 ? MATRIX_CONSTRUCT_SCALE :
    strcmp(name, "rotate_x") == 0 ? MATRIX_CONSTRUCT_ROTATE_X :
    strcmp(name, "rotate_y") == 0 ? MATRIX_CONSTRUCT_ROTATE_Y :
    strcmp(name, "rotate_z") == 0 ? MATRIX_CONSTRUCT_ROTATE_Z :
    strcmp(name, "rotate") == 0 ? MATRIX_CONSTRUCT_ROTATE :
    strcmp(name, "look_at_rh") == 0 ? MATRIX_CONSTRUCT_LOOK_AT_RH :
    strcmp(name, "look_at_lh") == 0 ? MATRIX_CONSTRUCT_LOOK_AT_LH :
    strcmp(name, "perspective_rh_zo") == 0 ? MATRIX_CONSTRUCT_PERSPECTIVE_RH_ZO :
    strcmp(name, "perspective_lh_zo") == 0 ? MATRIX_CONSTRUCT_PERSPECTIVE_LH_ZO :
    strcmp(name, "perspective_rh_no") == 0 ? MATRIX_CONSTRUCT_PERSPECTIVE_RH_NO :
    strcmp(name, "perspective_lh_no") == 0 ? MATRIX_CONSTRUCT_PERSPECTIVE_LH_NO :
    strcmp(name, "perspective_rh_zo_reversed") == 0 ? MATRIX_CONSTRUCT_PERSPECTIVE_RH_ZO_REVERSED :
    strcmp(name, "perspective_lh_zo_reversed") == 0 ? MATRIX_CONSTRUCT_PERSPECTIVE_LH_ZO_REVERSED :
    strcmp(name, "perspective_rh_zo_reversed_infinite") == 0 ? MATRIX_CONSTRUCT_PERSPECTIVE_RH_ZO_REVERSED_INFINITE :
    strcmp(name, "perspective_lh_zo_reversed_infinite") == 0 ? MATRIX_CONSTRUCT_PERSPECTIVE_LH_ZO_REVERSED_INFINITE : MATRIX_CONSTRUCT_NONE;
  if (kind == MATRIX_CONSTRUCT_NONE || sem_find_function(sem, name) || sem_find_local(sem, name) ||
      (sem->method_owner && sem_find_field(sem->method_owner, name))) return MATRIX_CONSTRUCT_NONE;
  return kind;
}

internal b8 sem_check_matrix_transform(struct Semantic* sem, struct Ast* call, enum MatrixConstruction kind) {
  b8 arbitrary = kind == MATRIX_CONSTRUCT_ROTATE;
  b8 axis_specific = kind >= MATRIX_CONSTRUCT_ROTATE_X && kind <= MATRIX_CONSTRUCT_ROTATE_Z;
  b8 camera = kind == MATRIX_CONSTRUCT_LOOK_AT_RH || kind == MATRIX_CONSTRUCT_LOOK_AT_LH;
  b8 perspective = matrix_is_perspective(kind);
  int count = perspective ? (kind >= MATRIX_CONSTRUCT_PERSPECTIVE_RH_ZO_REVERSED_INFINITE ? 3 : 4) : camera ? 3 : arbitrary ? 2 : 1;
  if (call->call.arg_count != count)
    return sem_fail(sem, "%s requires %d argument(s)", call->call.callee, count);
  struct Ast* arg = call->call.args[0];
  enum TypeKind type, element;
  const char* name;
  if (!sem_matrix_argument(sem, arg, &type, &name)) return FALSE;
  if (axis_specific || perspective) {
    if (!type_is_float(type)) return sem_fail(sem, "%s requires a floating-point angle", call->call.callee);
    element = type;
  } else {
    if (type != type_vector(TYPE_R32, 3) && type != type_vector(TYPE_R64, 3))
      return sem_fail(sem, "%s requires a vec3 or dvec3", call->call.callee);
    element = type_vector_element(type);
  }
  if (!sem_check_expr(sem, arg, type)) return FALSE;
  if (arbitrary) {
    struct Ast* angle = call->call.args[1];
    enum TypeKind angle_type;
    if (!sem_matrix_argument(sem, angle, &angle_type, &name)) return FALSE;
    if (!type_is_float(angle_type)) return sem_fail(sem, "rotate requires a floating-point angle");
    if (!sem_check_expr(sem, angle, element)) return FALSE;
  }
  if (perspective) {
    for (int i = 1; i < count; i++) {
      enum TypeKind other;
      if (!sem_matrix_argument(sem, call->call.args[i], &other, &name)) return FALSE;
      if (!type_is_numeric(other)) return sem_fail(sem, "perspective requires numeric scalar arguments");
      if (!sem_check_expr(sem, call->call.args[i], element)) return FALSE;
    }
  }
  if (camera) {
    for (int i = 1; i < 3; i++) {
      enum TypeKind other;
      if (!sem_matrix_argument(sem, call->call.args[i], &other, &name)) return FALSE;
      if (other != type) return sem_fail(sem, "%s requires three matching vec3 or dvec3 arguments", call->call.callee);
      if (!sem_check_expr(sem, call->call.args[i], type)) return FALSE;
    }
  }
  struct StructDef* target = sem_find_struct(sem, element == TYPE_R32 ? "$mat4" : "$dmat4");
  if (!struct_is_native_matrix(target))
    return sem_fail(sem, "native transform result matrix type is shadowed");
  if (!call->call.signature) {
    call->call.signature = sem_alloc(sem, sizeof(struct Ast));
    if (!call->call.signature) return sem_fail(sem, "out of memory resolving matrix transform");
    call->call.signature->kind = AST_FUNCTION;
  }
  call->call.signature->function.return_type = TYPE_STRUCT;
  call->call.signature->function.return_struct_name = target->name;
  call->call.signature->function.return_struct_tagged = TRUE;
  call->call.signature->function.nodiscard = TRUE;
  call->call.matrix_constructor = (u8)kind;
  return TRUE;
}

internal b8 sem_is_matrix_transpose(struct Semantic* sem, struct Ast* call) {
  const char* name = call->call.callee;
  return !call->call.receiver && !call->call.indirect && name &&
    strcmp(name, "transpose") == 0 && !sem_find_function(sem, name) &&
    !sem_find_local(sem, name) &&
    !(sem->method_owner && sem_find_field(sem->method_owner, name));
}

internal b8 sem_check_matrix_transpose(struct Semantic* sem, struct Ast* call) {
  if (call->call.arg_count != 1) return sem_fail(sem, "transpose requires one native matrix");
  enum TypeKind type;
  const char* name;
  struct Ast* arg = call->call.args[0];
  if (!sem_matrix_argument(sem, arg, &type, &name)) return FALSE;
  struct StructDef* def = type == TYPE_STRUCT && name ? sem_find_struct(sem, name) : NULL;
  if (!struct_is_native_matrix(def)) return sem_fail(sem, "transpose requires one native matrix");
  if (!sem_check_struct_expr(sem, arg, def->name)) return FALSE;
  if (!call->call.signature) {
    call->call.signature = sem_alloc(sem, sizeof(struct Ast));
    if (!call->call.signature) return sem_fail(sem, "out of memory resolving transpose");
    call->call.signature->kind = AST_FUNCTION;
  }
  call->call.signature->function.return_type = TYPE_STRUCT;
  call->call.signature->function.return_struct_name = def->name;
  call->call.signature->function.return_struct_tagged = TRUE;
  call->call.signature->function.nodiscard = TRUE;
  call->call.matrix_transpose = TRUE;
  return TRUE;
}

internal b8 sem_is_matrix_determinant(struct Semantic* sem, struct Ast* call) {
  const char* name = call->call.callee;
  return !call->call.receiver && !call->call.indirect && name &&
    strcmp(name, "determinant") == 0 && !sem_find_function(sem, name) &&
    !sem_find_local(sem, name) &&
    !(sem->method_owner && sem_find_field(sem->method_owner, name));
}

internal b8 sem_check_matrix_determinant(struct Semantic* sem, struct Ast* call) {
  if (call->call.arg_count != 1) return sem_fail(sem, "determinant requires one native matrix");
  enum TypeKind type;
  const char* name;
  struct Ast* arg = call->call.args[0];
  if (!sem_matrix_argument(sem, arg, &type, &name)) return FALSE;
  struct StructDef* def = type == TYPE_STRUCT && name ? sem_find_struct(sem, name) : NULL;
  if (!struct_is_native_matrix(def)) return sem_fail(sem, "determinant requires one native matrix");
  if (!sem_check_struct_expr(sem, arg, def->name)) return FALSE;
  if (!call->call.signature) {
    call->call.signature = sem_alloc(sem, sizeof(struct Ast));
    if (!call->call.signature) return sem_fail(sem, "out of memory resolving determinant");
    call->call.signature->kind = AST_FUNCTION;
  }
  call->call.signature->function.return_type = type_vector_element(def->fields[0].type);
  call->call.signature->function.nodiscard = TRUE;
  call->call.matrix_source = def->name;
  call->call.matrix_determinant = TRUE;
  return TRUE;
}

internal b8 sem_is_matrix_inverse(struct Semantic* sem, struct Ast* call) {
  const char* name = call->call.callee;
  return !call->call.receiver && !call->call.indirect && name &&
    strcmp(name, "inverse") == 0 && !sem_find_function(sem, name) &&
    !sem_find_local(sem, name) &&
    !(sem->method_owner && sem_find_field(sem->method_owner, name));
}

internal b8 sem_check_matrix_inverse(struct Semantic* sem, struct Ast* call) {
  if (call->call.arg_count != 1) return sem_fail(sem, "inverse requires one native matrix");
  enum TypeKind type;
  const char* name;
  struct Ast* arg = call->call.args[0];
  if (!sem_matrix_argument(sem, arg, &type, &name)) return FALSE;
  struct StructDef* def = type == TYPE_STRUCT && name ? sem_find_struct(sem, name) : NULL;
  if (!struct_is_native_matrix(def)) return sem_fail(sem, "inverse requires one native matrix");
  if (!sem_check_struct_expr(sem, arg, def->name)) return FALSE;
  if (!call->call.signature) {
    call->call.signature = sem_alloc(sem, sizeof(struct Ast));
    if (!call->call.signature) return sem_fail(sem, "out of memory resolving inverse");
    call->call.signature->kind = AST_FUNCTION;
  }
  call->call.signature->function.return_type = TYPE_STRUCT;
  call->call.signature->function.return_struct_name = def->name;
  call->call.signature->function.return_struct_tagged = TRUE;
  call->call.signature->function.nodiscard = TRUE;
  call->call.matrix_inverse = TRUE;
  return TRUE;
}

internal b8 sem_is_matrix_try_inverse(struct Semantic* sem, struct Ast* call) {
  const char* name = call->call.callee;
  return !call->call.receiver && !call->call.indirect && name &&
    strcmp(name, "try_inverse") == 0 && !sem_find_function(sem, name) &&
    !sem_find_local(sem, name) &&
    !(sem->method_owner && sem_find_field(sem->method_owner, name));
}

internal b8 sem_check_matrix_try_inverse(struct Semantic* sem, struct Ast* call) {
  if (call->call.arg_count != 2) return sem_fail(sem, "try_inverse requires a native matrix and matching output pointer");
  enum TypeKind type;
  const char* name;
  struct Ast* arg = call->call.args[0];
  if (!sem_matrix_argument(sem, arg, &type, &name)) return FALSE;
  struct StructDef* def = type == TYPE_STRUCT && name ? sem_find_struct(sem, name) : NULL;
  if (!struct_is_native_matrix(def)) return sem_fail(sem, "try_inverse requires a native matrix");
  if (!sem_check_struct_expr(sem, arg, def->name)) return FALSE;
  struct Ast* dest = call->call.args[1];
  if (dest->kind != AST_NULL) {
    enum TypeKind dest_type; const char* dest_name; i64 shape;
    if (!sem_pointer_expr(sem, dest, &dest_type, &dest_name, &shape)) return FALSE;
    if (shape != ARRAY_RAW_POINTER || !sem_same_element(TYPE_STRUCT, def->name, dest_type, dest_name))
      return sem_fail(sem, "try_inverse requires a matching raw matrix pointer");
  }
  if (!call->call.signature) {
    call->call.signature = sem_alloc(sem, sizeof(struct Ast));
    if (!call->call.signature) return sem_fail(sem, "out of memory resolving try_inverse");
    call->call.signature->kind = AST_FUNCTION;
  }
  call->call.signature->function.return_type = TYPE_BOOL;
  call->call.signature->function.nodiscard = TRUE;
  call->call.matrix_source = def->name;
  // Share the inverse flag; two arguments identify the checked form.
  call->call.matrix_inverse = TRUE;
  return TRUE;
}

internal b8 sem_is_view_bind(struct Semantic* sem, struct Ast* call) {
  const char* name = call->call.callee;
  return !call->call.receiver && !call->call.indirect && name &&
    strcmp(name, "layout_bind") == 0 && !sem_find_function(sem, name) &&
    !sem_find_local(sem, name) &&
    !(sem->method_owner && sem_find_field(sem->method_owner, name));
}

internal b8 sem_check_view_bind(struct Semantic* sem, struct Ast* call) {
  if (call->call.arg_count != 4)
    return sem_fail(sem, "layout_bind requires a view address, memory, available bytes and extent");
  struct Ast* dest = call->call.args[0];
  if (dest->kind != AST_IDENT && (dest->kind != AST_UNARY ||
      dest->unary.op != UN_ADDRESS_OF || (dest->unary.operand->kind != AST_IDENT &&
      dest->unary.operand->kind != AST_FIELD && dest->unary.operand->kind != AST_INDEX)))
    return sem_fail(sem, "layout_bind requires a named view pointer or the address of an addressable view");
  enum TypeKind type; const char* name; i64 shape;
  if (!sem_pointer_expr(sem, dest, &type, &name, &shape)) return FALSE;
  struct StructDef* def = type == TYPE_STRUCT && shape == ARRAY_RAW_POINTER
    ? sem_find_struct(sem, name) : NULL;
  if (!struct_is_any_view(def))
    return sem_fail(sem, "layout_bind requires a named view pointer or the address of an addressable view");
  struct Ast* source = call->call.args[1];
  if (source->kind != AST_NULL) {
    enum TypeKind source_type; const char* source_name; i64 source_shape;
    if (!sem_pointer_expr(sem, source, &source_type, &source_name, &source_shape)) return FALSE;
    struct StructField* element = &def->fields[0];
    if (struct_is_split_view(def)) {
      if (!((source_type == TYPE_VOID && source_shape == ARRAY_RAW_POINTER) ||
            (source_type == TYPE_U8 && (source_shape == ARRAY_RAW_POINTER || source_shape == ARRAY_UNSIZED || source_shape > 0))))
        return sem_fail(sem, "split view binding requires void* or mutable byte storage");
    } else if (source_shape < ARRAY_RAW_POINTER ||
        (!(source_type == TYPE_VOID && source_shape == ARRAY_RAW_POINTER) &&
         !sem_same_element(element->type, element->struct_name, source_type, source_name)))
      return sem_fail(sem, "layout_bind requires void* or matching element storage");
  }
  if (!sem_check_expr(sem, call->call.args[2], TYPE_USIZE) ||
      !sem_check_expr(sem, call->call.args[3], TYPE_USIZE)) return FALSE;
  if (!call->call.signature) {
    call->call.signature = sem_alloc(sem, sizeof(struct Ast));
    if (!call->call.signature) return sem_fail(sem, "out of memory resolving layout_bind");
    call->call.signature->kind = AST_FUNCTION;
  }
  call->call.signature->function.return_type = TYPE_BOOL;
  call->call.signature->function.nodiscard = TRUE;
  call->call.view_bind = TRUE;
  return TRUE;
}

internal b8 sem_is_view_copy(struct Semantic* sem, struct Ast* call) {
  const char* name = call->call.callee;
  return !call->call.receiver && !call->call.indirect && name &&
    strcmp(name, "layout_copy") == 0 && !sem_find_function(sem, name) &&
    !sem_find_local(sem, name) &&
    !(sem->method_owner && sem_find_field(sem->method_owner, name));
}

internal b8 sem_check_view_copy(struct Semantic* sem, struct Ast* call) {
  if (call->call.arg_count != 2)
    return sem_fail(sem, "layout_copy requires destination and source views");
  enum TypeKind elements[2]; const char* names[2];
  for (unsigned i = 0; i < 2; i++) {
    struct Ast* arg = call->call.args[i];
    if (arg->kind != AST_IDENT && arg->kind != AST_FIELD && arg->kind != AST_INDEX)
      return sem_fail(sem, "layout_copy requires addressable views");
    enum TypeKind type; const char* name; i64 shape;
    if (!sem_resolve_place(sem, arg, &type, &name, &shape)) return FALSE;
    struct StructDef* def = type == TYPE_STRUCT && !shape ? sem_find_struct(sem, name) : NULL;
    if (!struct_is_any_view(def))
      return sem_fail(sem, "layout_copy requires addressable views");
    if (i == 0 && sem_const_root(sem, arg))
      return sem_fail(sem, "layout_copy destination must be mutable");
    elements[i] = struct_is_split_view(def) ? TYPE_STRUCT : def->fields[0].type;
    names[i] = struct_is_split_view(def) ? split_view_record_tag(def) : def->fields[0].struct_name;
  }
  if (!sem_same_element(elements[0], names[0], elements[1], names[1]))
    return sem_fail(sem, "layout_copy requires matching nominal element types");
  if (!call->call.signature) {
    call->call.signature = sem_alloc(sem, sizeof(struct Ast));
    if (!call->call.signature) return sem_fail(sem, "out of memory resolving layout_copy");
    call->call.signature->kind = AST_FUNCTION;
  }
  call->call.signature->function.return_type = TYPE_BOOL;
  call->call.signature->function.nodiscard = TRUE;
  call->call.view_copy = TRUE;
  return TRUE;
}

internal b8 sem_layout_integer(struct Semantic* sem, struct Ast* expr, u64 limit,
                               const char* message, u64* out);

internal b8 sem_check_tail_mask(struct Semantic* sem, struct Ast* call) {
  if (call->call.arg_count != 2)
    return sem_fail(sem, "tail_mask requires a lane count and remaining extent");
  if (!call->call.tail_mask) {
    u64 lanes;
    if (!sem_layout_integer(sem, call->call.args[0], 64,
        "tail_mask lane count must be a positive compile-time integer at most 64", &lanes)) return FALSE;
    if (!type_valid_vector_lanes(lanes))
      return sem_fail(sem, "tail_mask lane count must be 3 or a power of two from 2 to 64");
    if (!call->call.signature) {
      call->call.signature = sem_alloc(sem, sizeof(struct Ast));
      if (!call->call.signature) return sem_fail(sem, "out of memory resolving tail_mask");
      call->call.signature->kind = AST_FUNCTION;
    }
    call->call.signature->function.return_type = type_mask((unsigned)lanes);
    call->call.signature->function.nodiscard = TRUE;
    call->call.tail_mask = TRUE;
  }
  return sem_check_expr(sem, call->call.args[1], TYPE_USIZE);
}

// Resolve an overload without speculative semantic checks or diagnostics.
// Infer each argument once; validate the winning signature normally afterward.
internal struct Ast* sem_select_overload(struct Semantic* sem, struct SemanticFunction* group,
                                         struct Ast* call) {
  if (!group->overload_next && !call->call.reverse_operator) return group->declaration;
  struct Ast* best = NULL;
  int best_cost = INT_MAX;
  b8 ambiguous = FALSE;
  b8 arity = FALSE;
  for (struct SemanticFunction* f = group; f; f = f->overload_next)
    if (f->declaration->function.parameter_count == call->call.arg_count) arity = TRUE;
  if (!arity) {
    sem_fail(sem, "no matching overload (argument count): %s", call->call.callee);
    return NULL;
  }
  struct OverloadArg { enum TypeKind type; const char* name; } small[16];
  struct OverloadArg* args = small;
  struct CompilerArenaMark mark = compiler_arena_mark(sem->frame_scratch);
  if (call->call.arg_count > 16) {
    if ((size_t)call->call.arg_count > SIZE_MAX / sizeof(*args)) {
      sem_fail(sem, "overload argument storage exceeds addressable range"); return NULL;
    }
    args = compiler_arena_alloc(sem->frame_scratch, (size_t)call->call.arg_count * sizeof(*args), FALSE);
    if (!args) { sem_fail(sem, "out of memory resolving overload"); return NULL; }
  }
  for (int i = 0; i < call->call.arg_count; i++) {
    if (!sem_matrix_argument(sem, call->call.args[i], &args[i].type, &args[i].name)) {
      compiler_arena_rewind(sem->frame_scratch, mark);
      return NULL;
    }
  }
  for (struct SemanticFunction* f = group; f; f = f->overload_next) {
    struct Ast* fn = f->declaration;
    if (fn->function.parameter_count != call->call.arg_count ||
        (call->call.reverse_operator && !fn->function.symmetric)) continue;
    int cost = 0;
    b8 viable = TRUE;
    for (int i = 0; i < call->call.arg_count; i++) {
      struct Parameter* p = &fn->function.parameters[i];
      struct Ast* arg = call->call.args[i];
      if (p->type == TYPE_STRUCT) {
        struct StructDef* def = sem_resolve_struct(sem, p->struct_name, p->struct_tagged);
        if (!def || args[i].type != TYPE_STRUCT || !args[i].name ||
            !sem_name_equal(def->name, args[i].name)) { viable = FALSE; break; }
        continue;
      }
      if (p->type == args[i].type) continue;
      b8 conversion;
      if (arg->kind == AST_INT)
        conversion = type_is_float(p->type) ? numeric_literal_fits_float(arg, p->type) :
          (type_is_integer(p->type) && type_literal_fits(p->type, arg->integer_magnitude, arg->integer_negative));
      else if (arg->kind == AST_FLOAT)
        conversion = type_is_float(p->type) && numeric_literal_fits_float(arg, p->type);
      else conversion = type_can_widen(args[i].type, p->type);
      if (!conversion) { viable = FALSE; break; }
      cost++;
    }
    if (!viable) continue;
    if (cost < best_cost) { best = fn; best_cost = cost; ambiguous = FALSE; }
    else if (cost == best_cost) ambiguous = TRUE;
  }
  compiler_arena_rewind(sem->frame_scratch, mark);
  sem->active_span = call->span;
  if (!best) { sem_fail(sem, "no matching overload: %s", call->call.callee); return NULL; }
  if (ambiguous) { sem_fail(sem, "ambiguous overload: %s", call->call.callee); return NULL; }
  return best;
}

internal b8 sem_check_call(struct Semantic* sem, struct Ast* call) {
  sem->active_span = call->span;
  if (!call->call.receiver && !call->call.indirect && call->call.callee && sem_type_alias(sem, call->call.callee)) {
    enum TypeKind target = sem_vector_constructor_type(sem, call);
    if (target != TYPE_INVALID) return sem_check_vector_constructor(sem, call, target);
  }
  if (sem_is_view_copy(sem, call)) return sem_check_view_copy(sem, call);
  if (sem_is_view_bind(sem, call)) return sem_check_view_bind(sem, call);
  enum MatrixConstruction transform = sem_matrix_transform_kind(sem, call);
  if (transform != MATRIX_CONSTRUCT_NONE) return sem_check_matrix_transform(sem, call, transform);
  if (sem_is_matrix_try_inverse(sem, call)) return sem_check_matrix_try_inverse(sem, call);
  if (sem_is_matrix_inverse(sem, call)) return sem_check_matrix_inverse(sem, call);
  if (sem_is_matrix_determinant(sem, call)) return sem_check_matrix_determinant(sem, call);
  if (sem_is_matrix_transpose(sem, call)) return sem_check_matrix_transpose(sem, call);
  if (call->call.asm_type) return sem_check_asm(sem, call);
  enum TypeKind constructor = sem_vector_constructor_type(sem, call);
  if (constructor != TYPE_INVALID) return sem_check_vector_constructor(sem, call, constructor);
  struct StructDef* matrix = sem_matrix_constructor_type(sem, call);
  if (matrix) return sem_check_matrix_constructor(sem, call, matrix);
  if (!call->call.receiver && !call->call.indirect) {
    enum AtomicOp op = atomic_op(call->call.callee);
    if (op) return sem_check_atomic(sem, call, op);
    if (strcmp(call->call.callee, "cpu_supports") == 0 &&
        !sem_find_function(sem, call->call.callee) && !sem_find_local(sem, call->call.callee) &&
        !(sem->method_owner && sem_find_field(sem->method_owner, call->call.callee)))
      return sem_check_cpu_supports(sem, call);
    if (strcmp(call->call.callee, "tail_mask") == 0 &&
        !sem_find_function(sem, call->call.callee) && !sem_find_local(sem, call->call.callee) &&
        !(sem->method_owner && sem_find_field(sem->method_owner, call->call.callee)))
      return sem_check_tail_mask(sem, call);
    if ((strcmp(call->call.callee, "vector_compress") == 0 ||
         strcmp(call->call.callee, "vector_expand") == 0) &&
        !sem_find_function(sem, call->call.callee) && !sem_find_local(sem, call->call.callee) &&
        !(sem->method_owner && sem_find_field(sem->method_owner, call->call.callee)))
      return sem_check_vector_compaction(sem, call);
    if (strcmp(call->call.callee, "select") == 0 &&
        !sem_find_function(sem, call->call.callee) && !sem_find_local(sem, call->call.callee) &&
        !(sem->method_owner && sem_find_field(sem->method_owner, call->call.callee)))
      return sem_check_vector_select(sem, call);
    if (strcmp(call->call.callee, "shuffle") == 0 &&
        !sem_find_function(sem, call->call.callee) && !sem_find_local(sem, call->call.callee) &&
        !(sem->method_owner && sem_find_field(sem->method_owner, call->call.callee)))
      return sem_check_vector_shuffle(sem, call);
    if (strcmp(call->call.callee, "fma") == 0 &&
        !sem_find_function(sem, call->call.callee) && !sem_find_local(sem, call->call.callee) &&
        !(sem->method_owner && sem_find_field(sem->method_owner, call->call.callee)))
      return sem_check_fma(sem, call);
    enum MathIntrinsic math = math_intrinsic_op(call->call.callee);
    if (math && !sem_find_function(sem, call->call.callee) && !sem_find_local(sem, call->call.callee) &&
        !(sem->method_owner && sem_find_field(sem->method_owner, call->call.callee)))
      return sem_check_math(sem, call, math);
    enum VectorReduction reduction = vector_reduction_op(call->call.callee);
    if (reduction && !sem_find_function(sem, call->call.callee) &&
        !sem_find_local(sem, call->call.callee) &&
        !(sem->method_owner && sem_find_field(sem->method_owner, call->call.callee)))
      return sem_check_vector_reduction(sem, call, reduction);
    if (vector_memory_op(call->call.callee) &&
        !sem_find_function(sem, call->call.callee) && !sem_find_local(sem, call->call.callee) &&
        !(sem->method_owner && sem_find_field(sem->method_owner, call->call.callee)))
      return sem_check_vector_memory(sem, call);
  }
  if (!call->call.indirect && !call->call.receiver && !call->call.signature) {
    struct SemanticLocal* local = sem_find_local(sem, call->call.callee);
    struct StructField* field = sem->method_owner && !sem_has_lexical_local(sem, call->call.callee)
      ? sem_find_field(sem->method_owner, call->call.callee) : NULL;
    if ((field && type_is_callback(field->type) && !field->is_pointer && !field->array_length) ||
        (!field && local && type_is_callback(local->type) && !local->array_length)) {
      struct Ast* target = sem_alloc(sem, sizeof(struct Ast));
      target->kind = AST_IDENT;
      target->span = call->span;
      target->name = call->call.callee;
      sem_lower_implicit_field(sem, target);
      call->call.indirect = target;
    }
  }
  if (call->call.receiver) {
    enum TypeKind type;
    const char* name;
    i64 shape;
    if (sem_const_root(sem, call->call.receiver)) return sem_fail(sem, "constant cannot be a mutable method receiver");
    if (!sem_resolve_place(sem, call->call.receiver, &type, &name, &shape)) return FALSE;
    if (type != TYPE_STRUCT || shape)
      return sem_fail(sem, "method call requires an addressable struct instance");
    struct StructDef* owner = sem_find_struct(sem, name);
    struct StructField* field = sem_find_field(owner, call->call.callee);
    if (field && type_is_callback(field->type) && !field->is_pointer && !field->array_length) {
      struct Ast* target = sem_alloc(sem, sizeof(struct Ast));
      target->kind = AST_FIELD;
      target->span = call->span;
      target->field.base = call->call.receiver;
      target->field.field = call->call.callee;
      call->call.indirect = target;
      call->call.receiver = NULL;
    } else {
      struct Ast* method = owner->method_index ? sem_name_get(owner->method_index, call->call.callee) : NULL;
      if (!owner->method_index && sem->function_count < SEM_NAME_INDEX_THRESHOLD) {
        for (int i = 0; i < sem->function_count; i++) {
          struct Ast* candidate = sem->functions[i].declaration;
          if (candidate->function.method_owner &&
              sem_name_equal(candidate->function.method_owner, name) &&
              sem_name_equal(candidate->function.method_name, call->call.callee)) {
            method = candidate;
            break;
          }
        }
      }
      if (!method) return sem_fail(sem, "unknown struct method: %s", call->call.callee);
      if (call->call.arg_count == INT_MAX || (size_t)call->call.arg_count + 1 > SIZE_MAX / sizeof(struct Ast*))
        return sem_fail(sem, "too many method arguments");
      struct Ast* address = sem_alloc(sem, sizeof(struct Ast));
      if (!address) return sem_fail(sem, "out of memory lowering method receiver");
      address->kind = AST_UNARY;
      address->span = call->call.receiver->span;
      address->unary.op = UN_ADDRESS_OF;
      address->unary.operand = call->call.receiver;
      // Parsed argument arrays are exact-sized, including zero arguments.
      struct Ast** args = sem_alloc(sem, ((size_t)call->call.arg_count + 1) * sizeof(*args));
      if (!args) return sem_fail(sem, "out of memory lowering method arguments");
      if (call->call.arg_count)
        memcpy(args + 1, call->call.args, (size_t)call->call.arg_count * sizeof(*args));
      args[0] = address;
      call->call.args = args;
      call->call.arg_count++;
      call->call.callee = method->function.name;
      call->call.receiver = NULL;
    }
  }
  struct Ast* declaration;
  if (call->call.indirect) {
    enum TypeKind type;
    if (!sem_infer_expr(sem, call->call.indirect, &type)) return FALSE;
    struct CallbackType* cb = sem_callback_type(sem, type);
    if (!cb) return sem_fail(sem, "indirect call requires a callback value");
    if (!sem_check_expr(sem, call->call.indirect, type)) return FALSE;
    call->call.callback_type = type;
    declaration = cb->signature;
  } else {
    struct SemanticFunction* function = sem_find_function(sem, call->call.callee);
    if (!function) return sem_fail(sem, "unknown function: %s", call->call.callee);
    declaration = sem_select_overload(sem, function, call);
    if (!declaration) return FALSE;
  }
  if (!sem_resolve_signature(sem, declaration)) return FALSE;
  if (sem->specialized_body && !sem->ct_steps && !sem_cpu_boundary_safe(declaration))
    return sem_fail(sem, "@cpu functions require scalar or pointer call boundaries");
  call->call.signature = declaration;
  if (call->call.arg_count != declaration->function.parameter_count)
    return sem_fail(sem, "wrong number of arguments to %s", call->call.callee);

  for (int i = 0; i < call->call.arg_count; i++) {
    struct Parameter* param = &declaration->function.parameters[i];
    if (param->array_length) {
      struct StructDef* def = param->type == TYPE_STRUCT
        ? sem_resolve_struct(sem, param->struct_name, param->struct_tagged) : NULL;
      if (param->type == TYPE_STRUCT && !def) return FALSE;
      if (!sem_check_pointer(sem, call->call.args[i], param->type,
          def ? def->name : NULL, param->array_length)) return FALSE;
    } else if (param->type == TYPE_STRUCT) {
      struct StructDef* def = sem_resolve_struct(sem,
        param->struct_name, param->struct_tagged);
      if (!def || !sem_check_struct_expr(sem, call->call.args[i], def->name))
        return FALSE;
    } else if (!sem_check_expr(sem, call->call.args[i], param->type))
      return FALSE;
  }
  return TRUE;
}

// Struct values are nominal: only the exact named type may be copied.
internal b8 sem_check_struct_expr(struct Semantic* sem, struct Ast* expr,
                                  const char* expected_name) {
  sem->active_span = expr->span;
  sem_lower_constant(sem, expr);
  if (expr->kind == AST_IDENT) {
    struct SemanticLocal* local = sem_find_local(sem, expr->name);
    if (local && local->immutable && local->type == TYPE_STRUCT && !local->array_length) {
      struct SourceSpan span = expr->span;
      *expr = *local->const_value; expr->span = span;
    }
  }
  if (!sem_lower_custom_operator(sem, expr)) return FALSE;
  if (expr->kind == AST_SWITCH_EXPR) return sem_check_switch_expr(sem, expr, TYPE_STRUCT, expected_name);
  if (expr->kind == AST_COMPTIME) return sem_fold_aggregate(sem, expr, TYPE_STRUCT, expected_name, 0);
  if (expr->kind == AST_STRUCT_LITERAL) {
    if (type_is_vector(expr->struct_literal.vector_type)) return sem_fail(sem, "incompatible struct types: vector is not a struct");
    if (expr->struct_literal.nominal_name &&
        strcmp(expr->struct_literal.nominal_name, expected_name) != 0)
      return sem_fail(sem, "incompatible struct types: expected %s, got %s",
        expected_name, expr->struct_literal.nominal_name);
    struct StructDef* def = sem_find_struct(sem, expected_name);
    if (struct_is_split_view(def)) return sem_fail(sem, "split view requires layout_bind or an identical descriptor copy");
    return def && sem_check_struct_fields(sem, def,
      expr->struct_literal.values, expr->struct_literal.count);
  }
  const char* actual_name = NULL;
  if (expr->kind == AST_BINARY && struct_is_native_matrix(sem_find_struct(sem, expected_name))) {
    enum TypeKind actual;
    if (!sem_matrix_binary(sem, expr, &actual, &actual_name)) return FALSE;
    if (actual != TYPE_STRUCT || !actual_name) return sem_fail(sem, "expected matrix value");
  } else if (expr->kind == AST_IDENT || expr->kind == AST_FIELD ||
      expr->kind == AST_INDEX) {
    enum TypeKind type;
    i64 array_length;
    if (!sem_resolve_access(sem, expr, &type, &actual_name, &array_length, TRUE)) return FALSE;
    if (array_length || type != TYPE_STRUCT)
      return sem_fail(sem, "expected struct value: %s", expected_name);
  } else if (expr->kind == AST_CALL) {
    if (!sem_check_call(sem, expr)) return FALSE;
    struct Ast* declaration = expr->call.signature;
    if (declaration->function.return_shape || declaration->function.return_type != TYPE_STRUCT)
      return sem_fail(sem, "expected struct value: %s", expected_name);
    struct StructDef* def = sem_resolve_struct(sem,
      declaration->function.return_struct_name,
      declaration->function.return_struct_tagged);
    if (!def) return FALSE;
    actual_name = def->name;
  } else {
    return sem_fail(sem, "expected struct value: %s", expected_name);
  }
  sem->active_span = expr->span;
  if (strcmp(expected_name, actual_name) != 0)
    return sem_fail(sem, "incompatible struct types: expected %s, got %s",
                    expected_name, actual_name);
  return TRUE;
}

// Identify raw pointer operands before ordinary scalar inference. This does
// not evaluate expressions. Invalid places are diagnosed by resolution.
internal b8 sem_pointer_candidate(struct Semantic* sem, struct Ast* expr, b8* result) {
  sem_lower_target(sem, expr);
  *result = FALSE;
  if (expr->kind == AST_CAST) {
    *result = shape_is_pointer(expr->type_expr.shape);
    return TRUE;
  }
  if (expr->kind == AST_NULL ||
      (expr->kind == AST_UNARY && expr->unary.op == UN_ADDRESS_OF)) {
    *result = TRUE;
    return TRUE;
  }
  if (expr->kind == AST_BINARY &&
      (expr->binary.op == BIN_ADD || expr->binary.op == BIN_SUB)) {
    if (!sem_pointer_candidate(sem, expr->binary.left, result)) return FALSE;
    if (*result && expr->binary.op == BIN_SUB) {
      b8 right;
      if (!sem_pointer_candidate(sem, expr->binary.right, &right)) return FALSE;
      if (right) *result = FALSE; // Pointer difference is a signed integer.
    }
    return TRUE;
  }
  if (expr->kind == AST_IDENT || expr->kind == AST_FIELD || expr->kind == AST_INDEX) {
    enum TypeKind type;
    const char* name;
    i64 length;
    if (!sem_resolve_access(sem, expr, &type, &name, &length, TRUE)) return FALSE;
    *result = shape_is_pointer(length);
  }
  if (expr->kind == AST_CALL) {
    if (!expr->call.receiver && !expr->call.indirect && strcmp(expr->call.callee, "print") == 0) return TRUE;
    if (!sem_check_call(sem, expr)) return FALSE;
    *result = shape_is_pointer(expr->call.signature->function.return_shape);
  }
  return TRUE;
}

internal b8 sem_layout_integer(struct Semantic* sem, struct Ast* expr, u64 limit,
                               const char* message, u64* out);

// Resolve the complete object type without generating or evaluating a value.
internal b8 sem_query_expression(struct Semantic* sem, struct Ast* query,
    enum TypeKind* type, const char** name, i64* shape) {
  struct Ast* operand = query->type_expr.operand;
  *name = NULL;
  *shape = ARRAY_SCALAR;
  sem->active_span = operand->span;
  sem_lower_implicit_field(sem, operand);
  sem_lower_constant(sem, operand);
  sem_lower_target(sem, operand);
  if (operand->kind == AST_STRUCT_LITERAL && operand->struct_literal.nominal_name) {
    *type = TYPE_STRUCT;
    *name = operand->struct_literal.nominal_name;
    return TRUE;
  }
  if (query->type_expr.ambiguous_name) {
    struct Ast* ident = operand->kind == AST_INDEX ? operand->index.base : operand;
    sem_lower_implicit_field(sem, ident);
    if (ident->kind == AST_IDENT && !sem_find_local(sem, ident->name)) {
      struct CallbackType* cb = sem_callback_name(sem, ident->name);
      struct EnumDef* en = sem_enum_name(sem, ident->name);
      struct TypeAlias* declared = sem_type_alias(sem, ident->name);
      if (declared) {
        *type = declared->type;
        *shape = declared->shape;
        *name = declared->struct_name;
      } else if (cb) *type = cb->type;
      else if (en) *type = en->type;
      else {
        struct StructDef* def = sem_find_struct_alias(sem, ident->name);
        enum TypeKind alias = type_game_vector_alias(ident->name, strlen(ident->name));
        if (!def && alias != TYPE_INVALID) *type = alias;
        else {
          if (!def) def = sem_resolve_struct(sem, ident->name, FALSE);
          if (!def) return FALSE;
          *type = TYPE_STRUCT;
          *name = def->name;
        }
      }
      if (operand->kind == AST_INDEX) {
        if (*shape) return sem_fail(sem, "Additional suffixes on shaped aliases are not supported yet");
        struct Ast* length = operand->index.offset;
        u64 value;
        if (!sem_layout_integer(sem, length, ARRAY_POINTER_TAG - 1,
              "Array length must be a positive representable integer", &value)) return FALSE;
        *shape = (i64)value;
      }
      return TRUE;
    }
  }
  if (operand->kind == AST_IDENT || operand->kind == AST_INDEX ||
      operand->kind == AST_FIELD) {
    if (!sem_resolve_access(sem, operand, type, name, shape, TRUE)) return FALSE;
    // Borrowed array parameters are pointer-backed, not owned array objects.
    if (operand->kind == AST_IDENT && *shape &&
        sem_find_local(sem, operand->name)->borrowed && !shape_is_pointer(*shape))
      *shape = ARRAY_RAW_POINTER;
    return TRUE;
  }
  if (operand->kind == AST_CALL) {
    if (!operand->call.receiver && !operand->call.indirect && strcmp(operand->call.callee, "print") == 0)
      return sem_fail(sem, "print cannot be used as an expression");
    if (!sem_check_call(sem, operand)) return FALSE;
    struct Ast* fn = operand->call.signature;
    *type = fn->function.return_type;
    *shape = fn->function.return_shape;
    if (*type == TYPE_STRUCT) {
      struct StructDef* def = sem_resolve_struct(sem, fn->function.return_struct_name,
                                                fn->function.return_struct_tagged);
      if (!def) return FALSE;
      *name = def->name;
    }
    return TRUE;
  }
  if (operand->kind == AST_NULL)
    return sem_fail(sem, "null requires a raw pointer context");
  b8 pointer;
  if (!sem_pointer_candidate(sem, operand, &pointer)) return FALSE;
  if (pointer) return sem_pointer_expr(sem, operand, type, name, shape);
  return sem_infer_expr(sem, operand, type) && sem_check_expr(sem, operand, *type);
}

// View layout queries are type-only with respect to the descriptor. The
// requested length is a runtime usize, independent of the current binding.
internal b8 sem_check_view_layout_query(struct Semantic* sem, struct Ast* expr) {
  if (!expr->type_expr.resolved) {
    struct Ast* operand = expr->type_expr.operand;
    if (operand->kind != AST_IDENT && operand->kind != AST_FIELD && operand->kind != AST_INDEX)
      return sem_fail(sem, "layout query requires an addressable view");
    enum TypeKind type; const char* name; i64 shape;
    if (!sem_resolve_access(sem, operand, &type, &name, &shape, TRUE)) return FALSE;
    struct StructDef* def = type == TYPE_STRUCT && !shape ? sem_find_struct(sem, name) : NULL;
    if (!struct_is_any_view(def))
      return sem_fail(sem, "layout query requires an addressable view");
    struct StructField* element = &def->fields[0];
    expr->type_expr.type = struct_is_split_view(def) ? TYPE_STRUCT : element->type;
    expr->type_expr.struct_name = struct_is_split_view(def) ? def->name : element->struct_name;
    expr->type_expr.tagged = TRUE;
    expr->type_expr.shape = ARRAY_SCALAR;
    expr->type_expr.resolved = TRUE;
  }
  return expr->kind != AST_LAYOUT_SIZE ||
    sem_check_expr(sem, expr->type_expr.length_expr, TYPE_USIZE);
}

internal b8 sem_check_type_query(struct Semantic* sem, struct Ast* expr) {
  if (expr->type_expr.resolved) return TRUE;
  if (expr->kind == AST_OFFSET) {
    if (expr->type_expr.type != TYPE_STRUCT)
      return sem_fail(sem, "offset requires a struct type");
    struct StructDef* def = sem_resolve_struct(sem, expr->type_expr.struct_name,
                                              expr->type_expr.tagged);
    if (!def) return FALSE;
    struct StructField* field = sem_find_field(def, expr->type_expr.offset_field);
    if (!field) return sem_fail(sem, "unknown struct field: %s", expr->type_expr.offset_field);
    expr->type_expr.offset_index = (u32)(field - def->fields);
    expr->type_expr.struct_name = def->name;
    expr->type_expr.tagged = TRUE;
    expr->type_expr.resolved = TRUE;
    return TRUE;
  }
  enum TypeKind type = expr->type_expr.type;
  i64 shape = expr->type_expr.shape;
  const char* name = NULL;
  if (expr->type_expr.operand) {
    if (!sem_query_expression(sem, expr, &type, &name, &shape)) return FALSE;
  } else if (type == TYPE_STRUCT) {
    struct StructDef* def = sem_resolve_struct(sem, expr->type_expr.struct_name,
                                              expr->type_expr.tagged);
    if (!def) return FALSE;
    name = def->name;
  }
  if (expr->type_expr.length_expr) {
    u64 value;
    if (!sem_layout_integer(sem, expr->type_expr.length_expr, ARRAY_POINTER_TAG - 1,
          "Array length must be a positive representable integer", &value)) return FALSE;
    shape = (i64)value;
  }
  if (type == TYPE_VOID && !shape_is_pointer(shape) && !shape_is_pointer_array(shape))
    return sem_fail(sem, "type query requires a complete object type");
  if (!sem_check_array_size(sem, type, name, shape)) return FALSE;
  // Code generation only needs this canonical type, never the operand AST.
  expr->type_expr.type = type;
  expr->type_expr.shape = shape;
  expr->type_expr.struct_name = (char*)name;
  expr->type_expr.tagged = TRUE;
  expr->type_expr.resolved = TRUE;
  return TRUE;
}

// Resolve only a type spelling, never evaluate an object or a function call.
internal b8 sem_type_info_operand(struct Semantic* sem, struct Ast* expr,
                                    struct StructDef** def) {
  *def = NULL;
  if (expr->type_expr.type == TYPE_STRUCT) {
    *def = sem_resolve_struct(sem, expr->type_expr.struct_name, expr->type_expr.tagged);
    if (!*def) return FALSE;
  }
  return sem_check_array_size(sem, expr->type_expr.type,
      *def ? (*def)->name : NULL, expr->type_expr.shape);
}

internal b8 sem_fold_type_info(struct Semantic* sem, struct Ast* expr) {
  struct StructDef* def;
  if (!sem_type_info_operand(sem, expr, &def)) return FALSE;
  enum TypeKind type = expr->type_expr.type;
  i64 shape = expr->type_expr.shape;
  enum TypeKind result = TYPE_BOOL;
  u64 bits = 0;
  switch (expr->type_expr.offset_index) {
    case TYPE_INFO_INTEGER: bits = !shape && type_is_integer(type); break;
    case TYPE_INFO_FLOAT: bits = !shape && type_is_float(type); break;
    case TYPE_INFO_BOOL: bits = !shape && type == TYPE_BOOL; break;
    case TYPE_INFO_SIMD: bits = !shape && type_is_vector(type) && !type_is_mask(type); break;
    case TYPE_INFO_MASK: bits = !shape && type_is_mask(type); break;
    case TYPE_INFO_POINTER: bits = shape_is_pointer(shape); break;
    case TYPE_INFO_ARRAY: bits = shape > 0; break;
    case TYPE_INFO_STRUCT: bits = !shape && def && !def->is_union; break;
    case TYPE_INFO_UNION: bits = !shape && def && def->is_union; break;
    case TYPE_INFO_ENUM: bits = !shape && type_is_enum(type); break;
    case TYPE_INFO_DISTINCT: bits = !shape && type_is_distinct(type); break;
    case TYPE_INFO_LANES:
      if (shape || !type_is_vector(type))
        return sem_fail(sem, "lane_count requires a SIMD or mask type");
      result = TYPE_USIZE; bits = type_vector_lanes(type); break;
    case TYPE_INFO_FIELDS:
      if (shape || !def || struct_is_native_matrix(def) || struct_is_any_view(def) || struct_is_split_layout(def))
        return sem_fail(sem, "field_count requires an ordinary struct or union type");
      result = TYPE_USIZE; bits = (u64)def->field_count; break;
    case TYPE_INFO_SAME: {
      struct Ast* rhs = expr->type_expr.operand;
      struct StructDef* other;
      if (!sem_type_info_operand(sem, rhs, &other)) return FALSE;
      bits = type == rhs->type_expr.type && shape == rhs->type_expr.shape && def == other;
      break;
    }
    default: return sem_fail(sem, "unknown type information query");
  }
  // Existing constant representation handles both runtime contexts and comptime.
  expr->kind = AST_COMPTIME_VALUE;
  expr->comptime.operand = NULL;
  expr->comptime.type = result;
  expr->comptime.bits = bits;
  return TRUE;
}

// Bitcasts deliberately exclude masks, enums, pointers and aggregate storage.
// Numeric scalar and vector types have no padding bits in LLVM's value type.
internal unsigned bitcast_width(enum TypeKind type) {
  unsigned lanes = 1;
  if (type_is_vector(type)) {
    lanes = type_vector_lanes(type);
    type = type_vector_element(type);
  }
  if (!type_is_numeric(type)) return 0;
  return lanes * (type_is_float(type) ? (type == TYPE_R32 ? 32 : 64) : (unsigned)type_width(type));
}

internal b8 sem_check_bitcast(struct Semantic* sem, struct Ast* expr) {
  unsigned target_width = bitcast_width(expr->type_expr.type);
  if (expr->type_expr.shape || !target_width)
    return sem_fail(sem, "bitcast target must be a numeric scalar or vector");
  enum TypeKind source;
  struct Ast* operand = expr->type_expr.operand;
  if (!sem_infer_expr(sem, operand, &source)) return FALSE;
  unsigned source_width = bitcast_width(source);
  if (!source_width)
    return sem_fail(sem, "bitcast source must be a numeric scalar or vector");
  if (source_width != target_width)
    return sem_fail(sem, "bitcast requires equal total bit widths (%u and %u)", source_width, target_width);
  return sem_check_expr(sem, operand, source);
}

internal b8 sem_check_cast(struct Semantic* sem, struct Ast* expr) {
  if (expr->type_expr.reinterpret_bits) return sem_check_bitcast(sem, expr);
  struct Ast* operand = expr->type_expr.operand;
  enum TypeKind target = expr->type_expr.type;
  i64 shape = expr->type_expr.shape;
  if (shape > 0 || (!shape && !type_is_numeric(target) && !type_is_enum(target) && !type_is_distinct(target) && !type_is_vector(target)))
    return sem_fail(sem, "cast target must be a numeric type or raw pointer");
  if (target == TYPE_STRUCT && !sem_resolve_struct(sem,
      expr->type_expr.struct_name, expr->type_expr.tagged)) return FALSE;
  b8 pointer;
  if (!sem_pointer_candidate(sem, operand, &pointer)) return FALSE;
  if (operand->kind == AST_IDENT || operand->kind == AST_FIELD || operand->kind == AST_INDEX) {
    enum TypeKind type;
    const char* name;
    i64 length;
    if (!sem_resolve_access(sem, operand, &type, &name, &length, TRUE)) return FALSE;
    pointer = length != 0;
  }
  if (pointer) {
    if (operand->kind == AST_NULL)
      return shape_is_pointer(shape) ? TRUE : sem_fail(sem, "null cast requires a pointer target");
    enum TypeKind type;
    const char* name;
    i64 length;
    if (!sem_pointer_expr(sem, operand, &type, &name, &length)) return FALSE;
    if (shape_is_pointer(shape) || target == TYPE_U64 || target == TYPE_USIZE) return TRUE;
    return sem_fail(sem, "pointer cast requires a pointer or u64 target");
  }
  enum TypeKind source;
  if (!sem_infer_expr(sem, operand, &source) || !sem_check_expr(sem, operand, source)) return FALSE;
  if (shape_is_pointer(shape)) {
    if (source == TYPE_U64 || source == TYPE_USIZE) return TRUE;
    return sem_fail(sem, "integer-to-pointer cast requires u64");
  }
  if (type_is_mask(target) || type_is_mask(source)) {
    if (source == target) return TRUE;
    return sem_fail(sem, "mask casts require identical mask types; use select for numeric conversion");
  }
  if (type_is_vector(target)) {
    if (type_is_vector(source)) {
      if (type_vector_lanes(source) != type_vector_lanes(target))
        return sem_fail(sem, "vector cast requires identical lane counts");
      return TRUE;
    }
    if (!type_is_numeric(source))
      return sem_fail(sem, "vector broadcast requires a numeric scalar source");
    return TRUE;
  }
  if (type_is_vector(source))
    return sem_fail(sem, "vector-to-scalar cast requires explicit lane selection");
  if (type_is_distinct(source) || type_is_distinct(target)) {
    if (source == target || (type_is_distinct(source) && type_is_integer(target)) ||
        (type_is_integer(source) && type_is_distinct(target))) return TRUE;
    return sem_fail(sem, "distinct type cast requires an integer or the same distinct type");
  }
  if (type_is_enum(source) || type_is_enum(target)) {
    if (source == target || (type_is_enum(source) && type_is_integer(target)) ||
        (type_is_integer(source) && type_is_enum(target))) return TRUE;
    return sem_fail(sem, "enum cast requires an integer or the same enum type");
  }
  if (!type_is_numeric(source)) return sem_fail(sem, "numeric cast requires a numeric source");
  return TRUE;
}

internal b8 sem_callback_candidate(struct Semantic* sem, struct Ast* expr, enum TypeKind* result) {
  *result = TYPE_INVALID;
  sem_lower_implicit_field(sem, expr);
  sem_lower_target(sem, expr);
  if (expr->kind == AST_FUNCTION_REF) { *result = expr->function_ref.type; return TRUE; }
  if (expr->kind == AST_IDENT || expr->kind == AST_FIELD || expr->kind == AST_INDEX) {
    if (expr->kind == AST_IDENT && !sem_find_local(sem, expr->name)) return TRUE;
    const char* name;
    i64 shape;
    enum TypeKind type;
    if (!sem_resolve_access(sem, expr, &type, &name, &shape, TRUE)) return FALSE;
    if (!shape && type_is_callback(type)) *result = type;
  } else if (expr->kind == AST_CALL && (expr->call.receiver || expr->call.indirect || strcmp(expr->call.callee, "print") != 0)) {
    if (!sem_check_call(sem, expr)) return FALSE;
    struct Ast* sig = expr->call.signature;
    if (!sig->function.return_shape && type_is_callback(sig->function.return_type))
      *result = sig->function.return_type;
  }
  return TRUE;
}

internal b8 sem_callback_binary(struct Semantic* sem, struct Ast* expr, b8* handled) {
  *handled = FALSE;
  if (expr->binary.op != BIN_EQUAL && expr->binary.op != BIN_NOT_EQUAL) return TRUE;
  enum TypeKind left, right;
  if (!sem_callback_candidate(sem, expr->binary.left, &left) ||
      !sem_callback_candidate(sem, expr->binary.right, &right)) return FALSE;
  if (!left && !right) return TRUE;
  enum TypeKind type = left ? left : right;
  if (!sem_check_expr(sem, expr->binary.left, type) ||
      !sem_check_expr(sem, expr->binary.right, type)) return FALSE;
  expr->kind = AST_CALLBACK_EQUAL;
  expr->binary.callback_type = type;
  *handled = TRUE;
  return TRUE;
}

internal b8 sem_pointer_binary(struct Semantic* sem, struct Ast* expr, b8* handled,
                               enum TypeKind* result) {
  *handled = FALSE;
  if (!sem_callback_binary(sem, expr, handled)) return FALSE;
  if (*handled) { *result = TYPE_BOOL; return TRUE; }
  enum BinaryOp op = expr->binary.op;
  if (!sem_comparison(op) && op != BIN_SUB) return TRUE;
  struct Ast* left = expr->binary.left;
  struct Ast* right = expr->binary.right;
  b8 lp, rp;
  if (!sem_pointer_candidate(sem, left, &lp) ||
      !sem_pointer_candidate(sem, right, &rp)) return FALSE;
  if (!lp && !rp) return TRUE;
  // Pointer minus integer is a pointer expression, not a difference.
  if (op == BIN_SUB && lp && !rp) return TRUE;
  *handled = TRUE;
  *result = op == BIN_SUB ? TYPE_ISIZE : TYPE_BOOL;
  if (op != BIN_EQUAL && op != BIN_NOT_EQUAL) {
    if (!lp || !rp || left->kind == AST_NULL || right->kind == AST_NULL)
      return sem_fail(sem, "pointer subtraction or ordering requires compatible raw pointers");
    enum TypeKind lt, rt;
    const char *ln, *rn;
    i64 ls, rs;
    if (!sem_pointer_expr(sem, left, &lt, &ln, &ls) ||
        !sem_pointer_expr(sem, right, &rt, &rn, &rs)) return FALSE;
    if (!shape_is_pointer(ls) || !shape_is_pointer(rs) || ls != rs ||
        !sem_same_element(lt, ln, rt, rn))
      return sem_fail(sem, "incompatible pointer element types");
    if (op == BIN_SUB && lt == TYPE_VOID && ls == ARRAY_RAW_POINTER)
      return sem_fail(sem, "pointer subtraction requires a complete pointed-to type");
    return TRUE;
  }
  if (!lp || !rp || (left->kind == AST_NULL && right->kind == AST_NULL))
    return sem_fail(sem, "pointer equality requires compatible raw pointers or null");
  enum TypeKind type;
  const char* name;
  i64 length;
  struct Ast* typed = left->kind == AST_NULL ? right : left;
  struct Ast* other = typed == left ? right : left;
  if (!sem_pointer_expr(sem, typed, &type, &name, &length)) return FALSE;
  if (!shape_is_pointer(length))
    return sem_fail(sem, "pointer equality requires raw pointers");
  return sem_check_pointer(sem, other, type, name, length);
}

// Inference is used for print() and for selecting comparison operand widths.
// Ordinary arithmetic assignments keep Ultima's existing destination-width rule.
internal b8 sem_check_shift_amount(struct Semantic* sem, struct Ast* expr,
                                    enum TypeKind type, enum TypeKind left) {
  if (!type_is_integer(type)) return sem_fail(sem, "shift count requires integer type");
  if (expr->kind == AST_INT &&
      (expr->integer_negative || expr->integer_magnitude >= (u64)type_width(left))) {
    sem->active_span = expr->span;
    return sem_fail(sem, "shift count out of range");
  }
  return sem_check_expr(sem, expr, type);
}

// Evaluate typed expressions in isolated compile-time function frames.
// Use unsigned bit patterns so host C signed overflow never affects results.
internal int ct_width(enum TypeKind type) {
  return type == TYPE_BOOL ? 1 : type == TYPE_CHAR ? 8 : type_width(type);
}

internal b8 ct_type(enum TypeKind type) {
  return ct_width(type) != 0 || type_is_float(type);
}

internal u64 ct_mask(enum TypeKind type) {
  int width = ct_width(type);
  return width == 64 ? UINT64_MAX : (1ULL << width) - 1;
}

internal b8 ct_negative(u64 bits, enum TypeKind type) {
  return type_is_signed(type_representation(type)) && (bits & (1ULL << (ct_width(type) - 1))) != 0;
}

internal u64 ct_convert(u64 bits, enum TypeKind from, enum TypeKind to) {
  if (ct_negative(bits, from)) bits |= ~ct_mask(from);
  return bits & ct_mask(to);
}

// Scalar slots carry the exact native-width representation, including f32
// NaN payloads. Conversion to a host floating value is for arithmetic only.
internal u64 ct_float_bits(float value) {
  u32 bits;
  memcpy(&bits, &value, sizeof(bits));
  return bits;
}

internal float ct_float(u64 bits) {
  u32 raw = (u32)bits;
  float value;
  memcpy(&value, &raw, sizeof(value));
  return value;
}

internal u64 ct_real_bits(double value, enum TypeKind type) {
  if (type == TYPE_R32) return ct_float_bits((float)value);
  u64 bits;
  memcpy(&bits, &value, sizeof(bits));
  return bits;
}

internal double ct_real(u64 bits, enum TypeKind type) {
  if (type == TYPE_R32) return (double)ct_float(bits);
  double value;
  memcpy(&value, &bits, sizeof(value));
  return value;
}

internal b8 ct_convert_value(struct Semantic* sem, u64 bits, enum TypeKind from,
                              enum TypeKind to, u64* out) {
  if (from == to) { *out = bits; return TRUE; }
  if (type_is_float(to)) {
    if (type_is_float(from)) {
      double value = ct_real(bits, from);
      *out = ct_real_bits(value, to);
    } else {
      b8 negative = ct_negative(bits, from);
      u64 magnitude = negative ? (0ULL - bits) & ct_mask(from) : bits;
      double value = to == TYPE_R32 ? (double)(float)magnitude : (double)magnitude;
      *out = ct_real_bits(negative ? -value : value, to);
    }
    return TRUE;
  }
  if (type_is_float(from)) {
    double value = ct_real(bits, from);
    double power = (double)(1ULL << (type_width(to) - 1));
    double minimum = type_is_signed(to) ? -power : 0.0;
    double maximum = type_is_signed(to) ? power : power * 2.0;
    double lower = minimum - 1.0;
    if (!(value < maximum && (lower == minimum ? value >= lower : value > lower)))
      return sem_fail(sem, "floating-point cast out of range in comptime expression");
    *out = (type_is_signed(to) ? (u64)(i64)value : (u64)value) & ct_mask(to);
    return TRUE;
  }
  *out = ct_convert(bits, from, to);
  return TRUE;
}

internal b8 ct_step(struct Semantic* sem, struct SourceSpan span) {
  sem->active_span = span;
  if (!sem->ct_steps || !*sem->ct_steps)
    return sem_fail(sem, "comptime evaluation step limit exceeded");
  --*sem->ct_steps;
  return TRUE;
}

internal b8 ct_call(struct Semantic* sem, struct Ast* expr, enum TypeKind expected, u64* out);
internal b8 ct_call_impl(struct Semantic* sem, struct Ast* expr, enum TypeKind expected, u64* out, u64* aggregate, const u64* receiver);
internal b8 ct_vector(struct Semantic* sem, struct Ast* expr, enum TypeKind type, u64* out);
internal b8 ct_aggregate_type(enum TypeKind type) { return type == TYPE_STRUCT || type_is_vector(type); }
internal b8 ct_eval(struct Semantic* sem, struct Ast* expr, enum TypeKind expected, u64* out);
internal b8 ct_checked_expr(struct Semantic* sem, struct Ast* expr, enum TypeKind type, u64* out);
internal b8 sem_check_stmt(struct Semantic* sem, struct Ast* stmt);

internal b8 ct_charge(struct Semantic* sem, u64 count) {
  if (!sem->ct_steps || count > *sem->ct_steps)
    return sem_fail(sem, "comptime evaluation step limit exceeded");
  *sem->ct_steps -= count;
  return TRUE;
}

internal u64* ct_alloc(struct Semantic* sem, u64 count) {
  if (!count || !ct_charge(sem, count)) return NULL;
  if (count > SIZE_MAX / sizeof(u64)) { sem_fail(sem, "out of memory creating comptime aggregate"); return NULL; }
  u64* data = compiler_arena_alloc(sem->ct_allocations, (size_t)count * sizeof(u64), FALSE);
  if (!data) sem_fail(sem, "out of memory creating comptime aggregate");
  return data;
}

// Slots are evaluator scalar values, not target byte layout.
internal b8 ct_slots(struct Semantic* sem, enum TypeKind type, const char* name, i64 length, u64* out) {
  if (length < 0 || shape_is_pointer_array(length)) return sem_fail(sem, "comptime aggregates cannot contain pointers");
  u64 count = 1;
  if (type == TYPE_STRUCT) {
    struct StructDef* def = sem_find_struct(sem, name);
    if (!def) return sem_fail(sem, "unknown comptime struct type");
    if (def->is_union) return sem_fail(sem, "comptime union values are not supported yet");
    count = 0;
    for (int i = 0; i < def->field_count; i++) {
      struct StructField* field = &def->fields[i];
      struct StructDef* nested = field->type == TYPE_STRUCT ? sem_resolve_struct(sem, field->struct_name, field->struct_tagged) : NULL;
      u64 slots;
      if (field->type == TYPE_STRUCT && !nested) return FALSE;
      if (!ct_slots(sem, field->type, nested ? nested->name : NULL,
            field->array_length ? field->array_length : shape_pointer(field->is_pointer), &slots)) return FALSE;
      if (slots > 100000 - count) return sem_fail(sem, "comptime aggregate exceeds slot limit");
      count += slots;
    }
  } else if (type_is_vector(type)) count = type_vector_lanes(type);
  else if (!ct_type(type)) return sem_fail(sem, "comptime aggregate requires scalar fields or elements");
  if (!count || (length > 0 && (u64)shape_array_total(length) > 100000 / count)) return sem_fail(sem, "comptime aggregate exceeds slot limit");
  *out = count * (length > 0 ? (u64)shape_array_total(length) : 1);
  return TRUE;
}

internal b8 ct_aggregate(struct Semantic* sem, struct Ast* expr, enum TypeKind type, const char* name, i64 shape, u64* out);

internal b8 ct_place(struct Semantic* sem, struct Ast* expr, enum TypeKind* type, const char** name, i64* shape, u64** data) {
  if (!ct_step(sem, expr->span)) return FALSE;
  if (expr->kind == AST_IDENT) {
    struct SemanticLocal* local = sem_find_local(sem, expr->name);
    if (!local || (!local->immutable && (!sem->ct_frame || local->file_scope)) || local->persistent ||
        (local->borrowed && (local->array_length <= 0 || !local->ct_data)))
      return sem_fail(sem, "comptime aggregate requires an automatic frame local");
    *type = local->type; *name = local->struct_name; *shape = local->array_length;
    *data = local->ct_data ? local->ct_data : &local->ct_bits;
    return TRUE;
  }
  if (expr->kind == AST_INDEX) {
    if (ast_is_aosoa_column(expr->index.base)) {
      struct Ast* column = expr->index.base;
      if (ast_is_split_vector(expr)) return sem_fail(sem, "split vector is not a contiguous comptime place");
      if (!ct_place(sem, ast_aosoa_column_owner(column), type, name, shape, data)) return FALSE;
      struct StructDef* wrapper = sem_find_struct(sem, *name);
      if (struct_is_split_view(wrapper)) return sem_fail(sem, "split view backing storage is runtime-only");
      if (*shape || *type != TYPE_STRUCT ||
          !(struct_is_native_aosoa(wrapper) || struct_is_component_aosoa(wrapper)))
        return sem_fail(sem, "invalid comptime AoSoA selection");
      struct StructDef* block = sem_find_struct(sem, wrapper->fields[0].struct_name);
      struct Ast* path[AOSOA_COLUMN_PATH_MAX];
      unsigned count = ast_aosoa_column_path(column, path);
      u64 index, block_slots, stride;
      enum TypeKind index_type;
      if (!sem_infer_expr(sem, expr->index.offset, &index_type) || !type_is_integer(index_type) ||
          !ct_checked_expr(sem, expr->index.offset, index_type, &index)) return FALSE;
      if (ct_negative(index, index_type) || index >= (u64)wrapper->aosoa_count)
        return sem_fail(sem, "array index out of bounds in comptime expression");
      if (!count || !block || !ct_slots(sem, TYPE_STRUCT, block->name, 0, &block_slots)) return FALSE;
      struct StructDef* group = block;
      struct StructField* selected = NULL;
      for (unsigned n = count; n > 0; n--) {
        unsigned ordinal = path[n - 1]->field.ordinal;
        if (!group || !ordinal || ordinal > (unsigned)group->field_count)
          return sem_fail(sem, "invalid comptime AoSoA field path");
        for (unsigned i = 0; i + 1 < ordinal; i++) {
          struct StructField* field = &group->fields[i];
          if (!ct_slots(sem, field->type, field->struct_name, field->array_length, &stride)) return FALSE;
          *data += stride;
        }
        selected = &group->fields[ordinal - 1];
        group = selected->type == TYPE_STRUCT ? sem_find_struct(sem, selected->struct_name) : NULL;
      }
      if (!selected || selected->array_length <= 0 || selected->type == TYPE_STRUCT)
        return sem_fail(sem, "invalid comptime AoSoA leaf");
      u64 width = (u64)selected->array_length;
      *data += (index / width) * block_slots;
      if (!ct_slots(sem, selected->type, NULL, 0, &stride)) return FALSE;
      *data += (index % width) * stride;
      *type = selected->type; *name = NULL; *shape = 0;
      return TRUE;
    }
    if (!ct_place(sem, expr->index.base, type, name, shape, data)) return FALSE;
    if (!*shape && *type == TYPE_STRUCT && *name && !expr->index.explicit_deref) {
      struct StructDef* def = sem_find_struct(sem, *name);
      if (struct_is_native_matrix(def)) {
        *shape = def->field_count;
        *type = def->fields[0].type;
        *name = NULL;
      }
    }
    if (!*shape && type_is_vector(*type)) {
      *shape = (i64)type_vector_lanes(*type);
      *type = type_vector_element(*type);
    }
    if (*shape <= 0) return sem_fail(sem, "comptime indexing requires a bounded array");
    enum TypeKind index_type;
    u64 index, stride;
    if (!sem_infer_expr(sem, expr->index.offset, &index_type) || !type_is_integer(index_type)) return sem_fail(sem, "array index must be an integer");
    if (!ct_checked_expr(sem, expr->index.offset, index_type, &index)) return FALSE;
    if (ct_negative(index, index_type) || index >= (u64)shape_array_count(*shape)) return sem_fail(sem, "array index out of bounds in comptime expression");
    i64 child = shape_deref(*shape);
    if (!ct_slots(sem, *type, *name, child, &stride)) return FALSE;
    *data += index * stride; *shape = child;
    return TRUE;
  }
  if (expr->kind == AST_FIELD) {
    if (expr->field.aggregate_source) {
      u64 slots;
      *type = TYPE_STRUCT; *name = expr->field.aggregate_source; *shape = 0;
      if (!ct_slots(sem, *type, *name, 0, &slots)) return FALSE;
      *data = ct_alloc(sem, slots);
      if (!*data || !ct_aggregate(sem, expr->field.base, *type, *name, 0, *data)) return FALSE;
    } else if (!ct_place(sem, expr->field.base, type, name, shape, data)) return FALSE;
    if (!*shape && type_is_vector(*type)) {
      int lane = type_vector_component(*type, expr->field.field);
      if (lane < 0) return sem_fail(sem, "invalid named vector component: %s", expr->field.field);
      *data += lane;
      *type = type_vector_element(*type);
      return TRUE;
    }
    if (*type != TYPE_STRUCT || *shape) return sem_fail(sem, "comptime field requires a struct value");
    struct StructDef* def = sem_find_struct(sem, *name);
    struct StructField* member = sem_find_field(def, expr->field.field);
    if (!member) return sem_fail(sem, "unknown comptime struct field");
    for (int i = 0; i <= member - def->fields; i++) {
      struct StructField* field = &def->fields[i];
      struct StructDef* nested = field->type == TYPE_STRUCT ? sem_resolve_struct(sem, field->struct_name, field->struct_tagged) : NULL;
      if (field->type == TYPE_STRUCT && !nested) return FALSE;
      const char* field_name = nested ? nested->name : NULL;
      u64 slots;
      if (!ct_slots(sem, field->type, field_name,
            field->array_length ? field->array_length : shape_pointer(field->is_pointer), &slots)) return FALSE;
      if (field == member) {
        *type = field->type; *name = field_name;
        *shape = field->array_length ? field->array_length : shape_pointer(field->is_pointer); return TRUE;
      }
      *data += slots;
    }
    return sem_fail(sem, "unknown comptime struct field");
  }
  return sem_fail(sem, "comptime requires an owned aggregate place");
}

// Resolve one logical record without treating its separated fields as an address.
internal b8 ct_soa_selection(struct Semantic* sem, struct Ast* expr,
    struct StructDef** def, u64** data, u64* index) {
  enum TypeKind type, index_type; const char* name; i64 shape;
  if (expr->index.soa_source && struct_is_split_view(sem_find_struct(sem, expr->index.soa_source)))
    return sem_fail(sem, "split view backing storage is runtime-only");
  struct Ast* column = expr->index.base;
  b8 nested = ast_is_aosoa_column(column);
  if (!ct_place(sem, nested ? ast_aosoa_column_owner(column) : column,
      &type, &name, &shape, data)) return FALSE;
  *def = sem_find_struct(sem, name);
  b8 blocked = struct_is_native_aosoa(*def) || struct_is_component_aosoa(*def);
  if (shape || type != TYPE_STRUCT || (!blocked && !struct_is_native_soa(*def)) || !(*def)->field_count)
    return sem_fail(sem, "invalid comptime split record selection");
  u64 bound = (u64)(blocked ? (*def)->aosoa_count : (*def)->fields[0].array_length);
  if (!sem_infer_expr(sem, expr->index.offset, &index_type) ||
      !ct_checked_expr(sem, expr->index.offset, index_type, index)) return FALSE;
  if (ct_negative(*index, index_type) || *index >= bound)
    return sem_fail(sem, "array index out of bounds in comptime expression");
  if (blocked) {
    struct StructDef* block = sem_find_struct(sem, (*def)->fields[0].struct_name);
    u64 slots;
    if (!block || !block->field_count || !ct_slots(sem, TYPE_STRUCT, block->name, 0, &slots)) return FALSE;
    struct StructField* first = &block->fields[0];
    while (first->type == TYPE_STRUCT) {
      struct StructDef* components = sem_find_struct(sem, first->struct_name);
      if (!components || !components->field_count) return sem_fail(sem, "invalid component block");
      first = &components->fields[0];
    }
    u64 width = (u64)first->array_length;
    if (!width) return sem_fail(sem, "invalid block width");
    *data += (*index / width) * slots;
    *index %= width;
    *def = block;
  }
  if (nested) {
    struct Ast* path[AOSOA_COLUMN_PATH_MAX];
    unsigned count = ast_aosoa_column_path(column, path);
    if (!count) return sem_fail(sem, "invalid nested record path");
    for (unsigned n = count; n > 0; n--) {
      unsigned ordinal = path[n - 1]->field.ordinal;
      if (!ordinal || ordinal > (unsigned)(*def)->field_count)
        return sem_fail(sem, "invalid nested record path");
      for (unsigned i = 0; i + 1 < ordinal; i++) {
        struct StructField* field = &(*def)->fields[i]; u64 slots;
        if (!ct_slots(sem, field->type, field->struct_name, field->array_length, &slots)) return FALSE;
        *data += slots;
      }
      *def = sem_find_struct(sem, (*def)->fields[ordinal - 1].struct_name);
      if (!*def) return sem_fail(sem, "invalid nested record group");
    }
  }
  return TRUE;
}

internal b8 ct_soa_transfer(struct Semantic* sem, struct StructDef* def,
    u64* data, u64 index, u64* record, b8 scatter) {
  for (int i = 0; i < def->field_count; i++) {
    struct StructField* field = &def->fields[i];
    if (field->type == TYPE_STRUCT) {
      // Both vector groups and nested records have leaf columns in nominal
      // field order. Physical slots contain no target padding.
      struct StructDef* group = sem_find_struct(sem, field->struct_name);
      u64 physical;
      if (!group || !ct_slots(sem, TYPE_STRUCT, group->name, 0, &physical)) return FALSE;
      struct StructField* first = &group->fields[0];
      while (first->type == TYPE_STRUCT) {
        struct StructDef* child = sem_find_struct(sem, first->struct_name);
        if (!child || !child->field_count) return sem_fail(sem, "invalid split group");
        first = &child->fields[0];
      }
      if (first->array_length <= 0 || !ct_soa_transfer(sem, group, data, index, record, scatter)) return FALSE;
      data += physical;
      record += physical / (u64)first->array_length;
      continue;
    }
    u64 stride;
    if (!ct_slots(sem, field->type, NULL, 0, &stride)) return FALSE;
    u64* item = data + index * stride;
    if (scatter) memcpy(item, record, (size_t)stride * sizeof(u64));
    else memcpy(record, item, (size_t)stride * sizeof(u64));
    data += stride * (u64)field->array_length;
    record += stride;
  }
  return TRUE;
}

// Transfer one logical record to/from either split representation. Physical
// padding is never considered a logical source record.
internal b8 ct_split_transfer(struct Semantic* sem, struct StructDef* layout,
    u64* data, u64 index, u64* record, b8 scatter) {
  if (struct_is_native_aosoa(layout) || struct_is_component_aosoa(layout)) {
    struct StructDef* block = sem_find_struct(sem, layout->fields[0].struct_name);
    u64 slots;
    if (!block || !block->field_count || !ct_slots(sem, TYPE_STRUCT, block->name, 0, &slots)) return FALSE;
    struct StructField* first = &block->fields[0];
    while (first->type == TYPE_STRUCT) {
      struct StructDef* components = sem_find_struct(sem, first->struct_name);
      if (!components || !components->field_count) return sem_fail(sem, "invalid component block");
      first = &components->fields[0];
    }
    u64 width = (u64)first->array_length;
    if (!width) return sem_fail(sem, "invalid block width");
    data += (index / width) * slots;
    index %= width;
    layout = block;
  }
  return ct_soa_transfer(sem, layout, data, index, record, scatter);
}

internal b8 ct_binary(struct Semantic* sem, enum BinaryOp op, enum TypeKind actual,
                       enum TypeKind right_type, enum TypeKind expected,
                       u64 a, u64 b, u64* out);
internal b8 ct_aggregate(struct Semantic* sem, struct Ast* expr, enum TypeKind type, const char* name, i64 shape, u64* out);

internal b8 ct_matrix_operand(struct Semantic* sem, struct Ast* expr, const char* name,
    enum TypeKind element, b8 scalar, unsigned count, u64* out) {
  if (!scalar) return ct_aggregate(sem, expr, TYPE_STRUCT, name, 0, out);
  if (!ct_checked_expr(sem, expr, element, out)) return FALSE;
  for (unsigned i = 1; i < count; i++) out[i] = out[0];
  return TRUE;
}

// Columns are flattened into n*n scalar slots, with no physical SIMD padding.
internal b8 ct_matrix_multiply(struct Semantic* sem, enum TypeKind element,
    unsigned n, const u64* a, const u64* b, u64* out) {
  if (!ct_charge(sem, n*n*(2*n-1))) return FALSE;
  for (unsigned c = 0; c < n; c++) {
    for (unsigned r = 0; r < n; r++) {
      u64 products[4];
      for (unsigned k = 0; k < n; k++)
        if (!ct_binary(sem, BIN_MUL, element, element, element,
            a[k*n+r], b[c*n+k], products+k)) return FALSE;
      for (unsigned width = n; width > 1; width = (width+1)/2) {
        for (unsigned k = 0; k < width/2; k++)
          if (!ct_binary(sem, BIN_ADD, element, element, element,
              products[2*k], products[2*k+1], products+k)) return FALSE;
        if (width & 1) products[width/2] = products[width-1];
      }
      out[c*n+r] = products[0];
    }
  }
  return TRUE;
}

internal b8 ct_aggregate(struct Semantic* sem, struct Ast* expr, enum TypeKind type, const char* name, i64 shape, u64* out) {
  u64 count;
  if (!ct_slots(sem, type, name, shape, &count) || !ct_charge(sem, count)) return FALSE;
  if (!shape && type_is_vector(type)) return ct_vector(sem, expr, type, out);
  if (shape ? !sem_check_array_value(sem, expr, type, name, shape) : !sem_check_struct_expr(sem, expr, name)) return FALSE;
  if (!shape && expr->kind == AST_SWITCH_EXPR) {
    struct Ast* selected = ct_switch_value(sem, expr);
    return selected && ct_aggregate(sem, selected, type, name, 0, out);
  }
  if (!shape && type == TYPE_STRUCT && expr->kind == AST_INDEX && expr->index.soa_source) {
    struct StructDef* def; u64* data; u64 index;
    return ct_soa_selection(sem, expr, &def, &data, &index) &&
      ct_soa_transfer(sem, def, data, index, out, FALSE);
  }
  if (!shape && type == TYPE_STRUCT && expr->kind == AST_BINARY) {
    struct StructDef* def = sem_find_struct(sem, name);
    if (!struct_is_native_matrix(def)) return sem_fail(sem, "expected native matrix");
    enum TypeKind element = type_vector_element(def->fields[0].type);
    u64 a[16], b[16];
    unsigned n = (unsigned)count;
    if (!ct_matrix_operand(sem, expr->binary.left, name, element, expr->binary.matrix_scalar_side == 1, n, a) ||
        !ct_matrix_operand(sem, expr->binary.right, name, element, expr->binary.matrix_scalar_side == 2, n, b)) return FALSE;
    if (expr->binary.op == BIN_MUL && !expr->binary.matrix_scalar_side)
      return ct_matrix_multiply(sem, element, (unsigned)def->field_count, a, b, out);
    for (unsigned i = 0; i < n; i++)
      if (!ct_binary(sem, expr->binary.op, element, element, element, a[i], b[i], out+i)) return FALSE;
    return TRUE;
  }
  if (expr->kind == AST_CALL && expr->call.signature && expr->call.signature->function.return_shape == shape &&
      expr->call.signature->function.return_type == type) {
    u64 ignored;
    return ct_call_impl(sem, expr, type, &ignored, out, NULL);
  }
  if (expr->kind == AST_IDENT || expr->kind == AST_FIELD || expr->kind == AST_INDEX) {
    enum TypeKind actual; const char* actual_name; i64 actual_shape; u64* data;
    if (!ct_place(sem, expr, &actual, &actual_name, &actual_shape, &data)) return FALSE;
    if (actual_shape == shape && sem_same_element(type, name, actual, actual_name)) {
      memmove(out, data, (size_t)count * sizeof(u64)); return TRUE;
    }
  }
  if (shape > 0) {
    i64 n = shape_array_count(shape), child = shape_deref(shape);
    u64 stride = count / (u64)n;
    if (expr->kind == AST_ARRAY_LITERAL) {
      for (i64 i = 0; i < n; i++) {
        struct Ast* item = expr->struct_literal.values[i];
        if (!(child || ct_aggregate_type(type) ? ct_aggregate(sem, item, type, name, child, out + i * stride)
                                  : ct_checked_expr(sem, item, type, out + i * stride))) return FALSE;
      }
    } else {
      if (!(child || ct_aggregate_type(type) ? ct_aggregate(sem, expr, type, name, child, out)
                                : ct_checked_expr(sem, expr, type, out))) return FALSE;
      for (i64 i = 1; i < n; i++) memcpy(out + i * stride, out, (size_t)stride * sizeof(u64));
    }
    return TRUE;
  }
  if (expr->kind != AST_STRUCT_LITERAL) return sem_fail(sem, "unsupported comptime struct value");
  struct StructDef* def = sem_find_struct(sem, name);
  for (int i = 0; i < def->field_count; i++) {
    struct StructField* field = &def->fields[i];
    struct Ast* item = expr->struct_literal.values[i];
    if (field->array_length > 0) {
      struct StructDef* nested = field->type == TYPE_STRUCT
        ? sem_resolve_struct(sem, field->struct_name, field->struct_tagged) : NULL;
      u64 slots;
      if (field->type == TYPE_STRUCT && !nested) return FALSE;
      const char* member_name = nested ? nested->name : NULL;
      if (!ct_slots(sem, field->type, member_name, field->array_length, &slots) ||
          !ct_aggregate(sem, item, field->type, member_name, field->array_length, out)) return FALSE;
      out += slots;
    } else if (field->type == TYPE_STRUCT) {
      struct StructDef* nested = sem_resolve_struct(sem, field->struct_name, field->struct_tagged);
      u64 slots;
      if (!nested || !ct_slots(sem, TYPE_STRUCT, nested->name, 0, &slots) || !ct_aggregate(sem, item, TYPE_STRUCT, nested->name, 0, out)) return FALSE;
      out += slots;
    } else if (type_is_vector(field->type)) {
      if (!ct_aggregate(sem, item, field->type, NULL, 0, out)) return FALSE;
      out += type_vector_lanes(field->type);
    } else if (!ct_checked_expr(sem, item, field->type, out++)) return FALSE;
  }
  return TRUE;
}


// Intrinsics are fallbacks, just as in ordinary call resolution.
internal b8 ct_simd_call(struct Semantic* sem, struct Ast* expr) {
  if (sem_vector_constructor_type(sem, expr) != TYPE_INVALID) return TRUE;
  const char* name = expr->call.callee;
  if (expr->call.receiver || expr->call.indirect || !name ||
      sem_find_function(sem, name) || sem_find_local(sem, name) ||
      (sem->method_owner && sem_find_field(sem->method_owner, name))) return FALSE;
  enum MathIntrinsic math = math_intrinsic_op(name);
  return strcmp(name, "vector_compress") == 0 || strcmp(name, "vector_expand") == 0 ||
         strcmp(name, "tail_mask") == 0 || strcmp(name, "select") == 0 ||
         strcmp(name, "shuffle") == 0 || vector_reduction_op(name) ||
         (math >= MATH_SATURATING_ADD && math <= MATH_BSWAP) ||
         (math >= MATH_SQRT && math <= MATH_ROUND) ||
         (math >= MATH_MIN && math <= MATH_SATURATE) ||
         (math >= MATH_SIN && math <= MATH_POW) || strcmp(name, "fma") == 0;
}

// A bounded borrow is an evaluator alias, not a target pointer. Only scalar
// and numeric SIMD slots are supported; no addresses can escape a frame.
internal b8 ct_borrow_type(enum TypeKind type) {
  return type_is_numeric(type) || type == TYPE_BOOL || type == TYPE_CHAR ||
    (type_is_vector(type) && !type_is_mask(type));
}

internal b8 ct_call_target(struct Semantic* sem, struct Ast* expr) {
  if (sem_is_view_copy(sem, expr) || expr->call.view_copy)
    return sem_fail(sem, "layout_copy cannot execute at compile time");
  if (sem_is_view_bind(sem, expr) || expr->call.view_bind)
    return sem_fail(sem, "layout_bind cannot execute at compile time");
  if (expr->call.asm_type) return sem_fail(sem, "inline assembly cannot execute at compile time");
  if (expr->call.receiver || expr->call.indirect || !expr->call.callee)
    return sem_fail(sem, "comptime requires direct scalar function calls");
  if (atomic_op(expr->call.callee)) return sem_fail(sem, "atomic operations cannot execute at compile time");
  struct SemanticFunction* target = sem_find_function(sem, expr->call.callee);
  if (!target && strcmp(expr->call.callee, "cpu_supports") == 0)
    return sem_fail(sem, "CPU feature queries cannot execute at compile time");
  if (!target && math_intrinsic_op(expr->call.callee))
    return sem_fail(sem, "math intrinsic cannot execute at compile time");
  if (!target && vector_memory_op(expr->call.callee))
    return sem_fail(sem, "vector memory operation cannot execute at compile time");
  if (!target || (sem_find_local(sem, expr->call.callee) &&
      type_is_callback(sem_find_local(sem, expr->call.callee)->type)))
    return sem_fail(sem, "comptime requires a defined Ultima function");
  struct Ast* fn = sem_select_overload(sem, target, expr);
  if (!fn) return FALSE;
  expr->call.signature = fn;
  if (fn->function.naked) return sem_fail(sem, "@naked functions cannot execute at compile time");
  if (fn->function.cpu_features) return sem_fail(sem, "@cpu functions cannot execute at compile time");
  if (!sem_resolve_signature(sem, fn)) return FALSE;
  if (!fn->function.body || fn->function.is_external ||
      (fn->function.method_owner && !sem_custom_operator(fn)))
    return sem_fail(sem, "comptime requires a defined Ultima function");
  if (fn->function.return_type == TYPE_STRUCT && struct_is_any_view(
      sem_resolve_struct(sem, fn->function.return_struct_name, fn->function.return_struct_tagged)))
    return sem_fail(sem, "view return values are runtime-only");
  if (fn->function.return_shape < 0 || (!ct_type(fn->function.return_type) && !ct_aggregate_type(fn->function.return_type)))
    return sem_fail(sem, "comptime requires a scalar function result");
  for (int i = 0; i < fn->function.parameter_count; i++) {
    struct Parameter* param = &fn->function.parameters[i];
    if (param->type == TYPE_STRUCT && struct_is_any_view(
        sem_resolve_struct(sem, param->struct_name, param->struct_tagged)))
      return sem_fail(sem, "view parameters are runtime-only");
    if (param->array_length > 0 && ct_borrow_type(param->type)) continue;
    if (param->array_length || (!ct_type(param->type) && !ct_aggregate_type(param->type)))
      return sem_fail(sem, "comptime requires scalar function parameters, by-value structs or bounded numeric array borrows");
  }
  return TRUE;
}

internal b8 ct_validate(struct Semantic* sem, struct Ast* expr) {
  sem->active_span = expr->span;
  sem_lower_implicit_field(sem, expr);
  sem_lower_target(sem, expr);
  if (!sem_lower_custom_operator(sem, expr)) return FALSE;
  switch (expr->kind) {
    case AST_SWITCH_EXPR:
      // Check all arms in semantic analysis; validate the selected value when
      // evaluating it, so unused branches have no compile-time side effects.
      return ct_validate(sem, expr->switch_stmt.selector);
    case AST_TYPE_INFO: return sem_fold_type_info(sem, expr);
    case AST_INT: case AST_FLOAT: case AST_BOOL: case AST_CHAR: case AST_COMPTIME_VALUE:
      return TRUE;
    case AST_STRUCT_LITERAL:
      if (!type_is_vector(expr->struct_literal.vector_type) &&
          !(expr->struct_literal.nominal_name && struct_is_native_matrix(
            sem_find_struct(sem, expr->struct_literal.nominal_name))))
        return sem_fail(sem, "comptime aggregate literal requires a type");
      for (int i = 0; i < expr->struct_literal.count; i++)
        if (!ct_validate(sem, expr->struct_literal.values[i])) return FALSE;
      return TRUE;
    case AST_IDENT: {
      struct SemanticLocal* local = sem_find_local(sem, expr->name);
      if (!local || (!local->immutable && (!sem->ct_frame || local->file_scope)) || local->persistent || local->array_length || (!ct_type(local->type) && !type_is_vector(local->type) &&
          !(local->type == TYPE_STRUCT && struct_is_native_matrix(sem_find_struct(sem, local->struct_name)))))
        return sem_fail(sem, "comptime currently requires constant expressions or scalar frame locals");
      return TRUE;
    }
    case AST_INDEX: case AST_FIELD:
      if (expr->kind == AST_FIELD && expr->field.base->kind == AST_IDENT && sem_enum_name(sem, expr->field.base->name))
        return sem_fail(sem, "unknown enum member: %s.%s", expr->field.base->name, expr->field.field);
      {
        enum TypeKind actual; const char* name; i64 shape;
        if (!sem_resolve_access(sem, expr, &actual, &name, &shape, TRUE)) return FALSE;
        if (expr->kind == AST_FIELD && expr->field.value_source)
          return ct_validate(sem, expr->field.base);
        if (expr->kind == AST_INDEX && (expr->index.value_source || expr->index.matrix_source))
          return ct_validate(sem, expr->index.base) && ct_validate(sem, expr->index.offset);
      }
      if (!sem->ct_frame && !sem_const_root(sem, expr) && !sem_temporary_aggregate_path(expr)) return sem_fail(sem, "comptime aggregate requires an automatic frame local or constant");
      if (expr->kind == AST_INDEX) return ct_validate(sem, expr->index.offset) &&
        (expr->index.base->kind == AST_IDENT || ast_is_aosoa_column(expr->index.base) ||
          ct_validate(sem, expr->index.base));
      return expr->field.base->kind == AST_IDENT || ct_validate(sem, expr->field.base);
    case AST_CALL:
      if (sem_is_matrix_try_inverse(sem, expr)) {
        if (!sem_check_call(sem, expr) || !ct_validate(sem, expr->call.args[0])) return FALSE;
        struct Ast* dest = expr->call.args[1];
        if (dest->kind == AST_NULL) return TRUE;
        if (!sem->ct_frame || dest->kind != AST_UNARY || dest->unary.op != UN_ADDRESS_OF)
          return sem_fail(sem, "comptime try_inverse requires the address of an automatic matrix local");
        // ct_place resolves and checks the owned destination exactly once at evaluation.
        return TRUE;
      }
      if (sem_matrix_transform_kind(sem, expr) != MATRIX_CONSTRUCT_NONE ||
          sem_matrix_constructor_type(sem, expr) || sem_is_matrix_transpose(sem, expr) ||
          sem_is_matrix_determinant(sem, expr) || sem_is_matrix_inverse(sem, expr) || ct_simd_call(sem, expr)) {
        if (!sem_check_call(sem, expr)) return FALSE;
        if (expr->call.tail_mask) return ct_validate(sem, expr->call.args[1]);
        int count = expr->call.vector_shuffle_sources ? expr->call.vector_shuffle_sources : expr->call.arg_count;
        for (int i = 0; i < count; i++)
          if (!ct_validate(sem, expr->call.args[i])) return FALSE;
        return TRUE;
      }
      if (!ct_call_target(sem, expr)) return FALSE;
      {
        struct Ast* fn = expr->call.signature;
        if (expr->call.arg_count != fn->function.parameter_count)
          return sem_fail(sem, "incorrect comptime function argument count");
        for (int i = 0; i < expr->call.arg_count; i++) {
          struct Parameter* param = &fn->function.parameters[i];
          if (param->array_length > 0) {
            if (!sem->ct_frame)
              return sem_fail(sem, "comptime bounded borrow requires mutable automatic array storage");
            if (!sem_check_pointer(sem, expr->call.args[i], param->type, NULL, param->array_length)) return FALSE;
          } else if (param->type != TYPE_STRUCT && !ct_validate(sem, expr->call.args[i])) return FALSE;
        }
        return TRUE;
      }
    case AST_LAYOUT_SIZE: case AST_LAYOUT_ALIGNMENT:
      return sem_check_view_layout_query(sem, expr) &&
        (expr->kind == AST_LAYOUT_ALIGNMENT || ct_validate(sem, expr->type_expr.length_expr));
    case AST_SIZE: case AST_ALIGNMENT: case AST_OFFSET:
      return sem_check_type_query(sem, expr);
    case AST_COMPTIME:
      return ct_validate(sem, expr->comptime.operand);
    case AST_CAST:
      if (expr->type_expr.reinterpret_bits)
        return sem_check_bitcast(sem, expr) && ct_validate(sem, expr->type_expr.operand);
      if (expr->type_expr.shape || (!type_is_numeric(expr->type_expr.type) && !type_is_enum(expr->type_expr.type) && !type_is_distinct(expr->type_expr.type) && !type_is_vector(expr->type_expr.type)))
        return sem_fail(sem, "comptime currently supports only numeric casts");
      return ct_validate(sem, expr->type_expr.operand);
    case AST_UNARY:
      if (expr->unary.op == UN_ADDRESS_OF)
        return sem_fail(sem, "comptime cannot access runtime memory");
      return ct_validate(sem, expr->unary.operand);
    case AST_BINARY:
      return ct_validate(sem, expr->binary.left) && ct_validate(sem, expr->binary.right);
    default:
      return sem_fail(sem, "comptime currently requires scalar constant expressions");
  }
}

internal b8 ct_binary(struct Semantic* sem, enum BinaryOp op, enum TypeKind actual,
                       enum TypeKind right_type, enum TypeKind expected,
                       u64 a, u64 b, u64* out) {
  u64 bits;
  if (type_is_float(actual)) {
    double x = ct_real(a, actual), y = ct_real(b, actual);
    if (sem_comparison(op)) {
      switch (op) {
        case BIN_EQUAL: *out = x == y; break;
        case BIN_NOT_EQUAL: *out = x != y; break;
        case BIN_LESS: *out = x < y; break;
        case BIN_LESS_EQUAL: *out = x <= y; break;
        case BIN_GREATER: *out = x > y; break;
        case BIN_GREATER_EQUAL: *out = x >= y; break;
        default: return FALSE;
      }
      return TRUE;
    }
    double value;
    if (actual == TYPE_R32) {
      volatile float fx = (float)x, fy = (float)y, rounded;
      switch (op) {
        case BIN_ADD: rounded = fx + fy; break;
        case BIN_SUB: rounded = fx - fy; break;
        case BIN_MUL: rounded = fx * fy; break;
        case BIN_DIV: rounded = fx / fy; break;
        default: return sem_fail(sem, "unsupported comptime floating-point operator");
      }
      value = rounded;
    } else {
      volatile double rounded;
      switch (op) {
        case BIN_ADD: rounded = x + y; break;
        case BIN_SUB: rounded = x - y; break;
        case BIN_MUL: rounded = x * y; break;
        case BIN_DIV: rounded = x / y; break;
        default: return sem_fail(sem, "unsupported comptime floating-point operator");
      }
      value = rounded;
    }
    return ct_convert_value(sem, ct_real_bits(value, actual), actual, expected, out);
  }
  u64 mask = ct_mask(actual);
  int width = ct_width(actual);
  switch (op) {
    case BIN_ADD: bits = a + b; break;
    case BIN_SUB: bits = a - b; break;
    case BIN_MUL: bits = a * b; break;
    case BIN_DIV: case BIN_MOD: {
      if (!b) return sem_fail(sem, "division by zero in comptime expression");
      b8 neg_a = ct_negative(a, actual), neg_b = ct_negative(b, actual);
      if (neg_a && a == (1ULL << (width - 1)) && b == mask)
        return sem_fail(sem, "signed division overflow in comptime expression");
      u64 magnitude_a = neg_a ? (0ULL - a) & mask : a;
      u64 magnitude_b = neg_b ? (0ULL - b) & mask : b;
      bits = op == BIN_DIV ? magnitude_a / magnitude_b : magnitude_a % magnitude_b;
      if (op == BIN_DIV ? neg_a != neg_b : neg_a) bits = 0ULL - bits;
      break;
    }
    case BIN_BIT_AND: bits = a & b; break;
    case BIN_BIT_OR: bits = a | b; break;
    case BIN_BIT_XOR: bits = a ^ b; break;
    case BIN_SHIFT_LEFT: case BIN_SHIFT_RIGHT:
      if (ct_negative(b, right_type) || b >= (u64)width)
        return sem_fail(sem, "shift count out of range in comptime expression");
      if (op == BIN_SHIFT_LEFT) bits = a << b;
      else {
        bits = a >> b;
        if (b && ct_negative(a, actual)) bits |= mask ^ (mask >> b);
      }
      break;
    case BIN_EQUAL: bits = a == b; break;
    case BIN_NOT_EQUAL: bits = a != b; break;
    case BIN_LESS: case BIN_LESS_EQUAL: case BIN_GREATER: case BIN_GREATER_EQUAL: {
      // Flip the sign bit to order signed two's-complement values.
      u64 bias = type_is_signed(actual) ? 1ULL << (width - 1) : 0;
      a ^= bias; b ^= bias;
      if (op == BIN_LESS) bits = a < b;
      else if (op == BIN_LESS_EQUAL) bits = a <= b;
      else if (op == BIN_GREATER) bits = a > b;
      else bits = a >= b;
      break;
    }
    default: return sem_fail(sem, "unsupported comptime operator");
  }
  if (!sem_comparison(op)) return ct_convert_value(sem, bits & mask, actual, expected, out);
  *out = bits;
  return TRUE;
}

// Native compilation only: host and target byte order agree. Serialize lane
// bits explicitly so changing lane widths never performs a floating conversion.
internal b8 ct_bitcast(struct Semantic* sem, struct Ast* expr, u64* out) {
  if (!sem_check_bitcast(sem, expr)) return FALSE;
  struct Ast* operand = expr->type_expr.operand;
  enum TypeKind source, target = expr->type_expr.type;
  if (!sem_infer_expr(sem, operand, &source)) return FALSE;
  u64 values[64];
  unsigned in_lanes = type_is_vector(source) ? type_vector_lanes(source) : 1;
  unsigned out_lanes = type_is_vector(target) ? type_vector_lanes(target) : 1;
  unsigned in_bytes = bitcast_width(source) / in_lanes / 8;
  unsigned out_bytes = bitcast_width(target) / out_lanes / 8;
  if (type_is_vector(source)) {
    if (!ct_aggregate(sem, operand, source, NULL, 0, values)) return FALSE;
  } else if (!ct_checked_expr(sem, operand, source, values)) return FALSE;
  sem->active_span = expr->span;
  if (!ct_charge(sem, in_lanes + out_lanes)) return FALSE;
  u8 bytes[64];
  u16 one = 1;
  u8 first;
  memcpy(&first, &one, 1);
  b8 little = first != 0;
  for (unsigned i = 0; i < in_lanes; i++)
    for (unsigned j = 0; j < in_bytes; j++) {
      unsigned shift = 8 * (little ? j : in_bytes - 1 - j);
      bytes[i * in_bytes + j] = (u8)(values[i] >> shift);
    }
  for (unsigned i = 0; i < out_lanes; i++) {
    u64 bits = 0;
    for (unsigned j = 0; j < out_bytes; j++) {
      unsigned shift = 8 * (little ? j : out_bytes - 1 - j);
      bits |= (u64)bytes[i * out_bytes + j] << shift;
    }
    out[i] = bits;
  }
  return TRUE;
}

// Vector values use the same scalar slots and rounding rules as ordinary values.
// Select once, then address each scalar column at its fixed evaluator stride.
internal b8 ct_split_vector_addresses(struct Semantic* sem, struct Ast* expr, u64* addresses[4]) {
  struct Ast* member = expr->index.base;
  struct Ast* owner = ast_aosoa_column_owner(member);
  if (owner->kind != AST_IDENT) return sem_fail(sem, "embedded view backing storage is runtime-only");
  struct SemanticLocal* local = sem_find_local(sem, owner->name);
  struct StructDef* wrapper = local ? sem_find_struct(sem, local->struct_name) : NULL;
  if (struct_is_component_view(wrapper)) return sem_fail(sem, "split view backing storage is runtime-only");
  if (!struct_is_component_aosoa(wrapper)) return sem_fail(sem, "invalid split vector owner");
  struct StructDef* block = sem_find_struct(sem, wrapper->fields[0].struct_name);
  struct Ast* path[AOSOA_COLUMN_PATH_MAX];
  unsigned count = ast_aosoa_column_path(member, path);
  struct StructDef* components = block;
  if (!count) return sem_fail(sem, "invalid split vector field path");
  for (unsigned n = count; n > 0; n--) {
    unsigned ordinal = path[n - 1]->field.ordinal;
    if (!components || !ordinal || ordinal > (unsigned)components->field_count)
      return sem_fail(sem, "invalid split vector field path");
    struct StructField* field = &components->fields[ordinal - 1];
    components = field->type == TYPE_STRUCT ? sem_find_struct(sem, field->struct_name) : NULL;
  }
  if (!components || components->field_count != (int)type_vector_lanes(member->field.split_vector))
    return sem_fail(sem, "invalid split vector component group");
  struct Ast column = {0}, selection = *expr;
  column.kind = AST_FIELD; column.span = member->span;
  column.field.base = member; column.field.ordinal = 1;
  column.field.aosoa_column = TRUE;
  selection.index.base = &column;
  enum TypeKind element; const char* name; i64 shape;
  if (!ct_place(sem, &selection, &element, &name, &shape, &addresses[0])) return FALSE;
  for (int i = 1; i < components->field_count; i++)
    addresses[i] = addresses[0] + i * components->fields[0].array_length;
  return TRUE;
}

internal b8 ct_vector(struct Semantic* sem, struct Ast* expr, enum TypeKind type, u64* out) {
  if (!ct_step(sem, expr->span) || !sem_check_expr(sem, expr, type)) return FALSE;
  if (expr->kind == AST_SWITCH_EXPR) {
    struct Ast* selected = ct_switch_value(sem, expr);
    return selected && ct_vector(sem, selected, type, out);
  }
  unsigned lanes = type_vector_lanes(type);
  enum TypeKind element = type_vector_element(type);
  if (ast_is_split_vector(expr)) {
    u64* addresses[4];
    if (!ct_split_vector_addresses(sem, expr, addresses)) return FALSE;
    for (unsigned i = 0; i < lanes; i++) out[i] = *addresses[i];
    return TRUE;
  }
  if (expr->kind == AST_INDEX && expr->index.matrix_source) {
    const char* name = expr->index.matrix_source;
    struct StructDef* def = sem_find_struct(sem, name);
    if (!struct_is_native_matrix(def) || def->fields[0].type != type)
      return sem_fail(sem, "invalid comptime matrix column");
    u64 values[16], index;
    enum TypeKind index_type;
    if (!ct_aggregate(sem, expr->index.base, TYPE_STRUCT, name, 0, values) ||
        !sem_infer_expr(sem, expr->index.offset, &index_type) ||
        !ct_checked_expr(sem, expr->index.offset, index_type, &index)) return FALSE;
    if (ct_negative(index, index_type) || index >= (u64)def->field_count)
      return sem_fail(sem, "array index out of bounds in comptime expression");
    memcpy(out, values + index * lanes, lanes * sizeof(u64));
    return TRUE;
  }
  if (expr->kind == AST_STRUCT_LITERAL) {
    for (unsigned i = 0; i < lanes; i++)
      if (!ct_checked_expr(sem, expr->struct_literal.values[i], element, out + i)) return FALSE;
    return TRUE;
  }
  if (expr->kind == AST_FIELD && expr->field.ordinal == AST_FIELD_SWIZZLE_ORDINAL) {
    enum TypeKind source = expr->field.value_source;
    u64 data[64];
    if (!type_is_vector(source) || !ct_aggregate(sem, expr->field.base, source, NULL, 0, data)) return FALSE;
    unsigned indices[4];
    if (type_vector_swizzle(source, expr->field.field, indices) != lanes ||
        type_vector_element(source) != element)
      return sem_fail(sem, "invalid comptime swizzle");
    u64 selected[4];
    for (unsigned i = 0; i < lanes; i++) selected[i] = data[indices[i]];
    memcpy(out, selected, lanes * sizeof(u64));
    return TRUE;
  }
  if (expr->kind == AST_IDENT || expr->kind == AST_INDEX || expr->kind == AST_FIELD) {
    enum TypeKind actual; const char* name; i64 shape; u64* data;
    if (!ct_place(sem, expr, &actual, &name, &shape, &data)) return FALSE;
    if (actual != type || shape) return sem_fail(sem, "incompatible comptime vector value");
    memcpy(out, data, lanes * sizeof(u64)); return TRUE;
  }
  if (expr->kind == AST_CALL) {
    u64 ignored;
    return ct_call_impl(sem, expr, type, &ignored, out, NULL);
  }
  if (expr->kind == AST_CAST) {
    if (expr->type_expr.reinterpret_bits) return ct_bitcast(sem, expr, out);
    struct Ast* operand = expr->type_expr.operand;
    enum TypeKind source;
    if (!sem_infer_expr(sem, operand, &source)) return FALSE;
    u64 values[64];
    if (type_is_vector(source)) {
      if (!ct_aggregate(sem, operand, source, NULL, 0, values)) return FALSE;
      source = type_vector_element(source);
    } else {
      if (!ct_checked_expr(sem, operand, source, values)) return FALSE;
      for (unsigned i = 1; i < lanes; i++) values[i] = values[0];
    }
    for (unsigned i = 0; i < lanes; i++)
      if (!ct_convert_value(sem, values[i], source, element, out + i)) return FALSE;
    return TRUE;
  }
  if (expr->kind == AST_UNARY && type_is_mask(type) && expr->unary.op == UN_LOGICAL_NOT) {
    if (!ct_aggregate(sem, expr->unary.operand, type, NULL, 0, out)) return FALSE;
    for (unsigned i = 0; i < lanes; i++) out[i] = !out[i];
    return TRUE;
  }
  if (expr->kind == AST_BINARY) {
    if (expr->binary.matrix_product_name) {
      const char* name = expr->binary.matrix_product_name;
      b8 right = expr->binary.matrix_product_right;
      u64 matrix[16], vector[4], result[4];
      if (right) {
        if (!ct_aggregate(sem, expr->binary.left, type, NULL, 0, vector) ||
            !ct_aggregate(sem, expr->binary.right, TYPE_STRUCT, name, 0, matrix)) return FALSE;
      } else {
        if (!ct_aggregate(sem, expr->binary.left, TYPE_STRUCT, name, 0, matrix) ||
            !ct_aggregate(sem, expr->binary.right, type, NULL, 0, vector)) return FALSE;
      }
      if (!ct_charge(sem, lanes * lanes + lanes * (lanes - 1))) return FALSE;
      for (unsigned i = 0; i < lanes; i++) {
        u64 products[4];
        for (unsigned j = 0; j < lanes; j++) {
          u64 m = matrix[right ? i*lanes+j : j*lanes+i];
          if (!ct_binary(sem, BIN_MUL, element, element, element,
              right ? vector[j] : m, right ? m : vector[j], products+j)) return FALSE;
        }
        for (unsigned n = lanes; n > 1; n = (n+1)/2) {
          for (unsigned j = 0; j < n/2; j++)
            if (!ct_binary(sem, BIN_ADD, element, element, element,
                products[2*j], products[2*j+1], products+j)) return FALSE;
          if (n & 1) products[n/2] = products[n-1];
        }
        result[i] = products[0];
      }
      memcpy(out, result, lanes * sizeof(u64));
      return TRUE;
    }
    enum TypeKind left, right;
    u64 a[64], b[64];
    if (!sem_infer_expr(sem, expr->binary.left, &left) || !sem_infer_expr(sem, expr->binary.right, &right)) return FALSE;
    enum TypeKind vector = type_is_vector(left) ? left : right;
    enum TypeKind operand_element = type_vector_element(vector);
    if (type_is_vector(left)) {
      if (!ct_aggregate(sem, expr->binary.left, left, NULL, 0, a)) return FALSE;
      left = type_vector_element(left);
    } else {
      left = operand_element;
      if (!ct_checked_expr(sem, expr->binary.left, left, a)) return FALSE;
      for (unsigned i = 1; i < lanes; i++) a[i] = a[0];
    }
    if (type_is_vector(right)) {
      if (!ct_aggregate(sem, expr->binary.right, right, NULL, 0, b)) return FALSE;
      right = type_vector_element(right);
    } else {
      // Shift counts keep their original type for range checking.
      if (!binary_is_shift(expr->binary.op)) right = operand_element;
      if (!ct_checked_expr(sem, expr->binary.right, right, b)) return FALSE;
      for (unsigned i = 1; i < lanes; i++) b[i] = b[0];
    }
    for (unsigned i = 0; i < lanes; i++)
      if (!ct_binary(sem, expr->binary.op, left, right, element, a[i], b[i], out + i)) return FALSE;
    return TRUE;
  }
  return sem_fail(sem, "unsupported comptime vector expression");
}

internal b8 ct_eval(struct Semantic* sem, struct Ast* expr, enum TypeKind expected, u64* out) {
  if (!ct_step(sem, expr->span)) return FALSE;
  if (!ct_type(expected)) {
    sem->active_span = expr->span;
    return sem_fail(sem, "unsupported comptime result type");
  }
  u64 a, b, bits;
  enum TypeKind actual, left_type, right_type;
  switch (expr->kind) {
    case AST_SWITCH_EXPR: {
      struct Ast* selected = ct_switch_value(sem, expr);
      return selected && ct_checked_expr(sem, selected, expected, out);
    }
    case AST_INT:
      if (type_is_float(expected)) {
        double value = expected == TYPE_R32 ? (double)(float)expr->integer_magnitude
                                           : (double)expr->integer_magnitude;
        *out = ct_real_bits(expr->integer_negative ? -value : value, expected);
        return TRUE;
      }
      bits = expr->integer_negative ? 0ULL - expr->integer_magnitude : expr->integer_magnitude;
      break;
    case AST_FLOAT:
      *out = ct_real_bits(expr->float_value, expected);
      return TRUE;
    case AST_IDENT: {
      struct SemanticLocal* local = sem_find_local(sem, expr->name);
      if (!local || (!local->immutable && (!sem->ct_frame || local->file_scope)) || local->persistent || local->array_length || !ct_type(local->type))
        return sem_fail(sem, "comptime cannot access runtime memory");
      return ct_convert_value(sem, local->ct_bits, local->type, expected, out);
    }
    case AST_INDEX: case AST_FIELD: {
      enum TypeKind source = expr->kind == AST_FIELD ? expr->field.value_source : expr->index.value_source;
      if (source) {
        struct Ast* base = expr->kind == AST_FIELD ? expr->field.base : expr->index.base;
        u64 values[64], lane;
        if (!ct_aggregate(sem, base, source, NULL, 0, values)) return FALSE;
        if (expr->kind == AST_FIELD) {
          int component = type_vector_component(source, expr->field.field);
          if (component < 0) return sem_fail(sem, "invalid comptime component");
          lane = (u64)component;
        } else {
          enum TypeKind index_type;
          if (!sem_infer_expr(sem, expr->index.offset, &index_type) ||
              !ct_checked_expr(sem, expr->index.offset, index_type, &lane)) return FALSE;
          if (ct_negative(lane, index_type) || lane >= type_vector_lanes(source))
            return sem_fail(sem, "array index out of bounds in comptime expression");
        }
        return ct_convert_value(sem, values[lane], type_vector_element(source), expected, out);
      }
      const char* name; i64 shape; u64* data;
      if (!ct_place(sem, expr, &actual, &name, &shape, &data)) return FALSE;
      if (shape || !ct_type(actual)) return sem_fail(sem, "comptime requires scalar element");
      return ct_convert_value(sem, *data, actual, expected, out);
    }
    case AST_LAYOUT_SIZE: case AST_LAYOUT_ALIGNMENT: {
      if (!sem_check_view_layout_query(sem, expr)) return FALSE;
      if (!sem->layout_query)
        return sem_fail(sem, "compile-time layout requires target ABI information");
      struct Ast query = *expr;
      query.kind = expr->kind == AST_LAYOUT_SIZE ? AST_SIZE : AST_ALIGNMENT;
      query.type_expr.operand = NULL;
      query.type_expr.length_expr = NULL;
      struct StructDef* view = query.type_expr.type == TYPE_STRUCT
        ? sem_find_struct(sem, query.type_expr.struct_name) : NULL;
      if (struct_is_component_view(view)) {
        query.type_expr.type = TYPE_STRUCT;
        query.type_expr.struct_name = (char*)view->view_block_tag;
        query.type_expr.tagged = AGGREGATE_STRUCT;
        query.type_expr.shape = 0;
        u64 amount = sem->layout_query(sem->layout_context, sem->struct_defs, &query);
        if (expr->kind == AST_LAYOUT_SIZE) {
          u64 length;
          if (!ct_checked_expr(sem, expr->type_expr.length_expr, TYPE_USIZE, &length)) return FALSE;
          u64 width = view->view_block_width;
          u64 blocks = length / width + (length % width != 0);
          amount = amount && blocks <= (u64)PTRDIFF_MAX / amount ? blocks * amount : 0;
        }
        return ct_convert_value(sem, amount, TYPE_USIZE, expected, out);
      }
      if (struct_is_split_view(view)) {
        struct StructDef* record = sem_find_struct(sem, split_view_record_tag(view));
        u64 length = 0, bytes = 0, max_align = 1;
        b8 valid = TRUE;
        if (expr->kind == AST_LAYOUT_SIZE &&
            !ct_checked_expr(sem, expr->type_expr.length_expr, TYPE_USIZE, &length)) return FALSE;
        u64 blocks = 1;
        if (view->view_block_width) {
          u64 width = view->view_block_width;
          blocks = length / width + (length % width != 0);
          length = width;
        }
        for (int i = 0; i < record->field_count; i++) {
          query.type_expr.type = record->fields[i].type;
          query.type_expr.struct_name = NULL;
          query.kind = AST_ALIGNMENT;
          u64 align = sem->layout_query(sem->layout_context, sem->struct_defs, &query);
          if (!align || (align & (align - 1))) return sem_fail(sem, "invalid SoA field ABI alignment");
          if (align > max_align) max_align = align;
          if (expr->kind == AST_LAYOUT_ALIGNMENT) continue;
          query.kind = AST_SIZE;
          u64 stride = sem->layout_query(sem->layout_context, sem->struct_defs, &query);
          if (!stride || length > (u64)PTRDIFF_MAX / stride) { valid = FALSE; break; }
          u64 start = (bytes + align - 1) & ~(align - 1);
          if (start > (u64)PTRDIFF_MAX || length * stride > (u64)PTRDIFF_MAX - start) { valid = FALSE; break; }
          bytes = start + length * stride;
        }
        if (expr->kind == AST_LAYOUT_ALIGNMENT) return ct_convert_value(sem, max_align, TYPE_USIZE, expected, out);
        bytes = (bytes + max_align - 1) & ~(max_align - 1);
        valid = valid && bytes && bytes <= (u64)PTRDIFF_MAX && blocks <= (u64)PTRDIFF_MAX / bytes;
        return ct_convert_value(sem, valid ? bytes * blocks : 0, TYPE_USIZE, expected, out);
      }
      u64 amount = sem->layout_query(sem->layout_context, sem->struct_defs, &query);
      if (expr->kind == AST_LAYOUT_SIZE) {
        u64 length;
        if (!ct_checked_expr(sem, expr->type_expr.length_expr, TYPE_USIZE, &length)) return FALSE;
        amount = amount && length <= (u64)PTRDIFF_MAX / amount ? length * amount : 0;
      }
      return ct_convert_value(sem, amount, TYPE_USIZE, expected, out);
    }
    case AST_SIZE: case AST_ALIGNMENT: case AST_OFFSET:
      if (!sem_check_type_query(sem, expr)) return FALSE;
      if (!sem->layout_query)
        return sem_fail(sem, "compile-time layout requires target ABI information");
      bits = sem->layout_query(sem->layout_context, sem->struct_defs, expr);
      return ct_convert_value(sem, bits, TYPE_U64, expected, out);
    case AST_CALL:
      return ct_call(sem, expr, expected, out);
    case AST_BOOL: bits = expr->bool_value; break;
    case AST_CHAR: bits = expr->char_value; break;
    case AST_TYPE_INFO:
      if (!sem_fold_type_info(sem, expr)) return FALSE;
      return ct_convert_value(sem, expr->comptime.bits, expr->comptime.type, expected, out);
    case AST_COMPTIME_VALUE:
      return ct_convert_value(sem, expr->comptime.bits, expr->comptime.type, expected, out);
    case AST_CAST:
      actual = expr->type_expr.type;
      if (expr->type_expr.reinterpret_bits)
        return ct_bitcast(sem, expr, &bits) && ct_convert_value(sem, bits, actual, expected, out);
      if (!sem_infer_expr(sem, expr->type_expr.operand, &left_type) ||
          !ct_eval(sem, expr->type_expr.operand, left_type, &a)) return FALSE;
      sem->active_span = expr->span;
      if (!ct_convert_value(sem, a, left_type, actual, &bits)) return FALSE;
      return ct_convert_value(sem, bits, actual, expected, out);
    case AST_UNARY:
      actual = expected;
      if (expr->unary.op == UN_BIT_NOT && !sem_infer_expr(sem, expr, &actual)) return FALSE;
      if (!ct_eval(sem, expr->unary.operand, actual, &a)) return FALSE;
      if (type_is_float(actual)) {
        *out = a ^ (1ULL << (actual == TYPE_R32 ? 31 : 63));
        return TRUE;
      }
      if (expr->unary.op == UN_NEGATE) bits = 0ULL - a;
      else if (expr->unary.op == UN_LOGICAL_NOT) bits = !a;
      else bits = ~a;
      return ct_convert_value(sem, bits & ct_mask(actual), actual, expected, out);
    case AST_BINARY: {
      enum BinaryOp op = expr->binary.op;
      struct Ast* left = expr->binary.left;
      struct Ast* right = expr->binary.right;
      actual = expected;
      if (op == BIN_LOGICAL_AND || op == BIN_LOGICAL_OR) {
        if (!ct_eval(sem, left, TYPE_BOOL, &a)) return FALSE;
        if ((op == BIN_LOGICAL_AND && !a) || (op == BIN_LOGICAL_OR && a)) {
          bits = a;
          break;
        }
        if (!ct_eval(sem, right, TYPE_BOOL, &bits)) return FALSE;
        break;
      }
      if (sem_comparison(op)) {
        if (!sem_infer_expr(sem, left, &left_type) || !sem_infer_expr(sem, right, &right_type)) return FALSE;
        actual = left_type == right_type && (left_type == TYPE_BOOL || left_type == TYPE_CHAR || type_is_enum(left_type) || type_is_distinct(left_type))
          ? left_type : numeric_common_operand_type(left, left_type, right, right_type);
      } else if (binary_is_bitwise(op) && !sem_infer_expr(sem, expr, &actual)) return FALSE;
      right_type = actual;
      if (binary_is_shift(op) && !sem_infer_expr(sem, right, &right_type)) return FALSE;
      if (!ct_eval(sem, left, actual, &a) || !ct_eval(sem, right, right_type, &b)) return FALSE;
      sem->active_span = expr->span;
      return ct_binary(sem, op, actual, right_type, expected, a, b, out);
    }
    default:
      sem->active_span = expr->span;
      return sem_fail(sem, "unsupported comptime expression");
  }
  *out = bits & ct_mask(expected);
  return TRUE;
}

internal b8 ct_checked_expr(struct Semantic* sem, struct Ast* expr,
                             enum TypeKind type, u64* out) {
  return ct_validate(sem, expr) && sem_check_expr(sem, expr, type) &&
         ct_eval(sem, expr, type, out);
}

// Const uses the same bounded evaluation engine as explicit comptime. A
// declaration cannot capture mutable locals, even in a comptime call frame.
internal struct Ast* ct_materialize(struct Semantic* sem, struct SourceSpan span, enum TypeKind type, const char* name, i64 shape, u64** data, struct Ast* root);

internal b8 sem_const_decl(struct Semantic* sem, struct Ast* stmt) {
  struct Ast* expr = stmt->var_decl.value;
  enum TypeKind type = stmt->var_decl.type;
  u64 budget = 100000, bits = 0;
  u64* previous_steps = sem->ct_steps;
  b8 previous_frame = sem->ct_frame;
  struct CompilerArenaMark mark = compiler_arena_mark(sem->ct_scratch);
  struct CompilerArena* previous_allocations = sem->ct_allocations;
  if (!previous_steps) {
    sem->ct_steps = &budget; sem->ct_allocations = sem->ct_scratch;
    if (profile_observer) profile_observer(TRUE, 0);
  }
  sem->ct_frame = FALSE;
  i64 length = stmt->var_decl.length;
  const char* name = NULL;
  b8 valid = TRUE;
  if (stmt->var_decl.constant_data) {
    name = stmt->var_decl.struct_name;
  } else {
    if (stmt->var_decl.length_expr) {
      u64 bound;
      valid = sem_layout_integer(sem, stmt->var_decl.length_expr, ARRAY_POINTER_TAG - 1,
        "Array length must be a positive representable integer", &bound);
      if (valid) length = (i64)bound;
    }
    if (valid && type == TYPE_STRUCT) {
      struct StructDef* def = sem_resolve_struct(sem, stmt->var_decl.struct_name, stmt->var_decl.tagged);
      valid = def != NULL;
      if (def) name = def->name;
    }
    if (valid && type == TYPE_INVALID) {
      struct Ast* operand = expr->kind == AST_COMPTIME ? expr->comptime.operand : expr;
      sem_lower_constant(sem, operand);
      if (operand->kind == AST_CALL) {
        valid = sem_check_call(sem, operand);
        if (valid) {
          struct Ast* fn = operand->call.signature;
          if (fn->function.return_shape > 0 || ct_aggregate_type(fn->function.return_type)) {
            type = fn->function.return_type; length = fn->function.return_shape;
            if (type == TYPE_STRUCT) {
              struct StructDef* def = sem_resolve_struct(sem, fn->function.return_struct_name, fn->function.return_struct_tagged);
              valid = def != NULL; if (def) name = def->name;
            }
          }
        }
      } else if (operand->kind == AST_STRUCT_LITERAL && operand->struct_literal.nominal_name) {
        type = TYPE_STRUCT; name = operand->struct_literal.nominal_name;
      } else if (sem_const_root(sem, operand)) {
        enum TypeKind actual; i64 shape; const char* actual_name;
        valid = sem_resolve_access(sem, operand, &actual, &actual_name, &shape, TRUE);
        if (valid && (shape > 0 || ct_aggregate_type(actual))) {
          type = actual; length = shape; name = actual_name;
        }
      }
    }
    if (valid && type == TYPE_INVALID) {
      valid = ct_validate(sem, expr) && sem_infer_expr(sem, expr, &type);
    }
    if (valid && (length > 0 || ct_aggregate_type(type))) {
      u64 count;
      valid = sem_check_array_size(sem, type, name, length) && ct_slots(sem, type, name, length, &count);
      u64* data = valid ? ct_alloc(sem, count) : NULL;
      struct Ast* operand = expr->kind == AST_COMPTIME ? expr->comptime.operand : expr;
      valid = data && ct_aggregate(sem, operand, type, name, length, data);
      if (valid) {
        u64* cursor = data;
        struct Ast temporary = {0};
        struct Ast* folded = ct_materialize(sem, stmt->span, type, name, length, &cursor, &temporary);
        u64* saved = folded ? sem_alloc(sem, (size_t)count * sizeof(u64)) : NULL;
        if (!saved) valid = sem_fail(sem, "out of memory materializing const aggregate");
        else {
          memcpy(saved, data, (size_t)count * sizeof(u64));
          stmt->var_decl.constant_data = saved;
          *expr = *folded;
        }
      }
    } else if (valid) {
      valid = ct_validate(sem, expr);
      if (valid && type == TYPE_INVALID) valid = sem_infer_expr(sem, expr, &type);
      if (valid && !ct_type(type)) valid = sem_fail(sem, "const requires a scalar type");
      if (valid) valid = sem_check_expr(sem, expr, type) && ct_eval(sem, expr, type, &bits);
    }
  }
  sem->ct_frame = previous_frame;
  sem->ct_steps = previous_steps;
  sem->ct_allocations = previous_allocations;
  if (!previous_steps) compiler_arena_rewind(sem->ct_scratch, mark);
  if (!previous_steps && profile_observer) profile_observer(FALSE, 100000 - budget);
  if (!valid) return FALSE;
  sem->active_span = stmt->span;
  if (!sem_add_local(sem, stmt->var_decl.name, type)) return FALSE;
  struct SemanticLocal* local = sem_local_at(sem, sem->locals_count - 1);
  local->immutable = TRUE;
  local->ct_bits = bits;
  stmt->var_decl.type = type;
  if (stmt->var_decl.constant_data) {
    local->ct_data = stmt->var_decl.constant_data;
    local->const_value = expr;
    local->array_length = length;
    local->struct_name = name;
    stmt->var_decl.length = length;
    stmt->var_decl.length_expr = NULL;
    stmt->var_decl.struct_name = (char*)name;
    stmt->var_decl.tagged = TRUE;
    return TRUE;
  }
  expr->kind = AST_COMPTIME_VALUE;
  expr->comptime.type = type;
  expr->comptime.bits = bits;
  return TRUE;
}

enum CtFlow { CT_NORMAL, CT_RETURN, CT_BREAK, CT_CONTINUE, CT_ESCAPE };

internal struct Ast* sem_find_escape_label(struct Semantic* sem, const char* name) {
  for (struct SemanticEscapeScope* scope = sem->escape_scope; scope; scope = scope->previous)
    if (sem_name_equal(scope->label->escape_stmt.name, name)) return scope->label;
  return NULL;
}

internal b8 sem_select_condition(struct Semantic* sem, struct Ast* condition, b8* result);
internal b8 sem_select_statement(struct Semantic* sem, struct Ast* stmt);
internal b8 sem_check_stmt(struct Semantic* sem, struct Ast* stmt);
// Order canonical bit patterns without host signed conversions or overflow.
internal u64 sem_switch_key(enum TypeKind type, u64 bits) {
  u64 bias = type_is_signed(type_representation(type)) ? 1ULL << (ct_width(type) - 1) : 0;
  return (bits & ct_mask(type)) ^ bias;
}

internal b8 sem_switch_endpoint(struct Semantic* sem, struct Ast* label, enum TypeKind type, u64* bits) {
  // @comptime is allowed; ordinary runtime calls and expressions are not.
  if (!sem_check_expr(sem, label, type)) return FALSE;
  if (label->kind == AST_INT)
    *bits = (label->integer_negative ? 0ULL - label->integer_magnitude : label->integer_magnitude) & ct_mask(type);
  else if (label->kind == AST_COMPTIME_VALUE)
    *bits = ct_convert(label->comptime.bits, label->comptime.type, type);
  else return sem_fail(sem, "switch case requires a constant label");
  return TRUE;
}

// Enums permit unnamed representations, so this is coverage of declared
// numeric values only. An unmatched representation needs a checked exit.
internal b8 sem_switch_enum_exhaustive(struct Semantic* sem, enum TypeKind type, struct Ast* list) {
  if (!type_is_enum(type)) return FALSE;
  for (int i = 0; i < list->block.count; i++)
    if (!list->block.statements[i]->switch_case.label_count) return FALSE;
  struct EnumDef* def = sem->enums;
  while (def && def->type != type) def = def->next;
  if (!def || !def->member_count) return FALSE;
  for (int m = 0; m < def->member_count; m++) {
    u64 key = sem_switch_key(type, def->members[m].bits);
    b8 covered = FALSE;
    for (int i = 0; i < list->block.count && !covered; i++) {
      struct Ast* arm = list->block.statements[i];
      for (int k = 0; k < arm->switch_case.label_count; k++) {
        struct AstSwitchLabel* entry = &arm->switch_case.labels[k];
        if (sem_switch_key(type, entry->bits) <= key &&
            key <= sem_switch_key(type, entry->upper_bits)) {
          covered = TRUE;
          break;
        }
      }
    }
    if (!covered) return FALSE;
  }
  return TRUE;
}

internal b8 sem_switch_labels(struct Semantic* sem, struct Ast* stmt) {
  enum TypeKind type;
  struct Ast* selector = stmt->switch_stmt.selector;
  if (!sem_infer_expr(sem, selector, &type)) return FALSE;
  if (!type_is_integer(type) && !type_is_enum(type))
    return sem_fail(sem, "switch selector must be an integer or enum");
  if (!sem_check_expr(sem, selector, type)) return FALSE;
  stmt->switch_stmt.type = type;
  stmt->switch_stmt.enum_exhaustive = FALSE;
  struct Ast* list = stmt->switch_stmt.cases;
  for (int i = 0; i < list->block.count; i++) {
    struct Ast* arm = list->block.statements[i];
    for (int k = 0; k < arm->switch_case.label_count; k++) {
      struct AstSwitchLabel* entry = &arm->switch_case.labels[k];
      struct Ast* label = entry->expression;
      if (!sem_switch_endpoint(sem, label, type, &entry->bits)) return FALSE;
      entry->upper_bits = entry->bits;
      if (entry->upper && !sem_switch_endpoint(sem, entry->upper, type, &entry->upper_bits)) return FALSE;
      u64 lower = sem_switch_key(type, entry->bits);
      u64 upper = sem_switch_key(type, entry->upper_bits);
      if (lower > upper) {
        sem->active_span = label->span;
        return sem_fail(sem, "switch case range lower endpoint exceeds upper endpoint");
      }
      // Compare canonical inclusive intervals, including earlier labels in this arm.
      for (int j = 0; j <= i; j++) {
        struct Ast* other = list->block.statements[j];
        int limit = j == i ? k : other->switch_case.label_count;
        for (int l = 0; l < limit; l++) {
          struct AstSwitchLabel* previous = &other->switch_case.labels[l];
          if (lower <= sem_switch_key(type, previous->upper_bits) &&
              sem_switch_key(type, previous->bits) <= upper) {
            sem->active_span = label->span;
            return sem_fail(sem, entry->upper || previous->upper
              ? "overlapping switch case ranges or values" : "duplicate switch case value");
          }
        }
      }
    }
  }
  stmt->switch_stmt.enum_exhaustive = sem_switch_enum_exhaustive(sem, type, list);
  return TRUE;
}

internal b8 sem_check_switch_expr(struct Semantic* sem, struct Ast* expr,
    enum TypeKind type, const char* name) {
  if (type == TYPE_VOID || type == TYPE_INVALID || type_is_callback(type) || (type == TYPE_STRUCT && !name))
    return sem_fail(sem, "invalid switch expression result type");
  if (!sem_switch_labels(sem, expr)) return FALSE;
  struct Ast* list = expr->switch_stmt.cases;
  b8 has_default = FALSE;
  for (int i = 0; i < list->block.count; i++) {
    struct Ast* arm = list->block.statements[i];
    if (!arm->switch_case.label_count) has_default = TRUE;
    if (!(type == TYPE_STRUCT ? sem_check_struct_expr(sem, arm->switch_case.body, name)
                              : sem_check_expr(sem, arm->switch_case.body, type))) return FALSE;
  }
  if (!has_default && !expr->switch_stmt.enum_exhaustive)
    return sem_fail(sem, "switch expression requires default or exhaustive enum coverage");
  expr->switch_stmt.result_type = type;
  return TRUE;
}

internal struct Ast* ct_switch_value(struct Semantic* sem, struct Ast* expr) {
  u64 value;
  enum TypeKind type = expr->switch_stmt.type;
  if (!ct_checked_expr(sem, expr->switch_stmt.selector, type, &value)) return NULL;
  u64 key = sem_switch_key(type, value);
  struct Ast* fallback = NULL;
  struct Ast* list = expr->switch_stmt.cases;
  for (int i = 0; i < list->block.count; i++) {
    struct Ast* arm = list->block.statements[i];
    if (!arm->switch_case.label_count) fallback = arm->switch_case.body;
    for (int k = 0; k < arm->switch_case.label_count; k++) {
      struct AstSwitchLabel* entry = &arm->switch_case.labels[k];
      if (sem_switch_key(type, entry->bits) <= key && key <= sem_switch_key(type, entry->upper_bits))
        return arm->switch_case.body;
    }
  }
  if (!fallback) sem_fail(sem, "unmatched value in exhaustive enum switch");
  return fallback;
}

internal b8 ct_stmt(struct Semantic* sem, struct Ast* stmt, enum CtFlow* flow, u64* out);

internal b8 ct_run_defer(struct Semantic* sem, struct Ast* stmt) {
  enum CtFlow cleanup_flow = CT_NORMAL;
  u64 ignored = 0;
  return ct_stmt(sem, stmt->escape_stmt.body, &cleanup_flow, &ignored);
}

internal b8 ct_block_statements(struct Semantic* sem, struct Ast* block, enum CtFlow* flow, u64* out) {
  int reached = 0;
  b8 valid = TRUE;
  while (reached < block->block.count && valid && *flow == CT_NORMAL)
    valid = ct_stmt(sem, block->block.statements[reached++], flow, out);
  while (valid && reached > 0) {
    struct Ast* stmt = block->block.statements[--reached];
    if (stmt->kind == AST_DEFER) valid = ct_run_defer(sem, stmt);
  }
  return valid;
}

internal b8 ct_scoped_stmt(struct Semantic* sem, struct Ast* stmt, enum CtFlow* flow, u64* out) {
  int count = sem->locals_count, start = sem->scope_start;
  sem->scope_start = count;
  b8 valid = ct_stmt(sem, stmt, flow, out);
  if (valid && stmt->kind == AST_DEFER) valid = ct_run_defer(sem, stmt);
  sem_restore_locals(sem, count);
  sem->scope_start = start;
  return valid;
}

// Whole-vector updates use the same operand rules as their binary counterparts.
internal b8 sem_vector_update(struct Semantic* sem, enum TypeKind type,
    enum AssignOp op, struct Ast* value) {
  enum BinaryOp binary;
  if (!assign_binary_op(op, &binary) || !vector_binary_allowed(type, binary))
    return sem_fail(sem, "unsupported vector compound operator");
  enum TypeKind rhs;
  if (!sem_infer_expr(sem, value, &rhs)) return FALSE;
  enum TypeKind element = type_vector_element(type);
  if (binary_is_shift(binary)) {
    if (type_is_vector(rhs)) {
      if (!type_is_integer(type_vector_element(rhs)))
        return sem_fail(sem, "vector shift counts require integers");
      if (type_vector_lanes(type) != type_vector_lanes(rhs))
        return sem_fail(sem, "vector shift counts require matching lane counts");
      return TRUE;
    }
    if (value->kind == AST_COMPTIME_VALUE && type_is_integer(rhs) &&
        (value->comptime.bits & ct_mask(rhs)) >= (u64)type_width(element))
      return sem_fail(sem, "shift count out of range");
    return sem_check_shift_amount(sem, value, rhs, element);
  }
  if (type_is_vector(rhs)) {
    if (type != rhs)
      return sem_fail(sem, "vector operands require identical element types and lane counts");
    return TRUE;
  }
  if (type_is_mask(type) || !type_is_numeric(rhs))
    return sem_fail(sem, "implicit vector broadcast requires a numeric scalar and numeric vector");
  return sem_check_expr(sem, value, element);
}

// All addressable pointer slots use the same element-scaled update rules.
internal b8 sem_pointer_update(struct Semantic* sem, enum TypeKind type,
    i64 shape, enum AssignOp op, struct Ast* value) {
  if (type == TYPE_VOID && shape == ARRAY_RAW_POINTER)
    return sem_fail(sem, "pointer arithmetic requires a complete pointed-to type");
  if (op == ASSIGN_INC || op == ASSIGN_DEC) return TRUE;
  if (op != ASSIGN_ADD && op != ASSIGN_SUB)
    return sem_fail(sem, "invalid pointer update");
  enum TypeKind offset;
  if (!sem_infer_expr(sem, value, &offset)) return FALSE;
  if (!type_is_integer(offset)) return sem_fail(sem, "pointer offset must be an integer");
  return sem_check_expr(sem, value, offset);
}

// Numeric scalar places share the ordinary scalar assignment rules.
internal b8 sem_component_update(struct Semantic* sem, enum TypeKind type,
    enum AssignOp op, struct Ast* value) {
  enum BinaryOp binary;
  if (!type_is_numeric(type)) return sem_fail(sem, "scalar update requires numeric type");
  if (op == ASSIGN_INC || op == ASSIGN_DEC) return TRUE;
  if (!assign_binary_op(op, &binary))
    return sem_fail(sem, "unsupported component compound operator");
  if (binary_is_bitwise(binary) && !type_is_integer(type))
    return sem_fail(sem, "bitwise operators require integers");
  if (binary == BIN_MOD && type_is_float(type))
    return sem_fail(sem, "remainder requires integer operands");
  if (binary_is_shift(binary)) {
    enum TypeKind amount;
    if (!sem_infer_expr(sem, value, &amount)) return FALSE;
    return sem_check_shift_amount(sem, value, amount, type);
  }
  if (type_is_integer(type) && (binary == BIN_DIV || binary == BIN_MOD) &&
      value->kind == AST_INT && !value->integer_magnitude)
    return sem_fail(sem, "division by zero");
  return sem_check_expr(sem, value, type);
}

internal b8 ct_component_update(struct Semantic* sem, enum TypeKind type,
    enum AssignOp op, struct Ast* value, u64* data) {
  enum BinaryOp binary;
  enum TypeKind amount_type = type;
  u64 old = *data, amount, result;
  if (op == ASSIGN_INC || op == ASSIGN_DEC) {
    binary = op == ASSIGN_INC ? BIN_ADD : BIN_SUB;
    amount = type_is_float(type) ? ct_real_bits(1.0, type) : 1;
  } else {
    if (!assign_binary_op(op, &binary)) return sem_fail(sem, "unsupported component compound operator");
    if (binary_is_shift(binary) && !sem_infer_expr(sem, value, &amount_type)) return FALSE;
    if (!ct_checked_expr(sem, value, amount_type, &amount)) return FALSE;
  }
  if (!ct_binary(sem, binary, type, amount_type, type, old, amount, &result)) return FALSE;
  *data = result;
  return TRUE;
}

internal b8 ct_vector_update(struct Semantic* sem, enum TypeKind type,
    enum AssignOp op, struct Ast* value, u64* data) {
  enum BinaryOp binary;
  if (!assign_binary_op(op, &binary)) return sem_fail(sem, "unsupported vector compound operator");
  enum TypeKind rhs, element = type_vector_element(type);
  unsigned lanes = type_vector_lanes(type);
  u64 old[64], amount[64], result[64];
  memcpy(old, data, lanes * sizeof(u64));
  if (!sem_infer_expr(sem, value, &rhs)) return FALSE;
  if (type_is_vector(rhs)) {
    if (!ct_aggregate(sem, value, rhs, NULL, 0, amount)) return FALSE;
    rhs = type_vector_element(rhs);
  } else {
    if (!binary_is_shift(binary)) rhs = element;
    if (!ct_checked_expr(sem, value, rhs, amount)) return FALSE;
    for (unsigned i = 1; i < lanes; i++) amount[i] = amount[0];
  }
  for (unsigned i = 0; i < lanes; i++)
    if (!ct_binary(sem, binary, element, rhs, element, old[i], amount[i], result + i)) return FALSE;
  memcpy(data, result, lanes * sizeof(u64));
  return TRUE;
}

internal b8 ct_matrix_update(struct Semantic* sem, const char* name,
    enum AssignOp op, struct Ast* rhs, u64* data) {
  struct StructDef* def = sem_find_struct(sem, name);
  enum TypeKind element = type_vector_element(def->fields[0].type);
  unsigned count = (unsigned)(def->field_count * def->field_count);
  enum BinaryOp binary;
  u64 old[16], amount[16], result[16];
  if (!assign_binary_op(op, &binary) || !ct_charge(sem, count)) return FALSE;
  memcpy(old, data, count*sizeof(u64));
  b8 product = op == ASSIGN_MUL && rhs->matrix_update_operand;
  b8 scalar = (op == ASSIGN_MUL && !product) || op == ASSIGN_DIV;
  if (!ct_matrix_operand(sem, rhs, name, element, scalar, count, amount)) return FALSE;
  if (product) {
    if (!ct_matrix_multiply(sem, element, (unsigned)def->field_count, old, amount, result)) return FALSE;
  } else {
    for (unsigned i = 0; i < count; i++)
      if (!ct_binary(sem, binary, element, element, element, old[i], amount[i], result+i)) return FALSE;
  }
  memcpy(data, result, count*sizeof(u64));
  return TRUE;
}

internal b8 ct_struct_update(struct Semantic* sem, const char* name, enum AssignOp op,
    struct Ast* rhs, u64* data, struct Ast* sig) {
  if (!sig) return ct_matrix_update(sem, name, op, rhs, data);
  u64 count, ignored;
  if (!ct_slots(sem, TYPE_STRUCT, name, 0, &count)) return FALSE;
  u64* result = ct_alloc(sem, count);
  if (!result) return FALSE;
  // Only the type is needed to resolve the already checked receiver; the
  // actual value is copied from the selected place before evaluating RHS.
  struct Ast typed = {0};
  typed.kind = AST_STRUCT_LITERAL; typed.span = rhs->span; typed.struct_literal.nominal_name = name;
  struct Ast* args[2] = {&typed, rhs};
  struct Ast call = {0};
  call.kind = AST_CALL; call.span = rhs->span; call.call.callee = sig->function.name;
  call.call.args = args; call.call.arg_count = 2; call.call.signature = sig;
  if (!ct_call_impl(sem, &call, TYPE_STRUCT, &ignored, result, data)) return FALSE;
  memcpy(data, result, (size_t)count * sizeof(u64));
  return TRUE;
}

internal b8 ct_assign(struct Semantic* sem, struct Ast* stmt) {
  struct SemanticLocal* local = sem_find_local(sem, stmt->assign.name);
  if (local && local->immutable)
    return sem_fail(sem, "cannot modify constant: %s", local->name);
  if (local && local->ct_data && !local->file_scope && !local->persistent &&
      (!local->borrowed || local->array_length > 0)) {
    if (stmt->assign.op != ASSIGN_SET) {
      if (!sem_check_stmt(sem, stmt)) return FALSE;
      if (!local->array_length && local->type == TYPE_STRUCT)
        return ct_struct_update(sem, local->struct_name, stmt->assign.op, stmt->assign.value, local->ct_data, stmt->assign.custom_update);
      if (local->array_length || !type_is_vector(local->type))
        return sem_fail(sem, "comptime aggregate assignment requires '='");
      return ct_vector_update(sem, local->type, stmt->assign.op, stmt->assign.value, local->ct_data);
    }
    u64 count;
    if (!ct_slots(sem, local->type, local->struct_name, local->array_length, &count)) return FALSE;
    if (!sem_check_stmt(sem, stmt)) return FALSE;
    u64* tmp = ct_alloc(sem, count);
    if (!tmp) return FALSE;
    if (stmt->assign.layout == LAYOUT_ASSIGN_SCATTER || stmt->assign.layout == LAYOUT_ASSIGN_SPLIT) {
      struct StructDef* def = sem_find_struct(sem, local->struct_name);
      i64 length = split_record_count(def);
      const char* record = split_record_tag(def);
      u64 stride;
      if (!ct_slots(sem, TYPE_STRUCT, record, 0, &stride) || !ct_charge(sem, count)) return FALSE;
      // Evaluator storage is not target byte layout. Clear all physical slots
      // so the unused lanes of a blocked destination are zero after conversion.
      memset(tmp, 0, (size_t)count * sizeof(u64));
      if (stmt->assign.layout == LAYOUT_ASSIGN_SPLIT) {
        enum TypeKind type; const char* name; i64 shape; u64* source;
        if (!ct_place(sem, stmt->assign.value, &type, &name, &shape, &source)) return FALSE;
        struct StructDef* source_def = sem_find_struct(sem, name);
        if (type != TYPE_STRUCT || shape || !struct_is_split_layout(source_def))
          return sem_fail(sem, "invalid comptime split conversion source");
        u64* item = ct_alloc(sem, stride);
        if (!item || !ct_charge(sem, stride * (u64)length)) return FALSE;
        for (u64 i = 0; i < (u64)length; i++) {
          if (!ct_split_transfer(sem, source_def, source, i, item, FALSE) ||
              !ct_split_transfer(sem, def, tmp, i, item, TRUE)) return FALSE;
        }
      } else {
        u64* source = ct_alloc(sem, stride * (u64)length);
        if (!source || !ct_aggregate(sem, stmt->assign.value, TYPE_STRUCT, record, length, source)) return FALSE;
        for (u64 i = 0; i < (u64)length; i++)
          if (!ct_split_transfer(sem, def, tmp, i, source + i * stride, TRUE)) return FALSE;
      }
    } else if (stmt->assign.layout == LAYOUT_ASSIGN_GATHER) {
      enum TypeKind type; const char* name; i64 shape; u64* source;
      if (!ct_place(sem, stmt->assign.value, &type, &name, &shape, &source)) return FALSE;
      struct StructDef* def = sem_find_struct(sem, name);
      if (type != TYPE_STRUCT || shape || !struct_is_split_layout(def))
        return sem_fail(sem, "invalid comptime split conversion source");
      u64 stride = count / (u64)local->array_length;
      if (!ct_charge(sem, count)) return FALSE;
      for (u64 i = 0; i < (u64)local->array_length; i++)
        if (!ct_split_transfer(sem, def, source, i, tmp + i * stride, FALSE)) return FALSE;
    } else if (!ct_aggregate(sem, stmt->assign.value, local->type, local->struct_name, local->array_length, tmp)) return FALSE;
    memcpy(local->ct_data, tmp, (size_t)count * sizeof(u64));
    return TRUE;
  }
  if (!local || local->file_scope || local->persistent ||
      local->array_length || !ct_type(local->type))
    return sem_fail(sem, "comptime assignment requires a mutable scalar frame local");
  if (!sem_check_stmt(sem, stmt)) return FALSE;
  enum TypeKind type = local->type, amount_type = type;
  enum AssignOp op = stmt->assign.op;
  u64 amount, result;
  if (assign_is_shift(op) && !sem_infer_expr(sem, stmt->assign.value, &amount_type)) return FALSE;
  if (stmt->assign.value) {
    if (!ct_checked_expr(sem, stmt->assign.value, amount_type, &amount)) return FALSE;
  } else amount = type_is_float(type) ? ct_real_bits(1.0, type) : 1;
  sem->active_span = stmt->span;
  if (op == ASSIGN_SET) {
    local->ct_bits = amount;
    return TRUE;
  }
  enum BinaryOp binary;
  switch (op) {
    case ASSIGN_ADD: case ASSIGN_INC: binary = BIN_ADD; break;
    case ASSIGN_SUB: case ASSIGN_DEC: binary = BIN_SUB; break;
    case ASSIGN_MUL: binary = BIN_MUL; break;
    case ASSIGN_DIV: binary = BIN_DIV; break;
    case ASSIGN_MOD: binary = BIN_MOD; break;
    case ASSIGN_BIT_AND: binary = BIN_BIT_AND; break;
    case ASSIGN_BIT_OR: binary = BIN_BIT_OR; break;
    case ASSIGN_BIT_XOR: binary = BIN_BIT_XOR; break;
    case ASSIGN_SHIFT_LEFT: binary = BIN_SHIFT_LEFT; break;
    case ASSIGN_SHIFT_RIGHT: binary = BIN_SHIFT_RIGHT; break;
    default: return sem_fail(sem, "unsupported comptime assignment operator");
  }
  if (!ct_binary(sem, binary, type, amount_type, type, local->ct_bits, amount, &result)) return FALSE;
  local->ct_bits = result;
  return TRUE;
}

// Build ordinary loop nodes in the compilation arena. The hidden counter is
// unspellable in source, and the optional public index is a per-iteration copy.
internal struct Ast* iteration_node(struct Semantic* sem, struct Ast* loop, enum ASTKind kind) {
  struct Ast* node = sem_alloc(sem, sizeof(*node));
  node->kind = kind;
  node->span = loop->span;
  return node;
}
internal struct Ast* iteration_ident(struct Semantic* sem, struct Ast* loop, const char* name) {
  struct Ast* node = iteration_node(sem, loop, AST_IDENT);
  node->name = (char*)name;
  return node;
}
internal struct Ast* iteration_integer(struct Semantic* sem, struct Ast* loop, i64 value) {
  struct Ast* node = iteration_node(sem, loop, AST_INT);
  node->int_value = value;
  node->integer_magnitude = (u64)value;
  return node;
}
internal b8 sem_lower_array_iteration(struct Semantic* sem, struct Ast* loop) {
  struct Ast* source = loop->for_stmt.iteration_source;
  if (!source) return TRUE;
  const char* value = loop->for_stmt.iteration_value;
  const char* index = loop->for_stmt.iteration_index;
  struct Ast* root = source;
  while (root->kind == AST_FIELD) root = root->field.base;
  if (root->kind != AST_IDENT)
    return sem_fail(sem, "Array iteration requires a named array or inline field");
  if (!strcmp(root->name, value) || (index && (!strcmp(root->name, index) || !strcmp(value, index))))
    return sem_fail(sem, "Array iteration source and bindings must have distinct names");
  struct SemanticLocal* local = sem_find_local(sem, root->name);
  if (!local) return sem_fail(sem, "Array iteration requires a named array or inline field");
  // Iterate layout wrappers as logical records, never their physical fields.
  struct StructDef* owner = local->type == TYPE_STRUCT && !local->array_length
    ? sem_find_struct(sem, local->struct_name) : NULL;
  if (source != root && (struct_is_split_layout(owner) || struct_is_any_view(owner)))
    return sem_fail(sem, "Iterate the logical collection, not its physical fields");
  b8 pointer = loop->for_stmt.iteration_pointer;
  if (pointer && local->immutable) return sem_fail(sem, "Pointer iteration requires mutable array storage");
  if (pointer && sem->ct_frame) return sem_fail(sem, "Pointer iteration is runtime-only");
  enum TypeKind type;
  const char* tag;
  i64 length;
  if (!sem_resolve_access(sem, source, &type, &tag, &length, !pointer)) return FALSE;
  if (!length && type == TYPE_STRUCT) {
    struct StructDef* wrapper = sem_find_struct(sem, tag);
    if (wrapper && wrapper->index_field) {
      struct Ast* field = iteration_node(sem, loop, AST_FIELD);
      field->field.base = source;
      field->field.field = wrapper->fields[wrapper->index_field - 1].name;
      source = field;
      if (!sem_resolve_access(sem, source, &type, &tag, &length, !pointer)) return FALSE;
    }
  }
  struct StructDef* collection = !length && type == TYPE_STRUCT ? sem_find_struct(sem, tag) : NULL;
  b8 runtime_view = struct_is_any_view(collection);
  b8 split = struct_is_split_view(collection) || struct_is_split_layout(collection);
  i64 count = 0, element_shape = 0;
  if (runtime_view || split) {
    if (pointer && split)
      return sem_fail(sem, "Pointer iteration requires contiguous records");
    if (runtime_view && sem->ct_frame)
      return sem_fail(sem, "View iteration is runtime-only");
    if (split) {
      type = TYPE_STRUCT;
      tag = runtime_view ? split_view_record_tag(collection) : split_record_tag(collection);
      if (!runtime_view) count = split_record_count(collection);
    } else {
      type = collection->fields[0].type;
      tag = collection->fields[0].struct_name;
    }
  } else if (!length && type_is_vector(type)) {
    // SIMD lanes are values, not independent iteration addresses. Masks in
    // particular have an internal byte representation distinct from bool.
    if (pointer) return sem_fail(sem, "SIMD iteration requires value bindings");
    count = (i64)type_vector_lanes(type);
    type = type_vector_element(type);
    tag = NULL;
  } else {
    if (length <= 0 || shape_is_pointer_array(length))
      return sem_fail(sem, "Array iteration requires a fixed-size array, SIMD value or memory view");
    count = shape_array_count(length);
    element_shape = shape_deref(length);
  }
  if (pointer && shape_is_multi_array(element_shape))
    return sem_fail(sem, "Pointer iteration of multidimensional planes is not supported");
  struct StructDef* def = type == TYPE_STRUCT ? sem_find_struct(sem, tag) : NULL;
  b8 tagged = def ? (def->is_union ? AGGREGATE_UNION : AGGREGATE_STRUCT) : FALSE;
  const char* counter = "$iteration_counter";
  struct Ast* init = iteration_node(sem, loop, AST_VAR_DECL);
  init->var_decl.type = TYPE_USIZE;
  init->var_decl.name = (char*)counter;
  init->var_decl.value = iteration_integer(sem, loop, 0);
  struct Ast* condition = iteration_node(sem, loop, AST_BINARY);
  condition->binary.op = BIN_LESS;
  condition->binary.left = iteration_ident(sem, loop, counter);
  if (runtime_view) {
    // Like an explicit counted loop, read the current accessible length at
    // each condition. Ordinary checked indexing validates each selection.
    struct Ast* extent = iteration_node(sem, loop, AST_FIELD);
    extent->field.base = source;
    extent->field.field = "length";
    condition->binary.right = extent;
  } else condition->binary.right = iteration_integer(sem, loop, count);
  struct Ast* increment = iteration_node(sem, loop, AST_ASSIGN);
  increment->assign.name = (char*)counter;
  increment->assign.op = ASSIGN_INC;
  struct Ast* element = iteration_node(sem, loop, AST_INDEX);
  element->index.base = source;
  element->index.offset = iteration_ident(sem, loop, counter);
  struct Ast* binding;
  if (pointer || element_shape) {
    binding = iteration_node(sem, loop, AST_ARRAY_DECL);
    binding->array_decl.type = type;
    binding->array_decl.struct_name = (char*)tag;
    binding->array_decl.tagged = tagged;
    binding->array_decl.name = (char*)value;
    binding->array_decl.length = pointer
      ? (element_shape ? shape_array_pointer(element_shape) : ARRAY_RAW_POINTER)
      : element_shape;
    if (pointer) {
      struct Ast* address = iteration_node(sem, loop, AST_UNARY);
      address->unary.op = UN_ADDRESS_OF;
      address->unary.operand = element;
      binding->array_decl.initializer = address;
    } else binding->array_decl.initializer = element;
  } else if (def) {
    binding = iteration_node(sem, loop, AST_STRUCT_VAR_DECL);
    binding->struct_var.struct_name = (char*)tag;
    binding->struct_var.tagged = tagged;
    binding->struct_var.name = (char*)value;
    binding->struct_var.value = element;
  } else {
    binding = iteration_node(sem, loop, AST_VAR_DECL);
    binding->var_decl.type = type;
    binding->var_decl.name = (char*)value;
    binding->var_decl.value = element;
  }
  struct Ast* body = iteration_node(sem, loop, AST_BLOCK);
  body->block.count = index ? 3 : 2;
  body->block.statements = sem_alloc(sem, (size_t)body->block.count * sizeof(struct Ast*));
  body->block.statements[0] = binding;
  if (index) {
    struct Ast* public_index = iteration_node(sem, loop, AST_VAR_DECL);
    public_index->var_decl.type = TYPE_USIZE;
    public_index->var_decl.name = (char*)index;
    public_index->var_decl.value = iteration_ident(sem, loop, counter);
    body->block.statements[1] = public_index;
  }
  body->block.statements[body->block.count - 1] = loop->for_stmt.body;
  loop->for_stmt.initializer = init;
  loop->for_stmt.condition = condition;
  loop->for_stmt.increment = increment;
  loop->for_stmt.body = body;
  loop->for_stmt.iteration_source = NULL;
  return TRUE;
}

internal b8 ct_loop(struct Semantic* sem, struct Ast* stmt, enum CtFlow* flow, u64* out) {
  b8 is_for = stmt->kind == AST_FOR;
  if (is_for && !sem_lower_array_iteration(sem, stmt)) return FALSE;
  b8 post_test = !is_for && stmt->while_stmt.post_test;
  struct Ast* condition = is_for ? stmt->for_stmt.condition : stmt->while_stmt.condition;
  struct Ast* body = is_for ? stmt->for_stmt.body : stmt->while_stmt.body;
  int count = sem->locals_count, start = sem->scope_start;
  sem->scope_start = count;
  b8 valid = TRUE;
  if (is_for && stmt->for_stmt.initializer)
    valid = ct_stmt(sem, stmt->for_stmt.initializer, flow, out);
  sem->loop_depth++;
  while (valid && *flow == CT_NORMAL) {
    if (!ct_step(sem, stmt->span)) { valid = FALSE; break; }
    u64 test = 1;
    if (!post_test && condition && !ct_checked_expr(sem, condition, TYPE_BOOL, &test)) {
      valid = FALSE;
      break;
    }
    if (!test) break;
    valid = ct_scoped_stmt(sem, body, flow, out);
    if (!valid || *flow == CT_RETURN || *flow == CT_ESCAPE) break;
    if (*flow == CT_BREAK) { *flow = CT_NORMAL; break; }
    // Continue in a for loop still executes its increment.
    *flow = CT_NORMAL;
    if (is_for && stmt->for_stmt.increment)
      valid = ct_stmt(sem, stmt->for_stmt.increment, flow, out);
    if (post_test) {
      if (!ct_checked_expr(sem, condition, TYPE_BOOL, &test)) { valid = FALSE; break; }
      if (!test) break;
    }
  }
  sem->loop_depth--;
  sem_restore_locals(sem, count);
  sem->scope_start = start;
  return valid;
}

internal b8 ct_stmt(struct Semantic* sem, struct Ast* stmt, enum CtFlow* flow, u64* out) {
  if (!ct_step(sem, stmt->span)) return FALSE;
  switch (stmt->kind) {
    case AST_CONST_DECL: return sem_const_decl(sem, stmt);
    case AST_DEFER: return sem_check_stmt(sem, stmt);
    case AST_RETURN:
      if (!stmt->return_value) return sem_fail(sem, "comptime requires a scalar return value");
      if (sem->ct_result) {
        if (!ct_aggregate(sem, stmt->return_value, sem->return_type, sem->return_struct_name, sem->return_shape, sem->ct_result)) return FALSE;
      } else if (!ct_checked_expr(sem, stmt->return_value, sem->return_type, out)) return FALSE;
      *flow = CT_RETURN;
      return TRUE;
    case AST_VAR_DECL: {
      if (stmt->uninitialized_storage) return sem_fail(sem, "uninitialized storage is not supported during comptime execution");
      if (type_is_vector(stmt->var_decl.type) && !stmt->persistent_storage) {
        enum TypeKind type = stmt->var_decl.type;
        u64* data = ct_alloc(sem, type_vector_lanes(type));
        if (!data || !ct_aggregate(sem, stmt->var_decl.value, type, NULL, 0, data) ||
            !sem_add_local(sem, stmt->var_decl.name, type)) return FALSE;
        sem_local_at(sem, sem->locals_count - 1)->ct_data = data;
        return TRUE;
      }
      if (stmt->persistent_storage || !ct_type(stmt->var_decl.type))
        return sem_fail(sem, "comptime requires nonpersistent scalar locals");
      u64 bits;
      if (!ct_checked_expr(sem, stmt->var_decl.value, stmt->var_decl.type, &bits) ||
          !sem_add_local(sem, stmt->var_decl.name, stmt->var_decl.type)) return FALSE;
      sem_local_at(sem, sem->locals_count - 1)->ct_bits = bits;
      return TRUE;
    }
    case AST_ARRAY_DECL: case AST_STRUCT_VAR_DECL: {
      if (stmt->uninitialized_storage) return sem_fail(sem, "uninitialized storage is not supported during comptime execution");
      if (stmt->persistent_storage) return sem_fail(sem, "comptime requires nonpersistent aggregate locals");
      int before = sem->locals_count;
      if (!sem_check_stmt(sem, stmt)) return FALSE;
      struct SemanticLocal local = *sem_local_at(sem, before);
      sem_restore_locals(sem, before);
      u64 count;
      if (!ct_slots(sem, local.type, local.struct_name, local.array_length, &count)) return FALSE;
      local.ct_data = ct_alloc(sem, count);
      if (!local.ct_data) return FALSE;
      struct Ast literal = {0};
      literal.span = stmt->span;
      struct Ast* init;
      if (stmt->kind == AST_ARRAY_DECL) {
        init = stmt->array_decl.initializer;
        literal.kind = AST_ARRAY_LITERAL;
        literal.struct_literal.values = stmt->array_decl.values;
        literal.struct_literal.count = stmt->array_decl.value_count;
      } else {
        init = stmt->struct_var.value;
        literal.kind = AST_STRUCT_LITERAL;
        literal.struct_literal.values = stmt->struct_var.values;
        literal.struct_literal.count = stmt->struct_var.value_count;
      }
      if (local.type == TYPE_STRUCT && !local.array_length && init &&
          stmt->kind == AST_STRUCT_VAR_DECL && stmt->struct_var.split_initializer == SPLIT_INIT_PHYSICAL) {
        if (!ct_aggregate(sem, init, local.type, local.struct_name, 0, local.ct_data)) return FALSE;
      } else if (local.type == TYPE_STRUCT && !local.array_length &&
          struct_is_split_layout(sem_find_struct(sem, local.struct_name))) {
        struct StructDef* def = sem_find_struct(sem, local.struct_name);
        if (!ct_charge(sem, count)) return FALSE;
        memset(local.ct_data, 0, (size_t)count * sizeof(u64));
        if (init) {
          const char* record = split_record_tag(def);
          i64 length = split_record_count(def);
          u64 stride;
          if (!ct_slots(sem, TYPE_STRUCT, record, 0, &stride) || !ct_charge(sem, count)) return FALSE;
          u8 mode = stmt->struct_var.split_initializer;
          if (mode == SPLIT_INIT_LAYOUT) {
            enum TypeKind actual; const char* name; i64 shape; u64* source;
            if (!ct_place(sem, init, &actual, &name, &shape, &source)) return FALSE;
            struct StructDef* source_def = sem_find_struct(sem, name);
            if (actual != TYPE_STRUCT || shape || !struct_is_split_layout(source_def))
              return sem_fail(sem, "invalid comptime split conversion source");
            u64* item = ct_alloc(sem, stride);
            if (!item || !ct_charge(sem, stride * (u64)length)) return FALSE;
            for (u64 i = 0; i < (u64)length; i++) {
              if (!ct_split_transfer(sem, source_def, source, i, item, FALSE) ||
                  !ct_split_transfer(sem, def, local.ct_data, i, item, TRUE)) return FALSE;
            }
          } else {
            i64 source_length = mode == SPLIT_INIT_ARRAY ? length : 0;
            u64* source = ct_alloc(sem, source_length ? stride * (u64)length : stride);
            if (!source || !ct_aggregate(sem, init, TYPE_STRUCT, record, source_length, source)) return FALSE;
            for (u64 i = 0; i < (u64)length; i++)
              if (!ct_split_transfer(sem, def, local.ct_data, i,
                  source + (source_length ? i * stride : 0), TRUE)) return FALSE;
          }
        }
      } else if (stmt->kind == AST_ARRAY_DECL && stmt->array_decl.soa_initializer) {
        enum TypeKind actual; const char* name; i64 shape; u64* source;
        if (!ct_place(sem, init, &actual, &name, &shape, &source)) return FALSE;
        struct StructDef* def = sem_find_struct(sem, name);
        if (actual != TYPE_STRUCT || shape || !struct_is_split_layout(def))
          return sem_fail(sem, "invalid comptime split conversion source");
        u64 stride = count / (u64)local.array_length;
        if (!ct_charge(sem, count)) return FALSE;
        for (u64 i = 0; i < (u64)local.array_length; i++)
          if (!ct_split_transfer(sem, def, source, i, local.ct_data + i * stride, FALSE)) return FALSE;
      } else if (!ct_aggregate(sem, init ? init : &literal, local.type, local.struct_name, local.array_length, local.ct_data)) return FALSE;
      if (!sem_add_local(sem, local.name, local.type)) return FALSE;
      struct SemanticLocal* installed = sem_local_at(sem, sem->locals_count - 1);
      local.previous = installed->previous;
      *installed = local;
      return TRUE;
    }
    case AST_INDEX_ASSIGN: case AST_FIELD_ASSIGN: {
      if (!sem_check_stmt(sem, stmt)) return FALSE;
      struct Ast target = {0}; target.span = stmt->span;
      struct Ast* value;
      enum AssignOp op;
      if (stmt->kind == AST_INDEX_ASSIGN) {
        target.kind = AST_INDEX; target.index.base = stmt->index_assign.base; target.index.offset = stmt->index_assign.offset;
        target.index.explicit_deref = stmt->index_assign.explicit_deref;
        value = stmt->index_assign.value;
        op = stmt->index_assign.op;
      } else {
        target.kind = AST_FIELD; target.field.base = stmt->field_assign.base; target.field.field = stmt->field_assign.field;
        value = stmt->field_assign.value;
        op = stmt->field_assign.op;
      }
      enum TypeKind type; const char* name; i64 shape; u64* data;
      if (!sem_resolve_place(sem, &target, &type, &name, &shape)) return FALSE;
      if (target.kind == AST_INDEX && target.index.soa_source) {
        struct StructDef* def; u64 index, count;
        if (!ct_soa_selection(sem, &target, &def, &data, &index) ||
            !ct_slots(sem, type, name, 0, &count)) return FALSE;
        u64* record = ct_alloc(sem, count);
        return record && ct_aggregate(sem, value, type, name, 0, record) &&
          ct_soa_transfer(sem, def, data, index, record, TRUE);
      }
      if (ast_is_split_vector(&target)) {
        u64* addresses[4]; u64 values[4];
        if (!ct_split_vector_addresses(sem, &target, addresses)) return FALSE;
        unsigned lanes = type_vector_lanes(type);
        if (op == ASSIGN_SET) {
          if (!ct_vector(sem, value, type, values)) return FALSE;
        } else {
          for (unsigned i = 0; i < lanes; i++) values[i] = *addresses[i];
          if (!ct_vector_update(sem, type, op, value, values)) return FALSE;
        }
        for (unsigned i = 0; i < lanes; i++) *addresses[i] = values[i];
        return TRUE;
      }
      if (stmt->kind == AST_FIELD_ASSIGN && stmt->field_assign.ordinal == AST_FIELD_SWIZZLE_ORDINAL) {
        u64* split[4];
        b8 scattered = ast_is_split_vector(target.field.base);
        if (scattered) {
          type = target.field.base->index.base->field.split_vector; shape = 0;
          if (!ct_split_vector_addresses(sem, target.field.base, split)) return FALSE;
        } else if (!ct_place(sem, target.field.base, &type, &name, &shape, &data)) return FALSE;
        unsigned indices[4];
        unsigned count = type_vector_swizzle(type, target.field.field, indices);
        if (shape || !count) return sem_fail(sem, "invalid comptime swizzle destination");
        enum TypeKind selected_type = type_vector(type_vector_element(type), count);
        u64 selected[4];
        if (op == ASSIGN_SET) {
          if (!ct_vector(sem, value, selected_type, selected)) return FALSE;
        } else {
          for (unsigned i = 0; i < count; i++) selected[i] = scattered ? *split[indices[i]] : data[indices[i]];
          if (!ct_vector_update(sem, selected_type, op, value, selected)) return FALSE;
        }
        for (unsigned i = 0; i < count; i++) {
          if (scattered) *split[indices[i]] = selected[i];
          else data[indices[i]] = selected[i];
        }
        return TRUE;
      }
      if (!ct_place(sem, &target, &type, &name, &shape, &data)) return FALSE;
      if (op != ASSIGN_SET && type == TYPE_STRUCT) return ct_struct_update(sem, name, op, value, data,
        stmt->kind == AST_INDEX_ASSIGN ? stmt->index_assign.custom_update : stmt->field_assign.custom_update);
      if (op != ASSIGN_SET) return type_is_vector(type)
        ? ct_vector_update(sem, type, op, value, data)
        : ct_component_update(sem, type, op, value, data);
      if (shape > 0 || ct_aggregate_type(type)) {
        u64 count;
        if (!ct_slots(sem, type, name, shape, &count)) return FALSE;
        u64* tmp = ct_alloc(sem, count);
        if (!tmp || !ct_aggregate(sem, value, type, name, shape, tmp)) return FALSE;
        memcpy(data, tmp, (size_t)count * sizeof(u64)); return TRUE;
      }
      return ct_checked_expr(sem, value, type, data);
    }
    case AST_ASSIGN:
      if (sem->method_owner && !sem_has_lexical_local(sem, stmt->assign.name) &&
          sem_find_field(sem->method_owner, stmt->assign.name)) {
        if (!sem_check_stmt(sem, stmt)) return FALSE;
        return ct_stmt(sem, stmt, flow, out);
      }
      return ct_assign(sem, stmt);
    case AST_SWITCH: {
      if (!sem_switch_labels(sem, stmt)) return FALSE;
      u64 value;
      if (!ct_checked_expr(sem, stmt->switch_stmt.selector, stmt->switch_stmt.type, &value)) return FALSE;
      struct Ast* list = stmt->switch_stmt.cases;
      int selected = -1, fallback = -1;
      for (int i = 0; i < list->block.count && selected < 0; i++) {
        struct Ast* arm = list->block.statements[i];
        if (!arm->switch_case.label_count) fallback = i;
        for (int k = 0; k < arm->switch_case.label_count; k++) {
          struct AstSwitchLabel* entry = &arm->switch_case.labels[k];
          u64 key = sem_switch_key(stmt->switch_stmt.type, value);
          if (sem_switch_key(stmt->switch_stmt.type, entry->bits) <= key &&
              key <= sem_switch_key(stmt->switch_stmt.type, entry->upper_bits)) {
            selected = i; break;
          }
        }
      }
      if (selected < 0) selected = fallback;
      if (selected < 0) {
        if (stmt->switch_stmt.enum_exhaustive)
          return sem_fail(sem, "unmatched value in exhaustive enum switch");
        return TRUE;
      }
      sem->switch_depth++;
      b8 valid = TRUE;
      for (int i = selected; i < list->block.count; i++) {
        struct Ast* arm = list->block.statements[i];
        valid = ct_scoped_stmt(sem, arm->switch_case.body, flow, out);
        if (!valid || *flow != CT_NORMAL || !arm->switch_case.fallthrough) break;
      }
      sem->switch_depth--;
      if (*flow == CT_BREAK) *flow = CT_NORMAL;
      return valid;
    }
    case AST_LOOP_LABEL: {
      if (sem_find_escape_label(sem, stmt->escape_stmt.name))
        return sem_fail(sem, "Duplicate enclosing loop label: %s", stmt->escape_stmt.name);
      struct SemanticEscapeScope scope = {stmt, sem->escape_scope};
      sem->escape_scope = &scope;
      b8 valid = ct_stmt(sem, stmt->escape_stmt.body, flow, out);
      sem->escape_scope = scope.previous;
      if (*flow == CT_ESCAPE && sem->ct_escape_target == stmt) {
        *flow = CT_NORMAL;
        sem->ct_escape_target = NULL;
      }
      return valid;
    }
    case AST_ESCAPE:
      sem->ct_escape_target = sem_find_escape_label(sem, stmt->escape_stmt.name);
      if (!sem->ct_escape_target) return sem_fail(sem, "escape requires an enclosing loop label: %s", stmt->escape_stmt.name);
      *flow = CT_ESCAPE;
      return TRUE;
    case AST_FOR: case AST_WHILE: return ct_loop(sem, stmt, flow, out);
    case AST_BREAK:
      if (!sem->loop_depth && !sem->switch_depth) return sem_fail(sem, "break outside loop");
      *flow = CT_BREAK;
      return TRUE;
    case AST_CONTINUE:
      if (!sem->loop_depth) return sem_fail(sem, "continue outside loop");
      *flow = CT_CONTINUE;
      return TRUE;
    case AST_COMPTIME_IF:
      if (!sem_select_statement(sem, stmt)) return FALSE;
      return ct_stmt(sem, stmt, flow, out);
    case AST_IF: {
      u64 condition;
      if (!ct_checked_expr(sem, stmt->if_stmt.condition, TYPE_BOOL, &condition)) return FALSE;
      struct Ast* branch = condition ? stmt->if_stmt.then_branch : stmt->if_stmt.else_branch;
      return !branch || ct_scoped_stmt(sem, branch, flow, out);
    }
    case AST_BLOCK: {
      int count = sem->locals_count, start = sem->scope_start;
      sem->scope_start = count;
      b8 valid = ct_block_statements(sem, stmt, flow, out);
      sem_restore_locals(sem, count);
      sem->scope_start = start;
      return valid;
    }
    case AST_CALL:
      if (stmt->call.asm_type) return sem_fail(sem, "inline assembly cannot execute at compile time");
      return sem_fail(sem, "unsupported statement in comptime function");
    default:
      return sem_fail(sem, "unsupported statement in comptime function");
  }
}

// Work in unsigned bit patterns, including at the signed 64-bit limits.
internal u64 ct_integer_intrinsic_lane(enum MathIntrinsic op, enum TypeKind type, u64 a, u64 b) {
  unsigned width = (unsigned)ct_width(type);
  u64 mask = ct_mask(type), sign = 1ULL << (width - 1);
  a &= mask;
  switch (op) {
    case MATH_SATURATING_ADD: case MATH_SATURATING_SUB: {
      b &= mask;
      b8 add = op == MATH_SATURATING_ADD;
      if (!type_is_signed(type)) {
        if (add) return b > mask - a ? mask : a + b;
        return b > a ? 0 : a - b;
      }
      u64 result = (add ? a + b : a - b) & mask;
      b8 overflow = add ? !((a ^ b) & sign) && !!((a ^ result) & sign)
                        : !!((a ^ b) & sign) && !!((a ^ result) & sign);
      return overflow ? (a & sign ? sign : sign - 1) : result;
    }
    case MATH_ROTATE_LEFT: case MATH_ROTATE_RIGHT: {
      unsigned count = (unsigned)(b & (width - 1));
      if (!count) return a;
      if (op == MATH_ROTATE_RIGHT) count = width - count;
      return ((a << count) | (a >> (width - count))) & mask;
    }
    case MATH_POPCOUNT: {
      u64 count = 0;
      while (a) { a &= a - 1; count++; }
      return count;
    }
    case MATH_CLZ: {
      unsigned count = 0;
      while (count < width && !(a & (sign >> count))) count++;
      return count;
    }
    case MATH_CTZ: {
      unsigned count = 0;
      while (count < width && !(a & (1ULL << count))) count++;
      return count;
    }
    case MATH_BITREVERSE: {
      u64 result = 0;
      for (unsigned i = 0; i < width; i++) { result = (result << 1) | (a & 1); a >>= 1; }
      return result;
    }
    case MATH_BSWAP: {
      u64 result = 0;
      for (unsigned i = 0; i < width; i += 8) { result = (result << 8) | (a & 255); a >>= 8; }
      return result;
    }
    default: return 0; // Only validated integer intrinsics reach this helper.
  }
}

internal b8 ct_integer_intrinsic(struct Semantic* sem, struct Ast* expr, enum TypeKind expected, u64* out, u64* aggregate) {
  enum MathIntrinsic op = expr->call.math_intrinsic;
  enum TypeKind result = expr->call.signature->function.return_type;
  b8 vector = type_is_vector(result);
  if (!!aggregate != !!vector) return sem_fail(sem, "comptime integer intrinsic requires matching result context");
  enum TypeKind element = vector ? type_vector_element(result) : result;
  unsigned lanes = vector ? type_vector_lanes(result) : 1;
  u64 a[64], b[64] = {0};
  if (vector) {
    if (!ct_aggregate(sem, expr->call.args[0], result, NULL, 0, a)) return FALSE;
  } else if (!ct_checked_expr(sem, expr->call.args[0], result, a)) return FALSE;
  if (expr->call.arg_count == 2) {
    enum TypeKind count = result;
    if ((op == MATH_ROTATE_LEFT || op == MATH_ROTATE_RIGHT) &&
        !sem_infer_expr(sem, expr->call.args[1], &count)) return FALSE;
    if (type_is_vector(count)) {
      if (!ct_aggregate(sem, expr->call.args[1], count, NULL, 0, b)) return FALSE;
    } else {
      if (!ct_checked_expr(sem, expr->call.args[1], count, b)) return FALSE;
      for (unsigned i = 1; i < lanes; i++) b[i] = b[0];
    }
  }
  sem->active_span = expr->span;
  if (!ct_charge(sem, lanes)) return FALSE;
  for (unsigned i = 0; i < lanes; i++) a[i] = ct_integer_intrinsic_lane(op, element, a[i], b[i]);
  if (vector) { memcpy(aggregate, a, lanes * sizeof(u64)); return TRUE; }
  return ct_convert_value(sem, a[0], result, expected, out);
}

// Use the precision-specific C math entry points, especially fmaf: a
// double FMA followed by a float conversion can round twice. No approximate
// hardware operations are evaluated here.
internal b8 ct_precise_math(struct Semantic* sem, struct Ast* expr, enum TypeKind expected, u64* out, u64* aggregate) {
  enum TypeKind result = expr->call.signature->function.return_type;
  b8 vector = type_is_vector(result);
  if (!!aggregate != !!vector) return sem_fail(sem, "comptime math intrinsic requires matching result context");
  enum TypeKind element = vector ? type_vector_element(result) : result;
  unsigned lanes = vector ? type_vector_lanes(result) : 1;
  u64 args[3][64];
  for (int j = 0; j < expr->call.arg_count; j++) {
    enum TypeKind source;
    if (!sem_infer_expr(sem, expr->call.args[j], &source)) return FALSE;
    if (vector && type_is_vector(source)) {
      if (!ct_aggregate(sem, expr->call.args[j], result, NULL, 0, args[j])) return FALSE;
    } else {
      if (!ct_checked_expr(sem, expr->call.args[j], element, args[j])) return FALSE;
      for (unsigned i = 1; i < lanes; i++) args[j][i] = args[j][0];
    }
  }
  sem->active_span = expr->span;
  if (!ct_charge(sem, lanes)) return FALSE;
  for (unsigned i = 0; i < lanes; i++) {
    u64 bits = args[0][i];
    enum MathIntrinsic op = expr->call.math_intrinsic;
    if (op == MATH_ABS) {
      if (type_is_float(element)) bits &= element == TYPE_R32 ? UINT32_MAX >> 1 : UINT64_MAX >> 1;
      else if (ct_negative(bits, element)) bits = (0ULL - bits) & ct_mask(element);
    } else if (element == TYPE_R32) {
      float x = ct_float(bits), y;
      if (expr->call.fused_multiply_add)
        y = fmaf(x, ct_float(args[1][i]), ct_float(args[2][i]));
      else switch (op) {
        case MATH_SQRT: y = sqrtf(x); break;
        case MATH_FLOOR: y = floorf(x); break;
        case MATH_CEIL: y = ceilf(x); break;
        case MATH_TRUNC: y = truncf(x); break;
        case MATH_ROUND: y = roundf(x); break;
        case MATH_SIN: y = sinf(x); break;
        case MATH_COS: y = cosf(x); break;
        case MATH_TAN: y = tanf(x); break;
        case MATH_ASIN: y = asinf(x); break;
        case MATH_ACOS: y = acosf(x); break;
        case MATH_ATAN: y = atanf(x); break;
        case MATH_RADIANS: y = x * 0.017453292519943295769236907684886f; break;
        case MATH_DEGREES: y = x * 57.295779513082320876798154814105f; break;
        case MATH_EXP: y = expf(x); break;
        case MATH_EXP2: y = exp2f(x); break;
        case MATH_LOG: y = logf(x); break;
        case MATH_LOG2: y = log2f(x); break;
        case MATH_ATAN2: y = atan2f(x, ct_float(args[1][i])); break;
        case MATH_POW: y = powf(x, ct_float(args[1][i])); break;
        default: return sem_fail(sem, "unsupported comptime math intrinsic");
      }
      bits = ct_float_bits(y);
    } else {
      double x = ct_real(bits, element), y;
      if (expr->call.fused_multiply_add)
        y = fma(x, ct_real(args[1][i], element), ct_real(args[2][i], element));
      else switch (op) {
        case MATH_SQRT: y = sqrt(x); break;
        case MATH_FLOOR: y = floor(x); break;
        case MATH_CEIL: y = ceil(x); break;
        case MATH_TRUNC: y = trunc(x); break;
        case MATH_ROUND: y = round(x); break;
        case MATH_SIN: y = sin(x); break;
        case MATH_COS: y = cos(x); break;
        case MATH_TAN: y = tan(x); break;
        case MATH_ASIN: y = asin(x); break;
        case MATH_ACOS: y = acos(x); break;
        case MATH_ATAN: y = atan(x); break;
        case MATH_RADIANS: y = x * 0.017453292519943295769236907684886; break;
        case MATH_DEGREES: y = x * 57.295779513082320876798154814105; break;
        case MATH_EXP: y = exp(x); break;
        case MATH_EXP2: y = exp2(x); break;
        case MATH_LOG: y = log(x); break;
        case MATH_LOG2: y = log2(x); break;
        case MATH_ATAN2: y = atan2(x, ct_real(args[1][i], element)); break;
        case MATH_POW: y = pow(x, ct_real(args[1][i], element)); break;
        default: return sem_fail(sem, "unsupported comptime math intrinsic");
      }
      bits = ct_real_bits(y, element);
    }
    args[0][i] = bits;
  }
  if (vector) { memcpy(aggregate, args[0], lanes * sizeof(u64)); return TRUE; }
  return ct_convert_value(sem, args[0][0], result, expected, out);
}

// Evaluate each constructor argument exactly once, then convert only the
// lanes that contribute to the result. Explicit numeric cast rules apply.
internal b8 ct_vector_constructor(struct Semantic* sem, struct Ast* expr,
                                  enum TypeKind expected, u64* aggregate) {
  enum TypeKind target = expr->call.signature->function.return_type;
  unsigned lanes = type_vector_lanes(target), at = 0;
  enum TypeKind element = type_vector_element(target);
  if (!aggregate || expected != target)
    return sem_fail(sem, "comptime vector constructor requires matching context");
  if (!ct_charge(sem, lanes)) return FALSE;
  for (int i = 0; i < expr->call.arg_count; i++) {
    struct Ast* arg = expr->call.args[i];
    enum TypeKind source;
    u64 data[64];
    if (!sem_infer_expr(sem, arg, &source)) return FALSE;
    if (type_is_vector(source)) {
      unsigned width = type_vector_lanes(source);
      if (!ct_aggregate(sem, arg, source, NULL, 0, data)) return FALSE;
      for (unsigned j = 0; j < width && at < lanes; j++, at++)
        if (!ct_convert_value(sem, data[j], type_vector_element(source), element, aggregate + at)) return FALSE;
    } else {
      u64 converted;
      if (!ct_checked_expr(sem, arg, source, data) ||
          !ct_convert_value(sem, data[0], source, element, &converted)) return FALSE;
      aggregate[at++] = converted;
      if (expr->call.arg_count == 1)
        while (at < lanes) aggregate[at++] = converted;
    }
  }
  return TRUE;
}

// Geometric dot products use the same adjacent-pair reduction as dot().
internal b8 ct_geometry_dot(struct Semantic* sem, enum TypeKind element,
    unsigned lanes, const u64* a, const u64* b, u64* out) {
  u64 product[64];
  if (!ct_charge(sem, lanes)) return FALSE;
  for (unsigned i = 0; i < lanes; i++)
    if (!ct_binary(sem, BIN_MUL, element, element, element, a[i], b[i], product + i)) return FALSE;
  while (lanes > 1) {
    unsigned half = lanes / 2, tail = lanes & 1;
    u64 last = tail ? product[lanes - 1] : 0;
    if (!ct_charge(sem, half)) return FALSE;
    for (unsigned i = 0; i < half; i++)
      if (!ct_binary(sem, BIN_ADD, element, element, element, product[2*i], product[2*i+1], product + i)) return FALSE;
    if (tail) product[half] = last;
    lanes = half + tail;
  }
  *out = product[0];
  return TRUE;
}

internal b8 ct_surface_math(struct Semantic* sem, struct Ast* expr,
    enum TypeKind source, const u64* a, const u64* b, u64* out) {
  enum VectorReduction op = expr->call.vector_reduction;
  enum TypeKind e = type_vector_element(source);
  unsigned lanes = type_vector_lanes(source);
  u64 t[64], d, scale, k, x, y;
  u64 one = ct_real_bits(1.0, e), two = ct_real_bits(2.0, e);
  if (op != VECTOR_REFLECT) {
    enum TypeKind factor;
    if (!sem_infer_expr(sem, expr->call.args[2], &factor)) return FALSE;
    if (type_is_vector(factor)) {
      if (!ct_aggregate(sem, expr->call.args[2], source, NULL, 0, t)) return FALSE;
    } else {
      if (!ct_checked_expr(sem, expr->call.args[2], e, t)) return FALSE;
      for (unsigned i = 1; i < lanes; i++) t[i] = t[0];
    }
  }
  sem->active_span = expr->span;
  if (op == VECTOR_LERP) {
    if (!ct_charge(sem, 3 * lanes)) return FALSE;
    for (unsigned i = 0; i < lanes; i++) {
      if (!ct_binary(sem, BIN_SUB, e,e,e,b[i],a[i],&x) ||
          !ct_binary(sem, BIN_MUL, e,e,e,x,t[i],&y) ||
          !ct_binary(sem, BIN_ADD, e,e,e,a[i],y,out+i)) return FALSE;
    }
    return TRUE;
  }
  if (!ct_geometry_dot(sem, e, lanes, a, b, &d)) return FALSE;
  if (op == VECTOR_REFLECT) {
    if (!ct_charge(sem, 1 + 2 * lanes) ||
        !ct_binary(sem, BIN_MUL, e,e,e,two,d,&scale)) return FALSE;
    for (unsigned i = 0; i < lanes; i++) {
      if (!ct_binary(sem, BIN_MUL, e,e,e,scale,b[i],&x) ||
          !ct_binary(sem, BIN_SUB, e,e,e,a[i],x,out+i)) return FALSE;
    }
    return TRUE;
  }
  // GLSL refraction: k = 1 - eta^2 * (1 - dot(N,I)^2).
  if (!ct_charge(sem, 6) ||
      !ct_binary(sem, BIN_MUL, e,e,e,t[0],t[0],&x) ||
      !ct_binary(sem, BIN_MUL, e,e,e,d,d,&y) ||
      !ct_binary(sem, BIN_SUB, e,e,e,one,y,&y) ||
      !ct_binary(sem, BIN_MUL, e,e,e,x,y,&x) ||
      !ct_binary(sem, BIN_SUB, e,e,e,one,x,&k)) return FALSE;
  if (ct_real(k, e) < 0.0) {
    if (!ct_charge(sem, lanes)) return FALSE;
    memset(out, 0, lanes * sizeof(u64));
    return TRUE;
  }
  k = e == TYPE_R32 ? ct_float_bits(sqrtf(ct_float(k))) : ct_real_bits(sqrt(ct_real(k,e)),e);
  if (!ct_charge(sem, 3 + 3 * lanes) ||
      !ct_binary(sem, BIN_MUL, e,e,e,t[0],d,&x) ||
      !ct_binary(sem, BIN_ADD, e,e,e,x,k,&scale)) return FALSE;
  for (unsigned i = 0; i < lanes; i++) {
    if (!ct_binary(sem, BIN_MUL, e,e,e,t[0],a[i],&x) ||
        !ct_binary(sem, BIN_MUL, e,e,e,scale,b[i],&y) ||
        !ct_binary(sem, BIN_SUB, e,e,e,x,y,out+i)) return FALSE;
  }
  return TRUE;
}

// Evaluate operands in source order, then perform the same adjacent-pair
// reduction tree used by native code generation. Charge every lane operation.
internal b8 ct_limit_pair(struct Semantic* sem, enum TypeKind e, b8 min,
    u64 a, u64 b, u64* out) {
  if (type_is_float(e)) {
    double x = ct_real(a, e), y = ct_real(b, e);
    if (x != x) { *out = a; return TRUE; }
    if (y != y) { *out = b; return TRUE; }
    if (x == y) { *out = min ? a | b : a & b; return TRUE; }
  }
  u64 choose;
  if (!ct_binary(sem, min ? BIN_LESS : BIN_GREATER, e, e, TYPE_BOOL, a, b, &choose)) return FALSE;
  *out = choose ? a : b;
  return TRUE;
}

internal b8 ct_limits(struct Semantic* sem, struct Ast* expr, enum TypeKind expected,
    u64* out, u64* aggregate) {
  enum MathIntrinsic op = expr->call.math_intrinsic;
  enum TypeKind type = expr->call.signature->function.return_type;
  b8 vector = type_is_vector(type);
  if (!!aggregate != !!vector) return sem_fail(sem, "comptime limits require matching result context");
  enum TypeKind e = vector ? type_vector_element(type) : type;
  unsigned lanes = vector ? type_vector_lanes(type) : 1;
  u64 args[3][64], result;
  for (int j = 0; j < expr->call.arg_count; j++) {
    enum TypeKind source;
    if (!sem_infer_expr(sem, expr->call.args[j], &source)) return FALSE;
    if (type_is_vector(source)) {
      if (!ct_aggregate(sem, expr->call.args[j], type, NULL, 0, args[j])) return FALSE;
    } else {
      if (!ct_checked_expr(sem, expr->call.args[j], e, args[j])) return FALSE;
      for (unsigned i = 1; i < lanes; i++) args[j][i] = args[j][0];
    }
  }
  sem->active_span = expr->span;
  if (!ct_charge(sem, lanes * (op == MATH_CLAMP || op == MATH_SATURATE ? 2 : 1))) return FALSE;
  for (unsigned i = 0; i < lanes; i++) {
    u64 a = args[0][i];
    if (op == MATH_MIN || op == MATH_MAX) {
      if (!ct_limit_pair(sem, e, op == MATH_MIN, a, args[1][i], &result)) return FALSE;
    } else {
      u64 low = op == MATH_SATURATE ? 0 : args[1][i];
      u64 high = op == MATH_SATURATE ? (type_is_float(e) ? ct_real_bits(1.0, e) : 1) : args[2][i];
      if (!ct_limit_pair(sem, e, FALSE, a, low, &result) ||
          !ct_limit_pair(sem, e, TRUE, result, high, &result)) return FALSE;
    }
    if (vector) aggregate[i] = result;
  }
  return vector ? TRUE : ct_convert_value(sem, result, type, expected, out);
}

internal b8 ct_simd_eval(struct Semantic* sem, struct Ast* expr, enum TypeKind expected, u64* out, u64* aggregate) {
  if (!sem_check_call(sem, expr)) return FALSE;
  if (expr->call.vector_constructor) return ct_vector_constructor(sem, expr, expected, aggregate);
  if (expr->call.tail_mask) {
    enum TypeKind result = expr->call.signature->function.return_type;
    if (!aggregate || expected != result)
      return sem_fail(sem, "comptime tail_mask requires a matching mask result");
    u64 remaining;
    unsigned lanes = type_vector_lanes(result);
    if (!ct_checked_expr(sem, expr->call.args[1], TYPE_USIZE, &remaining) ||
        !ct_charge(sem, lanes)) return FALSE;
    for (unsigned i = 0; i < lanes; i++) aggregate[i] = i < remaining;
    return TRUE;
  }
  if (expr->call.fused_multiply_add ||
      (expr->call.math_intrinsic >= MATH_SQRT && expr->call.math_intrinsic <= MATH_ROUND) ||
      (expr->call.math_intrinsic >= MATH_SIN && expr->call.math_intrinsic <= MATH_POW))
    return ct_precise_math(sem, expr, expected, out, aggregate);
  if (expr->call.math_intrinsic >= MATH_MIN && expr->call.math_intrinsic <= MATH_SATURATE)
    return ct_limits(sem, expr, expected, out, aggregate);
  if (expr->call.math_intrinsic) return ct_integer_intrinsic(sem, expr, expected, out, aggregate);
  enum TypeKind source;
  if (!sem_infer_expr(sem, expr->call.args[0], &source)) return FALSE;
  unsigned lanes = type_vector_lanes(source);
  enum TypeKind element = type_vector_element(source);
  enum TypeKind result = expr->call.signature->function.return_type;
  if (!!aggregate != !!type_is_vector(result))
    return sem_fail(sem, "comptime SIMD result requires matching context");
  u64 a[64], b[64], c[64];
  if (!ct_aggregate(sem, expr->call.args[0], source, NULL, 0, a)) return FALSE;
  if (expr->call.vector_compaction) {
    if (!ct_aggregate(sem, expr->call.args[1], type_mask(lanes), NULL, 0, b) ||
        !ct_charge(sem, lanes)) return FALSE;
    unsigned pos = 0;
    for (unsigned i = 0; i < lanes; i++) aggregate[i] = 0;
    for (unsigned i = 0; i < lanes; i++) {
      if (!b[i]) continue;
      if (expr->call.vector_compaction == 1) aggregate[pos++] = a[i];
      else aggregate[i] = a[pos++];
    }
    return TRUE;
  }
  if (expr->call.vector_select) {
    if (!ct_aggregate(sem, expr->call.args[1], result, NULL, 0, b) ||
        !ct_aggregate(sem, expr->call.args[2], result, NULL, 0, c) || !ct_charge(sem, lanes)) return FALSE;
    for (unsigned i = 0; i < lanes; i++) aggregate[i] = a[i] ? b[i] : c[i];
    return TRUE;
  }
  if (expr->call.vector_shuffle_sources) {
    unsigned sources = expr->call.vector_shuffle_sources;
    if (sources == 2 && !ct_aggregate(sem, expr->call.args[1], source, NULL, 0, b)) return FALSE;
    unsigned count = type_vector_lanes(result);
    if (!ct_charge(sem, count)) return FALSE;
    for (unsigned i = 0; i < count; i++) {
      u64 index = expr->call.args[sources + i]->comptime.bits;
      if (index >= (u64)lanes * sources) return sem_fail(sem, "shuffle lane index out of bounds");
      aggregate[i] = index < lanes ? a[index] : b[index - lanes];
    }
    return TRUE;
  }
  enum VectorReduction op = expr->call.vector_reduction;
  enum VectorReduction geometry = op;
  unsigned original_lanes = lanes;
  if (op == VECTOR_REDUCE_DOT || op == VECTOR_DISTANCE || op >= VECTOR_CROSS) {
    if (!ct_aggregate(sem, expr->call.args[1], source, NULL, 0, b)) return FALSE;
  }
  sem->active_span = expr->span;
  if (op >= VECTOR_REFLECT) return ct_surface_math(sem, expr, source, a, b, aggregate);
  if (op == VECTOR_CROSS) {
    if (!ct_charge(sem, 9)) return FALSE;
    for (unsigned i = 0; i < 3; i++) {
      unsigned j = (i + 1) % 3, k = (i + 2) % 3;
      u64 left, right;
      if (!ct_binary(sem, BIN_MUL, element, element, element, a[j], b[k], &left) ||
          !ct_binary(sem, BIN_MUL, element, element, element, a[k], b[j], &right) ||
          !ct_binary(sem, BIN_SUB, element, element, element, left, right, aggregate + i)) return FALSE;
    }
    return TRUE;
  }
  if (op == VECTOR_DISTANCE) {
    if (!ct_charge(sem, lanes)) return FALSE;
    for (unsigned i = 0; i < lanes; i++)
      if (!ct_binary(sem, BIN_SUB, element, element, element, a[i], b[i], a + i)) return FALSE;
  }
  if (op == VECTOR_NORMALIZE) memcpy(c, a, lanes * sizeof(u64));
  if (op == VECTOR_REDUCE_DOT || op >= VECTOR_LENGTH_SQUARED) {
    if (!ct_charge(sem, lanes)) return FALSE;
    for (unsigned i = 0; i < lanes; i++)
      if (!ct_binary(sem, BIN_MUL, element, element, element, a[i],
                     op == VECTOR_REDUCE_DOT ? b[i] : a[i], a + i)) return FALSE;
    op = VECTOR_REDUCE_ADD;
  }
  sem->active_span = expr->span;
  while (lanes > 1) {
    unsigned half = lanes / 2;
    unsigned tail = lanes & 1;
    u64 last = tail ? a[lanes - 1] : 0;
    if (!ct_charge(sem, half)) return FALSE;
    for (unsigned i = 0; i < half; i++) {
      u64 x = a[2*i], y = a[2*i+1], choose;
      if (op == VECTOR_REDUCE_ADD) {
        if (!ct_binary(sem, BIN_ADD, element, element, element, x, y, a + i)) return FALSE;
      } else if (op == VECTOR_REDUCE_ANY) a[i] = !!(x | y);
      else if (op == VECTOR_REDUCE_ALL) a[i] = !!(x & y);
      else {
        b8 min = op == VECTOR_REDUCE_MIN;
        if (type_is_float(element)) {
          double dx = ct_real(x, element), dy = ct_real(y, element);
          if (dx != dx) { a[i] = x; continue; }
          if (dy != dy) { a[i] = y; continue; }
          if (dx == dy) { a[i] = min ? x | y : x & y; continue; }
        }
        if (!ct_binary(sem, min ? BIN_LESS : BIN_GREATER, element, element, TYPE_BOOL, x, y, &choose)) return FALSE;
        a[i] = choose ? x : y;
      }
    }
    if (tail) a[half] = last;
    lanes = half + tail;
  }
  if (geometry == VECTOR_LENGTH || geometry == VECTOR_DISTANCE || geometry == VECTOR_NORMALIZE) {
    if (!ct_charge(sem, 1)) return FALSE;
    a[0] = element == TYPE_R32 ? ct_float_bits(sqrtf(ct_float(a[0])))
                               : ct_real_bits(sqrt(ct_real(a[0], element)), element);
    if (geometry == VECTOR_NORMALIZE) {
      if (!ct_charge(sem, original_lanes)) return FALSE;
      // IEEE division: a zero vector normalizes to NaN lanes, not an invented direction.
      for (unsigned i = 0; i < original_lanes; i++)
        if (!ct_binary(sem, BIN_DIV, element, element, element, c[i], a[0], aggregate + i)) return FALSE;
      return TRUE;
    }
  }
  return ct_convert_value(sem, a[0], element, expected, out);
}

internal b8 ct_call(struct Semantic* sem, struct Ast* expr, enum TypeKind expected, u64* out) {
  return ct_call_impl(sem, expr, expected, out, NULL, NULL);
}

internal b8 ct_matrix_rotation(struct Semantic* sem, struct Ast* expr,
    enum TypeKind element, u64* out) {
  enum MatrixConstruction kind = expr->call.matrix_constructor;
  u64 axis[3], angle;
  if (kind == MATRIX_CONSTRUCT_ROTATE &&
      !ct_aggregate(sem, expr->call.args[0], type_vector(element, 3), NULL, 0, axis)) return FALSE;
  if (!ct_checked_expr(sem, expr->call.args[kind == MATRIX_CONSTRUCT_ROTATE ? 1 : 0], element, &angle)) return FALSE;
  if (!ct_charge(sem, kind == MATRIX_CONSTRUCT_ROTATE ? 32 : 4)) return FALSE;
  u64 one = ct_real_bits(1.0, element);
  u64 si = element == TYPE_R32 ? ct_float_bits(sinf(ct_float(angle))) : ct_real_bits(sin(ct_real(angle, element)), element);
  u64 co = element == TYPE_R32 ? ct_float_bits(cosf(ct_float(angle))) : ct_real_bits(cos(ct_real(angle, element)), element);
  for (unsigned c = 0; c < 4; c++) for (unsigned r = 0; r < 4; r++) out[c*4+r] = c == r ? one : 0;
  if (kind != MATRIX_CONSTRUCT_ROTATE) {
    unsigned a = (unsigned)(kind - MATRIX_CONSTRUCT_ROTATE_X);
    unsigned i = (a+1)%3, j = (a+2)%3;
    out[i*4+i] = out[j*4+j] = co;
    out[i*4+j] = si;
    out[j*4+i] = si ^ (element == TYPE_R32 ? 0x80000000ULL : 0x8000000000000000ULL);
    return TRUE;
  }
  u64 x = axis[0], y = axis[1], z = axis[2];
#define ROT_OP(t, op, a, b) u64 t; if (!ct_binary(sem, BIN_##op, element, element, element, a, b, &t)) return FALSE;
#define ROT_STORE(i, t) out[i] = t;
  ULTIMA_ROTATION(ROT_OP, ROT_STORE)
#undef ROT_STORE
#undef ROT_OP
  return TRUE;
}

internal b8 ct_matrix_camera(struct Semantic* sem, struct Ast* expr,
    enum TypeKind element, u64* out) {
  enum TypeKind vector = type_vector(element, 3);
  u64 eye[3], target[3], up[3];
  if (!ct_aggregate(sem, expr->call.args[0], vector, NULL, 0, eye) ||
      !ct_aggregate(sem, expr->call.args[1], vector, NULL, 0, target) ||
      !ct_aggregate(sem, expr->call.args[2], vector, NULL, 0, up)) return FALSE;
  if (!ct_charge(sem, 57)) return FALSE;
  b8 rh = expr->call.matrix_constructor == MATRIX_CONSTRUCT_LOOK_AT_RH;
  const u64* a = rh ? eye : target;
  const u64* b = rh ? target : eye;
  u64 ax = a[0], ay = a[1], az = a[2], bx = b[0], by = b[1], bz = b[2];
  u64 ex = eye[0], ey = eye[1], ez = eye[2], ux = up[0], uy = up[1], uz = up[2];
  for (unsigned i = 0; i < 16; i++) out[i] = 0;
  out[15] = ct_real_bits(1.0, element);
#define CAMERA_OP(t, op, a, b) u64 t; if (!ct_binary(sem, BIN_##op, element, element, element, a, b, &t)) return FALSE;
#define CAMERA_ROOT(t, a) u64 t = element == TYPE_R32 ? ct_float_bits(sqrtf(ct_float(a))) : ct_real_bits(sqrt(ct_real(a, element)), element);
#define CAMERA_NEG(t, a) u64 t = (a) ^ (element == TYPE_R32 ? 0x80000000ULL : 0x8000000000000000ULL);
#define CAMERA_STORE(i, t) out[i] = t;
  ULTIMA_CAMERA(CAMERA_OP, CAMERA_ROOT, CAMERA_NEG, CAMERA_STORE)
#undef CAMERA_STORE
#undef CAMERA_NEG
#undef CAMERA_ROOT
#undef CAMERA_OP
  return TRUE;
}

internal b8 ct_matrix_perspective(struct Semantic* sem, struct Ast* expr,
    enum TypeKind element, u64* out) {
  enum MatrixConstruction kind = expr->call.matrix_constructor;
  unsigned mode = (unsigned)(kind - MATRIX_CONSTRUCT_PERSPECTIVE_RH_ZO);
  b8 rh = !(mode & 1), infinite = mode >= 6;
  u64 args[4] = {0};
  for (int i = 0; i < expr->call.arg_count; i++)
    if (!ct_checked_expr(sem, expr->call.args[i], element, &args[i])) return FALSE;
  if (!ct_charge(sem, infinite ? 4 : 12)) return FALSE;
  u64 fov = args[0], aspect = args[1], near_plane = args[2], far_plane = args[3];
  u64 one = ct_real_bits(1.0, element), half = ct_real_bits(0.5, element);
  u64 sign = element == TYPE_R32 ? 0x80000000ULL : 0x8000000000000000ULL;
  for (unsigned i = 0; i < 16; i++) out[i] = 0;
  out[11] = rh ? one ^ sign : one;
#define PROJ_OP(t, op, a, b) u64 t; if (!ct_binary(sem, BIN_##op, element, element, element, a, b, &t)) return FALSE;
#define PROJ_TAN(t, a) u64 t = element == TYPE_R32 ? ct_float_bits(tanf(ct_float(a))) : ct_real_bits(tan(ct_real(a, element)), element);
#define PROJ_STORE(i, t) out[i] = t;
#define PROJ_SIGN(t, a) u64 t = rh ? (a) ^ sign : (a);
  ULTIMA_PERSPECTIVE_XY(PROJ_OP, PROJ_TAN, PROJ_STORE)
  if (infinite) {
    out[14] = near_plane;
  } else {
    u64 far_depth = ct_real_bits(mode >= 4 ? 0.0 : 1.0, element);
    double d = mode >= 4 ? -1.0 : mode >= 2 ? 2.0 : 1.0;
    u64 delta = ct_real_bits(d, element), neg_delta = ct_real_bits(-d, element);
    ULTIMA_PERSPECTIVE_FINITE(PROJ_OP, PROJ_STORE, PROJ_SIGN)
  }
#undef PROJ_SIGN
#undef PROJ_STORE
#undef PROJ_TAN
#undef PROJ_OP
  return TRUE;
}

internal b8 ct_matrix_constructor(struct Semantic* sem, struct Ast* expr,
    enum TypeKind expected, u64* aggregate) {
  if (expected != TYPE_STRUCT || !aggregate)
    return sem_fail(sem, "matrix constructor requires an aggregate context");
  struct StructDef* def = sem_find_struct(sem, expr->call.signature->function.return_struct_name);
  unsigned n = (unsigned)def->field_count;
  enum TypeKind element = type_vector_element(def->fields[0].type);
  if (!ct_charge(sem, n*n)) return FALSE;
  if (matrix_is_perspective(expr->call.matrix_constructor))
    return ct_matrix_perspective(sem, expr, element, aggregate);
  if (expr->call.matrix_constructor == MATRIX_CONSTRUCT_LOOK_AT_RH ||
      expr->call.matrix_constructor == MATRIX_CONSTRUCT_LOOK_AT_LH)
    return ct_matrix_camera(sem, expr, element, aggregate);
  if (expr->call.matrix_constructor >= MATRIX_CONSTRUCT_ROTATE_X &&
      expr->call.matrix_constructor <= MATRIX_CONSTRUCT_ROTATE)
    return ct_matrix_rotation(sem, expr, element, aggregate);
  if (expr->call.matrix_constructor == MATRIX_CONSTRUCT_TRANSLATE ||
      expr->call.matrix_constructor == MATRIX_CONSTRUCT_SCALE) {
    u64 values[3];
    if (!ct_aggregate(sem, expr->call.args[0], type_vector(element, 3), NULL, 0, values)) return FALSE;
    for (unsigned c = 0; c < 4; c++) for (unsigned r = 0; r < 4; r++)
      aggregate[c*4+r] = c == r ? ct_real_bits(1.0, element) : 0;
    for (unsigned i = 0; i < 3; i++)
      aggregate[expr->call.matrix_constructor == MATRIX_CONSTRUCT_TRANSLATE ? 12+i : 5*i] = values[i];
    return TRUE;
  }
  if (expr->call.matrix_source) {
    struct StructDef* source = sem_find_struct(sem, expr->call.matrix_source);
    unsigned m = (unsigned)source->field_count;
    enum TypeKind from = type_vector_element(source->fields[0].type);
    u64 values[16];
    if (!ct_aggregate(sem, expr->call.args[0], TYPE_STRUCT, source->name, 0, values)) return FALSE;
    for (unsigned c = 0; c < n; c++) for (unsigned row = 0; row < n; row++) {
      u64* dest = aggregate + c*n + row;
      if (c < m && row < m) {
        if (!ct_convert_value(sem, values[c*m+row], from, element, dest)) return FALSE;
      } else *dest = ct_real_bits(c == row ? 1.0 : 0.0, element);
    }
    return TRUE;
  }
  unsigned at = 0;
  for (int i = 0; i < expr->call.arg_count; i++) {
    struct Ast* arg = expr->call.args[i];
    enum TypeKind from;
    if (!sem_infer_expr(sem, arg, &from)) return FALSE;
    if (type_is_vector(from)) {
      u64 values[64];
      if (!ct_aggregate(sem, arg, from, NULL, 0, values)) return FALSE;
      for (unsigned j = 0; j < type_vector_lanes(from); j++, at++)
        if (!ct_convert_value(sem, values[j], type_vector_element(from), element, aggregate+at)) return FALSE;
    } else {
      u64 bits, converted;
      if (!ct_checked_expr(sem, arg, from, &bits) ||
          !ct_convert_value(sem, bits, from, element, &converted)) return FALSE;
      if (expr->call.arg_count == 1) {
        for (unsigned c = 0; c < n; c++) for (unsigned row = 0; row < n; row++)
          aggregate[c*n+row] = c == row ? converted : 0;
        return TRUE;
      }
      aggregate[at++] = converted;
    }
  }
  return TRUE;
}

internal b8 ct_matrix_transpose(struct Semantic* sem, struct Ast* expr,
    enum TypeKind expected, u64* aggregate) {
  if (expected != TYPE_STRUCT || !aggregate)
    return sem_fail(sem, "transpose requires an aggregate context");
  struct StructDef* def = sem_find_struct(sem, expr->call.signature->function.return_struct_name);
  unsigned n = (unsigned)def->field_count;
  u64 values[16];
  if (!ct_aggregate(sem, expr->call.args[0], TYPE_STRUCT, def->name, 0, values) ||
      !ct_charge(sem, n*n)) return FALSE;
  for (unsigned c = 0; c < n; c++) for (unsigned r = 0; r < n; r++)
    aggregate[c*n+r] = values[r*n+c];
  return TRUE;
}

internal b8 ct_matrix_determinant(struct Semantic* sem, struct Ast* expr,
    enum TypeKind expected, u64* out) {
  struct StructDef* def = sem_find_struct(sem, expr->call.matrix_source);
  unsigned n = (unsigned)def->field_count;
  enum TypeKind e = type_vector_element(def->fields[0].type);
  u64 v[16], result;
  if (!ct_aggregate(sem, expr->call.args[0], TYPE_STRUCT, def->name, 0, v)) return FALSE;
  // Charge each arithmetic operation against the compile-time budget.
#define DET_OP(t, op, a, b) u64 t; if (!ct_charge(sem, 1) || !ct_binary(sem, BIN_##op, e, e, e, a, b, &t)) return FALSE;
#define DET_FINISH(t) result = t;
  switch (n) {
    case 2: { ULTIMA_DET2(DET_OP, DET_FINISH) break; }
    case 3: { ULTIMA_DET3(DET_OP, DET_FINISH) break; }
    case 4: { ULTIMA_DET4(DET_OP, DET_FINISH) break; }
    default: return sem_fail(sem, "invalid native matrix determinant dimension");
  }
#undef DET_OP
#undef DET_FINISH
  return ct_convert_value(sem, result, e, expected, out);
}

internal b8 ct_inverse_finite(enum TypeKind e, u64 bits) {
  u64 exponent = e == TYPE_R32 ? 0x7f800000ULL : 0x7ff0000000000000ULL;
  return (bits & exponent) != exponent;
}

internal b8 ct_matrix_inverse(struct Semantic* sem, struct Ast* expr,
    enum TypeKind expected, u64* out, u64* aggregate) {
  b8 checked = expr->call.arg_count == 2;
  if (checked ? (expected != TYPE_BOOL || !out || aggregate) : (expected != TYPE_STRUCT || !aggregate))
    return sem_fail(sem, "invalid matrix inverse result context");
  struct StructDef* def = sem_find_struct(sem, checked ? expr->call.matrix_source : expr->call.signature->function.return_struct_name);
  unsigned n = (unsigned)def->field_count;
  enum TypeKind e = type_vector_element(def->fields[0].type);
  u64 v[16], adj[16], det, result[16];
  if (!ct_aggregate(sem, expr->call.args[0], TYPE_STRUCT, def->name, 0, v)) return FALSE;
  u64* dest_data = NULL;
  if (checked) {
    *out = 0;
    struct Ast* dest = expr->call.args[1];
    if (dest->kind == AST_NULL) return TRUE;
    if (!sem->ct_frame || dest->kind != AST_UNARY || dest->unary.op != UN_ADDRESS_OF)
      return sem_fail(sem, "comptime try_inverse requires the address of an automatic matrix local");
    struct Ast* place = dest->unary.operand;
    enum TypeKind actual; const char* name; i64 shape;
    if (sem_const_root(sem, place)) return sem_fail(sem, "try_inverse destination cannot be constant");
    if (!ct_place(sem, place, &actual, &name, &shape, &dest_data)) return FALSE;
    if (shape || !sem_same_element(TYPE_STRUCT, def->name, actual, name))
      return sem_fail(sem, "invalid comptime try_inverse destination");
    if (!ct_charge(sem, n*n)) return FALSE;
    for (unsigned i = 0; i < n*n; i++) if (!ct_inverse_finite(e, v[i])) return TRUE;
  }
#define INV_OP(t, op, a, b) u64 t; if (!ct_charge(sem, 1) || !ct_binary(sem, BIN_##op, e, e, e, a, b, &t)) return FALSE;
#define INV_NEG(t, a) u64 t = (a) ^ (e == TYPE_R32 ? 0x80000000ULL : 0x8000000000000000ULL); if (!ct_charge(sem, 1)) return FALSE;
#define INV_STORE(i, t) adj[i] = t;
#define INV_FINISH(t) det = t;
  switch (n) {
    case 2: { ULTIMA_DET2(INV_OP, INV_FINISH) ULTIMA_ADJ2(INV_OP, INV_NEG, INV_STORE) break; }
    case 3: { ULTIMA_DET3(INV_OP, INV_FINISH) ULTIMA_ADJ3(INV_OP, INV_NEG, INV_STORE) break; }
    case 4: { ULTIMA_DET4(INV_OP, INV_FINISH) ULTIMA_ADJ4(INV_OP, INV_NEG, INV_STORE) break; }
    default: return sem_fail(sem, "invalid native matrix inverse dimension");
  }
#undef INV_FINISH
#undef INV_STORE
#undef INV_NEG
#undef INV_OP
  if (checked && (!ct_inverse_finite(e, det) || ct_real(det, e) == 0.0)) return TRUE;
  for (unsigned i = 0; i < n*n; i++) {
    if (!ct_charge(sem, 1) || !ct_binary(sem, BIN_DIV, e, e, e, adj[i], det, (checked ? result : aggregate)+i)) return FALSE;
    if (checked && !ct_inverse_finite(e, result[i])) return TRUE;
  }
  if (checked) {
    memcpy(dest_data, result, n*n*sizeof(u64));
    *out = 1;
  }
  return TRUE;
}

internal b8 ct_call_impl(struct Semantic* sem, struct Ast* expr, enum TypeKind expected, u64* out, u64* aggregate, const u64* receiver) {
  sem->active_span = expr->span;
  if (expr->call.matrix_inverse) return ct_matrix_inverse(sem, expr, expected, out, aggregate);
  if (expr->call.matrix_determinant) return ct_matrix_determinant(sem, expr, expected, out);
  if (expr->call.matrix_transpose) return ct_matrix_transpose(sem, expr, expected, aggregate);
  if (expr->call.matrix_constructor) return ct_matrix_constructor(sem, expr, expected, aggregate);
  if (ct_simd_call(sem, expr)) return ct_simd_eval(sem, expr, expected, out, aggregate);
  if (!ct_call_target(sem, expr)) return FALSE;
  if (sem->ct_depth >= 64) return sem_fail(sem, "comptime call depth limit exceeded");
  struct Ast* fn = expr->call.signature;
  if (!!aggregate != (fn->function.return_shape > 0 || ct_aggregate_type(fn->function.return_type)))
    return sem_fail(sem, "comptime aggregate result requires an aggregate context");
  if (expr->call.arg_count != fn->function.parameter_count)
    return sem_fail(sem, "incorrect comptime function argument count");
  // Keep the caller's lexical scope isolated. Compiler-side storage only;
  // this frame never appears in the compiled program.
  // Contexts only: returned aggregate payloads live in the outer evaluation arena.
  struct CompilerArenaMark mark = compiler_arena_mark(sem->frame_scratch);
  struct Semantic* frame = compiler_arena_alloc(sem->frame_scratch, sizeof(*frame), FALSE);
  if (!frame) return sem_fail(sem, "out of memory creating comptime frame");
  sem_init_child(frame, sem);
  if (sem_custom_operator(fn)) frame->method_owner = sem_find_struct(frame, fn->function.method_owner);
  frame->return_type = fn->function.return_type;
  frame->return_shape = fn->function.return_shape;
  frame->return_struct_name = NULL;
  frame->ct_result = aggregate;
  if (fn->function.return_type == TYPE_STRUCT) {
    struct StructDef* def = sem_resolve_struct(sem, fn->function.return_struct_name, fn->function.return_struct_tagged);
    if (!def) { compiler_arena_rewind(sem->frame_scratch, mark); return FALSE; }
    frame->return_struct_name = def->name;
  }
  frame->ct_frame = TRUE;
  frame->ct_depth++;
  frame->loop_depth = 0;
  frame->switch_depth = 0;
  b8 valid = TRUE;
  enum CtFlow flow = CT_NORMAL;
  u64 bits = 0;
  for (int step = 0; step < fn->function.parameter_count && valid; step++) {
    int i = expr->call.reverse_operator ? fn->function.parameter_count - 1 - step : step;
    struct Parameter* param = &fn->function.parameters[i];
    if (param->array_length > 0) {
      struct Ast* arg = expr->call.args[i];
      enum TypeKind actual; const char* name; i64 length; u64* data;
      // Resolve once in the caller. The callee sees only its declared prefix.
      // ct_place rejects runtime globals, raw pointers and persistent storage.
      if (!sem->ct_frame) {
        valid = sem_fail(sem, "comptime bounded borrow requires mutable automatic array storage"); break;
      }
      valid = sem_check_pointer(sem, arg, param->type, NULL, param->array_length) &&
        ct_place(sem, arg, &actual, &name, &length, &data);
      if (!valid) break;
      if (actual != param->type || name || length < param->array_length) {
        valid = sem_fail(sem, "comptime bounded borrow has incompatible type or bounds"); break;
      }
      valid = sem_add_local(frame, param->name, param->type);
      if (valid) {
        struct SemanticLocal* local = sem_local_at(frame, frame->locals_count - 1);
        local->ct_data = data;
        local->array_length = param->array_length;
        local->borrowed = TRUE;
      }
    } else if (param->type == TYPE_STRUCT) {
      struct StructDef* def = sem_resolve_struct(sem, param->struct_name, param->struct_tagged);
      u64 count;
      valid = def && ct_slots(sem, TYPE_STRUCT, def->name, 0, &count);
      u64* data = valid ? ct_alloc(sem, count) : NULL;
      if (data && i == 0 && receiver) memcpy(data, receiver, (size_t)count * sizeof(u64));
      valid = data && ((i == 0 && receiver) || ct_aggregate(sem, expr->call.args[i], TYPE_STRUCT, def->name, 0, data)) &&
              sem_add_local(frame, param->name, TYPE_STRUCT);
      if (valid) {
        sem_local_at(frame, frame->locals_count - 1)->ct_data = data;
        sem_local_at(frame, frame->locals_count - 1)->struct_name = def->name;
      }
    } else if (type_is_vector(param->type)) {
      u64* data = ct_alloc(sem, type_vector_lanes(param->type));
      valid = data && ct_aggregate(sem, expr->call.args[i], param->type, NULL, 0, data) &&
              sem_add_local(frame, param->name, param->type);
      if (valid) sem_local_at(frame, frame->locals_count - 1)->ct_data = data;
    } else {
      valid = ct_checked_expr(sem, expr->call.args[i], param->type, &bits) &&
              sem_add_local(frame, param->name, param->type);
      if (valid) sem_local_at(frame, frame->locals_count - 1)->ct_bits = bits;
    }
  }
  struct Ast* body = fn->function.body;
  if (valid) valid = ct_block_statements(frame, body, &flow, &bits);
  if (valid && flow != CT_RETURN) valid = sem_fail(frame, "comptime function did not return a value");
  compiler_arena_rewind(sem->frame_scratch, mark);
  if (!valid) return FALSE;
  sem->active_span = expr->span;
  return aggregate ? TRUE : ct_convert_value(sem, bits, fn->function.return_type, expected, out);
}

internal struct Ast* ct_materialize(struct Semantic* sem, struct SourceSpan span, enum TypeKind type, const char* name, i64 shape, u64** data, struct Ast* root) {
  struct Ast* expr = root ? root : sem_alloc(sem, sizeof(*expr));
  if (!expr) { sem_fail(sem, "out of memory materializing comptime aggregate"); return NULL; }
  expr->span = span;
  if (shape > 0 || ct_aggregate_type(type)) {
    struct StructDef* def = type == TYPE_STRUCT ? sem_find_struct(sem, name) : NULL;
    int count = shape > 0 ? (int)shape_array_count(shape) : type_is_vector(type) ? (int)type_vector_lanes(type) : def->field_count;
    expr->kind = shape > 0 ? AST_ARRAY_LITERAL : AST_STRUCT_LITERAL;
    expr->struct_literal.count = count;
    expr->struct_literal.nominal_name = name;
    expr->struct_literal.vector_type = !shape && type_is_vector(type) ? type : TYPE_INVALID;
    expr->struct_literal.values = sem_alloc(sem, (size_t)count * sizeof(struct Ast*));
    if (!expr->struct_literal.values) { sem_fail(sem, "out of memory materializing comptime aggregate"); return NULL; }
    for (int i = 0; i < count; i++) {
      enum TypeKind member_type = type; const char* member_name = name;
      i64 member_shape = shape > 0 ? shape_deref(shape) : 0;
      if (!shape && type_is_vector(type)) member_type = type_vector_element(type);
      else if (!shape) {
        struct StructField* field = &def->fields[i]; member_type = field->type;
        member_shape = field->array_length;
        member_name = member_type == TYPE_STRUCT ? sem_resolve_struct(sem, field->struct_name, field->struct_tagged)->name : NULL;
      }
      expr->struct_literal.values[i] = ct_materialize(sem, span, member_type, member_name, member_shape, data, NULL);
      if (!expr->struct_literal.values[i]) return NULL;
    }
  } else {
    expr->kind = AST_COMPTIME_VALUE; expr->comptime.type = type; expr->comptime.bits = *(*data)++;
  }
  return expr;
}

internal b8 sem_fold_aggregate(struct Semantic* sem, struct Ast* expr, enum TypeKind type, const char* name, i64 length) {
  u64 budget = 100000, count;
  u64* previous_steps = sem->ct_steps;
  struct CompilerArenaMark mark = compiler_arena_mark(sem->ct_scratch);
  struct CompilerArena* previous_allocations = sem->ct_allocations;
  b8 previous_frame = sem->ct_frame;
  if (!previous_steps) {
    sem->ct_steps = &budget; sem->ct_allocations = sem->ct_scratch;
    if (profile_observer) profile_observer(TRUE, 0);
  }
  sem->ct_frame = FALSE;
  b8 valid = ct_slots(sem, type, name, length, &count);
  u64* data = valid ? ct_alloc(sem, count) : NULL;
  valid = data && ct_aggregate(sem, expr->comptime.operand, type, name, length, data);
  if (valid) {
    struct Ast temporary = {0};
    struct Ast* folded = ct_materialize(sem, expr->span, type, name, length, &data, &temporary);
    if (folded) { *expr = *folded; }
    else valid = FALSE;
  }
  sem->ct_frame = previous_frame; sem->ct_steps = previous_steps; sem->ct_allocations = previous_allocations;
  if (!previous_steps) compiler_arena_rewind(sem->ct_scratch, mark);
  if (!previous_steps && profile_observer) profile_observer(FALSE, 100000 - budget);
  return valid;
}

internal b8 sem_comptime(struct Semantic* sem, struct Ast* expr, enum TypeKind* result) {
  struct Ast* operand = expr->comptime.operand;
  u64 budget = 100000, bits = 0;
  u64* previous_steps = sem->ct_steps;
  b8 previous_frame = sem->ct_frame;
  struct CompilerArenaMark mark = compiler_arena_mark(sem->ct_scratch);
  struct CompilerArena* previous_allocations = sem->ct_allocations;
  if (!previous_steps) {
    sem->ct_steps = &budget; sem->ct_allocations = sem->ct_scratch;
    if (profile_observer) profile_observer(TRUE, 0);
  }
  // An explicit comptime expression in a runtime function cannot capture
  // parameters, even if that function happens to be called at comptime.
  sem->ct_frame = FALSE;
  b8 valid = ct_validate(sem, operand) && sem_infer_expr(sem, operand, result);
  if (valid && type_is_vector(*result)) {
    u64 values[64];
    valid = ct_aggregate(sem, operand, *result, NULL, 0, values);
    if (valid) {
      u64* cursor = values;
      struct Ast temporary = {0};
      struct Ast* folded = ct_materialize(sem, expr->span, *result, NULL, 0, &cursor, &temporary);
      if (folded) { *expr = *folded; }
      else valid = FALSE;
    }
    sem->ct_frame = previous_frame; sem->ct_steps = previous_steps; sem->ct_allocations = previous_allocations;
    if (!previous_steps) compiler_arena_rewind(sem->ct_scratch, mark);
    if (!previous_steps && profile_observer) profile_observer(FALSE, 100000 - budget);
    return valid;
  }
  if (valid && !ct_type(*result)) {
    sem->active_span = expr->span;
    valid = sem_fail(sem, "unsupported comptime result type");
  }
  if (valid) valid = sem_check_expr(sem, operand, *result) && ct_eval(sem, operand, *result, &bits);
  sem->ct_frame = previous_frame;
  sem->ct_steps = previous_steps;
  sem->ct_allocations = previous_allocations;
  if (!previous_steps) compiler_arena_rewind(sem->ct_scratch, mark);
  if (!previous_steps && profile_observer) profile_observer(FALSE, 100000 - budget);
  if (!valid) return FALSE;
  expr->kind = AST_COMPTIME_VALUE;
  expr->comptime.type = *result;
  expr->comptime.bits = bits;
  return TRUE;
}

internal b8 sem_check_vector_shuffle(struct Semantic* sem, struct Ast* call) {
  if (call->call.arg_count < 3)
    return sem_fail(sem, "shuffle requires a vector and at least two lane indices");
  if (call->call.vector_shuffle_sources) return TRUE;
  enum TypeKind source, second;
  if (!sem_infer_expr(sem, call->call.args[0], &source)) return FALSE;
  if (!type_is_vector(source)) return sem_fail(sem, "shuffle requires a vector or mask source");
  if (!sem_infer_expr(sem, call->call.args[1], &second)) return FALSE;
  unsigned sources = type_is_vector(second) ? 2 : 1;
  if (sources == 2 && second != source)
    return sem_fail(sem, "shuffle requires identical source vector or mask types");
  unsigned lanes = (unsigned)call->call.arg_count - sources;
  enum TypeKind element = type_vector_element(source);
  unsigned width = type_is_mask(source) ? 8 : type_is_float(element)
    ? (element == TYPE_R32 ? 32 : 64) : (unsigned)type_width(element);
  if (!type_valid_vector_lanes(lanes) || lanes * width > 512)
    return sem_fail(sem, "shuffle result lane count must be 3 or a power of two from 2 to 64, with total width at most 512 bits");
  for (unsigned i = 0; i < sources; i++)
    if (!sem_check_expr(sem, call->call.args[i], source)) return FALSE;
  unsigned limit = type_vector_lanes(source) * sources;
  for (unsigned i = sources; i < (unsigned)call->call.arg_count; i++) {
    struct Ast* arg = call->call.args[i];
    struct Ast folded = {0};
    folded.kind = AST_COMPTIME;
    folded.span = arg->span;
    folded.comptime.operand = arg;
    enum TypeKind index_type;
    if (!sem_comptime(sem, &folded, &index_type)) return FALSE;
    sem->active_span = arg->span;
    if (!type_is_integer(index_type) || ct_negative(folded.comptime.bits, index_type))
      return sem_fail(sem, "shuffle lane index must be a nonnegative compile-time integer");
    if (folded.comptime.bits >= limit)
      return sem_fail(sem, "shuffle lane index out of bounds");
    *arg = folded;
  }
  if (!call->call.signature) {
    call->call.signature = sem_alloc(sem, sizeof(struct Ast));
    if (!call->call.signature) return sem_fail(sem, "out of memory resolving shuffle intrinsic");
    call->call.signature->kind = AST_FUNCTION;
  }
  call->call.signature->function.return_type = type_vector(element, lanes);
  call->call.signature->function.nodiscard = TRUE;
  call->call.vector_shuffle_sources = (u8)sources;
  return TRUE;
}

internal b8 sem_select_condition(struct Semantic* sem, struct Ast* condition, b8* result) {
  struct Ast folded = {0};
  folded.kind = AST_COMPTIME;
  folded.span = condition->span;
  folded.comptime.operand = condition;
  enum TypeKind type;
  if (!sem_comptime(sem, &folded, &type)) return FALSE;
  sem->active_span = condition->span;
  if (type != TYPE_BOOL) return sem_fail(sem, "@comptime if condition must be bool");
  *result = folded.comptime.bits != 0;
  return TRUE;
}

internal b8 sem_select_statement(struct Semantic* sem, struct Ast* stmt) {
  b8 selected;
  if (!sem_select_condition(sem, stmt->if_stmt.condition, &selected)) return FALSE;
  struct Ast* branch = selected ? stmt->if_stmt.then_branch : stmt->if_stmt.else_branch;
  if (branch) *stmt = *branch;
  else {
    stmt->kind = AST_BLOCK;
    stmt->block.statements = NULL;
    stmt->block.count = 0;
  }
  return TRUE;
}

internal b8 sem_layout_integer(struct Semantic* sem, struct Ast* expr, u64 limit,
                               const char* message, u64* out) {
  struct Ast folded = {0};
  folded.kind = AST_COMPTIME;
  folded.span = expr->span;
  folded.comptime.operand = expr;
  enum TypeKind type;
  if (!sem_comptime(sem, &folded, &type)) return FALSE;
  u64 bits = folded.comptime.bits;
  sem->active_span = expr->span;
  if (!type_is_integer(type) || ct_negative(bits, type) || !bits || bits > limit ||
      (limit == ARRAY_POINTER_TAG - 1 && shape_is_multi_array((i64)bits)))
    return sem_fail(sem, "%s", message);
  *out = bits;
  return TRUE;
}

// Indexed operations share the runtime-only memory marker and signature.
internal b8 sem_check_vector_indexed_memory(struct Semantic* sem, struct Ast* call, b8 store, b8 masked) {
  int count = (store ? 3 : 2) + (masked ? 1 : 0);
  if (call->call.arg_count != count)
    return sem_fail(sem, "%s requires %d argument(s)", call->call.callee, count);
  enum TypeKind element, indices;
  const char* name;
  i64 length;
  if (!sem_pointer_expr(sem, call->call.args[0], &element, &name, &length)) return FALSE;
  if (length < ARRAY_RAW_POINTER || !type_is_numeric(element))
    return sem_fail(sem, "indexed vector memory requires a numeric scalar pointer or array");
  if (!sem_infer_expr(sem, call->call.args[1], &indices)) return FALSE;
  if (!type_is_vector(indices) || !type_is_integer(type_vector_element(indices)))
    return sem_fail(sem, "indexed vector memory requires an integer SIMD index vector");
  unsigned lanes = type_vector_lanes(indices);
  unsigned width = type_is_float(element) ? (element == TYPE_R32 ? 32 : 64) : (unsigned)type_width(element);
  if (!type_valid_vector_lanes(lanes) || lanes * width > 512)
    return sem_fail(sem, "indexed vector memory result exceeds the supported SIMD width");
  enum TypeKind vector = type_vector(element, lanes);
  if (!sem_check_expr(sem, call->call.args[1], indices)) return FALSE;
  if (store) {
    enum TypeKind actual;
    if (!sem_infer_expr(sem, call->call.args[2], &actual)) return FALSE;
    if (actual != vector)
      return sem_fail(sem, "vector scatter requires matching value type and index lane count");
    if (!sem_check_expr(sem, call->call.args[2], vector)) return FALSE;
  }
  if (masked) {
    struct Ast* arg = call->call.args[count - 1];
    enum TypeKind mask;
    if (!sem_infer_expr(sem, arg, &mask)) return FALSE;
    if (mask != type_mask(lanes))
      return sem_fail(sem, "masked indexed vector memory requires a mask matching the index lane count");
    if (!sem_check_expr(sem, arg, mask)) return FALSE;
  }
  if (!call->call.signature) {
    call->call.signature = sem_alloc(sem, sizeof(struct Ast));
    if (!call->call.signature) return sem_fail(sem, "out of memory resolving indexed vector memory");
    call->call.signature->kind = AST_FUNCTION;
  }
  call->call.signature->function.return_type = store ? TYPE_VOID : vector;
  call->call.signature->function.nodiscard = !store;
  call->call.vector_memory_type = vector;
  call->call.vector_memory_alignment = 1;
  return TRUE;
}

internal b8 sem_check_vector_memory(struct Semantic* sem, struct Ast* call) {
  if (call->call.vector_memory_alignment) return TRUE;
  b8 masked_indexed = strcmp(call->call.callee, "vector_gather_masked") == 0 ||
                      strcmp(call->call.callee, "vector_scatter_masked") == 0;
  if (masked_indexed || strcmp(call->call.callee, "vector_gather") == 0 ||
      strcmp(call->call.callee, "vector_scatter") == 0)
    return sem_check_vector_indexed_memory(sem, call,
      strcmp(call->call.callee, "vector_scatter") == 0 ||
      strcmp(call->call.callee, "vector_scatter_masked") == 0, masked_indexed);
  b8 compress = strcmp(call->call.callee, "vector_compress_store") == 0;
  b8 expand = strcmp(call->call.callee, "vector_expand_load") == 0;
  b8 masked = compress || expand || strcmp(call->call.callee, "vector_load_masked") == 0 ||
              strcmp(call->call.callee, "vector_store_masked") == 0;
  b8 store = compress || strcmp(call->call.callee, "vector_store_aligned") == 0 ||
             strcmp(call->call.callee, "vector_store_unaligned") == 0 ||
             strcmp(call->call.callee, "vector_store_masked") == 0;
  b8 aligned = strcmp(call->call.callee, "vector_load_aligned") == 0 ||
               strcmp(call->call.callee, "vector_store_aligned") == 0;
  int count = (aligned || (masked && store)) ? 3 : 2;
  if (call->call.arg_count != count)
    return sem_fail(sem, "%s requires %d argument(s)", call->call.callee, count);
  enum TypeKind element, vector;
  const char* name;
  i64 length;
  if (!sem_pointer_expr(sem, call->call.args[0], &element, &name, &length)) return FALSE;
  if (length < ARRAY_RAW_POINTER || !type_is_numeric(element))
    return sem_fail(sem, "vector memory operation requires a numeric scalar pointer or array");
  u64 lanes;
  if (store) {
    if (!sem_infer_expr(sem, call->call.args[1], &vector)) return FALSE;
    if (!type_is_vector(vector) || type_is_mask(vector) || type_vector_element(vector) != element)
      return sem_fail(sem, "vector store requires a numeric vector matching the destination element type");
    if (!sem_check_expr(sem, call->call.args[1], vector)) return FALSE;
    lanes = type_vector_lanes(vector);
  } else {
    if (masked) {
      enum TypeKind mask;
      if (!sem_infer_expr(sem, call->call.args[1], &mask)) return FALSE;
      if (!type_is_mask(mask)) return sem_fail(sem, "masked vector load requires a mask");
      lanes = type_vector_lanes(mask);
    } else if (!sem_layout_integer(sem, call->call.args[1], 64,
        "vector load lane count must be a positive compile-time integer at most 64", &lanes)) return FALSE;
    unsigned width = type_is_float(element) ? (element == TYPE_R32 ? 32 : 64) : (unsigned)type_width(element);
    if (!type_valid_vector_lanes(lanes) || lanes * width > 512)
      return sem_fail(sem, "vector load lane count must be 3 or a power of two from 2 to 64, with total width at most 512 bits");
    vector = type_vector(element, (unsigned)lanes);
  }
  if (masked) {
    struct Ast* arg = call->call.args[store ? 2 : 1];
    enum TypeKind mask;
    if (!sem_infer_expr(sem, arg, &mask)) return FALSE;
    if (mask != type_mask((unsigned)lanes))
      return sem_fail(sem, "masked vector memory requires a mask matching the vector lane count");
    if (!sem_check_expr(sem, arg, mask)) return FALSE;
  } else if (length > 0 && (u64)length < lanes)
    return sem_fail(sem, "vector memory operation exceeds known array bounds");
  u64 alignment = 1;
  if (aligned) {
    if (!sem_layout_integer(sem, call->call.args[2], 1ULL << 29,
        "vector memory alignment must be a positive compile-time integer at most 2^29", &alignment)) return FALSE;
    if (alignment & (alignment - 1))
      return sem_fail(sem, "vector memory alignment must be a power of two");
  }
  if (!call->call.signature) {
    call->call.signature = sem_alloc(sem, sizeof(struct Ast));
    if (!call->call.signature) return sem_fail(sem, "out of memory resolving vector memory intrinsic");
    call->call.signature->kind = AST_FUNCTION;
  }
  call->call.signature->function.return_type = compress ? TYPE_USIZE : store ? TYPE_VOID : vector;
  call->call.signature->function.nodiscard = compress || !store;
  call->call.vector_memory_type = vector;
  call->call.vector_memory_alignment = (unsigned)alignment;
  return TRUE;
}

internal b8 sem_resolve_signature_bound(struct Semantic* sem, enum TypeKind type,
    const char* name, b8 tagged, struct Ast* expr, i64* length) {
  if (!expr) return TRUE;
  u64 value;
  if (!sem_layout_integer(sem, expr, ARRAY_POINTER_TAG - 1,
      "Array length must be a positive representable integer", &value)) return FALSE;
  struct StructDef* def = type == TYPE_STRUCT ? sem_resolve_struct(sem, name, tagged) : NULL;
  if (type == TYPE_STRUCT && !def) return FALSE;
  if (!sem_check_array_size(sem, type, def ? def->name : NULL, (i64)value)) return FALSE;
  *length = (i64)value;
  return TRUE;
}

internal b8 sem_resolve_signature(struct Semantic* sem, struct Ast* fn) {
  if (fn->function.signature_state == 2) return TRUE;
  if (fn->function.signature_state == 1) {
    sem->active_span = fn->span;
    return sem_fail(sem, "circular compile-time function signature: %s", fn->function.name);
  }
  b8 pending = fn->function.return_length_expr != NULL;
  for (int i = 0; i < fn->function.parameter_count; i++)
    if (fn->function.parameters[i].length_expr) pending = TRUE;
  if (!pending) { fn->function.signature_state = 2; return TRUE; }

  fn->function.signature_state = 1;
  struct CompilerArenaMark mark = compiler_arena_mark(sem->frame_scratch);
  struct Semantic* scope = compiler_arena_alloc(sem->frame_scratch, sizeof(*scope), FALSE);
  if (!scope) return sem_fail(sem, "out of memory resolving function signature");
  sem_init_child(scope, sem);
  scope->ct_frame = FALSE;
  b8 ok = sem_resolve_signature_bound(scope, fn->function.return_type,
    fn->function.return_struct_name, fn->function.return_struct_tagged,
    fn->function.return_length_expr, &fn->function.return_shape);
  for (int i = 0; ok && i < fn->function.parameter_count; i++) {
    struct Parameter* param = &fn->function.parameters[i];
    ok = sem_resolve_signature_bound(scope, param->type, param->struct_name,
      param->struct_tagged, param->length_expr, &param->array_length);
  }
  compiler_arena_rewind(sem->frame_scratch, mark);
  if (!ok) return FALSE;
  fn->function.signature_state = 2;
  return TRUE;
}

internal b8 sem_resolve_alignment(struct Semantic* sem, struct Ast* stmt) {
  if (!stmt->alignment_expr) return TRUE;
  const char* message = "align requires a positive power-of-two integer at most 536870912";
  u64 value;
  if (!sem_layout_integer(sem, stmt->alignment_expr, 1ULL << 29, message, &value)) return FALSE;
  if (value & (value - 1)) return sem_fail(sem, "%s", message);
  stmt->explicit_alignment = (u32)value;
  stmt->alignment_expr = NULL;
  return TRUE;
}

internal b8 sem_infer_binary_values(struct Semantic* sem, struct Ast* expr,
    enum TypeKind left, enum TypeKind right, enum TypeKind* result) {
  if (type_is_vector(left) || type_is_vector(right)) {
    if (binary_is_shift(expr->binary.op)) {
      if (!type_is_vector(left) || !type_is_integer(type_vector_element(left)))
        return sem_fail(sem, "vector shift requires an integer vector on the left");
      enum TypeKind element = type_vector_element(left);
      *result = left;
      if (type_is_vector(right)) {
        if (!type_is_integer(type_vector_element(right)))
          return sem_fail(sem, "vector shift counts require integers");
        if (type_vector_lanes(left) != type_vector_lanes(right))
          return sem_fail(sem, "vector shift counts require matching lane counts");
        return TRUE;
      }
      // Uniform counts retain their original width until checked.
      if (expr->binary.right->kind == AST_COMPTIME_VALUE && type_is_integer(right) &&
          (expr->binary.right->comptime.bits & ct_mask(right)) >= (u64)type_width(element))
        return sem_fail(sem, "shift count out of range");
      return sem_check_shift_amount(sem, expr->binary.right, right, element);
    }
    enum TypeKind vector = type_is_vector(left) ? left : right;
    if (type_is_vector(left) && type_is_vector(right)) {
      if (left != right)
        return sem_fail(sem, "vector operands require identical element types and lane counts");
    } else {
      // One scalar operand: use the normal contextual scalar conversion rules.
      // Do not promote the vector or implicitly convert numeric masks.
      b8 scalar_left = !type_is_vector(left);
      enum TypeKind scalar = scalar_left ? left : right;
      if (type_is_mask(vector) || !type_is_numeric(scalar))
        return sem_fail(sem, "implicit vector broadcast requires a numeric scalar and numeric vector");
      if (!sem_check_expr(sem, scalar_left ? expr->binary.left : expr->binary.right,
                          type_vector_element(vector))) return FALSE;
    }
    if (sem_comparison(expr->binary.op) && !type_is_mask(vector)) {
      *result = type_mask(type_vector_lanes(vector));
      return TRUE;
    }
    if (!vector_binary_allowed(vector, expr->binary.op))
      return sem_fail(sem, "unsupported vector operator");
    *result = vector;
    return TRUE;
  }
  if (expr->binary.op == BIN_LOGICAL_AND ||
      expr->binary.op == BIN_LOGICAL_OR) {
    if (left != TYPE_BOOL || right != TYPE_BOOL)
      return sem_fail(sem, "logical operators require bool");
    *result = TYPE_BOOL;
    return TRUE;
  }

  if (binary_is_bitwise(expr->binary.op)) {
    if (!type_is_integer(left) || !type_is_integer(right))
      return sem_fail(sem, "bitwise operators require integers");
    if (binary_is_shift(expr->binary.op)) {
      *result = left;
      return sem_check_expr(sem, expr->binary.left, left) &&
             sem_check_shift_amount(sem, expr->binary.right, right, left);
    }
    *result = integer_common_operand_type(expr->binary.left, left, expr->binary.right, right);
    if (*result == TYPE_INVALID) return sem_fail(sem, "no safe common integer type");
    return sem_check_expr(sem, expr->binary.left, *result) &&
           sem_check_expr(sem, expr->binary.right, *result);
  }

  if (sem_comparison(expr->binary.op)) {
    if (expr->binary.op == BIN_EQUAL || expr->binary.op == BIN_NOT_EQUAL) {
      if (!((left == TYPE_BOOL && right == TYPE_BOOL) ||
            (left == TYPE_CHAR && right == TYPE_CHAR) ||
            ((type_is_enum(left) || type_is_distinct(left)) && left == right) ||
            (type_is_numeric(left) && type_is_numeric(right))))
        return sem_fail(sem, "incompatible types in equality comparison");
    } else if (!type_is_numeric(left) || !type_is_numeric(right)) {
      return sem_fail(sem, "ordered comparison requires integers");
    }
    if (type_is_numeric(left) && type_is_numeric(right) &&
        numeric_common_operand_type(expr->binary.left, left,
          expr->binary.right, right) == TYPE_INVALID)
      return sem_fail(sem, "no safe common integer type");
    *result = TYPE_BOOL;
    return TRUE;
  }

  if (!type_is_numeric(left) || !type_is_numeric(right))
    return sem_fail(sem, "arithmetic requires integers");
  if (expr->binary.op == BIN_MOD &&
      (!sem_integer(left) || !sem_integer(right)))
    return sem_fail(sem, "remainder requires integer operands");
  if (sem_integer(left) && sem_integer(right) &&
      sem_zero_divisor(expr->binary.op, expr->binary.right)) {
    sem->active_span = expr->binary.right->span;
    return sem_fail(sem, "division by zero");
  }
  *result = numeric_common_operand_type(expr->binary.left, left,
                                       expr->binary.right, right);
  if (*result == TYPE_INVALID)
    return sem_fail(sem, "no safe common integer type");
  return TRUE;
}

internal b8 sem_infer_expr(struct Semantic* sem, struct Ast* expr,
                           enum TypeKind* result) {
  sem->active_span = expr->span;
  sem_lower_implicit_field(sem, expr);
  sem_lower_scalar_constant(sem, expr);
  sem_lower_target(sem, expr);
  if (!sem_lower_custom_operator(sem, expr)) return FALSE;
  switch (expr->kind) {
    case AST_SWITCH_EXPR: {
      struct Ast* list = expr->switch_stmt.cases;
      if (!list->block.count) return sem_fail(sem, "empty switch expression");
      enum TypeKind type;
      if (!sem_infer_expr(sem, list->block.statements[0]->switch_case.body, &type)) return FALSE;
      if (type == TYPE_STRUCT) return sem_fail(sem, "switch record result requires explicit type context");
      // Without a contextual result type, require identical inferred types.
      for (int i = 1; i < list->block.count; i++) {
        enum TypeKind other;
        if (!sem_infer_expr(sem, list->block.statements[i]->switch_case.body, &other)) return FALSE;
        if (other != type) return sem_fail(sem, "switch expression arms require a common explicit result type");
      }
      if (!sem_check_switch_expr(sem, expr, type, NULL)) return FALSE;
      *result = type;
      return TRUE;
    }
    case AST_COMPTIME:
      return sem_comptime(sem, expr, result);
    case AST_STRUCT_LITERAL:
      if (!type_is_vector(expr->struct_literal.vector_type)) return sem_fail(sem, "aggregate literal requires an explicit type");
      *result = expr->struct_literal.vector_type; return TRUE;
    case AST_TYPE_INFO:
      if (!sem_fold_type_info(sem, expr)) return FALSE;
      *result = expr->comptime.type;
      return TRUE;
    case AST_COMPTIME_VALUE:
      *result = expr->comptime.type;
      return TRUE;
    case AST_LAYOUT_SIZE: case AST_LAYOUT_ALIGNMENT:
      if (!sem_check_view_layout_query(sem, expr)) return FALSE;
      *result = TYPE_USIZE;
      return TRUE;
    case AST_SIZE:
    case AST_OFFSET:
    case AST_ALIGNMENT:
      if (!sem_check_type_query(sem, expr)) return FALSE;
      *result = TYPE_U64;
      return TRUE;
    case AST_CAST:
      if (!sem_check_cast(sem, expr)) return FALSE;
      if (expr->type_expr.shape) return sem_fail(sem, "pointer cannot be used as a scalar value");
      *result = expr->type_expr.type;
      return TRUE;
    case AST_FUNCTION_REF:
      *result = expr->function_ref.type; return TRUE;
    case AST_CALLBACK_EQUAL:
      *result = TYPE_BOOL; return TRUE;
    case AST_NULL:
      return sem_fail(sem, "null requires a raw pointer context");
    case AST_INT:
      *result = integer_literal_default(expr);
      return TRUE;

    case AST_FLOAT:
      *result = TYPE_R64;
      return TRUE;

    case AST_CHAR:
      *result = TYPE_CHAR;
      return TRUE;

    case AST_STRING:
      *result = TYPE_STR;
      return TRUE;

    case AST_BOOL:
      *result = TYPE_BOOL;
      return TRUE;

    case AST_IDENT: {
      struct SemanticLocal* local = sem_find_local(sem, expr->name);
      if (!local)
        return sem_fail(sem, "unknown identifier: %s", expr->name);
      if (local->array_length)
        return sem_fail(sem, "array cannot be used as a value: %s", expr->name);
      if (local->type == TYPE_STRUCT)
        return sem_fail(sem, "struct cannot be used as a whole value: %s", expr->name);
      *result = local->type;
      return TRUE;
    }

    case AST_INDEX:
    case AST_FIELD: {
      const char* struct_name;
      i64 array_length;
      if (!sem_resolve_access(sem, expr, result, &struct_name, &array_length, TRUE)) return FALSE;
      if (array_length) return sem_fail(sem, "pointer cannot be used as a scalar value");
      if (*result == TYPE_STRUCT)
        return sem_fail(sem, "struct cannot be used as a whole value");
      return TRUE;
    }

    case AST_CALL: {
      if (!expr->call.receiver && !expr->call.indirect && strcmp(expr->call.callee, "print") == 0)
        return sem_fail(sem, "print cannot be used as an expression");
      if (!sem_check_call(sem, expr))
        return FALSE;
      if (expr->call.signature->function.return_shape)
        return sem_fail(sem, "pointer cannot be used as a scalar value");
      *result = expr->call.signature->function.return_type;
      if (*result == TYPE_VOID) {
        sem->active_span = expr->span;
        return sem_fail(sem, "void function cannot be used as a value: %s", expr->call.callee);
      }
      return TRUE;
    }

    case AST_UNARY: {
      if (expr->unary.op == UN_ADDRESS_OF)
        return sem_fail(sem, "address-of requires a pointer context");
      enum TypeKind operand;
      if (!sem_infer_expr(sem, expr->unary.operand, &operand))
        return FALSE;
      if (expr->unary.op == UN_LOGICAL_NOT) {
        if (type_is_mask(operand)) { *result = operand; return TRUE; }
        if (operand != TYPE_BOOL)
          return sem_fail(sem, "logical not requires bool");
        *result = TYPE_BOOL;
        return TRUE;
      }
      if (expr->unary.op == UN_BIT_NOT) {
        if (!type_is_integer(operand)) return sem_fail(sem, "bitwise operators require integers");
        *result = operand;
        return sem_check_expr(sem, expr->unary.operand, operand);
      }
      if (!type_is_signed(operand) && !type_is_float(operand))
        return sem_fail(sem, "unary negation requires integer of signed type");
      *result = operand;
      return TRUE;
    }

    case AST_BINARY: {
      b8 handled;
      if (!sem_pointer_binary(sem, expr, &handled, result)) return FALSE;
      if (handled) return TRUE;
      if (expr->binary.op == BIN_MUL) {
        const char* name;
        if (!sem_matrix_binary(sem, expr, result, &name)) return FALSE;
        if (*result == TYPE_STRUCT) return sem_fail(sem, "matrix expression requires a matrix context");
        return TRUE;
      }
      enum TypeKind left;
      enum TypeKind right;
      if (!sem_infer_expr(sem, expr->binary.left, &left) ||
          !sem_infer_expr(sem, expr->binary.right, &right))
        return FALSE;

      return sem_infer_binary_values(sem, expr, left, right, result);
    }

    default:
      return sem_fail(sem, "cannot infer expression type: %d", expr->kind);
  }
}

// Check an expression against its destination, including implicit i32 -> i64
// widening. Never silently narrow i64 or convert integers to/from bool.
internal b8 sem_signature_type(struct Semantic* sem, enum TypeKind a, const char* an, b8 at,
    i64 ashape, enum TypeKind b, const char* bn, b8 bt, i64 bshape) {
  if (a != b || ashape != bshape) return FALSE;
  if (a != TYPE_STRUCT) return TRUE;
  struct StructDef* ad = sem_resolve_struct(sem, an, at);
  struct StructDef* bd = sem_resolve_struct(sem, bn, bt);
  return ad && ad == bd;
}

internal b8 sem_callback_matches(struct Semantic* sem, struct Ast* fn, struct Ast* sig) {
  if (fn->function.method_owner || strcmp(fn->function.name, "main") == 0 ||
      (fn->function.nodiscard && !sig->function.nodiscard) ||
      fn->function.parameter_count != sig->function.parameter_count ||
      !sem_signature_type(sem, fn->function.return_type, fn->function.return_struct_name,
        fn->function.return_struct_tagged, fn->function.return_shape, sig->function.return_type,
        sig->function.return_struct_name, sig->function.return_struct_tagged, sig->function.return_shape)) return FALSE;
  for (int i = 0; i < fn->function.parameter_count; i++) {
    struct Parameter* a = &fn->function.parameters[i];
    struct Parameter* b = &sig->function.parameters[i];
    if (!sem_signature_type(sem, a->type, a->struct_name, a->struct_tagged, a->array_length,
      b->type, b->struct_name, b->struct_tagged, b->array_length)) return FALSE;
  }
  return TRUE;
}

internal b8 sem_check_expr(struct Semantic* sem, struct Ast* expr,
                           enum TypeKind expected) {
  sem->active_span = expr->span;
  sem_lower_implicit_field(sem, expr);
  sem_lower_scalar_constant(sem, expr);
  sem_lower_target(sem, expr);
  if (!sem_lower_custom_operator(sem, expr)) return FALSE;
  if (expr->kind == AST_SWITCH_EXPR) return sem_check_switch_expr(sem, expr, expected, NULL);
  if (type_is_vector(expected)) {
    if (expr->kind == AST_STRUCT_LITERAL) {
      if (expr->struct_literal.nominal_name || (type_is_vector(expr->struct_literal.vector_type) && expr->struct_literal.vector_type != expected))
        return sem_fail(sem, "incompatible vector types");
      if (expr->struct_literal.count != (int)type_vector_lanes(expected))
        return sem_fail(sem, "vector initializer must contain exactly the declared number of lanes");
      for (int i = 0; i < expr->struct_literal.count; i++)
        if (!sem_check_expr(sem, expr->struct_literal.values[i], type_vector_element(expected))) return FALSE;
      return TRUE;
    }
    if (expr->kind == AST_BINARY || (type_is_mask(expected) && expr->kind == AST_UNARY && expr->unary.op == UN_LOGICAL_NOT)) {
      enum TypeKind actual;
      if (!sem_infer_expr(sem, expr, &actual)) return FALSE;
      if (actual != expected) return sem_fail(sem, "incompatible vector types");
      return TRUE;
    }
  }
  if (type_is_callback(expected)) {
    if (expr->kind == AST_NULL) return TRUE;
    if (expr->kind == AST_FUNCTION_REF)
      return expr->function_ref.type == expected || sem_fail(sem, "incompatible callback types");
    struct Ast* target = expr;
    if (expr->kind == AST_UNARY && expr->unary.op == UN_ADDRESS_OF)
      target = expr->unary.operand;
    if (target->kind == AST_IDENT && !sem_find_local(sem, target->name)) {
      struct SemanticFunction* fn = sem_find_function(sem, target->name);
      if (!fn) return sem_fail(sem, "unknown function: %s", target->name);
      if (fn->overload_next) return sem_fail(sem, "overloaded function requires a direct call: %s", target->name);
      struct CallbackType* cb = sem_callback_type(sem, expected);
      if (!sem_resolve_signature(sem, fn->declaration)) return FALSE;
      if (!cb || !sem_callback_matches(sem, fn->declaration, cb->signature))
        return sem_fail(sem, "incompatible callback signature: %s", target->name);
      char* name = target->name;
      expr->kind = AST_FUNCTION_REF;
      expr->function_ref.name = name;
      expr->function_ref.type = expected;
      return TRUE;
    }
    if (expr->kind == AST_IDENT || expr->kind == AST_FIELD || expr->kind == AST_INDEX || expr->kind == AST_CALL) {
      enum TypeKind actual;
      if (!sem_infer_expr(sem, expr, &actual)) return FALSE;
      return actual == expected || sem_fail(sem, "incompatible callback types");
    }
    return sem_fail(sem, "callback requires a compatible function, callback value, or null");
  }
  // Aggregate assignments and calls use sem_check_struct_expr with a nominal type.
  if (expected == TYPE_STRUCT)
    return sem_fail(sem, "struct cannot be used as a whole value");
  switch (expr->kind) {
    case AST_CALLBACK_EQUAL:
      return expected == TYPE_BOOL || sem_fail(sem, "cannot implicitly convert bool to integer");
    case AST_TYPE_INFO:
    case AST_COMPTIME:
    case AST_COMPTIME_VALUE:
    case AST_LAYOUT_SIZE: case AST_LAYOUT_ALIGNMENT:
    case AST_SIZE:
    case AST_OFFSET:
    case AST_ALIGNMENT:
    case AST_CAST: {
      enum TypeKind actual;
      if (!sem_infer_expr(sem, expr, &actual)) return FALSE;
      if (actual == expected || type_can_widen(actual, expected)) return TRUE;
      return sem_bad_integer_conversion(sem, actual, expected);
    }
    case AST_NULL:
      return sem_fail(sem, "null requires a raw pointer context");
    case AST_CHAR:
      if (expected != TYPE_CHAR)
        return sem_fail(sem, "cannot implicitly convert char to %s", type_name(expected));
      return TRUE;

    case AST_STRING:
      if (expected != TYPE_STR)
        return sem_fail(sem, "cannot implicitly convert str to %s", type_name(expected));
      return TRUE;

    case AST_FLOAT:
      if (!type_is_float(expected))
        return sem_fail(sem, "cannot implicitly convert floating-point to %s",
                        type_name(expected));
      if (!numeric_literal_fits_float(expr, expected))
        return sem_fail(sem, "floating-point literal does not fit in %s",
                        type_name(expected));
      return TRUE;

    case AST_BOOL:
      if (expected != TYPE_BOOL)
        return sem_fail(sem, "cannot implicitly convert bool to %s",
                        type_is_numeric(expected) ? "integer" : type_name(expected));
      return TRUE;

    case AST_INT:
      if (type_is_float(expected)) {
        if (!numeric_literal_fits_float(expr, expected))
          return sem_fail(sem, "integer literal is not exactly representable in %s",
                          type_name(expected));
        return TRUE;
      }
      if (!sem_integer(expected))
        return sem_fail(sem, "cannot implicitly convert integer to %s", type_name(expected));
      if (!type_literal_fits(expected, expr->integer_magnitude,
                             expr->integer_negative))
        return sem_fail(sem, "integer literal does not fit in %s",
                        type_name(expected));
      return TRUE;

    case AST_FIELD:
    case AST_INDEX: {
      enum TypeKind actual;
      const char* struct_name;
      i64 array_length;
      if (!sem_resolve_access(sem, expr, &actual, &struct_name, &array_length, TRUE)) return FALSE;
      if (array_length) return sem_fail(sem, "pointer cannot be used as a scalar value");
      if (actual == TYPE_STRUCT)
        return sem_fail(sem, "struct cannot be used as a whole value");
      if (actual == expected || type_can_widen(actual, expected)) return TRUE;
      sem->active_span = expr->span;
      return sem_bad_integer_conversion(sem, actual, expected);
    }

    case AST_IDENT: {
      struct SemanticLocal* local = sem_find_local(sem, expr->name);
      if (!local)
        return sem_fail(sem, "unknown identifier: %s", expr->name);
      if (local->array_length)
        return sem_fail(sem, "array cannot be used as a value: %s", expr->name);
      if (local->type == TYPE_STRUCT)
        return sem_fail(sem, "struct cannot be used as a whole value: %s", expr->name);
      if (local->type == expected || type_can_widen(local->type, expected))
        return TRUE;
      if (local->type == TYPE_BOOL || expected == TYPE_BOOL)
        return sem_fail(sem, "cannot implicitly convert bool and integer: %s", expr->name);
      return sem_bad_integer_conversion(sem, local->type, expected);
    }

    case AST_CALL: {
      if (!expr->call.receiver && !expr->call.indirect && strcmp(expr->call.callee, "print") == 0)
        return sem_fail(sem, "print cannot be used as an expression");
      if (!sem_check_call(sem, expr))
        return FALSE;
      if (expr->call.signature->function.return_shape)
        return sem_fail(sem, "pointer cannot be used as a scalar value");
      enum TypeKind actual = expr->call.signature->function.return_type;
      if (actual == TYPE_VOID) {
        sem->active_span = expr->span;
        return sem_fail(sem, "void function cannot be used as a value: %s", expr->call.callee);
      }
      if (actual == expected || type_can_widen(actual, expected))
        return TRUE;
      if (actual == TYPE_BOOL || expected == TYPE_BOOL)
        return sem_fail(sem, "cannot implicitly convert bool and integer");
      return sem_bad_integer_conversion(sem, actual, expected);
    }

    case AST_UNARY: {
      if (expr->unary.op == UN_BIT_NOT) {
        enum TypeKind actual;
        if (!sem_infer_expr(sem, expr, &actual)) return FALSE;
        if (type_is_integer(expected) && type_can_widen(actual, expected)) return TRUE;
        return sem_bad_integer_conversion(sem, actual, expected);
      }
      if (expr->unary.op == UN_ADDRESS_OF)
        return sem_fail(sem, "address-of requires a pointer context");
      enum TypeKind operand;
      if (!sem_infer_expr(sem, expr->unary.operand, &operand))
        return FALSE;
      if (expr->unary.op == UN_LOGICAL_NOT) {
        if (operand != TYPE_BOOL)
          return sem_fail(sem, "logical not requires bool");
        if (expected != TYPE_BOOL)
          return sem_fail(sem, "cannot implicitly convert bool to integer");
        return sem_check_expr(sem, expr->unary.operand, TYPE_BOOL);
      }
      if (!(type_is_signed(expected) || type_is_float(expected)) ||
          !(type_is_signed(operand) || type_is_float(operand)))
        return sem_fail(sem, "unary negation requires integer of signed type");
      return sem_check_expr(sem, expr->unary.operand, expected);
    }

    case AST_BINARY: {
      if (binary_is_bitwise(expr->binary.op)) {
        enum TypeKind actual;
        if (!sem_infer_expr(sem, expr, &actual)) return FALSE;
        if (type_is_integer(expected) && type_can_widen(actual, expected)) return TRUE;
        return sem_bad_integer_conversion(sem, actual, expected);
      }
      b8 handled;
      enum TypeKind pointer_result;
      if (!sem_pointer_binary(sem, expr, &handled, &pointer_result)) return FALSE;
      if (handled) {
        if (type_can_widen(pointer_result, expected)) return TRUE;
        if (pointer_result == TYPE_BOOL)
          return sem_fail(sem, "cannot implicitly convert bool to integer");
        return sem_bad_integer_conversion(sem, pointer_result, expected);
      }
      if (expr->binary.op == BIN_LOGICAL_AND ||
          expr->binary.op == BIN_LOGICAL_OR) {
        enum TypeKind left;
        enum TypeKind right;
        if (!sem_infer_expr(sem, expr->binary.left, &left) ||
            !sem_infer_expr(sem, expr->binary.right, &right))
          return FALSE;
        if (left != TYPE_BOOL || right != TYPE_BOOL)
          return sem_fail(sem, "logical operators require bool");
        if (expected != TYPE_BOOL)
          return sem_fail(sem, "cannot implicitly convert bool to integer");
        // Type-check both operands, including the one that might be skipped at runtime.
        return sem_check_expr(sem, expr->binary.left, TYPE_BOOL) &&
               sem_check_expr(sem, expr->binary.right, TYPE_BOOL);
      }

      if (sem_comparison(expr->binary.op)) {
        enum TypeKind left;
        enum TypeKind right;
        if (!sem_infer_expr(sem, expr->binary.left, &left) ||
            !sem_infer_expr(sem, expr->binary.right, &right))
          return FALSE;
        enum TypeKind operands;
        if (expr->binary.op == BIN_EQUAL || expr->binary.op == BIN_NOT_EQUAL) {
          if (left == TYPE_BOOL && right == TYPE_BOOL)
            operands = TYPE_BOOL;
          else if (left == TYPE_CHAR && right == TYPE_CHAR)
            operands = TYPE_CHAR;
          else if ((type_is_enum(left) || type_is_distinct(left)) && left == right)
            operands = left;
          else if (type_is_numeric(left) && type_is_numeric(right))
            operands = numeric_common_operand_type(expr->binary.left, left,
              expr->binary.right, right);
          else
            return sem_fail(sem, "incompatible types in equality comparison");
        } else {
          if (!type_is_numeric(left) || !type_is_numeric(right))
            return sem_fail(sem, "ordered comparison requires integers");
          operands = numeric_common_operand_type(expr->binary.left, left,
            expr->binary.right, right);
        }
        if (operands == TYPE_INVALID)
          return sem_fail(sem, "no safe common integer type");
        if (expected != TYPE_BOOL) {
          sem->active_span = expr->span;
          return sem_fail(sem, "cannot implicitly convert bool to integer");
        }
        return sem_check_expr(sem, expr->binary.left, operands) &&
               sem_check_expr(sem, expr->binary.right, operands);
      }

      if (!type_is_numeric(expected)) {
        sem->active_span = expr->span;
        return sem_fail(sem, "cannot implicitly convert numeric expression to %s",
                        type_name(expected));
      }
      if (expr->binary.op == BIN_MOD && type_is_float(expected))
        return sem_fail(sem, "remainder requires integer operands");
      if (type_is_integer(expected) &&
          sem_zero_divisor(expr->binary.op, expr->binary.right)) {
        sem->active_span = expr->binary.right->span;
        return sem_fail(sem, "division by zero");
      }
      return sem_check_expr(sem, expr->binary.left, expected) &&
             sem_check_expr(sem, expr->binary.right, expected);
    }

    default:
      return sem_fail(sem, "expr kind not supported: %d", expr->kind);
  }
}


// A braced block and an unbraced if/loop body both introduce a scope.
internal b8 sem_check_scoped(struct Semantic* sem, struct Ast* stmt) {
  int previous_count = sem->locals_count;
  int previous_start = sem->scope_start;
  sem->scope_start = previous_count;
  b8 valid = sem_check_stmt(sem, stmt);
  sem_restore_locals(sem, previous_count);
  sem->scope_start = previous_start;
  return valid;
}

internal b8 sem_storage_constant(struct Semantic* sem, struct Ast* value) {
  if (value->kind == AST_IDENT) {
    struct SemanticLocal* local = sem_find_local(sem, value->name);
    if (local && local->immutable && !local->array_length && type_is_vector(local->type)) {
      struct SourceSpan span = value->span;
      *value = *local->const_value; value->span = span;
    }
  }
  if ((value->kind == AST_INDEX || value->kind == AST_FIELD) && sem_const_root(sem, value)) {
    enum TypeKind type; const char* name; i64 shape;
    if (!sem_resolve_access(sem, value, &type, &name, &shape, TRUE)) return FALSE;
    struct Ast operand = *value;
    struct Ast folded = {0};
    folded.kind = AST_COMPTIME; folded.span = value->span; folded.comptime.operand = &operand;
    b8 valid = shape || type == TYPE_STRUCT
      ? sem_fold_aggregate(sem, &folded, type, name, shape)
      : sem_comptime(sem, &folded, &type);
    if (!valid) return FALSE;
    *value = folded;
    return TRUE;
  }
  switch (value->kind) {
    case AST_INT: case AST_FLOAT: case AST_BOOL: case AST_CHAR:
    case AST_STRING: case AST_NULL: case AST_FUNCTION_REF:
    case AST_SIZE: case AST_ALIGNMENT: case AST_OFFSET:
    case AST_COMPTIME_VALUE: return TRUE;
    case AST_UNARY: {
      if (value->unary.op != UN_ADDRESS_OF || value->unary.operand->kind != AST_IDENT)
        return FALSE;
      struct SemanticLocal* target = sem_find_local(sem, value->unary.operand->name);
      return target && target->persistent && !target->thread_local_storage;
    }
    case AST_ARRAY_LITERAL: case AST_STRUCT_LITERAL:
      for (int i = 0; i < value->struct_literal.count; i++)
        if (!sem_storage_constant(sem, value->struct_literal.values[i])) return FALSE;
      return TRUE;
    default: return FALSE;
  }
}

internal b8 sem_storage_initializer(struct Semantic* sem, struct Ast* decl,
                                    struct Ast* value) {
  if (!decl->persistent_storage || sem_storage_constant(sem, value)) return TRUE;
  sem->active_span = value->span;
  return sem_fail(sem, "global and persist initializers must be compile-time constants (including thread_local; TLS addresses are not constants)");
}

// Value containment is acyclic after struct layout validation. Raw pointers
// do not own the referenced record and therefore do not embed its views.
internal b8 sem_contains_view(struct Semantic* sem, struct StructDef* def) {
  if (!def) return FALSE;
  if (struct_is_any_view(def)) return TRUE;
  for (int i = 0; i < def->field_count; i++) {
    struct StructField* f = &def->fields[i];
    if (f->type == TYPE_STRUCT && !f->is_pointer && !shape_is_pointer_array(f->array_length) &&
        sem_contains_view(sem, f->struct_tagged ? sem_find_struct(sem, f->struct_name)
          : sem_find_struct_alias(sem, f->struct_name))) return TRUE;
  }
  return FALSE;
}

internal b8 sem_check_stmt(struct Semantic* sem, struct Ast* stmt) {
  sem->active_span = stmt->span;
  if (stmt->uninitialized_storage && (stmt->persistent_storage || sem->collecting_globals))
    return sem_fail(sem, "uninitialized storage requires automatic local storage");
  if ((stmt->kind == AST_VAR_DECL || stmt->kind == AST_ARRAY_DECL || stmt->kind == AST_STRUCT_VAR_DECL) &&
      !sem_resolve_alignment(sem, stmt)) return FALSE;
  switch (stmt->kind) {
    case AST_CONST_DECL: return sem_const_decl(sem, stmt);
    case AST_VAR_DECL:
      if (!stmt->uninitialized_storage && (!sem_check_expr(sem, stmt->var_decl.value, stmt->var_decl.type) ||
          !sem_storage_initializer(sem, stmt, stmt->var_decl.value)))
        return FALSE;
      sem->active_span = stmt->span;
      if (!sem_add_local(sem, stmt->var_decl.name, stmt->var_decl.type)) return FALSE;
      sem_local_at(sem, sem->locals_count - 1)->persistent = stmt->persistent_storage;
      sem_local_at(sem, sem->locals_count - 1)->thread_local_storage = stmt->thread_local_storage;
      return TRUE;

    case AST_STRUCT_VAR_DECL: {
      const char* name = stmt->struct_var.struct_name;
      struct StructDef* def = sem_resolve_struct(sem, name, stmt->struct_var.tagged);
      if (!def) return FALSE;
      if ((stmt->persistent_storage || sem->collecting_globals) && sem_contains_view(sem, def))
        return sem_fail(sem, "view currently requires automatic local storage");
      if (stmt->uninitialized_storage && sem_contains_view(sem, def))
        return sem_fail(sem, "uninitialized view descriptors are not supported");
      if (struct_is_split_layout(def)) {
        b8 components = struct_is_component_aosoa(def);
        b8 blocked = struct_is_native_aosoa(def) || components;
        if (stmt->persistent_storage || sem->collecting_globals)
          return sem_fail(sem, blocked ? "AoSoA currently requires automatic local storage" : "SoA currently requires automatic local storage");
        u64 alignment;
        if (sem_element_size(sem, TYPE_STRUCT, def->name, &alignment) >= (u64)PTRDIFF_MAX)
          return sem_fail(sem, blocked ? "AoSoA object size exceeds native addressable range" : "SoA object size exceeds native addressable range");
        struct Ast* init = stmt->struct_var.value;
        stmt->struct_var.split_initializer = SPLIT_INIT_RECORD;
        if (init) {
          const char* record = split_record_tag(def);
          if (!def->field_count) return sem_fail(sem, "cannot initialize an empty split record");
          i64 length = split_record_count(def);
          if (init->kind == AST_IDENT) {
            struct SemanticLocal* source = sem_find_local(sem, init->name);
            struct StructDef* layout = source && source->type == TYPE_STRUCT && !source->array_length
              ? sem_find_struct(sem, source->struct_name) : NULL;
            stmt->struct_var.split_initializer = source && source->array_length ? SPLIT_INIT_ARRAY :
              struct_is_split_layout(layout) ? SPLIT_INIT_LAYOUT : SPLIT_INIT_RECORD;
            // Preserve the existing physical-copy contract for identical
            // component layouts. All other conversions copy logical records.
            if (components && layout == def)
              stmt->struct_var.split_initializer = SPLIT_INIT_PHYSICAL;
            if (stmt->struct_var.split_initializer == SPLIT_INIT_LAYOUT) {
              if (strcmp(record, split_record_tag(layout)) != 0)
                return sem_fail(sem, "split conversion requires matching nominal record types");
              if (length != split_record_count(layout))
                return sem_fail(sem, "split conversion requires matching known lengths");
            }
          }
          // Rechecking a function after constant evaluation may encounter a
          // previously folded AoS identifier rather than the original name.
          if (init->kind == AST_ARRAY_LITERAL)
            stmt->struct_var.split_initializer = SPLIT_INIT_ARRAY;
          if (stmt->struct_var.split_initializer == SPLIT_INIT_ARRAY) {
            if (!sem_check_array_value(sem, init, TYPE_STRUCT, record, length)) return FALSE;
          } else if (stmt->struct_var.split_initializer == SPLIT_INIT_PHYSICAL) {
            if (!sem_check_struct_expr(sem, init, def->name)) return FALSE;
          } else if (stmt->struct_var.split_initializer == SPLIT_INIT_RECORD &&
                     !sem_check_struct_expr(sem, init, record)) return FALSE;
        }
      } else if (stmt->uninitialized_storage) {
        if (struct_is_any_view(def)) return sem_fail(sem, "uninitialized view descriptors are not supported");
      } else if (stmt->struct_var.value) {
        if (!sem_check_struct_expr(sem, stmt->struct_var.value, def->name) ||
            !sem_storage_initializer(sem, stmt, stmt->struct_var.value))
          return FALSE;
      } else {
        if (struct_is_split_view(def)) {
          // Parser synthesizes this empty descriptor; source literals are forbidden.
          if (stmt->struct_var.value_count != 3 || stmt->struct_var.values[0]->kind != AST_NULL)
            return sem_fail(sem, "split view must be bound explicitly");
        }
        if (!sem_check_struct_fields(sem, def,
              stmt->struct_var.values, stmt->struct_var.value_count))
          return FALSE;
        for (int i = 0; i < stmt->struct_var.value_count; i++)
          if (!sem_storage_initializer(sem, stmt, stmt->struct_var.values[i])) return FALSE;
      }
      sem->active_span = stmt->span;
      if (!sem_add_local(sem, stmt->struct_var.name, TYPE_STRUCT)) return FALSE;
      sem_local_at(sem, sem->locals_count - 1)->struct_name = def->name;
      sem_local_at(sem, sem->locals_count - 1)->persistent = stmt->persistent_storage;
      sem_local_at(sem, sem->locals_count - 1)->thread_local_storage = stmt->thread_local_storage;
      return TRUE;
    }

    case AST_FIELD_ASSIGN: {
      struct Ast target = {0};
      target.kind = AST_FIELD;
      target.span = stmt->span;
      target.field.base = stmt->field_assign.base;
      target.field.field = stmt->field_assign.field;
      enum TypeKind field_type;
      const char* struct_name;
      i64 length;
      if (sem_const_root(sem, &target)) return sem_fail(sem, "cannot modify constant");
      if (!sem_resolve_place(sem, &target, &field_type, &struct_name, &length)) return FALSE;
      if (target.kind == AST_INDEX) {
        struct Ast* rhs = stmt->field_assign.value;
        enum AssignOp op = stmt->field_assign.op;
        memset(&stmt->index_assign, 0, sizeof(stmt->index_assign));
        stmt->kind = AST_INDEX_ASSIGN;
        stmt->index_assign.base = target.index.base;
        stmt->index_assign.offset = target.index.offset;
        stmt->index_assign.value = rhs;
        stmt->index_assign.op = op;
        return sem_check_stmt(sem, stmt);
      }
      stmt->field_assign.ordinal = target.field.ordinal;
      if (target.field.ordinal == AST_FIELD_SWIZZLE_ORDINAL) {
        enum TypeKind base_type; const char* base_name; i64 base_length;
        if (!sem_resolve_place(sem, target.field.base, &base_type, &base_name, &base_length)) return FALSE;
        unsigned indices[4], used = 0;
        unsigned count = type_vector_swizzle(base_type, target.field.field, indices);
        if (base_length || !count) return sem_fail(sem, "invalid swizzle destination");
        for (unsigned i = 0; i < count; i++) {
          unsigned bit = 1u << indices[i];
          if (used & bit) return sem_fail(sem, "swizzle assignment cannot repeat a destination lane");
          used |= bit;
        }
      }
      if (length > 0) {
        enum TypeKind owner_type; const char* owner_name; i64 owner_shape;
        if (!sem_resolve_place(sem, target.field.base, &owner_type, &owner_name, &owner_shape)) return FALSE;
        // Preserve the existing whole-column restrictions for synthesized layouts.
        if (owner_name && owner_name[0] == '$')
          return sem_fail(sem, "whole-array field assignment is not supported for native layout columns");
        if (stmt->field_assign.op != ASSIGN_SET)
          return sem_fail(sem, "whole-array field compound assignment is not supported");
        return sem_check_array_value(sem, stmt->field_assign.value, field_type, struct_name, length);
      }
      if (stmt->field_assign.op != ASSIGN_SET) {
        if (shape_is_pointer(length))
          return sem_pointer_update(sem, field_type, length, stmt->field_assign.op, stmt->field_assign.value);
        if (!length && type_is_numeric(field_type))
          return sem_component_update(sem, field_type, stmt->field_assign.op, stmt->field_assign.value);
        if (stmt->field_assign.op == ASSIGN_INC || stmt->field_assign.op == ASSIGN_DEC)
          return sem_fail(sem, "postfix update requires a numeric scalar or raw pointer");
        if (!length && field_type == TYPE_STRUCT)
          return sem_struct_update(sem, struct_name, stmt->field_assign.op, stmt->field_assign.value,
            &target, &stmt->field_assign.custom_update);
        if (!length && type_is_vector(field_type))
          return sem_vector_update(sem, field_type, stmt->field_assign.op, stmt->field_assign.value);
        return sem_fail(sem, "compound field assignment requires a numeric scalar, vector, matrix or raw pointer");
      }
      if (shape_is_pointer(length))
        return sem_check_pointer(sem, stmt->field_assign.value, field_type, struct_name, length);
      return field_type == TYPE_STRUCT
        ? sem_check_struct_expr(sem, stmt->field_assign.value, struct_name)
        : sem_check_expr(sem, stmt->field_assign.value, field_type);
    }

    case AST_ARRAY_DECL: {
      if (stmt->array_decl.length_expr) {
        u64 value;
        if (!sem_layout_integer(sem, stmt->array_decl.length_expr, ARRAY_POINTER_TAG - 1,
              "Array length must be a positive representable integer", &value)) return FALSE;
        stmt->array_decl.length = (i64)value;
        stmt->array_decl.length_expr = NULL;
        if (!stmt->uninitialized_storage && !stmt->array_decl.initializer && stmt->array_decl.value_count != stmt->array_decl.length)
          return sem_fail(sem, "Array initializer must have exactly the declared number of values");
      }
      struct StructDef* def = NULL;
      if (stmt->array_decl.type == TYPE_STRUCT) {
        def = sem_resolve_struct(sem,
          stmt->array_decl.struct_name, stmt->array_decl.tagged);
        if (!def) return FALSE;
      }
      if (def && stmt->array_decl.length > 0 && !shape_is_pointer_array(stmt->array_decl.length) &&
          (stmt->persistent_storage || sem->collecting_globals || stmt->uninitialized_storage) &&
          sem_contains_view(sem, def))
        return sem_fail(sem, "embedded views require initialized automatic storage");
      if (shape_is_array_pointer(stmt->array_decl.length) && (stmt->persistent_storage || sem->collecting_globals))
        return sem_fail(sem, "array pointer declarations currently require automatic storage");
      if (!sem_check_array_size(sem, stmt->array_decl.type,
          def ? def->name : NULL, stmt->array_decl.length)) return FALSE;
      stmt->array_decl.soa_initializer = FALSE;
      struct Ast* init = stmt->array_decl.initializer;
      if (init && init->kind == AST_IDENT && stmt->array_decl.length > 0 && !shape_is_pointer_array(stmt->array_decl.length) && !shape_is_multi_array(stmt->array_decl.length)) {
        struct SemanticLocal* source = sem_find_local(sem, init->name);
        struct StructDef* layout = source && source->type == TYPE_STRUCT && !source->array_length
          ? sem_find_struct(sem, source->struct_name) : NULL;
        if (struct_is_split_layout(layout)) {
          if (!def || strcmp(def->name, split_record_tag(layout)) != 0)
            return sem_fail(sem, "SoA conversion requires matching nominal record types");
          if (!layout->field_count || split_record_count(layout) != stmt->array_decl.length)
            return sem_fail(sem, "SoA conversion requires matching known lengths");
          if (stmt->persistent_storage || sem->collecting_globals)
            return sem_fail(sem, "SoA conversion requires automatic array storage");
          stmt->array_decl.soa_initializer = TRUE;
        }
      }
      if (stmt->array_decl.initializer && !stmt->array_decl.soa_initializer) {
        b8 valid = shape_is_pointer(stmt->array_decl.length)
          ? sem_check_pointer(sem, stmt->array_decl.initializer,
              stmt->array_decl.type, def ? def->name : NULL, stmt->array_decl.length)
          : sem_check_array_value(sem, stmt->array_decl.initializer,
              stmt->array_decl.type, def ? def->name : NULL, stmt->array_decl.length);
        if (!valid || !sem_storage_initializer(sem, stmt, stmt->array_decl.initializer)) return FALSE;
      }
      for (int i = 0; i < stmt->array_decl.value_count; i++) {
        b8 valid = shape_is_pointer_array(stmt->array_decl.length)
          ? sem_check_pointer(sem, stmt->array_decl.values[i], stmt->array_decl.type, def ? def->name : NULL, ARRAY_RAW_POINTER)
          : def ? sem_check_struct_expr(sem, stmt->array_decl.values[i], def->name)
          : sem_check_expr(sem, stmt->array_decl.values[i], stmt->array_decl.type);
        if (!valid || !sem_storage_initializer(sem, stmt, stmt->array_decl.values[i])) return FALSE;
      }
      sem->active_span = stmt->span;
      if (!sem_add_array(sem, stmt->array_decl.name,
          stmt->array_decl.type, stmt->array_decl.length)) return FALSE;
      if (def) sem_local_at(sem, sem->locals_count - 1)->struct_name = def->name;
      sem_local_at(sem, sem->locals_count - 1)->persistent = stmt->persistent_storage;
      sem_local_at(sem, sem->locals_count - 1)->thread_local_storage = stmt->thread_local_storage;
      return TRUE;
    }

    case AST_INDEX_ASSIGN: {
      struct Ast target = {0};
      target.kind = AST_INDEX;
      target.span = stmt->span;
      target.index.base = stmt->index_assign.base;
      target.index.offset = stmt->index_assign.offset;
      target.index.explicit_deref = stmt->index_assign.explicit_deref;
      enum TypeKind element;
      const char* struct_name;
      i64 length;
      if (sem_const_root(sem, &target)) return sem_fail(sem, "cannot modify constant");
      b8 setter_handled = FALSE;
      if (!sem_resolve_access_impl(sem, &target, &element, &struct_name, &length, FALSE,
          sem->has_index_setter ? stmt : NULL, &setter_handled)) return FALSE;
      if (setter_handled) return TRUE;
      // Persist a lowered custom subscript on the assignment AST, not just
      // the temporary place used for checking it.
      stmt->index_assign.base = target.index.base;
      stmt->index_assign.offset = target.index.offset;
      stmt->index_assign.explicit_deref = target.index.explicit_deref;
      if (stmt->index_assign.op != ASSIGN_SET) {
        if (shape_is_pointer(length))
          return sem_pointer_update(sem, element, length, stmt->index_assign.op, stmt->index_assign.value);
        if (!length && type_is_numeric(element))
          return sem_component_update(sem, element, stmt->index_assign.op, stmt->index_assign.value);
        if (stmt->index_assign.op == ASSIGN_INC || stmt->index_assign.op == ASSIGN_DEC)
          return sem_fail(sem, "postfix update requires a numeric scalar or raw pointer");
        if (!length && element == TYPE_STRUCT)
          return sem_struct_update(sem, struct_name, stmt->index_assign.op, stmt->index_assign.value,
            &target, &stmt->index_assign.custom_update);
        if (!length && type_is_vector(element))
          return sem_vector_update(sem, element, stmt->index_assign.op, stmt->index_assign.value);
        return sem_fail(sem, "compound index assignment requires a numeric scalar, vector, matrix or raw pointer");
      }
      if (length > 0) return sem_check_array_value(sem, stmt->index_assign.value, element, struct_name, length);
      if (shape_is_pointer(length))
        return sem_check_pointer(sem, stmt->index_assign.value, element, struct_name, length);
      return element == TYPE_STRUCT
        ? sem_check_struct_expr(sem, stmt->index_assign.value, struct_name)
        : sem_check_expr(sem, stmt->index_assign.value, element);
    }

    case AST_ASSIGN: {
      if (sem->method_owner && !sem_has_lexical_local(sem, stmt->assign.name) &&
          sem_find_field(sem->method_owner, stmt->assign.name)) {
        struct Ast target = {0};
        target.kind = AST_IDENT;
        target.span = stmt->span;
        target.name = stmt->assign.name;
        sem_lower_implicit_field(sem, &target);
        struct Ast* value = stmt->assign.value;
        enum AssignOp op = stmt->assign.op;
        stmt->kind = AST_FIELD_ASSIGN;
        stmt->field_assign.base = target.field.base;
        stmt->field_assign.field = target.field.field;
        stmt->field_assign.value = value;
        stmt->field_assign.ordinal = 0;
        stmt->field_assign.op = op;
        return sem_check_stmt(sem, stmt);
      }
      struct SemanticLocal* local = sem_find_local(sem, stmt->assign.name);
      if (!local)
        return sem_fail(sem, "unknown identifier: %s", stmt->assign.name);
      if (local->immutable) return sem_fail(sem, "cannot modify constant: %s", local->name);
      stmt->assign.layout = LAYOUT_ASSIGN_NONE;
      if (stmt->assign.op == ASSIGN_SET && stmt->assign.value) {
        struct Ast* rhs = stmt->assign.value;
        struct SemanticLocal* source = rhs->kind == AST_IDENT ? sem_find_local(sem, rhs->name) : NULL;
        struct StructDef* dest_layout = local->type == TYPE_STRUCT && !local->array_length
          ? sem_find_struct(sem, local->struct_name) : NULL;
        struct StructDef* source_layout = source && source->type == TYPE_STRUCT && !source->array_length
          ? sem_find_struct(sem, source->struct_name) : NULL;
        // All split layouts share record transfer; identical nominal layouts
        // continue down the physical-copy path below.
        if (struct_is_split_layout(dest_layout)) {
          if ((source && source->array_length) || rhs->kind == AST_ARRAY_LITERAL) {
            if (!sem_check_array_value(sem, rhs, TYPE_STRUCT, split_record_tag(dest_layout),
                split_record_count(dest_layout))) return FALSE;
            stmt->assign.layout = LAYOUT_ASSIGN_SCATTER;
            return TRUE;
          }
          // Same nominal layout retains ordinary physical-copy semantics,
          // including self-assignment and any explicitly written padding lanes.
          if (struct_is_split_layout(source_layout) && dest_layout != source_layout) {
            if (strcmp(split_record_tag(dest_layout), split_record_tag(source_layout)) != 0)
              return sem_fail(sem, "split conversion requires matching nominal record types");
            if (split_record_count(dest_layout) != split_record_count(source_layout))
              return sem_fail(sem, "split conversion requires matching known lengths");
            stmt->assign.layout = LAYOUT_ASSIGN_SPLIT;
            return TRUE;
          }
        }
        if (struct_is_split_layout(source_layout) && local->array_length > 0 && !shape_is_pointer_array(local->array_length) && !shape_is_multi_array(local->array_length)) {
          if (local->type != TYPE_STRUCT || strcmp(local->struct_name, split_record_tag(source_layout)) != 0)
            return sem_fail(sem, "split conversion requires matching nominal record types");
          if (split_record_count(source_layout) != local->array_length)
            return sem_fail(sem, "split conversion requires matching known lengths");
          stmt->assign.layout = LAYOUT_ASSIGN_GATHER;
          return TRUE;
        }
      }
      if (shape_is_pointer(local->array_length)) {
        if (stmt->assign.op == ASSIGN_SET)
          return sem_check_pointer(sem, stmt->assign.value, local->type, local->struct_name, local->array_length);
        return sem_pointer_update(sem, local->type, local->array_length, stmt->assign.op, stmt->assign.value);
      }
      if (local->array_length) {
        if (stmt->assign.op != ASSIGN_SET)
          return sem_fail(sem, "whole-array assignment requires '='");
        return sem_check_array_value(sem, stmt->assign.value, local->type,
                                     local->struct_name, local->array_length);
      }
      if (local->type == TYPE_STRUCT) {
        if (stmt->assign.op != ASSIGN_SET) {
          struct Ast target = {0};
          target.kind = AST_IDENT; target.span = stmt->span; target.name = stmt->assign.name;
          return sem_struct_update(sem, local->struct_name, stmt->assign.op, stmt->assign.value,
            &target, &stmt->assign.custom_update);
        }
        return sem_check_struct_expr(sem, stmt->assign.value, local->struct_name);
      }
      if (type_is_vector(local->type) && stmt->assign.op != ASSIGN_SET)
        return sem_vector_update(sem, local->type, stmt->assign.op, stmt->assign.value);
      if (assign_is_bitwise(stmt->assign.op)) {
        if (!type_is_integer(local->type)) return sem_fail(sem, "bitwise operators require integers");
        if (assign_is_shift(stmt->assign.op)) {
          enum TypeKind amount;
          if (!sem_infer_expr(sem, stmt->assign.value, &amount)) return FALSE;
          return sem_check_shift_amount(sem, stmt->assign.value, amount, local->type);
        }
      }
      if (stmt->assign.op != ASSIGN_SET && !type_is_numeric(local->type))
        return sem_fail(sem, "update requires integer variable: %s", stmt->assign.name);
      if (stmt->assign.op == ASSIGN_MOD && type_is_float(local->type))
        return sem_fail(sem, "remainder requires integer operands");
      if (type_is_integer(local->type) &&
          (stmt->assign.op == ASSIGN_DIV || stmt->assign.op == ASSIGN_MOD) &&
          stmt->assign.value->kind == AST_INT &&
          stmt->assign.value->integer_magnitude == 0) {
        sem->active_span = stmt->assign.value->span;
        return sem_fail(sem, "division by zero");
      }
      if (stmt->assign.value)
        return sem_check_expr(sem, stmt->assign.value, local->type);
      return TRUE;
    }

    case AST_CALL:
      if (!stmt->call.receiver && !stmt->call.indirect && strcmp(stmt->call.callee, "print") == 0) {
        if (stmt->call.arg_count != 1)
          return sem_fail(sem, "print expects one argument");
        enum TypeKind arg_type;
        if (!sem_infer_expr(sem, stmt->call.args[0], &arg_type))
          return FALSE;
        if (type_is_callback(arg_type)) return sem_fail(sem, "cannot print a callback value");
        if (type_is_vector(arg_type)) return sem_fail(sem, "cannot print a vector value; select a lane");
        return sem_check_expr(sem, stmt->call.args[0], arg_type);
      }
      if (!sem_check_call(sem, stmt)) return FALSE;
      if (stmt->call.signature->function.nodiscard) {
        sem->active_span = stmt->span;
        return sem_fail(sem, "cannot discard result of @nodiscard function: %s",
                        stmt->call.callee);
      }
      return TRUE;

    case AST_DEFER:
      if (sem->collecting_globals) return sem_fail(sem, "defer requires a local scope");
      return sem_check_stmt(sem, stmt->escape_stmt.body);

    case AST_RETURN:
      if (sem->return_type == TYPE_VOID && !sem->return_shape) {
        if (stmt->return_value)
          return sem_fail(sem, "void function cannot return a value");
        return TRUE;
      }
      if (!stmt->return_value)
        return sem_fail(sem, "non-void function must return a value");
      if (sem->return_shape > 0)
        return sem_check_array_value(sem, stmt->return_value, sem->return_type, sem->return_struct_name, sem->return_shape);
      if (sem->return_shape)
        return sem_check_pointer(sem, stmt->return_value, sem->return_type,
                                 sem->return_struct_name, sem->return_shape);
      if (sem->return_type == TYPE_STRUCT)
        return sem_check_struct_expr(sem, stmt->return_value,
                                     sem->return_struct_name);
      return sem_check_expr(sem, stmt->return_value, sem->return_type);

    case AST_BLOCK: {
      int previous_count = sem->locals_count;
      int previous_start = sem->scope_start;
      sem->scope_start = previous_count;
      for (int i = 0; i < stmt->block.count; i++) {
        if (!sem_check_stmt(sem, stmt->block.statements[i])) {
          sem_restore_locals(sem, previous_count);
          sem->scope_start = previous_start;
          return FALSE;
        }
      }
      sem_restore_locals(sem, previous_count);
      sem->scope_start = previous_start;
      return TRUE;
    }

    case AST_COMPTIME_IF:
      if (!sem_select_statement(sem, stmt)) return FALSE;
      return sem_check_stmt(sem, stmt);
    case AST_IF:
      if (!sem_check_expr(sem, stmt->if_stmt.condition, TYPE_BOOL) ||
          !sem_check_scoped(sem, stmt->if_stmt.then_branch))
        return FALSE;
      return !stmt->if_stmt.else_branch ||
             sem_check_scoped(sem, stmt->if_stmt.else_branch);

    case AST_SWITCH: {
      if (!sem_switch_labels(sem, stmt)) return FALSE;
      struct Ast* list = stmt->switch_stmt.cases;
      sem->switch_depth++;
      b8 valid = TRUE;
      for (int i = 0; i < list->block.count && valid; i++)
        valid = sem_check_scoped(sem, list->block.statements[i]->switch_case.body);
      sem->switch_depth--;
      return valid;
    }
    case AST_WHILE:
      if (!sem_check_expr(sem, stmt->while_stmt.condition, TYPE_BOOL))
        return FALSE;
      sem->loop_depth++;
      b8 valid = sem_check_scoped(sem, stmt->while_stmt.body);
      sem->loop_depth--;
      return valid;

    case AST_FOR: {
      if (!sem_lower_array_iteration(sem, stmt)) return FALSE;
      int previous_count = sem->locals_count;
      int previous_start = sem->scope_start;
      sem->scope_start = previous_count;
      b8 valid = TRUE;
      if (stmt->for_stmt.initializer)
        valid = sem_check_stmt(sem, stmt->for_stmt.initializer);
      if (valid && stmt->for_stmt.condition)
        valid = sem_check_expr(sem, stmt->for_stmt.condition, TYPE_BOOL);
      if (valid) {
        sem->loop_depth++;
        valid = sem_check_scoped(sem, stmt->for_stmt.body);
        sem->loop_depth--;
      }
      if (valid && stmt->for_stmt.increment)
        valid = sem_check_stmt(sem, stmt->for_stmt.increment);
      sem_restore_locals(sem, previous_count);
      sem->scope_start = previous_start;
      return valid;
    }

    case AST_LOOP_LABEL: {
      if (sem_find_escape_label(sem, stmt->escape_stmt.name))
        return sem_fail(sem, "Duplicate enclosing loop label: %s", stmt->escape_stmt.name);
      struct SemanticEscapeScope scope = {stmt, sem->escape_scope};
      sem->escape_scope = &scope;
      b8 valid = sem_check_stmt(sem, stmt->escape_stmt.body);
      sem->escape_scope = scope.previous;
      return valid;
    }
    case AST_ESCAPE:
      return sem_find_escape_label(sem, stmt->escape_stmt.name) != NULL ||
        sem_fail(sem, "escape requires an enclosing loop label: %s", stmt->escape_stmt.name);

    case AST_BREAK:
      return sem->loop_depth > 0 || sem->switch_depth > 0 || sem_fail(sem, "break outside loop");

    case AST_CONTINUE:
      return sem->loop_depth > 0 || sem_fail(sem, "continue outside loop");

    default:
      return sem_fail(sem, "stmt kind not supported: %d", stmt->kind);
  }
}

// A break/continue directly within a case can bypass a later return.
// Nested loops and switches own their break targets; be conservative about
// continue in a nested switch as it may escape to an enclosing loop.
internal b8 sem_case_escape(struct Ast* stmt) {
  switch (stmt->kind) {
    case AST_BREAK: case AST_CONTINUE: case AST_ESCAPE: return TRUE;
    case AST_BLOCK:
      for (int i = 0; i < stmt->block.count; i++)
        if (sem_case_escape(stmt->block.statements[i])) return TRUE;
      return FALSE;
    case AST_IF:
      return sem_case_escape(stmt->if_stmt.then_branch) ||
        (stmt->if_stmt.else_branch && sem_case_escape(stmt->if_stmt.else_branch));
    default: return FALSE;
  }
}

// A non-main function must return on all reachable exits. A loop does not
// guarantee a return because its condition might be false immediately.
internal b8 sem_guarantees_return(struct Ast* stmt) {
  switch (stmt->kind) {
    case AST_RETURN:
      return TRUE;

    case AST_BLOCK:
      for (int i = 0; i < stmt->block.count; i++) {
        if (sem_guarantees_return(stmt->block.statements[i]))
          return TRUE;
      }
      return FALSE;

    case AST_SWITCH: {
      struct Ast* list = stmt->switch_stmt.cases;
      b8 has_default = FALSE, next_returns = FALSE;
      // Every arm is a possible entry point; a normal exit can reach a
      // returning successor only through an explicit fallthrough.
      for (int i = list->block.count - 1; i >= 0; i--) {
        struct Ast* arm = list->block.statements[i];
        if (!arm->switch_case.label_count) has_default = TRUE;
        if (sem_case_escape(arm->switch_case.body)) return FALSE;
        next_returns = sem_guarantees_return(arm->switch_case.body) ||
          (arm->switch_case.fallthrough && next_returns);
        if (!next_returns) return FALSE;
      }
      return has_default || stmt->switch_stmt.enum_exhaustive;
    }
    case AST_IF:
      return stmt->if_stmt.else_branch &&
             sem_guarantees_return(stmt->if_stmt.then_branch) &&
             sem_guarantees_return(stmt->if_stmt.else_branch);

    default:
      return FALSE;
  }
}

// Native C signatures are deliberately restricted until aggregate and
// narrow-integer ABI lowering is supported.
internal b8 external_scalar_type(enum TypeKind type) {
  return type == TYPE_I32 || type == TYPE_U32 ||
         type == TYPE_I64 || type == TYPE_U64 || type_is_float(type) || type_is_callback(type);
}

b8 semantic_analyze(struct Ast* program, struct CompilerArena* storage) {
  return semantic_analyze_unit(program, TRUE, storage);
}

internal b8 sem_overload_eligible(struct Ast* fn) {
  // Value-receiver operators share the ordinary overload machinery. Ordinary
  // methods still use a pointer receiver and are not overloadable yet.
  if (fn->function.is_external || (fn->function.method_owner && !sem_custom_operator(fn)) ||
      fn->function.naked || fn->function.cpu_features || fn->function.return_length_expr ||
      fn->function.return_shape || type_is_callback(fn->function.return_type) ||
      strcmp(fn->function.name, "main") == 0) return FALSE;
  for (int i = 0; i < fn->function.parameter_count; i++) {
    struct Parameter* p = &fn->function.parameters[i];
    if (p->array_length || p->length_expr || type_is_callback(p->type)) return FALSE;
  }
  return TRUE;
}

internal b8 sem_same_parameters(struct Semantic* sem, struct Ast* a, struct Ast* b) {
  if (a->function.parameter_count != b->function.parameter_count) return FALSE;
  for (int i = 0; i < a->function.parameter_count; i++) {
    struct Parameter* x = &a->function.parameters[i];
    struct Parameter* y = &b->function.parameters[i];
    if (!sem_signature_type(sem, x->type, x->struct_name, x->struct_tagged, x->array_length,
        y->type, y->struct_name, y->struct_tagged, y->array_length)) return FALSE;
  }
  return TRUE;
}

internal b8 sem_declaration_matches(struct Semantic* sem, struct Ast* a, struct Ast* b) {
  if (a->function.nodiscard != b->function.nodiscard ||
      a->function.is_internal != b->function.is_internal ||
      a->function.parameter_count != b->function.parameter_count ||
      !sem_signature_type(sem, a->function.return_type, a->function.return_struct_name,
        a->function.return_struct_tagged, a->function.return_shape, b->function.return_type,
        b->function.return_struct_name, b->function.return_struct_tagged, b->function.return_shape)) return FALSE;
  for (int i = 0; i < a->function.parameter_count; i++) {
    struct Parameter* x = &a->function.parameters[i];
    struct Parameter* y = &b->function.parameters[i];
    if (!sem_signature_type(sem, x->type, x->struct_name, x->struct_tagged, x->array_length,
      y->type, y->struct_name, y->struct_tagged, y->array_length)) return FALSE;
  }
  return TRUE;
}

b8 semantic_analyze_unit(struct Ast* program, b8 require_main, struct CompilerArena* storage) {
  return semantic_analyze_unit_with_layout(program, require_main, NULL, NULL, storage);
}

internal b8 sem_analyze(struct Ast* program, b8 require_main,
                       SemanticLayoutQuery query, void* context,
                       struct Ast* condition, b8* selected,
                       struct CompilerArena* storage,
                       unsigned base_asm_width, struct SemanticScratch* scratch) {
  struct SemanticFunction small_functions[SEM_NAME_INDEX_THRESHOLD];
  struct SemanticLocal small_globals[SEM_NAME_INDEX_THRESHOLD];
  struct Semantic sem = {0};
  struct SemanticSymbols symbols = {0};
  sem.symbols = &symbols;
  // Count declarations (including prototypes and methods) before registration.
  // Stable records are required because the name index borrows their addresses.
  sem.functions = small_functions;
  sem.root_locals = small_globals;
  sem.ct_scratch = &scratch->comptime;
  sem.frame_scratch = &scratch->frames;
  sem.asm_width = base_asm_width;
  sem.storage = storage;
  sem.layout_query = query;
  sem.layout_context = context;
  b8 found_main = FALSE;
  size_t function_capacity = 0;
  for (struct Ast* fn = program; fn; fn = fn->function.next) {
    if (fn->function.merged_declaration) continue;
    if (function_capacity == INT_MAX) return sem_fail(&sem, "function record count exceeds addressable index range");
    function_capacity++;
  }
  if (function_capacity > SEM_NAME_INDEX_THRESHOLD) {
    if (function_capacity > SIZE_MAX / sizeof(*sem.functions))
      return sem_fail(&sem, "function record storage exceeds addressable range");
    sem.functions = compiler_arena_alloc(storage, function_capacity * sizeof(*sem.functions), FALSE);
    if (!sem.functions) return sem_fail(&sem, "out of memory allocating function records");
  }
  sem.struct_defs = program && program->function.program ? program->function.program->struct_defs : NULL;
  sem.type_aliases = program && program->function.program ? program->function.program->type_aliases : NULL;
  sem.callbacks = program && program->function.program ? program->function.program->callbacks : NULL;
  sem.enums = program && program->function.program ? program->function.program->enums : NULL;
  // Type lists are immutable for this analysis, including a copied conditional
  // prefix. Build each namespace independently only above the small-list cutoff.
  size_t tags = 0, aliases = 0, enums = 0, callbacks = 0;
  for (struct StructDef* def = sem.struct_defs; def; def = def->next) {
    tags++;
    def->method_index = NULL;
    def->layout_state = 0;
    if (def->index_field) sem.has_custom_index = TRUE;
    if (def->alias) aliases++;
  }
  for (struct EnumDef* def = sem.enums; def; def = def->next) enums++;
  for (struct CallbackType* cb = sem.callbacks; cb; cb = cb->next) callbacks++;
  for (struct StructDef* def = sem.struct_defs; def; def = def->next) {
    if ((tags >= SEM_NAME_INDEX_THRESHOLD && !sem_name_insert(storage, &symbols.tags, def->name, def)) ||
        (def->alias && aliases >= SEM_NAME_INDEX_THRESHOLD && !sem_name_insert(storage, &symbols.aliases, def->alias, def)))
      return sem_fail(&sem, "out of memory indexing struct names");
  }
  if (enums >= SEM_NAME_INDEX_THRESHOLD)
    for (struct EnumDef* def = sem.enums; def; def = def->next)
      if (!sem_name_insert(storage, &symbols.enums, def->name, def))
        return sem_fail(&sem, "out of memory indexing enum names");
  if (callbacks >= SEM_NAME_INDEX_THRESHOLD) {
    if (callbacks > SIZE_MAX / sizeof(*symbols.callback_types))
      return sem_fail(&sem, "callback table exceeds addressable range");
    symbols.callback_types = compiler_arena_alloc(storage, callbacks * sizeof(*symbols.callback_types), TRUE);
    if (!symbols.callback_types) return sem_fail(&sem, "out of memory indexing callback types");
    symbols.callback_count = callbacks;
    for (struct CallbackType* cb = sem.callbacks; cb; cb = cb->next) {
      size_t ordinal = (size_t)(cb->type - TYPE_CALLBACK_BASE);
      if (!type_is_callback(cb->type) || ordinal >= callbacks || symbols.callback_types[ordinal])
        return sem_fail(&sem, "invalid callback type ID");
      symbols.callback_types[ordinal] = cb;
      if (!sem_name_insert(storage, &symbols.callbacks, cb->name, cb))
        return sem_fail(&sem, "out of memory indexing callback names");
    }
  }
  for (struct TypeAlias* alias = sem.type_aliases; alias; alias = alias->next) {
    sem.active_span = alias->span;
    if (sem_find_struct_alias(&sem, alias->name) || sem_callback_name(&sem, alias->name) || sem_enum_name(&sem, alias->name))
      return sem_fail(&sem, "duplicate type alias: %s", alias->name);
  }
  for (struct EnumDef* def = sem.enums; def; def = def->next) {
    sem.active_span = def->span;
    if (sem_find_struct(&sem, def->name) || sem_find_struct_alias(&sem, def->name) || sem_callback_name(&sem, def->name))
      return sem_fail(&sem, "duplicate enum type: %s", def->name);
  }
  for (struct CallbackType* cb = sem.callbacks; cb; cb = cb->next) {
    struct Ast* sig = cb->signature;
    sem.active_span = sig->span;
    if (sem_find_struct_alias(&sem, cb->name)) return sem_fail(&sem, "duplicate callback type: %s", cb->name);
    enum TypeKind type = sig->function.return_type;
    if (type == TYPE_STRUCT && !sem_resolve_struct(&sem, sig->function.return_struct_name, sig->function.return_struct_tagged)) return FALSE;
    if (!sig->function.return_shape && type != TYPE_VOID && !external_scalar_type(type))
      return sem_fail(&sem, "unsupported callback return type: %s", type_name(type));
    if (!sig->function.return_shape && type == TYPE_VOID && sig->function.nodiscard)
      return sem_fail(&sem, "@nodiscard requires a non-void return type");
    for (int i = 0; i < sig->function.parameter_count; i++) {
      struct Parameter* param = &sig->function.parameters[i];
      sem.active_span = param->span;
      if (param->type == TYPE_STRUCT && !sem_resolve_struct(&sem, param->struct_name, param->struct_tagged)) return FALSE;
      if (!param->array_length && param->type != TYPE_STR && !external_scalar_type(param->type))
        return sem_fail(&sem, "unsupported callback parameter type: %s", type_name(param->type));
    }
  }
  for (struct StructDef* def = sem.struct_defs; def; def = def->next) {
    sem.active_span = def->span;
    if (sem_find_struct(&sem, def->name) != def)
      return sem_fail(&sem, "duplicate struct: %s", def->name);
    if (def->alias && sem_find_struct_alias(&sem, def->alias) != def)
      return sem_fail(&sem, "duplicate struct alias: %s", def->alias);
    if (def->alias && strcmp(def->alias, "print") == 0)
      return sem_fail(&sem, "reserved struct alias: print");
    if (strcmp(def->name, "print") == 0)
      return sem_fail(&sem, "reserved struct name: print");
  }

  for (struct StructDef* def = sem.struct_defs; def; def = def->next)
    if (!sem_check_struct_layout(&sem, def)) return FALSE;

  for (struct StructDef* def = sem.struct_defs; def; def = def->next) {
    // Generated physical block counts are ordinary one-dimensional extents.
    // An enormous count must not be mistaken for an encoded array shape.
    if ((struct_is_native_aosoa(def) || struct_is_component_aosoa(def)) &&
        (shape_is_multi_array(def->fields[0].array_length) || shape_is_pointer_array(def->fields[0].array_length))) {
      sem.active_span = def->span;
      return sem_fail(&sem, "struct object size exceeds native addressable range");
    }
    if (!def->is_union) {
      u64 align;
      sem.active_span = def->span;
      if (sem_element_size(&sem, TYPE_STRUCT, def->name, &align) >= (u64)PTRDIFF_MAX)
        return sem_fail(&sem, "struct object size exceeds native addressable range");
    }
    if (def->is_union) {
      struct StructField* first = &def->fields[0];
      sem.active_span = first->span;
      if (first->array_length || ((first->type == TYPE_STRUCT || type_is_vector(first->type)) && !first->is_pointer))
        return sem_fail(&sem, "union first member must be a scalar or pointer");
      u64 align;
      if (sem_element_size(&sem, TYPE_STRUCT, def->name, &align) >= (u64)PTRDIFF_MAX)
        return sem_fail(&sem, "union object size exceeds native addressable range");
    }
    for (int i = 0; i < def->constant_count; i++) {
      struct StructConstant* constant = &def->constants[i];
      sem.active_span = constant->span;
      if (sem_find_field(def, constant->name) || sem_find_constant(def, constant->name) != constant)
        return sem_fail(&sem, "duplicate struct member: %s", constant->name);
      if (!sem_check_struct_expr(&sem, constant->value, def->name)) return FALSE;
    }
  }

  // Pass 1: register every signature so forward calls and recursion work.
  for (struct Ast* fn = program; fn; fn = fn->function.next) {
    sem.active_span = fn->span;
    if (fn->function.merged_declaration) continue;
    if (fn->kind != AST_FUNCTION ||
        (fn->function.body && fn->function.body->kind != AST_BLOCK))
      return sem_fail(&sem, "expected function declaration");
    if (atomic_op(fn->function.name)) return sem_fail(&sem, "reserved atomic intrinsic name: %s", fn->function.name);
    if (strncmp(fn->function.name, "rt_", 3) == 0)
      return sem_fail(&sem, "reserved runtime function name: %s", fn->function.name);
    if (!fn->function.is_internal && fn->function.body && real_math_native_symbol(fn->function.name))
      return sem_fail(&sem, "reserved native math symbol: %s (use internal for a custom function)", fn->function.name);
    if (strcmp(fn->function.name, "print") == 0 ||
        sem_type_alias(&sem, fn->function.name) || sem_find_struct(&sem, fn->function.name) ||
        sem_find_struct_alias(&sem, fn->function.name) || sem_callback_name(&sem, fn->function.name) || sem_enum_name(&sem, fn->function.name))
      return sem_fail(&sem, "duplicate function: %s", fn->function.name);

    if (fn->function.method_owner) {
      if (sem_custom_operator(fn)) {
        sem.has_custom_operators = TRUE;
        if (fn->function.symmetric) sem.has_symmetric_operators = TRUE;
        if (strcmp(fn->function.method_name, "$operator_index") == 0) sem.has_custom_index = TRUE;
        if (strcmp(fn->function.method_name, "$operator_index_set") == 0) sem.has_index_setter = TRUE;
      }
      struct StructDef* owner = sem_find_struct(&sem, fn->function.method_owner);
      if (owner && owner->index_field && (!strcmp(fn->function.method_name, "$operator_index") ||
          !strcmp(fn->function.method_name, "$operator_index_set")))
        return sem_fail(&sem, "@index field cannot coexist with a custom indexing operator");
      if (sem_find_field(owner, fn->function.method_name) ||
          sem_find_constant(owner, fn->function.method_name))
        return sem_fail(&sem, "duplicate struct member: %s", fn->function.method_name);
    }
    if (strcmp(fn->function.name, "main") == 0) {
      if (fn->function.is_external)
        return sem_fail(&sem, "main cannot be external");
      if (fn->function.is_internal)
        return sem_fail(&sem, "main cannot be internal");
      if (!fn->function.body) return sem_fail(&sem, "main requires a definition");
      found_main = TRUE;
      if (fn->function.return_type != TYPE_I64 || fn->function.return_shape || fn->function.parameter_count != 0)
        return sem_fail(&sem, "main must be i64 main()");
    }

    if (fn->function.return_type == TYPE_STRUCT &&
        !sem_resolve_struct(&sem, fn->function.return_struct_name,
                            fn->function.return_struct_tagged))
      return FALSE;
    if (shape_is_array_pointer(fn->function.return_shape)) {
      struct StructDef* def = fn->function.return_type == TYPE_STRUCT ? sem_resolve_struct(&sem, fn->function.return_struct_name, fn->function.return_struct_tagged) : NULL;
      if (!sem_check_array_size(&sem, fn->function.return_type, def ? def->name : NULL, fn->function.return_shape)) return FALSE;
    }
    if (fn->function.return_shape > 0) {
      if (fn->function.return_type == TYPE_VOID) return sem_fail(&sem, "void cannot be an array element");
      if (fn->function.is_external) return sem_fail(&sem, "external functions cannot return fixed arrays");
      struct StructDef* def = fn->function.return_type == TYPE_STRUCT ? sem_resolve_struct(&sem, fn->function.return_struct_name, fn->function.return_struct_tagged) : NULL;
      if (!sem_check_array_size(&sem, fn->function.return_type, def ? def->name : NULL, fn->function.return_shape)) return FALSE;
    }
    if (fn->function.nodiscard && fn->function.return_type == TYPE_VOID &&
        !fn->function.return_shape)
      return sem_fail(&sem, "@nodiscard requires a non-void return type");
    if (fn->function.is_external && !fn->function.return_shape &&
        fn->function.return_type != TYPE_VOID &&
        !external_scalar_type(fn->function.return_type))
      return sem_fail(&sem, "unsupported external return type: %s", type_name(fn->function.return_type));
    for (int i = 0; i < fn->function.parameter_count; i++) {
      struct Parameter* param = &fn->function.parameters[i];
      sem.active_span = param->span;
      if (fn->function.is_external && !param->array_length &&
          param->type != TYPE_STR && !external_scalar_type(param->type))
        return sem_fail(&sem, "unsupported external parameter type: %s", type_name(param->type));
      struct StructDef* def = param->type == TYPE_STRUCT
        ? sem_resolve_struct(&sem, param->struct_name, param->struct_tagged) : NULL;
      if (param->type == TYPE_STRUCT && !def) return FALSE;
      if (!sem_check_array_size(&sem, param->type, def ? def->name : NULL,
                                param->array_length)) return FALSE;
    }
    struct SemanticFunction* group = sem_find_function(&sem, fn->function.name);
    struct SemanticFunction* previous = group;
    if (group && sem_overload_eligible(group->declaration) && sem_overload_eligible(fn)) {
      // Preserve prototype merging for identical parameter types only.
      while (previous && !sem_same_parameters(&sem, previous->declaration, fn))
        previous = previous->overload_next;
    } else if (group && group->overload_next) {
      return sem_fail(&sem, "incompatible function declaration in overload set: %s", fn->function.name);
    }
    if (previous) {
      struct Ast* old = previous->declaration;
      if (old->function.is_external || fn->function.is_external ||
          (old->function.body && fn->function.body))
        return sem_fail(&sem, "duplicate function: %s", fn->function.name);
      if (fn->function.body) {
        old->function.merged_declaration = TRUE;
        previous->declaration = fn;
      } else fn->function.merged_declaration = TRUE;
    } else {
      struct SemanticFunction* entry = &sem.functions[sem.function_count++];
      *entry = (struct SemanticFunction){fn->function.name, fn, NULL};
      if (group) {
        entry->overload_next = group->overload_next;
        group->overload_next = entry;
      }
      if (symbols.functions.capacity) {
        if (!sem_name_insert(storage, &symbols.functions, fn->function.name, &sem.functions[sem.function_count - 1]))
          return sem_fail(&sem, "out of memory indexing function names");
      } else if (sem.function_count == SEM_NAME_INDEX_THRESHOLD) {
        for (int i = 0; i < sem.function_count; i++)
          if (!sem_name_insert(storage, &symbols.functions, sem.functions[i].name, &sem.functions[i]))
            return sem_fail(&sem, "out of memory indexing function names");
      }
    }
  }
  if (require_main && !found_main) {
    sem.active_span = program ? program->span : (struct SourceSpan){1, 1, 1};
    return sem_fail(&sem, "missing main function");
  }

  // A first-stage overload set is local to its compilation unit. Give each
  // canonical definition a private native symbol before checking any calls.
  for (int i = 0; i < sem.function_count; i++) {
    struct SemanticFunction* f = &sem.functions[i];
    if (!f->overload_next || sem_find_function(&sem, f->name) != f) continue;
    unsigned ordinal = 0;
    for (struct SemanticFunction* member = f; member; member = member->overload_next) {
      struct Ast* fn = member->declaration;
      if (!fn->function.body || !sem_overload_eligible(fn)) {
        sem.active_span = fn->span;
        return sem_fail(&sem, "incompatible function declaration: %s (overloads require local definitions)", f->name);
      }
      size_t length = strlen(f->name) + 48;
      char* symbol = sem_alloc(&sem, length);
      if (!symbol) return sem_fail(&sem, "out of memory naming overload");
      snprintf(symbol, length, "$overload$%s$%u", f->name, ordinal++);
      fn->function_link_name = symbol;
    }
  }

  // Index canonical method declarations only after prototype merging. The
  // index borrows compilation ASTs, never stack-local SemanticFunction records.
  if (sem.function_count >= SEM_NAME_INDEX_THRESHOLD) {
    for (int i = 0; i < sem.function_count; i++) {
      struct Ast* method = sem.functions[i].declaration;
      if (!method->function.method_owner) continue;
      struct StructDef* owner = sem_find_struct(&sem, method->function.method_owner);
      if (!owner->method_index) {
        owner->method_index = compiler_arena_alloc(storage, sizeof(*owner->method_index), TRUE);
        if (!owner->method_index) return sem_fail(&sem, "out of memory indexing methods");
      }
      if (!sem_name_insert(storage, owner->method_index, method->function.method_name, method))
        return sem_fail(&sem, "out of memory indexing methods");
    }
  }

  // A writable pointer getter would allow bypassing setter policy through
  // nested writes and address taking. Require a value getter or no getter.
  if (sem.has_index_setter) for (int i = 0; i < sem.function_count; i++) {
    struct Ast* fn = sem.functions[i].declaration;
    if (!sem_custom_operator(fn) || strcmp(fn->function.method_name, "$operator_index_set")) continue;
    struct Ast* getter = sem_operator_member(&sem, fn->function.method_owner, "$operator_index");
    if (getter && getter->function.return_shape) {
      sem.active_span = fn->span;
      return sem_fail(&sem, "custom indexing setter cannot coexist with a pointer-returning index operator");
    }
  }

  // File-scope storage is visible in every function; initializers are constant.
  size_t global_capacity = 0;
  for (struct Ast* decl = program->function.program->globals; decl; decl = decl->storage_next) {
    if (global_capacity == INT_MAX) return sem_fail(&sem, "binding count exceeds addressable index range");
    global_capacity++;
  }
  if (global_capacity > SEM_NAME_INDEX_THRESHOLD) {
    if (global_capacity > SIZE_MAX / sizeof(*sem.root_locals))
      return sem_fail(&sem, "global binding storage exceeds addressable range");
    sem.root_locals = compiler_arena_alloc(storage, global_capacity * sizeof(*sem.root_locals), FALSE);
    if (!sem.root_locals) return sem_fail(&sem, "out of memory allocating global bindings");
  }
  sem.collecting_globals = TRUE;
  for (struct Ast* decl = program->function.program->globals; decl; decl = decl->storage_next) {
    const char* name = (decl->kind == AST_VAR_DECL || decl->kind == AST_CONST_DECL) ? decl->var_decl.name :
      decl->kind == AST_ARRAY_DECL ? decl->array_decl.name : decl->struct_var.name;
    sem.active_span = decl->span;
    if (strcmp(name, "print") == 0 || sem_find_function(&sem, name) ||
        sem_type_alias(&sem, name) || sem_find_struct_alias(&sem, name) || sem_callback_name(&sem, name) || sem_enum_name(&sem, name))
      return sem_fail(&sem, "duplicate file-scope name: %s", name);
    if (!sem_check_stmt(&sem, decl)) return FALSE;
    sem_local_at(&sem, sem.locals_count - 1)->file_scope = TRUE;
    sem.global_count = sem.locals_count;
    if (symbols.globals.capacity) {
      struct SemanticLocal* local = &sem.root_locals[sem.global_count - 1];
      if (!sem_name_insert(storage, &symbols.globals, local->name, local))
        return sem_fail(&sem, "out of memory indexing file-scope names");
    } else if (sem.global_count == SEM_NAME_INDEX_THRESHOLD) {
      for (int i = 0; i < sem.global_count; i++)
        if (!sem_name_insert(storage, &symbols.globals, sem.root_locals[i].name, &sem.root_locals[i]))
          return sem_fail(&sem, "out of memory indexing file-scope names");
    }
  }

  sem.collecting_globals = FALSE;
  if (condition) return sem_select_condition(&sem, condition, selected);

  // Resolve every signature against file-scope constants, then compare all
  // prototypes with the canonical declaration. Calls from earlier initializers
  // may already have resolved individual signatures on demand.
  for (struct Ast* fn = program; fn; fn = fn->function.next) {
    if (!fn->function.name) continue;
    if (!sem_resolve_signature(&sem, fn)) return FALSE;
    if (fn->function.naked) {
      sem.active_span = fn->span;
      if (target_native_arch() == NATIVE_ARCH_OTHER)
        return sem_fail(&sem, "@naked requires native x86-64 or ARM64");
      if (!(fn->function.return_type == TYPE_VOID && !fn->function.return_shape) &&
          !sem_naked_abi_type(fn->function.return_type, fn->function.return_shape))
        return sem_fail(&sem, "@naked requires 32- or 64-bit scalar or raw pointer ABI types");
      for (int i = 0; i < fn->function.parameter_count; i++) {
        struct Parameter* param = &fn->function.parameters[i];
        if (!sem_naked_abi_type(param->type, param->array_length)) {
          sem.active_span = param->span;
          return sem_fail(&sem, "@naked requires 32- or 64-bit scalar or raw pointer ABI types");
        }
      }
    }
    if (fn->function.cpu_features && !sem_cpu_boundary_safe(fn)) {
      sem.active_span = fn->span;
      return sem_fail(&sem, "@cpu functions require scalar or pointer call boundaries");
    }
    struct SemanticFunction* canonical = sem_find_function(&sem, fn->function.name);
    if (canonical && canonical->overload_next) {
      while (canonical && !sem_same_parameters(&sem, canonical->declaration, fn))
        canonical = canonical->overload_next;
      if (!canonical) return sem_fail(&sem, "incompatible function declaration: %s", fn->function.name);
    }
    if (canonical && canonical->declaration != fn &&
        !sem_resolve_signature(&sem, canonical->declaration)) return FALSE;
    if (canonical && canonical->declaration != fn &&
        !sem_declaration_matches(&sem, canonical->declaration, fn)) {
      sem.active_span = fn->span;
      return sem_fail(&sem, "incompatible function declaration: %s", fn->function.name);
    }
  }

  // Pass 2: check all function bodies before LLVM module creation.
  for (int f = 0; f < sem.function_count; f++) {
    struct Ast* fn = sem.functions[f].declaration;
    if (!fn->function.body) continue;
    // The parser has checked the assembly-only body; no Ultima locals,
    // expression evaluation or implicit return are permitted here.
    if (fn->function.naked) continue;
    sem.specialized_body = fn->function.cpu_features != NULL;
    sem.asm_width = target_asm_width(base_asm_width, fn->function.cpu_features);
    sem.method_owner = fn->function.method_owner ? sem_find_struct(&sem, fn->function.method_owner) : NULL;
    sem_restore_locals(&sem, sem.global_count);
    sem.scope_start = sem.global_count;
    sem.escape_scope = NULL;
    sem.ct_escape_target = NULL;
    sem.loop_depth = 0;
    sem.switch_depth = 0;
    sem.return_type = fn->function.return_type;
    sem.return_shape = fn->function.return_shape;
    sem.return_struct_name = NULL;
    if (sem.return_type == TYPE_STRUCT) {
      struct StructDef* def = sem_resolve_struct(&sem,
        fn->function.return_struct_name, fn->function.return_struct_tagged);
      if (!def) return FALSE;
      sem.return_struct_name = def->name;
    }
    sem.active_span = fn->span;

    // Parameters and declarations in the outermost body share one scope.
    for (int i = 0; i < fn->function.parameter_count; i++) {
      struct Parameter* param = &fn->function.parameters[i];
      sem.active_span = param->span;
      if (!sem_add_array(&sem, param->name, param->type, param->array_length))
        return FALSE;
      sem_local_at(&sem, sem.locals_count - 1)->borrowed = param->array_length != 0;
      if (param->type == TYPE_STRUCT) {
        struct StructDef* def = sem_resolve_struct(&sem,
          param->struct_name, param->struct_tagged);
        if (!def) return FALSE;
        sem_local_at(&sem, sem.locals_count - 1)->struct_name = def->name;
      }
    }

    struct Ast* body = fn->function.body;
    for (int i = 0; i < body->block.count; i++) {
      if (!sem_check_stmt(&sem, body->block.statements[i]))
        return FALSE;
    }

    if ((fn->function.return_type != TYPE_VOID || fn->function.return_shape) &&
        strcmp(fn->function.name, "main") != 0 && !sem_guarantees_return(body)) {
      sem.active_span = fn->span;
      return sem_fail(&sem, "missing return in function: %s", fn->function.name);
    }
  }

  return TRUE;
}


b8 semantic_analyze_unit_with_layout(struct Ast* program, b8 require_main,
                                    SemanticLayoutQuery query, void* context,
                                    struct CompilerArena* storage) {
  return semantic_analyze_unit_with_target(program, require_main, query, context, 128, storage);
}

b8 semantic_analyze_unit_with_target(struct Ast* program, b8 require_main,
                                    SemanticLayoutQuery query, void* context,
                                    unsigned asm_width, struct CompilerArena* storage) {
  struct SemanticScratch scratch = {0};
  b8 valid = semantic_analyze_unit_with_scratch(program, require_main, query, context, asm_width, &scratch, storage);
  semantic_scratch_dispose(&scratch);
  return valid;
}

b8 semantic_analyze_unit_with_scratch(struct Ast* program, b8 require_main,
                                    SemanticLayoutQuery query, void* context,
                                    unsigned asm_width, struct SemanticScratch* scratch,
                                    struct CompilerArena* storage) {
  return sem_analyze(program, require_main, query, context, NULL, NULL, storage, asm_width, scratch);
}

// Conditional selection must not lower the real program's still-unresolved AST.
// Copy the parsed prefix, including all mutable child arrays and function bodies.
internal void* prefix_copy(struct CompilerArena* allocations, const void* source, size_t size) {
  void* data = compiler_arena_alloc(allocations, size, FALSE);
  if (!data) { fprintf(stderr, "out of memory copying conditional prefix\n"); exit(1); }
  if (source) memcpy(data, source, size); else memset(data, 0, size);
  return data;
}

internal struct Ast* prefix_ast(struct CompilerArena* allocations, struct Ast* src);
internal struct Ast** prefix_values(struct CompilerArena* allocations, struct Ast** src, int count, int capacity) {
  if (!src) return NULL;
  struct Ast** dst = prefix_copy(allocations, NULL, sizeof(*dst) * (size_t)capacity);
  for (int i = 0; i < count; i++) dst[i] = prefix_ast(allocations, src[i]);
  return dst;
}

internal struct Ast* prefix_ast(struct CompilerArena* allocations, struct Ast* src) {
  if (!src) return NULL;
  struct Ast* dst = prefix_copy(allocations, src, sizeof(*dst));
#define CHILD(field) dst->field = prefix_ast(allocations, src->field)
#define VALUES(field, count, capacity) dst->field = prefix_values(allocations, src->field, src->count, capacity)
  switch (src->kind) {
    case AST_INDEX: CHILD(index.base); CHILD(index.offset); break;
    case AST_UNARY: CHILD(unary.operand); break;
    case AST_BINARY: CHILD(binary.left); CHILD(binary.right); break;
    case AST_COMPTIME: CHILD(comptime.operand); break;
    case AST_LAYOUT_SIZE: case AST_LAYOUT_ALIGNMENT:
    case AST_TYPE_INFO:
    case AST_SIZE: case AST_ALIGNMENT: case AST_OFFSET: case AST_CAST:
      CHILD(type_expr.operand); CHILD(type_expr.length_expr); break;
    case AST_FIELD: CHILD(field.base); break;
    case AST_FIELD_ASSIGN: CHILD(field_assign.base); CHILD(field_assign.value); break;
    case AST_INDEX_ASSIGN: CHILD(index_assign.base); CHILD(index_assign.offset); CHILD(index_assign.value); break;
    case AST_ASSIGN: CHILD(assign.value); break;
    case AST_VAR_DECL: case AST_CONST_DECL:
      CHILD(var_decl.value); CHILD(var_decl.length_expr); CHILD(alignment_expr); break;
    case AST_ARRAY_DECL:
      CHILD(array_decl.initializer); CHILD(array_decl.length_expr); CHILD(alignment_expr);
      VALUES(array_decl.values, array_decl.value_count, src->array_decl.value_count); break;
    case AST_STRUCT_VAR_DECL:
      CHILD(struct_var.value); CHILD(alignment_expr);
      VALUES(struct_var.values, struct_var.value_count, src->struct_var.value_count); break;
    case AST_STRUCT_LITERAL: case AST_ARRAY_LITERAL:
      VALUES(struct_literal.values, struct_literal.count, src->struct_literal.count); break;
    case AST_CALL:
      CHILD(call.receiver); CHILD(call.indirect);
      if (src->call.assembly) dst->call.assembly = prefix_copy(allocations, src->call.assembly, sizeof(struct AstAssembly));
      VALUES(call.args, call.arg_count, src->call.arg_count); break;
    case AST_RETURN: CHILD(return_value); break;
    case AST_IF: case AST_COMPTIME_IF:
      CHILD(if_stmt.condition); CHILD(if_stmt.then_branch); CHILD(if_stmt.else_branch); break;
    case AST_SWITCH: case AST_SWITCH_EXPR: CHILD(switch_stmt.selector); CHILD(switch_stmt.cases); break;
    case AST_SWITCH_CASE:
      if (src->switch_case.label_count) {
        dst->switch_case.labels = prefix_copy(allocations, src->switch_case.labels,
          sizeof(struct AstSwitchLabel) * (size_t)src->switch_case.label_count);
        for (int i = 0; i < src->switch_case.label_count; i++) {
          dst->switch_case.labels[i].expression = prefix_ast(allocations, src->switch_case.labels[i].expression);
          dst->switch_case.labels[i].upper = prefix_ast(allocations, src->switch_case.labels[i].upper);
        }
      }
      CHILD(switch_case.body); break;
    case AST_LOOP_LABEL: case AST_DEFER: CHILD(escape_stmt.body); break;
    case AST_WHILE: CHILD(while_stmt.condition); CHILD(while_stmt.body); break;
    case AST_FOR: CHILD(for_stmt.initializer); CHILD(for_stmt.condition); CHILD(for_stmt.increment); CHILD(for_stmt.body); CHILD(for_stmt.iteration_source); break;
    case AST_BLOCK: VALUES(block.statements, block.count, src->block.count); break;
    case AST_FUNCTION:
      CHILD(function.body); CHILD(function.return_length_expr);
      if (src->function.program) dst->function.program = prefix_copy(allocations, src->function.program, sizeof(struct AstProgram));
      if (src->function.parameter_count) {
        dst->function.parameters = prefix_copy(allocations, src->function.parameters,
          sizeof(struct Parameter) * (size_t)src->function.parameter_count);
        for (int i = 0; i < src->function.parameter_count; i++)
          dst->function.parameters[i].length_expr = prefix_ast(allocations, src->function.parameters[i].length_expr);
      }
      dst->function.next = NULL; break;
    default: break;
  }
#undef CHILD
#undef VALUES
  return dst;
}

b8 semantic_select_file_condition(struct Ast* prefix, struct Ast* condition,
                                  SemanticLayoutQuery query, void* context, b8* selected) {
  struct SemanticScratch scratch = {0};
  b8 valid = semantic_select_file_condition_with_scratch(prefix, condition, query, context, selected, &scratch);
  semantic_scratch_dispose(&scratch);
  return valid;
}

b8 semantic_select_file_condition_with_scratch(struct Ast* prefix, struct Ast* condition,
                                  SemanticLayoutQuery query, void* context, b8* selected,
                                  struct SemanticScratch* scratch) {
  struct CompilerArena* allocations = &scratch->prefix;
  struct CompilerArenaMark mark = compiler_arena_mark(allocations);
  struct Ast* root = prefix_ast(allocations, prefix);
  struct Ast** next = &root->function.next;
  for (struct Ast* fn = prefix->function.next; fn; fn = fn->function.next) {
    *next = prefix_ast(allocations, fn); next = &(*next)->function.next;
  }
  *next = NULL;
  next = &root->function.program->globals;
  for (struct Ast* decl = prefix->function.program->globals; decl; decl = decl->storage_next) {
    *next = prefix_ast(allocations, decl); next = &(*next)->storage_next;
  }
  *next = NULL;
  struct StructDef** def_next = &root->function.program->struct_defs;
  for (struct StructDef* def = prefix->function.program->struct_defs; def; def = def->next) {
    struct StructDef* copy = prefix_copy(allocations, def, sizeof(*copy));
    copy->method_index = NULL;
    copy->fields = prefix_copy(allocations, def->fields, sizeof(*def->fields) * (size_t)def->field_count);
    copy->constants = prefix_copy(allocations, def->constants, sizeof(*def->constants) * (size_t)def->constant_count);
    for (int i = 0; i < def->constant_count; i++) copy->constants[i].value = prefix_ast(allocations, def->constants[i].value);
    *def_next = copy; def_next = &copy->next;
  }
  *def_next = NULL;
  struct CallbackType** cb_next = &root->function.program->callbacks;
  for (struct CallbackType* cb = prefix->function.program->callbacks; cb; cb = cb->next) {
    struct CallbackType* copy = prefix_copy(allocations, cb, sizeof(*copy));
    copy->signature = prefix_ast(allocations, cb->signature);
    *cb_next = copy; cb_next = &copy->next;
  }
  *cb_next = NULL;
  b8 valid = sem_analyze(root, FALSE, query, context, prefix_ast(allocations, condition), selected, allocations, 128, scratch);
  compiler_arena_rewind(allocations, mark);
  return valid;
}
