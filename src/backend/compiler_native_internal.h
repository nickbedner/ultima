#pragma once
// Private LLVM backend state; the public native interface remains LLVM-free.
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <llvm-c/Core.h>
#include <llvm-c/Target.h>
#include <llvm-c/TargetMachine.h>
#include "ast.h"
#include "compiler_debug.h"
#include "compiler_member_index_types.h"
#include "compiler_hash.h"
#include "compiler_storage.h"
#include "compiler_native.h"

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
static inline const char* backend_name(const void* records, size_t stride, size_t offset, unsigned i) {
  const char* name;
  memcpy(&name, (const unsigned char*)records + stride * i + offset, sizeof(name));
  return name;
}

// Compilation-wide indexes use 32-bit ordinals and are sized from declarations.
static inline size_t backend_wide_slot(const u32* slots, size_t capacity,
    const void* records, size_t stride, size_t offset, const char* name) {
  size_t slot = (size_t)compiler_hash_name(name) & (capacity - 1);
  while (slots[slot] && !compiler_name_equal(
      backend_name(records, stride, offset, slots[slot] - 1), name))
    slot = (slot + 1) & (capacity - 1);
  return slot;
}

static inline size_t backend_index_capacity(size_t count) {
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

static inline int backend_find(const u32* slots, size_t capacity,
    const void* records, size_t stride, size_t offset, unsigned count, const char* name) {
  if (!name) return -1;
  if (count >= COMPILER_MEMBER_INDEX_THRESHOLD)
    return (int)slots[backend_wide_slot(slots, capacity, records, stride, offset, name)] - 1;
  for (unsigned i = 0; i < count; i++) {
    const char* key = backend_name(records, stride, offset, i);
    if (key && compiler_name_equal(key, name)) return (int)i;
  }
  return -1;
}

static inline void backend_index_append(u32* slots, size_t capacity,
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

// Explicit alignment inserts zero-sized ABI anchors before requested fields.
// Source ordinals never include these private LLVM-only elements.
static inline unsigned codegen_field_index(struct StructDef* def, unsigned field) {
  return field + def->fields[field].alignment_prefix;
}

LLVMTypeRef codegen_type(struct Codegen* cg, enum TypeKind type);
struct CodegenStruct* structs_find(struct Codegen* cg, const char* name);
struct CodegenStruct* structs_resolve(struct Codegen* cg,
    const char* name, b8 tagged);
LLVMTypeRef codegen_declared_type(struct Codegen* cg,
    enum TypeKind type, const char* struct_name, b8 tagged);
LLVMTypeRef codegen_shaped_array(LLVMTypeRef element, i64 shape);
LLVMTypeRef codegen_pointer_element(struct Codegen* cg, enum TypeKind type,
    const char* name, i64 shape);
void declare_structs(struct Codegen* cg, struct StructDef* first);
u64 native_layout_amount(struct Codegen* cg, struct Ast* expr);
LLVMMetadataRef codegen_debug_type(struct Codegen* cg, enum TypeKind type,
    const char* name, b8 tagged, i64 shape, b8 borrowed);
void codegen_debug_composites(struct Codegen* cg, struct AstProgram* program);

// Stable-address chunks keep cached Local pointers valid across growth.
static inline struct Local* locals_at(struct Codegen* cg, int index) {
  if (index < 8) return &cg->inline_locals[index];
  size_t slot = (size_t)index - 8;
  return &cg->local_chunks[slot / 64][slot % 64];
}

struct Local* locals_find(struct Codegen* cg, const char* name);
void locals_restore(struct Codegen* cg, int count);
void locals_put(struct Codegen* cg, const char* name,
                         LLVMValueRef alloca, enum TypeKind type);
struct Function* functions_find(struct Codegen* cg, const char* name);
LLVMValueRef codegen_alloca(struct Codegen* cg, LLVMTypeRef type,
                                     const char* name);
LLVMValueRef codegen_local_alloca(struct Codegen* cg, LLVMTypeRef type,
                                           const char* name, u32 requested);

struct PlaceType {
  enum TypeKind type;
  const char* struct_name;
  i64 array_length;
};

LLVMValueRef codegen_vector_shift(struct Codegen* cg, LLVMValueRef value,
    struct Ast* count, enum TypeKind type, b8 right);
LLVMValueRef codegen_vector_operand(struct Codegen* cg, struct Ast* expr,
                                           enum TypeKind vector);
LLVMValueRef codegen_vector_binary(struct Codegen* cg, enum TypeKind type,
    enum BinaryOp op, LLVMValueRef a, LLVMValueRef b);
LLVMValueRef codegen_swizzle_value(struct Codegen* cg, LLVMValueRef value,
    const unsigned indices[4], unsigned count);
void codegen_swizzle_update(struct Codegen* cg, struct Ast* target,
    enum TypeKind selected_type, enum AssignOp op, struct Ast* rhs);
void codegen_vector_update(struct Codegen* cg, LLVMValueRef address,
    enum TypeKind type, enum AssignOp op, struct Ast* rhs);
LLVMValueRef codegen_vector_reduction(struct Codegen* cg, struct Ast* call);
LLVMValueRef codegen_math(struct Codegen* cg, struct Ast* call);
LLVMValueRef codegen_vector_constructor(struct Codegen* cg, struct Ast* call);
LLVMValueRef codegen_fma(struct Codegen* cg, struct Ast* call);
LLVMValueRef codegen_vector_memory(struct Codegen* cg, struct Ast* call);
LLVMValueRef codegen_vector_shuffle(struct Codegen* cg, struct Ast* call);
LLVMValueRef codegen_tail_mask(struct Codegen* cg, struct Ast* call);
LLVMValueRef codegen_vector_compaction(struct Codegen* cg, struct Ast* call);
LLVMValueRef codegen_vector_select(struct Codegen* cg, struct Ast* call);
LLVMValueRef codegen_atomic(struct Codegen* cg, struct Ast* call);
LLVMValueRef codegen_inline_asm(struct Codegen* cg, struct Ast* call);
LLVMValueRef codegen_cpu_supports(struct Codegen* cg, struct Ast* call);
struct PlaceType codegen_pointer_type(struct Codegen* cg, struct Ast* expr);
struct PlaceType codegen_place_type(struct Codegen* cg, struct Ast* expr);
void codegen_shift_guard(struct Codegen* cg, LLVMValueRef invalid);
LLVMValueRef codegen_place_address(struct Codegen* cg, struct Ast* expr);
enum TypeKind infer_expr_type(struct Codegen* cg, struct Ast* expr);
LLVMValueRef codegen_integer_offset(struct Codegen* cg, struct Ast* expr);
LLVMValueRef codegen_numeric_cast(struct Codegen* cg, LLVMValueRef value,
    enum TypeKind from, enum TypeKind to, unsigned lanes);
LLVMValueRef codegen_pointer_expr(struct Codegen* cg, struct Ast* expr);
void codegen_index_guard(struct Codegen* cg, LLVMValueRef index, u64 length);
void codegen_split_vector_addresses(struct Codegen* cg, struct Ast* expr, LLVMValueRef addresses[4]);
LLVMValueRef codegen_split_vector_gather(struct Codegen* cg, enum TypeKind type, LLVMValueRef addresses[4]);
LLVMValueRef codegen_expr(struct Codegen* cg, struct Ast* expr,
                                   enum TypeKind expected);

LLVMValueRef codegen_call(struct Codegen* cg, struct Ast* call);
LLVMValueRef codegen_switch(struct Codegen* cg, struct Ast* stmt, LLVMTypeRef result_type, const char* result_name);
LLVMValueRef codegen_array_base(struct Codegen* cg, struct Local* local);
LLVMValueRef codegen_aosoa_block(struct Codegen* cg,
    struct CodegenStruct* wrapper, struct CodegenStruct* block,
    LLVMValueRef base, LLVMValueRef index, LLVMValueRef* lane);
u64 codegen_split_view_alignment(struct Codegen* cg, struct CodegenStruct* view,
    struct CodegenStruct* record);
LLVMValueRef codegen_split_view_size(struct Codegen* cg, struct CodegenStruct* view,
    struct CodegenStruct* record, LLVMValueRef extent, int selected, LLVMValueRef* columns,
    LLVMValueRef* valid, LLVMValueRef* block_stride);
struct CodegenStruct* codegen_soa_selection(struct Codegen* cg, struct Ast* expr);
LLVMValueRef codegen_soa_index(struct Codegen* cg, struct Ast* expr,
    struct CodegenStruct** storage, LLVMValueRef* base);
LLVMValueRef codegen_record_gather(struct Codegen* cg,
    struct CodegenStruct* storage, struct CodegenStruct* record,
    LLVMValueRef base, LLVMValueRef index);
void codegen_record_scatter(struct Codegen* cg,
    struct CodegenStruct* storage, struct CodegenStruct* record,
    LLVMValueRef base, LLVMValueRef index, LLVMValueRef value);
LLVMValueRef codegen_soa_view_record(struct Codegen* cg, struct CodegenStruct* view,
    struct Ast* selection, struct Ast* rhs);
b8 codegen_mask_lane(struct Codegen* cg, struct Ast* expr);
LLVMValueRef codegen_view_bind(struct Codegen* cg, struct Ast* call);
LLVMValueRef codegen_view_copy(struct Codegen* cg, struct Ast* call);
void codegen_struct_update(struct Codegen* cg, LLVMValueRef address,
    const char* name, enum AssignOp op, struct Ast* rhs, struct Ast* sig);
LLVMValueRef codegen_inline_array(struct Codegen* cg, enum TypeKind type,
    const char* name, i64 length, struct Ast* expr);
LLVMValueRef codegen_struct_expr(struct Codegen* cg, struct Ast* expr,
                                          const char* struct_name);
void codegen_persistent(struct Codegen* cg, struct Ast* stmt);
LLVMValueRef codegen_const_storage(struct Codegen* cg, struct Local* local);
void codegen_const_decl(struct Codegen* cg, struct Ast* stmt);
void codegen_array_value(struct Codegen* cg, LLVMValueRef dest,
    enum TypeKind type, const char* struct_name, i64 length, struct Ast* expr);
void codegen_soa_initialize(struct Codegen* cg, struct CodegenStruct* storage,
    LLVMValueRef dest, struct Ast* init, u8 mode);
void codegen_soa_to_aos(struct Codegen* cg, LLVMValueRef dest,
    struct CodegenStruct* record, i64 length, struct Ast* init);

// Scalar expression helpers shared by statement and function lowering.
LLVMValueRef codegen_shift(struct Codegen* cg, LLVMValueRef value,
    struct Ast* count, enum TypeKind type, b8 right);
LLVMValueRef codegen_divrem(struct Codegen* cg, LLVMValueRef left,
                                     LLVMValueRef right, enum TypeKind type,
                                     b8 remainder);
void codegen_pointer_update(struct Codegen* cg, LLVMValueRef address,
    enum TypeKind type, const char* name, i64 shape, enum AssignOp op, struct Ast* rhs);
void codegen_component_update(struct Codegen* cg, LLVMValueRef address,
    enum TypeKind type, enum AssignOp op, struct Ast* rhs);
LLVMTypeRef codegen_signature(struct Codegen* cg, struct Ast* sig);

void codegen_stmt(struct Codegen* cg, struct Ast* stmt);
void codegen_emit_defers(struct Codegen* cg, struct CodegenDefer* stop);

// Optimization policy and pass execution. Object emission uses the public native interface.
void fn_attr_set(LLVMContextRef ctx, LLVMValueRef fn, const char* name, b8 enable);
void optimize_llvm(LLVMModuleRef mod, LLVMTargetMachineRef machine, const char* pipeline);
void optimize_local_level(struct Codegen* cg, unsigned policy);
const char* optimization_pipeline(enum OptimizationLevel level);
LLVMCodeGenOptLevel optimization_codegen(enum OptimizationLevel level);
