#include "semantic_internal.h"
#include "compiler_member_index.h"
#include <limits.h>

internal struct SemanticNameEntry* sem_name_slot(struct SemanticNameIndex* index,
                                                   const char* name, u64 hash) {
  size_t i = (size_t)hash & (index->capacity - 1);
  for (;;) {
    struct SemanticNameEntry* e = &index->entries[i];
    if (!e->name || (e->hash == hash && compiler_name_equal(e->name, name))) return e;
    i = (i + 1) & (index->capacity - 1);
  }
}

void* sem_name_get(struct SemanticNameIndex* index, const char* name) {
  return sem_name_slot(index, name, compiler_hash_name(name))->value;
}

// Keep the first declaration for duplicate type names, just as the original
// list search did. Function prototype merging updates the canonical record
// in place, so its index entry never needs replacing.
b8 sem_name_insert(struct CompilerArena* storage, struct SemanticNameIndex* index,
                            const char* name, void* value) {
  u64 hash = compiler_hash_name(name);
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

void sem_init_child(struct Semantic* child, const struct Semantic* parent) {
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
  size_t slot = (size_t)compiler_hash_name(name) & mask;
  for (;;) {
    u32 entry = sem->local_index->slots[slot];
    if (!entry || compiler_name_equal(sem_local_at(sem, (int)entry - 1)->name, name)) return slot;
    slot = (slot + 1) & mask;
  }
}

internal int sem_lexical_index(struct Semantic* sem, const char* name) {
  if (sem->local_index && sem->locals_count - sem->global_count >= SEM_NAME_INDEX_THRESHOLD)
    return (int)sem->local_index->slots[sem_local_slot(sem, name)] - 1;
  for (int i = sem->locals_count - 1; i >= sem->global_count; i--)
    if (compiler_name_equal(sem_local_at(sem, i)->name, name)) return i;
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
void sem_restore_locals(struct Semantic* sem, int count) {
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
      size_t home = (size_t)compiler_hash_name(sem_local_at(sem, (int)entry - 1)->name) & mask;
      if (((hole - home) & mask) < ((scan - home) & mask)) {
        sem->local_index->slots[hole] = entry;
        sem->local_index->slots[scan] = 0;
        hole = scan;
      }
    }
  }
}

internal struct SemanticLocal* sem_find_local_uncached(struct Semantic* sem,
                                                       const char* name) {
  int index = sem_lexical_index(sem, name);
  if (index >= 0) return sem_local_at(sem, index);
  // Child frames share only the visible file-scope prefix, never caller locals.
  if (sem->symbols->globals.capacity) return sem_name_get(&sem->symbols->globals, name);
  for (int i = sem->global_count - 1; i >= 0; i--)
    if (compiler_name_equal(sem->root_locals[i].name, name)) return &sem->root_locals[i];
  return NULL;
}

