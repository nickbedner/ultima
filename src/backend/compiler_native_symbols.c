#include "compiler_native_internal.h"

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
    struct Local** chunks = compiler_storage_alloc(cg->scratch, capacity, sizeof(*chunks), TRUE);
    memcpy(chunks, cg->local_chunks, cg->local_chunk_capacity * sizeof(*chunks));
    cg->local_chunks = chunks;
    cg->local_chunk_capacity = capacity;
  }
  if (!cg->local_chunks[chunk])
    cg->local_chunks[chunk] = compiler_storage_alloc(cg->scratch, 64, sizeof(struct Local), FALSE);
  return locals_at(cg, cg->locals_count);
}

internal size_t locals_slot(struct Codegen* cg, const char* name) {
  size_t mask = cg->local_slots_capacity - 1;
  size_t slot = (size_t)compiler_hash_name(name) & mask;
  while (cg->local_slots[slot] && !compiler_name_equal(
      locals_at(cg, (int)cg->local_slots[slot] - 1)->name, name))
    slot = (slot + 1) & mask;
  return slot;
}

internal int locals_index(struct Codegen* cg, const char* name) {
  if (cg->cleanup_visible_plus_one) {
    for (int i = (int)(cg->cleanup_visible_plus_one - 1) - 1; i >= 0; i--)
      if (compiler_name_equal(locals_at(cg, i)->name, name)) return i;
    return -1;
  }
  if (cg->local_slots && cg->locals_count >= COMPILER_MEMBER_INDEX_THRESHOLD)
    return (int)cg->local_slots[locals_slot(cg, name)] - 1;
  for (int i = cg->locals_count - 1; i >= 0; i--)
    if (compiler_name_equal(locals_at(cg, i)->name, name)) return i;
  return -1;
}

struct Local* locals_find(struct Codegen* cg, const char* name) {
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
  cg->local_slots = compiler_storage_alloc(cg->scratch, cg->local_slots_capacity, sizeof(*cg->local_slots), TRUE);
  for (int i = 0; i < cg->locals_count; i++) locals_index_put(cg, i);
}

// Pop bindings in reverse declaration order, restoring shadowed globals or locals.
void locals_restore(struct Codegen* cg, int count) {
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
      size_t home = (size_t)compiler_hash_name(locals_at(cg, (int)entry - 1)->name) & mask;
      if (((hole - home) & mask) < ((scan - home) & mask)) {
        cg->local_slots[hole] = entry;
        cg->local_slots[scan] = 0;
        hole = scan;
      }
    }
  }
}

void locals_put(struct Codegen* cg, const char* name,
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

struct Function* functions_find(struct Codegen* cg, const char* name) {
  int index = backend_find(cg->function_slots, cg->function_slots_capacity, cg->functions, sizeof(cg->functions[0]),
    offsetof(struct Function, name), cg->function_count, name);
  return index < 0 ? NULL : &cg->functions[index];
}

// Allocate fixed-size local storage in the function entry block.
// Allocas inside a loop body would otherwise consume more stack each iteration.
LLVMValueRef codegen_alloca(struct Codegen* cg, LLVMTypeRef type,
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

LLVMValueRef codegen_local_alloca(struct Codegen* cg, LLVMTypeRef type,
                                           const char* name, u32 requested) {
  LLVMValueRef slot = codegen_alloca(cg, type, name);
  if (requested > LLVMABIAlignmentOfType(cg->target_data, type))
    LLVMSetAlignment(slot, requested);
  return slot;
}
