#pragma once

#include "semantic.h"
#include "ast.h"
#include "compiler_hash.h"
#include <string.h>

// Private semantic state shared by the analyzer and its implementation modules.
// Semantic analysis resolves types and lowers source-level member access.
// It does not depend on LLVM.
// Keep this phase separate so the editor can eventually reuse it.
struct SemanticFunction {
  const char* name;
  struct Ast* declaration;
  struct SemanticFunction* overload_next;
};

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
  struct SemanticNameIndex type_aliases;
  b8 has_scalar_enum_aliases;
  b8 duplicate_type_aliases;
  struct CallbackType** callback_types;
  size_t callback_count;
};
#define SEM_NAME_INDEX_THRESHOLD 8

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

static inline struct SemanticLocal* sem_local_at(struct Semantic* sem, int index) {
  if (index < sem->global_count || (!sem->isolated && sem->collecting_globals))
    return sem->root_locals + index;
  unsigned slot = (unsigned)(index - sem->global_count);
  if (slot < 8) return sem->inline_locals + slot;
  return sem->local_chunks[slot / 8 - 1] + slot % 8;
}

static inline void* sem_alloc(struct Semantic* sem, size_t size) {
  return compiler_arena_alloc(sem->storage, size, TRUE);
}

b8 sem_fail(struct Semantic* sem, const char* message, ...);

// Symbol tables, lexical scopes and stable binding storage.
void* sem_name_get(struct SemanticNameIndex* index, const char* name);
b8 sem_name_insert(struct CompilerArena* storage, struct SemanticNameIndex* index,
                            const char* name, void* value);
void sem_init_child(struct Semantic* child, const struct Semantic* parent);
void sem_restore_locals(struct Semantic* sem, int count);
struct SemanticLocal* sem_find_local(struct Semantic* sem,
                                              const char* name);
struct SemanticFunction* sem_find_function(struct Semantic* sem,
                                                    const char* name);
struct EnumDef* sem_enum_name(struct Semantic* sem, const char* name);
b8 sem_add_local(struct Semantic* sem, const char* name,
                          enum TypeKind type);
b8 sem_add_array(struct Semantic* sem, const char* name,
                          enum TypeKind type, i64 length);
struct TypeAlias* sem_type_alias(struct Semantic* sem, const char* name);
struct StructDef* sem_find_struct(struct Semantic* sem, const char* name);
struct StructDef* sem_find_struct_alias(struct Semantic* sem, const char* name);
struct StructDef* sem_resolve_struct(struct Semantic* sem,
    const char* name, b8 tagged);
struct StructField* sem_find_field(struct StructDef* def, const char* name);
b8 sem_has_lexical_local(struct Semantic* sem, const char* name);
struct StructConstant* sem_find_constant(struct StructDef* def, const char* name);
struct CallbackType* sem_callback_type(struct Semantic* sem, enum TypeKind type);
struct CallbackType* sem_callback_name(struct Semantic* sem, const char* name);

// Object type, shape, conversion, initializer and layout validation.
static inline b8 sem_same_element(enum TypeKind a, const char* an,
                            enum TypeKind b, const char* bn) {
  return a == b && (a != TYPE_STRUCT || (an && bn && strcmp(an, bn) == 0));
}

b8 sem_pointer_expr(struct Semantic* sem, struct Ast* expr,
    enum TypeKind* type, const char** name, i64* length);
b8 sem_check_pointer(struct Semantic* sem, struct Ast* expr,
    enum TypeKind type, const char* name, i64 bound);
b8 sem_check_array_value(struct Semantic* sem, struct Ast* expr,
    enum TypeKind type, const char* name, i64 length);
b8 sem_check_struct_fields(struct Semantic* sem,
    struct StructDef* def, struct Ast** values, int count, struct AstDesignator* designators);
b8 sem_check_struct_layout(struct Semantic* sem, struct StructDef* def);
u64 sem_element_size(struct Semantic* sem, enum TypeKind type,
                              const char* name, u64* align);