struct SemanticLocal* sem_find_local(struct Semantic* sem,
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

struct SemanticFunction* sem_find_function(struct Semantic* sem,
                                                    const char* name) {
  if (sem->symbols->functions.capacity) return sem_name_get(&sem->symbols->functions, name);
  for (int i = 0; i < sem->function_count; i++) {
    if (compiler_name_equal(sem->functions[i].name, name))
      return &sem->functions[i];
  }
  return NULL;
}

struct EnumDef* sem_enum_name(struct Semantic* sem, const char* name) {
  if (sem->symbols->enums.capacity) return sem_name_get(&sem->symbols->enums, name);
  for (struct EnumDef* def = sem->enums; def; def = def->next)
    if (compiler_name_equal(def->name, name)) return def;
  return NULL;
}

b8 sem_add_local(struct Semantic* sem, const char* name,
                          enum TypeKind type) {
  if (atomic_op(name)) return sem_fail(sem, "reserved atomic intrinsic name: %s", name);
  if (sem_enum_name(sem, name)) return sem_fail(sem, "variable name conflicts with enum type: %s", name);
  if (sem->symbols->has_scalar_enum_aliases) {
    if (sem->symbols->type_aliases.capacity && !sem->symbols->duplicate_type_aliases) {
      struct TypeAlias* alias = sem_type_alias(sem, name);
      if (alias && !alias->shape && type_is_enum(alias->type))
        return sem_fail(sem, "variable name conflicts with enum type alias: %s", name);
    } else {
      for (struct TypeAlias* alias = sem->type_aliases; alias; alias = alias->next) {
        if (!alias->shape && type_is_enum(alias->type) && compiler_name_equal(alias->name, name))
          return sem_fail(sem, "variable name conflicts with enum type alias: %s", name);
      }
    }
  }
  if (sem->scope_start < sem->global_count && sem->symbols->globals.capacity) {
    struct SemanticLocal* existing = sem_name_get(&sem->symbols->globals, name);
    if (existing && existing - sem->root_locals >= sem->scope_start)
      return sem_fail(sem, "duplicate variable: %s", name);
  }
  if (!sem->symbols->globals.capacity) {
    for (int i = sem->scope_start; i < sem->global_count; i++)
      if (compiler_name_equal(sem->root_locals[i].name, name))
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

b8 sem_add_array(struct Semantic* sem, const char* name,
                          enum TypeKind type, i64 length) {
  if (!sem_add_local(sem, name, type)) return FALSE;
  sem_local_at(sem, sem->locals_count - 1)->array_length = length;
  return TRUE;
}

struct TypeAlias* sem_type_alias(struct Semantic* sem, const char* name) {
  if (sem->symbols->type_aliases.capacity)
    return sem_name_get(&sem->symbols->type_aliases, name);
  for (struct TypeAlias* alias = sem->type_aliases; alias; alias = alias->next)
    if (compiler_name_equal(alias->name, name)) return alias;
  return NULL;
}

struct StructDef* sem_find_struct(struct Semantic* sem, const char* name) {
  if (sem->symbols->tags.capacity) return sem_name_get(&sem->symbols->tags, name);
  for (struct StructDef* def = sem->struct_defs; def; def = def->next)
    if (compiler_name_equal(def->name, name)) return def;
  return NULL;
}

struct StructDef* sem_find_struct_alias(struct Semantic* sem, const char* name) {
  if (sem->symbols->aliases.capacity) return sem_name_get(&sem->symbols->aliases, name);
  for (struct StructDef* def = sem->struct_defs; def; def = def->next)
    if (def->alias && compiler_name_equal(def->alias, name)) return def;
  return NULL;
}

struct StructDef* sem_resolve_struct(struct Semantic* sem,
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

struct StructField* sem_find_field(struct StructDef* def, const char* name) {
  int i = compiler_member_find(def->field_index, def->fields, sizeof(*def->fields),
    (unsigned)def->field_count, name);
  return i < 0 ? NULL : &def->fields[i];
}

b8 sem_has_lexical_local(struct Semantic* sem, const char* name) {
  return sem_lexical_index(sem, name) >= 0;
}

struct StructConstant* sem_find_constant(struct StructDef* def, const char* name) {
  int i = compiler_member_find(def->constant_index, def->constants, sizeof(*def->constants),
    (unsigned)def->constant_count, name);
  return i < 0 ? NULL : &def->constants[i];
}

struct CallbackType* sem_callback_type(struct Semantic* sem, enum TypeKind type) {
  if (!type_is_callback(type)) return NULL;
  if (sem->symbols->callback_types) {
    size_t ordinal = (size_t)(type - TYPE_CALLBACK_BASE);
    return ordinal < sem->symbols->callback_count ? sem->symbols->callback_types[ordinal] : NULL;
  }
  for (struct CallbackType* cb = sem->callbacks; cb; cb = cb->next)
    if (cb->type == type) return cb;
  return NULL;
}

struct CallbackType* sem_callback_name(struct Semantic* sem, const char* name) {
  if (sem->symbols->callbacks.capacity) return sem_name_get(&sem->symbols->callbacks, name);
  for (struct CallbackType* cb = sem->callbacks; cb; cb = cb->next)
    if (compiler_name_equal(cb->name, name)) return cb;
  return NULL;
}