b8 sem_check_array_size(struct Semantic* sem, enum TypeKind type,
                                  const char* name, i64 length);
b8 sem_check_struct_expr(struct Semantic* sem, struct Ast* expr,
                                  const char* expected_name);
b8 sem_pointer_candidate(struct Semantic* sem, struct Ast* expr, b8* result);
b8 sem_check_view_layout_query(struct Semantic* sem, struct Ast* expr);
b8 sem_check_type_query(struct Semantic* sem, struct Ast* expr);
b8 sem_fold_type_info(struct Semantic* sem, struct Ast* expr);
unsigned bitcast_width(enum TypeKind type);
b8 sem_check_bitcast(struct Semantic* sem, struct Ast* expr);
b8 sem_check_cast(struct Semantic* sem, struct Ast* expr);
b8 sem_layout_integer(struct Semantic* sem, struct Ast* expr, u64 limit,
                               const char* message, u64* out);
b8 sem_resolve_signature(struct Semantic* sem, struct Ast* fn);
b8 sem_resolve_alignment(struct Semantic* sem, struct Ast* stmt);
b8 sem_signature_type(struct Semantic* sem, enum TypeKind a, const char* an, b8 at,
    i64 ashape, enum TypeKind b, const char* bn, b8 bt, i64 bshape);
b8 sem_callback_matches(struct Semantic* sem, struct Ast* fn, struct Ast* sig);
b8 sem_storage_initializer(struct Semantic* sem, struct Ast* decl,
                                    struct Ast* value);
b8 sem_contains_view(struct Semantic* sem, struct StructDef* def);

// Expression and evaluator entry points used by type validation.
void sem_lower_implicit_field(struct Semantic* sem, struct Ast* expr);
void sem_lower_target(struct Semantic* sem, struct Ast* expr);
void sem_lower_scalar_constant(struct Semantic* sem, struct Ast* expr);
void sem_lower_constant(struct Semantic* sem, struct Ast* expr);
struct SemanticLocal* sem_const_root(struct Semantic* sem, struct Ast* expr);
b8 sem_resolve_access(struct Semantic* sem, struct Ast* expr,
    enum TypeKind* type, const char** struct_name, i64* array_length, b8 read);
b8 sem_resolve_place(struct Semantic* sem, struct Ast* expr,
    enum TypeKind* type, const char** struct_name, i64* array_length);
b8 sem_lower_custom_operator(struct Semantic* sem, struct Ast* expr);
b8 sem_check_call(struct Semantic* sem, struct Ast* call);
b8 ct_negative(u64 bits, enum TypeKind type);
b8 sem_check_switch_expr(struct Semantic* sem, struct Ast* expr,
    enum TypeKind type, const char* name);
b8 sem_fold_aggregate(struct Semantic* sem, struct Ast* expr, enum TypeKind type, const char* name, i64 length);
b8 sem_comptime(struct Semantic* sem, struct Ast* expr, enum TypeKind* result);
b8 sem_infer_expr(struct Semantic* sem, struct Ast* expr,
                           enum TypeKind* result);
b8 sem_check_expr(struct Semantic* sem, struct Ast* expr,
                           enum TypeKind expected);

// Shared expression, call and place validation entry points.
b8 sem_comparison(enum BinaryOp op);
b8 sem_temporary_aggregate_path(struct Ast* expr);
b8 sem_resolve_access_impl(struct Semantic* sem, struct Ast* expr,
    enum TypeKind* type, const char** struct_name, i64* array_length, b8 read,
    struct Ast* setter_stmt, b8* setter_handled);
b8 sem_check_atomic(struct Semantic* sem, struct Ast* call, enum AtomicOp op);
b8 sem_check_vector_select(struct Semantic* sem, struct Ast* call);
b8 sem_check_vector_compaction(struct Semantic* sem, struct Ast* call);
b8 vector_memory_op(const char* name);
enum VectorReduction vector_reduction_op(const char* name);
b8 sem_check_vector_reduction(struct Semantic* sem, struct Ast* call, enum VectorReduction op);
b8 real_math_native_symbol(const char* name);
enum MathIntrinsic math_intrinsic_op(const char* name);
b8 sem_check_math(struct Semantic* sem, struct Ast* call, enum MathIntrinsic op);
b8 sem_check_fma(struct Semantic* sem, struct Ast* call);
b8 sem_check_cpu_supports(struct Semantic* sem, struct Ast* call);
b8 sem_cpu_boundary_safe(struct Ast* fn);
b8 sem_naked_abi_type(enum TypeKind type, i64 shape);
b8 sem_check_asm(struct Semantic* sem, struct Ast* call);
enum TypeKind sem_vector_constructor_type(struct Semantic* sem, struct Ast* call);
b8 sem_check_vector_constructor(struct Semantic* sem, struct Ast* call, enum TypeKind target);
b8 sem_custom_operator(struct Ast* fn);
b8 sem_lower_custom_index(struct Semantic* sem, struct Ast* expr,
    const char* name, b8 read, b8* handled, enum TypeKind* type, const char** result_name);
struct Ast* sem_operator_member(struct Semantic* sem, const char* name, const char* op);
b8 sem_lower_index_setter(struct Semantic* sem, struct Ast* stmt,
    struct Ast* base, const char* name, b8* handled);
b8 sem_value_argument(struct Semantic* sem, struct Ast* arg,
    enum TypeKind* type, const char** name);
b8 sem_value_binary(struct Semantic* sem, struct Ast* expr,
    enum TypeKind* type, const char** name);
b8 sem_struct_update(struct Semantic* sem, const char* name,
    enum AssignOp op, struct Ast* rhs, struct Ast* place, struct Ast** selected);
b8 sem_is_view_bind(struct Semantic* sem, struct Ast* call);
b8 sem_check_view_bind(struct Semantic* sem, struct Ast* call);
b8 sem_is_view_copy(struct Semantic* sem, struct Ast* call);
b8 sem_check_view_copy(struct Semantic* sem, struct Ast* call);
b8 sem_check_tail_mask(struct Semantic* sem, struct Ast* call);
struct Ast* sem_select_overload(struct Semantic* sem, struct SemanticFunction* group,
                                         struct Ast* call);
b8 sem_pointer_binary(struct Semantic* sem, struct Ast* expr, b8* handled,
                               enum TypeKind* result);
b8 sem_check_shift_amount(struct Semantic* sem, struct Ast* expr,
                                    enum TypeKind type, enum TypeKind left);
b8 sem_check_vector_shuffle(struct Semantic* sem, struct Ast* call);
b8 sem_check_vector_memory(struct Semantic* sem, struct Ast* call);
b8 sem_infer_binary_values(struct Semantic* sem, struct Ast* expr,
    enum TypeKind left, enum TypeKind right, enum TypeKind* result);

// Compile-time evaluator entry points used during expression validation.
u64 ct_mask(enum TypeKind type);
u64 ct_convert(u64 bits, enum TypeKind from, enum TypeKind to);

// Shared statement validation entry points.
struct Ast* sem_find_escape_label(struct Semantic* sem, const char* name);
u64 sem_switch_key(enum TypeKind type, u64 bits);
b8 sem_switch_labels(struct Semantic* sem, struct Ast* stmt);
b8 sem_lower_array_iteration(struct Semantic* sem, struct Ast* loop);
b8 sem_select_condition(struct Semantic* sem, struct Ast* condition, b8* result);
b8 sem_select_statement(struct Semantic* sem, struct Ast* stmt);
b8 sem_check_stmt(struct Semantic* sem, struct Ast* stmt);
b8 sem_guarantees_return(struct Ast* stmt);

// Evaluator entry points used during statement validation.
int ct_width(enum TypeKind type);
b8 sem_const_decl(struct Semantic* sem, struct Ast* stmt);
