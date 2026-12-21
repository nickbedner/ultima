#include <limits.h>
#include <stddef.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "semantic.h"
#include "integer.h"
#include "numeric.h"

// Semantic analysis resolves types and lowers source-level member access.
// It does not depend on LLVM.
// Keep this phase separate so the editor can eventually reuse it.
struct SemanticFunction {
  const char* name;
  struct Ast* declaration;
};

struct CtAllocation {
  struct CtAllocation* next;
  u64 data[];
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
};

struct PrefixAllocation { struct PrefixAllocation* next; max_align_t align; };
internal void* prefix_copy(struct PrefixAllocation** allocations, const void* source, size_t size);

struct Semantic {
  struct PrefixAllocation** prefix_allocations;
  struct StructDef* struct_defs;
  struct CallbackType* callbacks;
  struct EnumDef* enums;
  SemanticLayoutQuery layout_query;
  void* layout_context;
  struct SemanticFunction functions[128];
  int function_count;
  struct SemanticLocal locals[256];
  int locals_count;
  int global_count;
  int scope_start;
  int loop_depth;
  enum TypeKind return_type;
  const char* return_struct_name;
  i64 return_shape;
  struct SourceSpan active_span;
  struct StructDef* method_owner;
  b8 specialized_body;
  b8 ct_frame;
  unsigned ct_depth;
  u64* ct_steps;
  struct CtAllocation** ct_allocations;
  u64* ct_result;
};

internal void* sem_alloc(struct Semantic* sem, size_t size) {
  return sem->prefix_allocations ? prefix_copy(sem->prefix_allocations, NULL, size) : calloc(1, size);
}

internal void sem_release(struct Semantic* sem, void* memory) {
  if (!sem->prefix_allocations) free(memory);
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

internal struct SemanticLocal* sem_find_local(struct Semantic* sem,
                                              const char* name) {
  for (int i = sem->locals_count - 1; i >= 0; i--) {
    if (strcmp(sem->locals[i].name, name) == 0)
      return &sem->locals[i];
  }
  return NULL;
}

internal struct SemanticFunction* sem_find_function(struct Semantic* sem,
                                                    const char* name) {
  for (int i = 0; i < sem->function_count; i++) {
    if (strcmp(sem->functions[i].name, name) == 0)
      return &sem->functions[i];
  }
  return NULL;
}

internal struct EnumDef* sem_enum_name(struct Semantic* sem, const char* name) {
  for (struct EnumDef* def = sem->enums; def; def = def->next)
    if (strcmp(def->name, name) == 0) return def;
  return NULL;
}

internal b8 sem_add_local(struct Semantic* sem, const char* name,
                          enum TypeKind type) {
  if (atomic_op(name)) return sem_fail(sem, "reserved atomic intrinsic name: %s", name);
  if (sem_enum_name(sem, name)) return sem_fail(sem, "variable name conflicts with enum type: %s", name);
  for (int i = sem->scope_start; i < sem->locals_count; i++) {
    if (strcmp(sem->locals[i].name, name) == 0)
      return sem_fail(sem, "duplicate variable: %s", name);
  }

  if (sem->locals_count == 256)
    return sem_fail(sem, "too many local variables");

  sem->locals[sem->locals_count++] = (struct SemanticLocal){name, type, 0, NULL, FALSE, FALSE, 0, FALSE};
  return TRUE;
}

internal b8 sem_add_array(struct Semantic* sem, const char* name,
                          enum TypeKind type, i64 length) {
  if (!sem_add_local(sem, name, type)) return FALSE;
  sem->locals[sem->locals_count - 1].array_length = length;
  return TRUE;
}

internal struct StructDef* sem_find_struct(struct Semantic* sem, const char* name) {
  for (struct StructDef* def = sem->struct_defs; def; def = def->next)
    if (strcmp(def->name, name) == 0) return def;
  return NULL;
}

internal struct StructDef* sem_find_struct_alias(struct Semantic* sem, const char* name) {
  for (struct StructDef* def = sem->struct_defs; def; def = def->next)
    if (def->alias && strcmp(def->alias, name) == 0) return def;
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

internal struct StructField* sem_find_field(struct StructDef* def, const char* name) {
  for (int i = 0; i < def->field_count; i++)
    if (strcmp(def->fields[i].name, name) == 0) return &def->fields[i];
  return NULL;
}

internal b8 sem_has_lexical_local(struct Semantic* sem, const char* name) {
  for (int i = sem->locals_count - 1; i >= sem->global_count; i--)
    if (strcmp(sem->locals[i].name, name) == 0) return TRUE;
  return FALSE;
}

// Prefer lexical locals, then instance fields, then file-scope variables.
internal void sem_lower_implicit_field(struct Semantic* sem, struct Ast* expr) {
  if (expr->kind != AST_IDENT || !sem->method_owner ||
      sem_has_lexical_local(sem, expr->name) || !sem_find_field(sem->method_owner, expr->name))
    return;
  char* field = expr->name;
  struct Ast* receiver = sem_alloc(sem, sizeof(struct Ast));
  receiver->kind = AST_IDENT;
  receiver->span = expr->span;
  receiver->name = "$self";
  struct Ast* zero = sem_alloc(sem, sizeof(struct Ast));
  zero->kind = AST_INT;
  zero->span = expr->span;
  struct Ast* deref = sem_alloc(sem, sizeof(struct Ast));
  deref->kind = AST_INDEX;
  deref->span = expr->span;
  deref->index.base = receiver;
  deref->index.offset = zero;
  deref->index.arrow_deref = TRUE;
  expr->kind = AST_FIELD;
  expr->field.base = deref;
  expr->field.field = field;
}

internal struct StructConstant* sem_find_constant(struct StructDef* def, const char* name) {
  for (int i = 0; i < def->constant_count; i++)
    if (strcmp(def->constants[i].name, name) == 0) return &def->constants[i];
  return NULL;
}

internal void sem_lower_target(struct Semantic* sem, struct Ast* expr) {
  u64 os = 0;
  if (expr->kind == AST_FIELD && expr->field.base->kind == AST_IDENT &&
      strcmp(expr->field.base->name, "target") == 0 && strcmp(expr->field.field, "os") == 0 &&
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
  } else if (expr->kind == AST_IDENT && !sem_find_local(sem, expr->name) &&
             (!sem->method_owner || !sem_find_field(sem->method_owner, expr->name))) {
    if (strcmp(expr->name, "OS_WINDOWS") == 0) os = 1;
    else if (strcmp(expr->name, "OS_LINUX") == 0) os = 2;
    else if (strcmp(expr->name, "OS_MACOS") == 0) os = 3;
    else if (strcmp(expr->name, "OS_OTHER") == 0) os = 4;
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
  if (!local || !local->immutable || local->array_length || local->type == TYPE_STRUCT) return;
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

internal b8 sem_check_cast(struct Semantic* sem, struct Ast* expr);

internal struct CallbackType* sem_callback_type(struct Semantic* sem, enum TypeKind type) {
  for (struct CallbackType* cb = sem->callbacks; cb; cb = cb->next)
    if (cb->type == type) return cb;
  return NULL;
}

internal struct CallbackType* sem_callback_name(struct Semantic* sem, const char* name) {
  for (struct CallbackType* cb = sem->callbacks; cb; cb = cb->next)
    if (strcmp(cb->name, name) == 0) return cb;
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
    if (expr->unary.operand->kind == AST_INDEX && *type == TYPE_BOOL && !*length) {
      struct Ast* base = expr->unary.operand->index.base;
      if (base->kind == AST_IDENT || base->kind == AST_FIELD || base->kind == AST_INDEX) {
        enum TypeKind base_type;
        const char* base_name;
        i64 base_shape;
        if (!sem_resolve_place(sem, base, &base_type, &base_name, &base_shape)) return FALSE;
        if (!base_shape && type_is_mask(base_type)) return sem_fail(sem, "cannot take the address of a mask lane");
      }
    }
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
  if (expr->kind == AST_ARRAY_LITERAL) {
    if (expr->struct_literal.count != length) return sem_fail(sem, "array copy requires matching known lengths");
    for (int i = 0; i < expr->struct_literal.count; i++) {
      if (!(type == TYPE_STRUCT ? sem_check_struct_expr(sem, expr->struct_literal.values[i], name)
                                : sem_check_expr(sem, expr->struct_literal.values[i], type))) return FALSE;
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
  return type == TYPE_STRUCT ? sem_check_struct_expr(sem, expr, name)
                             : sem_check_expr(sem, expr, type);
}

// Resolve the type of an lvalue, retaining its nominal struct identity.
internal b8 sem_resolve_place(struct Semantic* sem, struct Ast* expr,
    enum TypeKind* type, const char** struct_name, i64* array_length) {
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
    enum TypeKind base_type;
    const char* base_struct;
    i64 length;
    if (expr->index.base->kind == AST_IDENT || expr->index.base->kind == AST_FIELD ||
        expr->index.base->kind == AST_INDEX) {
      if (!sem_resolve_place(sem, expr->index.base, &base_type, &base_struct, &length))
        return FALSE;
    } else if (!sem_pointer_expr(sem, expr->index.base, &base_type, &base_struct, &length))
      return FALSE;
    if (expr->index.arrow_deref && length != ARRAY_RAW_POINTER)
      return sem_fail(sem, "arrow requires a raw struct pointer");
    if (!length && type_is_vector(base_type)) {
      length = (i64)type_vector_lanes(base_type);
      base_type = type_vector_element(base_type);
    }
    if (!length) return sem_fail(sem, "indexing requires an array");
    if (base_type == TYPE_VOID && length == ARRAY_RAW_POINTER)
      return sem_fail(sem, "cannot dereference void pointer; cast it first");
    enum TypeKind index_type;
    if (!sem_infer_expr(sem, expr->index.offset, &index_type)) return FALSE;
    if (!type_is_integer(index_type))
      return sem_fail(sem, "array index must be an integer");
    if (!sem_check_expr(sem, expr->index.offset, index_type)) return FALSE;
    if (length > 0 && expr->index.offset->kind == AST_INT &&
        ((expr->index.offset->integer_negative && expr->index.offset->integer_magnitude != 0) ||
         expr->index.offset->integer_magnitude >= (u64)length)) {
      sem->active_span = expr->index.offset->span;
      return sem_fail(sem, "array index out of bounds");
    }
    *type = base_type;
    *struct_name = base_struct;
    *array_length = shape_deref(length);
    return TRUE;
  }
  if (expr->kind == AST_FIELD) {
    if (expr->field.base->kind == AST_IDENT && sem_enum_name(sem, expr->field.base->name))
      return sem_fail(sem, "unknown enum member: %s.%s", expr->field.base->name, expr->field.field);
    enum TypeKind base_type;
    const char* base_struct;
    i64 length;
    if (!sem_resolve_place(sem, expr->field.base, &base_type, &base_struct, &length))
      return FALSE;
    if (length || base_type != TYPE_STRUCT)
      return sem_fail(sem, "field access requires a struct");
    struct StructDef* def = sem_find_struct(sem, base_struct);
    struct StructField* field = def ? sem_find_field(def, expr->field.field) : NULL;
    if (!field) return sem_fail(sem, "unknown struct field: %s", expr->field.field);
    *type = field->type;
    *array_length = field->array_length ? field->array_length : shape_pointer(field->is_pointer);
    if (field->type == TYPE_STRUCT) {
      struct StructDef* nested = sem_resolve_struct(sem, field->struct_name, field->struct_tagged);
      if (!nested) return FALSE;
      *struct_name = nested->name;
    }
    return TRUE;
  }
  return sem_fail(sem, "expected assignable variable, array element, or struct field");
}

internal b8 sem_check_struct_fields(struct Semantic* sem,
    struct StructDef* def, struct Ast** values, int count) {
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
internal b8 sem_check_struct_layout(struct Semantic* sem, struct StructDef* def,
    int* state) {
  int index = 0;
  for (struct StructDef* it = sem->struct_defs; it != def; it = it->next) index++;
  if (state[index] == 2) return TRUE;
  if (state[index] == 1)
    return sem_fail(sem, "recursive struct value layout: %s", def->name);
  state[index] = 1;
  for (int i = 0; i < def->field_count; i++) {
    struct StructField* field = &def->fields[i];
    if (field->type != TYPE_STRUCT) continue;
    sem->active_span = field->span;
    struct StructDef* nested = sem_resolve_struct(sem,
      field->struct_name, field->struct_tagged);
    if (!nested) return FALSE;
    if (!field->is_pointer && !sem_check_struct_layout(sem, nested, state)) return FALSE;
  }
  state[index] = 2;
  return TRUE;
}

// Native storage sizing; account for padding and pointer-sized text fields.
internal u64 sem_element_size(struct Semantic* sem, enum TypeKind type,
                              const char* name, u64* align) {
  if (type == TYPE_STRUCT) {
    struct StructDef* def = sem_find_struct(sem, name);
    u64 size = 0, max_align = 1;
    for (int i = 0; i < def->field_count; i++) {
      struct StructField* field = &def->fields[i];
      struct StructDef* nested = field->type == TYPE_STRUCT
        ? sem_resolve_struct(sem, field->struct_name, field->struct_tagged) : NULL;
      u64 a;
      u64 n;
      if (field->is_pointer) n = a = sizeof(void*);
      else n = sem_element_size(sem, field->type, nested ? nested->name : NULL, &a);
      if (field->array_length > 0) {
        if (n > (u64)INT64_MAX / (u64)field->array_length) { *align = a; return INT64_MAX; }
        n *= (u64)field->array_length;
      }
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
  if (length <= 0) return TRUE;
  u64 align = 1;
  u64 size = sem_element_size(sem, type, name, &align);
  if (!size) size = 1;
  if ((u64)length > (u64)PTRDIFF_MAX / size)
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

internal b8 sem_check_vector_shuffle(struct Semantic* sem, struct Ast* call);

internal b8 vector_memory_op(const char* name) {
  if (!name) return FALSE;
  return strcmp(name, "vector_load_aligned") == 0 ||
         strcmp(name, "vector_load_unaligned") == 0 ||
         strcmp(name, "vector_store_aligned") == 0 ||
         strcmp(name, "vector_store_unaligned") == 0;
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
  return VECTOR_REDUCE_NONE;
}

internal b8 sem_check_vector_reduction(struct Semantic* sem, struct Ast* call, enum VectorReduction op) {
  int count = op == VECTOR_REDUCE_DOT ? 2 : 1;
  if (call->call.arg_count != count)
    return sem_fail(sem, "%s requires %d argument(s)", call->call.callee, count);
  enum TypeKind source;
  if (!sem_infer_expr(sem, call->call.args[0], &source)) return FALSE;
  b8 mask = op == VECTOR_REDUCE_ANY || op == VECTOR_REDUCE_ALL;
  if (mask ? !type_is_mask(source) : (!type_is_vector(source) || type_is_mask(source)))
    return sem_fail(sem, mask ? "mask reduction requires a mask" : "numeric reduction requires a numeric vector");
  if (count == 2) {
    enum TypeKind second;
    if (!sem_infer_expr(sem, call->call.args[1], &second)) return FALSE;
    if (source != second) return sem_fail(sem, "dot requires identical numeric vector types");
  }
  for (int i = 0; i < count; i++)
    if (!sem_check_expr(sem, call->call.args[i], source)) return FALSE;
  if (!call->call.signature) {
    call->call.signature = sem_alloc(sem, sizeof(struct Ast));
    if (!call->call.signature) return sem_fail(sem, "out of memory resolving vector reduction");
    call->call.signature->kind = AST_FUNCTION;
  }
  call->call.signature->function.return_type = type_vector_element(source);
  call->call.signature->function.nodiscard = TRUE;
  call->call.vector_reduction = op;
  return TRUE;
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
  return MATH_NONE;
}

internal b8 sem_check_math(struct Semantic* sem, struct Ast* call, enum MathIntrinsic op) {
  if (call->call.math_intrinsic) return TRUE;
  if (call->call.arg_count != 1) return sem_fail(sem, "math intrinsic requires 1 argument");
  enum TypeKind type;
  if (!sem_infer_expr(sem, call->call.args[0], &type)) return FALSE;
  enum TypeKind element = type_is_vector(type) ? type_vector_element(type) : type;
  if (op == MATH_RECIPROCAL_APPROX || op == MATH_RSQRT_APPROX) {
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

internal b8 sem_check_call(struct Semantic* sem, struct Ast* call) {
  sem->active_span = call->span;
  if (!call->call.receiver && !call->call.indirect) {
    enum AtomicOp op = atomic_op(call->call.callee);
    if (op) return sem_check_atomic(sem, call, op);
    if (strcmp(call->call.callee, "cpu_supports") == 0 &&
        !sem_find_function(sem, call->call.callee) && !sem_find_local(sem, call->call.callee) &&
        !(sem->method_owner && sem_find_field(sem->method_owner, call->call.callee)))
      return sem_check_cpu_supports(sem, call);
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
    if ((field && type_is_callback(field->type) && !field->is_pointer) ||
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
    if (field && type_is_callback(field->type) && !field->is_pointer) {
      struct Ast* target = sem_alloc(sem, sizeof(struct Ast));
      target->kind = AST_FIELD;
      target->span = call->span;
      target->field.base = call->call.receiver;
      target->field.field = call->call.callee;
      call->call.indirect = target;
      call->call.receiver = NULL;
    } else {
      struct SemanticFunction* method = NULL;
      for (int i = 0; i < sem->function_count; i++) {
        struct Ast* candidate = sem->functions[i].declaration;
        if (candidate->function.method_owner &&
            strcmp(candidate->function.method_owner, name) == 0 &&
            strcmp(candidate->function.method_name, call->call.callee) == 0) {
          method = &sem->functions[i];
          break;
        }
      }
      if (!method) return sem_fail(sem, "unknown struct method: %s", call->call.callee);
      if (call->call.arg_count >= 32) return sem_fail(sem, "too many method arguments");
      struct Ast* address = sem_alloc(sem, sizeof(struct Ast));
      address->kind = AST_UNARY;
      address->span = call->call.receiver->span;
      address->unary.op = UN_ADDRESS_OF;
      address->unary.operand = call->call.receiver;
      memmove(call->call.args + 1, call->call.args,
        (size_t)call->call.arg_count * sizeof(struct Ast*));
      call->call.args[0] = address;
      call->call.arg_count++;
      call->call.callee = (char*)method->name;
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
    declaration = function->declaration;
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
  if (expr->kind == AST_COMPTIME) return sem_fold_aggregate(sem, expr, TYPE_STRUCT, expected_name, 0);
  if (expr->kind == AST_STRUCT_LITERAL) {
    if (expr->struct_literal.nominal_name &&
        strcmp(expr->struct_literal.nominal_name, expected_name) != 0)
      return sem_fail(sem, "incompatible struct types: expected %s, got %s",
        expected_name, expr->struct_literal.nominal_name);
    struct StructDef* def = sem_find_struct(sem, expected_name);
    return def && sem_check_struct_fields(sem, def,
      expr->struct_literal.values, expr->struct_literal.count);
  }
  const char* actual_name = NULL;
  if (expr->kind == AST_IDENT || expr->kind == AST_FIELD ||
      expr->kind == AST_INDEX) {
    enum TypeKind type;
    i64 array_length;
    if (!sem_resolve_place(sem, expr, &type, &actual_name, &array_length)) return FALSE;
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
    if (!sem_resolve_place(sem, expr, &type, &name, &length)) return FALSE;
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
      if (cb) *type = cb->type;
      else if (en) *type = en->type;
      else {
        struct StructDef* def = sem_resolve_struct(sem, ident->name, FALSE);
        if (!def) return FALSE;
        *type = TYPE_STRUCT;
        *name = def->name;
      }
      if (operand->kind == AST_INDEX) {
        struct Ast* length = operand->index.offset;
        u64 value;
        if (!sem_layout_integer(sem, length, INT64_MAX,
              "Array length must be a positive representable integer", &value)) return FALSE;
        *shape = (i64)value;
      }
      return TRUE;
    }
  }
  if (operand->kind == AST_IDENT || operand->kind == AST_INDEX ||
      operand->kind == AST_FIELD) {
    if (!sem_resolve_place(sem, operand, type, name, shape)) return FALSE;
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
    if (!sem_layout_integer(sem, expr->type_expr.length_expr, INT64_MAX,
          "Array length must be a positive representable integer", &value)) return FALSE;
    shape = (i64)value;
  }
  if (type == TYPE_VOID && !shape_is_pointer(shape))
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
  if (shape > 0 || (!shape && !type_is_numeric(target) && !type_is_enum(target) && !type_is_vector(target)))
    return sem_fail(sem, "cast target must be a numeric type or raw pointer");
  if (target == TYPE_STRUCT && !sem_resolve_struct(sem,
      expr->type_expr.struct_name, expr->type_expr.tagged)) return FALSE;
  b8 pointer;
  if (!sem_pointer_candidate(sem, operand, &pointer)) return FALSE;
  if (operand->kind == AST_IDENT || operand->kind == AST_FIELD || operand->kind == AST_INDEX) {
    enum TypeKind type;
    const char* name;
    i64 length;
    if (!sem_resolve_place(sem, operand, &type, &name, &length)) return FALSE;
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
    if (!sem_resolve_place(sem, expr, &type, &name, &shape)) return FALSE;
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

// Floating values use a double representation in the evaluator. r32 values
// are rounded at each r32 operation, not merely at the final conversion.
internal u64 ct_real_bits(double value) {
  u64 bits;
  memcpy(&bits, &value, sizeof(bits));
  return bits;
}

internal double ct_real(u64 bits) {
  double value;
  memcpy(&value, &bits, sizeof(value));
  return value;
}

internal b8 ct_convert_value(struct Semantic* sem, u64 bits, enum TypeKind from,
                              enum TypeKind to, u64* out) {
  if (from == to) { *out = bits; return TRUE; }
  if (type_is_float(to)) {
    if (type_is_float(from)) {
      double value = ct_real(bits);
      *out = ct_real_bits(to == TYPE_R32 ? (double)(float)value : value);
    } else {
      b8 negative = ct_negative(bits, from);
      u64 magnitude = negative ? (0ULL - bits) & ct_mask(from) : bits;
      double value = to == TYPE_R32 ? (double)(float)magnitude : (double)magnitude;
      *out = ct_real_bits(negative ? -value : value);
    }
    return TRUE;
  }
  if (type_is_float(from)) {
    double value = ct_real(bits);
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
internal b8 ct_call_impl(struct Semantic* sem, struct Ast* expr, enum TypeKind expected, u64* out, u64* aggregate);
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
  struct CtAllocation* allocation = malloc(sizeof(*allocation) + (size_t)count * sizeof(u64));
  if (!allocation) { sem_fail(sem, "out of memory creating comptime aggregate"); return NULL; }
  allocation->next = *sem->ct_allocations;
  *sem->ct_allocations = allocation;
  return allocation->data;
}

internal void ct_free_allocations(struct CtAllocation* allocation) {
  while (allocation) {
    struct CtAllocation* next = allocation->next;
    free(allocation);
    allocation = next;
  }
}

// Slots are evaluator scalar values, not target byte layout.
internal b8 ct_slots(struct Semantic* sem, enum TypeKind type, const char* name, i64 length, u64* out) {
  if (length < 0) return sem_fail(sem, "comptime aggregates cannot contain pointers");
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
      if (!ct_slots(sem, field->type, nested ? nested->name : NULL, shape_pointer(field->is_pointer), &slots)) return FALSE;
      if (slots > 100000 - count) return sem_fail(sem, "comptime aggregate exceeds slot limit");
      count += slots;
    }
  } else if (!ct_type(type)) return sem_fail(sem, "comptime aggregate requires scalar fields or elements");
  if (!count || (length > 0 && (u64)length > 100000 / count)) return sem_fail(sem, "comptime aggregate exceeds slot limit");
  *out = count * (length > 0 ? (u64)length : 1);
  return TRUE;
}

internal b8 ct_place(struct Semantic* sem, struct Ast* expr, enum TypeKind* type, const char** name, i64* shape, u64** data) {
  if (!ct_step(sem, expr->span)) return FALSE;
  if (expr->kind == AST_IDENT) {
    struct SemanticLocal* local = sem_find_local(sem, expr->name);
    if (!local || (!local->immutable && (!sem->ct_frame || local < sem->locals + sem->global_count)) || local->persistent || local->borrowed)
      return sem_fail(sem, "comptime aggregate requires an automatic frame local");
    *type = local->type; *name = local->struct_name; *shape = local->array_length;
    *data = local->ct_data ? local->ct_data : &local->ct_bits;
    return TRUE;
  }
  if (expr->kind == AST_INDEX) {
    if (!ct_place(sem, expr->index.base, type, name, shape, data)) return FALSE;
    if (*shape <= 0) return sem_fail(sem, "comptime indexing requires an owned array");
    enum TypeKind index_type;
    u64 index, stride;
    if (!sem_infer_expr(sem, expr->index.offset, &index_type) || !type_is_integer(index_type)) return sem_fail(sem, "array index must be an integer");
    if (!ct_checked_expr(sem, expr->index.offset, index_type, &index)) return FALSE;
    if (ct_negative(index, index_type) || index >= (u64)*shape) return sem_fail(sem, "array index out of bounds in comptime expression");
    if (!ct_slots(sem, *type, *name, 0, &stride)) return FALSE;
    *data += index * stride; *shape = 0;
    return TRUE;
  }
  if (expr->kind == AST_FIELD) {
    if (!ct_place(sem, expr->field.base, type, name, shape, data)) return FALSE;
    if (*type != TYPE_STRUCT || *shape) return sem_fail(sem, "comptime field requires a struct value");
    struct StructDef* def = sem_find_struct(sem, *name);
    for (int i = 0; i < def->field_count; i++) {
      struct StructField* field = &def->fields[i];
      struct StructDef* nested = field->type == TYPE_STRUCT ? sem_resolve_struct(sem, field->struct_name, field->struct_tagged) : NULL;
      if (field->type == TYPE_STRUCT && !nested) return FALSE;
      const char* field_name = nested ? nested->name : NULL;
      u64 slots;
      if (!ct_slots(sem, field->type, field_name, shape_pointer(field->is_pointer), &slots)) return FALSE;
      if (strcmp(field->name, expr->field.field) == 0) {
        *type = field->type; *name = field_name; *shape = 0; return TRUE;
      }
      *data += slots;
    }
    return sem_fail(sem, "unknown comptime struct field");
  }
  return sem_fail(sem, "comptime requires an owned aggregate place");
}

internal b8 ct_aggregate(struct Semantic* sem, struct Ast* expr, enum TypeKind type, const char* name, i64 shape, u64* out) {
  u64 count;
  if (!ct_slots(sem, type, name, shape, &count) || !ct_charge(sem, count)) return FALSE;
  if (shape ? !sem_check_array_value(sem, expr, type, name, shape) : !sem_check_struct_expr(sem, expr, name)) return FALSE;
  if (expr->kind == AST_CALL && expr->call.signature->function.return_shape == shape &&
      expr->call.signature->function.return_type == type) {
    u64 ignored;
    return ct_call_impl(sem, expr, type, &ignored, out);
  }
  if (expr->kind == AST_IDENT || expr->kind == AST_FIELD || expr->kind == AST_INDEX) {
    enum TypeKind actual; const char* actual_name; i64 actual_shape; u64* data;
    if (!ct_place(sem, expr, &actual, &actual_name, &actual_shape, &data)) return FALSE;
    if (actual_shape == shape && sem_same_element(type, name, actual, actual_name)) {
      memmove(out, data, (size_t)count * sizeof(u64)); return TRUE;
    }
  }
  if (shape > 0) {
    u64 stride = count / (u64)shape;
    if (expr->kind == AST_ARRAY_LITERAL) {
      for (i64 i = 0; i < shape; i++) {
        struct Ast* item = expr->struct_literal.values[i];
        if (!(type == TYPE_STRUCT ? ct_aggregate(sem, item, type, name, 0, out + i * stride)
                                  : ct_checked_expr(sem, item, type, out + i * stride))) return FALSE;
      }
    } else {
      if (!(type == TYPE_STRUCT ? ct_aggregate(sem, expr, type, name, 0, out)
                                : ct_checked_expr(sem, expr, type, out))) return FALSE;
      for (i64 i = 1; i < shape; i++) memcpy(out + i * stride, out, (size_t)stride * sizeof(u64));
    }
    return TRUE;
  }
  if (expr->kind != AST_STRUCT_LITERAL) return sem_fail(sem, "unsupported comptime struct value");
  struct StructDef* def = sem_find_struct(sem, name);
  for (int i = 0; i < def->field_count; i++) {
    struct StructField* field = &def->fields[i];
    struct Ast* item = expr->struct_literal.values[i];
    if (field->type == TYPE_STRUCT) {
      struct StructDef* nested = sem_resolve_struct(sem, field->struct_name, field->struct_tagged);
      u64 slots;
      if (!nested || !ct_slots(sem, TYPE_STRUCT, nested->name, 0, &slots) || !ct_aggregate(sem, item, TYPE_STRUCT, nested->name, 0, out)) return FALSE;
      out += slots;
    } else if (!ct_checked_expr(sem, item, field->type, out++)) return FALSE;
  }
  return TRUE;
}


internal b8 ct_call_target(struct Semantic* sem, struct Ast* expr) {
  if (expr->call.receiver || expr->call.indirect || !expr->call.callee)
    return sem_fail(sem, "comptime requires direct scalar function calls");
  if (atomic_op(expr->call.callee)) return sem_fail(sem, "atomic operations cannot execute at compile time");
  struct SemanticFunction* target = sem_find_function(sem, expr->call.callee);
  if (!target && strcmp(expr->call.callee, "cpu_supports") == 0)
    return sem_fail(sem, "CPU feature queries cannot execute at compile time");
  if (!target && strcmp(expr->call.callee, "select") == 0)
    return sem_fail(sem, "vector selection cannot execute at compile time");
  if (!target && strcmp(expr->call.callee, "shuffle") == 0)
    return sem_fail(sem, "vector shuffle cannot execute at compile time");
  if (!target && strcmp(expr->call.callee, "fma") == 0)
    return sem_fail(sem, "fma cannot execute at compile time");
  if (!target && math_intrinsic_op(expr->call.callee))
    return sem_fail(sem, "math intrinsic cannot execute at compile time");
  if (!target && vector_reduction_op(expr->call.callee))
    return sem_fail(sem, "vector reduction cannot execute at compile time");
  if (!target && vector_memory_op(expr->call.callee))
    return sem_fail(sem, "vector memory operation cannot execute at compile time");
  if (!target || (sem_find_local(sem, expr->call.callee) &&
      type_is_callback(sem_find_local(sem, expr->call.callee)->type)))
    return sem_fail(sem, "comptime requires a defined Ultima function");
  struct Ast* fn = target->declaration;
  if (fn->function.cpu_features) return sem_fail(sem, "@cpu functions cannot execute at compile time");
  if (!sem_resolve_signature(sem, fn)) return FALSE;
  if (!fn->function.body || fn->function.is_external || fn->function.method_owner)
    return sem_fail(sem, "comptime requires a defined Ultima function");
  if (fn->function.return_shape < 0 || (!ct_type(fn->function.return_type) && fn->function.return_type != TYPE_STRUCT))
    return sem_fail(sem, "comptime requires a scalar function result");
  for (int i = 0; i < fn->function.parameter_count; i++) {
    struct Parameter* param = &fn->function.parameters[i];
    if (param->array_length || (!ct_type(param->type) && param->type != TYPE_STRUCT))
      return sem_fail(sem, "comptime requires scalar function parameters or by-value structs");
  }
  return TRUE;
}

internal b8 ct_validate(struct Semantic* sem, struct Ast* expr) {
  sem->active_span = expr->span;
  sem_lower_target(sem, expr);
  switch (expr->kind) {
    case AST_INT: case AST_FLOAT: case AST_BOOL: case AST_CHAR: case AST_COMPTIME_VALUE:
      return TRUE;
    case AST_IDENT: {
      struct SemanticLocal* local = sem_find_local(sem, expr->name);
      if (!local || (!local->immutable && (!sem->ct_frame || local < sem->locals + sem->global_count)) || local->persistent || local->array_length || !ct_type(local->type))
        return sem_fail(sem, "comptime currently requires constant expressions or scalar frame locals");
      return TRUE;
    }
    case AST_INDEX: case AST_FIELD:
      if (expr->kind == AST_FIELD && expr->field.base->kind == AST_IDENT && sem_enum_name(sem, expr->field.base->name))
        return sem_fail(sem, "unknown enum member: %s.%s", expr->field.base->name, expr->field.field);
      if (!sem->ct_frame && !sem_const_root(sem, expr)) return sem_fail(sem, "comptime aggregate requires an automatic frame local or constant");
      if (expr->kind == AST_INDEX) return ct_validate(sem, expr->index.offset) &&
        (expr->index.base->kind == AST_IDENT || ct_validate(sem, expr->index.base));
      return expr->field.base->kind == AST_IDENT || ct_validate(sem, expr->field.base);
    case AST_CALL:
      if (!ct_call_target(sem, expr)) return FALSE;
      {
        struct Ast* fn = sem_find_function(sem, expr->call.callee)->declaration;
        if (expr->call.arg_count != fn->function.parameter_count)
          return sem_fail(sem, "incorrect comptime function argument count");
        for (int i = 0; i < expr->call.arg_count; i++)
          if (fn->function.parameters[i].type != TYPE_STRUCT && !ct_validate(sem, expr->call.args[i])) return FALSE;
        return TRUE;
      }
    case AST_SIZE: case AST_ALIGNMENT: case AST_OFFSET:
      return sem_check_type_query(sem, expr);
    case AST_COMPTIME:
      return ct_validate(sem, expr->comptime.operand);
    case AST_CAST:
      if (expr->type_expr.reinterpret_bits)
        return sem_fail(sem, "bitcast cannot execute at compile time");
      if (expr->type_expr.shape || (!type_is_numeric(expr->type_expr.type) && !type_is_enum(expr->type_expr.type)))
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
    double x = ct_real(a), y = ct_real(b);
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
    *out = ct_real_bits(value);
    return TRUE;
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

internal b8 ct_eval(struct Semantic* sem, struct Ast* expr, enum TypeKind expected, u64* out) {
  if (!ct_step(sem, expr->span)) return FALSE;
  if (!ct_type(expected)) {
    sem->active_span = expr->span;
    return sem_fail(sem, "unsupported comptime result type");
  }
  u64 a, b, bits;
  enum TypeKind actual, left_type, right_type;
  switch (expr->kind) {
    case AST_INT:
      if (type_is_float(expected)) {
        double value = expected == TYPE_R32 ? (double)(float)expr->integer_magnitude
                                           : (double)expr->integer_magnitude;
        *out = ct_real_bits(expr->integer_negative ? -value : value);
        return TRUE;
      }
      bits = expr->integer_negative ? 0ULL - expr->integer_magnitude : expr->integer_magnitude;
      break;
    case AST_FLOAT:
      *out = ct_real_bits(expected == TYPE_R32 ? (double)(float)expr->float_value : expr->float_value);
      return TRUE;
    case AST_IDENT: {
      struct SemanticLocal* local = sem_find_local(sem, expr->name);
      if (!local || (!local->immutable && (!sem->ct_frame || local < sem->locals + sem->global_count)) || local->persistent || local->array_length || !ct_type(local->type))
        return sem_fail(sem, "comptime cannot access runtime memory");
      return ct_convert_value(sem, local->ct_bits, local->type, expected, out);
    }
    case AST_INDEX: case AST_FIELD: {
      const char* name; i64 shape; u64* data;
      if (!ct_place(sem, expr, &actual, &name, &shape, &data)) return FALSE;
      if (shape || !ct_type(actual)) return sem_fail(sem, "comptime requires scalar element");
      return ct_convert_value(sem, *data, actual, expected, out);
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
    case AST_COMPTIME_VALUE:
      return ct_convert_value(sem, expr->comptime.bits, expr->comptime.type, expected, out);
    case AST_CAST:
      if (expr->type_expr.reinterpret_bits)
        return sem_fail(sem, "bitcast cannot execute at compile time");
      actual = expr->type_expr.type;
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
        *out = ct_real_bits(-ct_real(a));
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
        actual = left_type == right_type && (left_type == TYPE_BOOL || left_type == TYPE_CHAR || type_is_enum(left_type))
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
internal struct Ast* ct_materialize(struct Semantic* sem, struct SourceSpan span, enum TypeKind type, const char* name, i64 shape, u64** data);

internal b8 sem_const_decl(struct Semantic* sem, struct Ast* stmt) {
  struct Ast* expr = stmt->var_decl.value;
  enum TypeKind type = stmt->var_decl.type;
  u64 budget = 100000, bits = 0;
  u64* previous_steps = sem->ct_steps;
  b8 previous_frame = sem->ct_frame;
  struct CtAllocation* allocations = NULL;
  struct CtAllocation** previous_allocations = sem->ct_allocations;
  if (!previous_steps) { sem->ct_steps = &budget; sem->ct_allocations = &allocations; }
  sem->ct_frame = FALSE;
  i64 length = stmt->var_decl.length;
  const char* name = NULL;
  b8 valid = TRUE;
  if (stmt->var_decl.constant_data) {
    name = stmt->var_decl.struct_name;
  } else {
    if (stmt->var_decl.length_expr) {
      u64 bound;
      valid = sem_layout_integer(sem, stmt->var_decl.length_expr, INT64_MAX,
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
          if (fn->function.return_shape > 0 || fn->function.return_type == TYPE_STRUCT) {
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
        valid = sem_resolve_place(sem, operand, &actual, &actual_name, &shape);
        if (valid && (shape > 0 || actual == TYPE_STRUCT)) {
          type = actual; length = shape; name = actual_name;
        }
      }
    }
    if (valid && (length > 0 || type == TYPE_STRUCT)) {
      u64 count;
      valid = sem_check_array_size(sem, type, name, length) && ct_slots(sem, type, name, length, &count);
      u64* data = valid ? ct_alloc(sem, count) : NULL;
      struct Ast* operand = expr->kind == AST_COMPTIME ? expr->comptime.operand : expr;
      valid = data && ct_aggregate(sem, operand, type, name, length, data);
      if (valid) {
        u64* cursor = data;
        struct Ast* folded = ct_materialize(sem, stmt->span, type, name, length, &cursor);
        u64* saved = folded ? sem_alloc(sem, (size_t)count * sizeof(u64)) : NULL;
        if (!saved) valid = sem_fail(sem, "out of memory materializing const aggregate");
        else {
          memcpy(saved, data, (size_t)count * sizeof(u64));
          stmt->var_decl.constant_data = saved;
          *expr = *folded; sem_release(sem, folded);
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
  ct_free_allocations(allocations);
  if (!valid) return FALSE;
  sem->active_span = stmt->span;
  if (!sem_add_local(sem, stmt->var_decl.name, type)) return FALSE;
  struct SemanticLocal* local = &sem->locals[sem->locals_count - 1];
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

enum CtFlow { CT_NORMAL, CT_RETURN, CT_BREAK, CT_CONTINUE };

internal b8 sem_select_condition(struct Semantic* sem, struct Ast* condition, b8* result);
internal b8 sem_select_statement(struct Semantic* sem, struct Ast* stmt);
internal b8 sem_check_stmt(struct Semantic* sem, struct Ast* stmt);
internal b8 ct_stmt(struct Semantic* sem, struct Ast* stmt, enum CtFlow* flow, u64* out);

internal b8 ct_scoped_stmt(struct Semantic* sem, struct Ast* stmt, enum CtFlow* flow, u64* out) {
  int count = sem->locals_count, start = sem->scope_start;
  sem->scope_start = count;
  b8 valid = ct_stmt(sem, stmt, flow, out);
  sem->locals_count = count;
  sem->scope_start = start;
  return valid;
}

internal b8 ct_assign(struct Semantic* sem, struct Ast* stmt) {
  struct SemanticLocal* local = sem_find_local(sem, stmt->assign.name);
  if (local && local->immutable)
    return sem_fail(sem, "cannot modify constant: %s", local->name);
  if (local && local->ct_data && local >= sem->locals + sem->global_count && !local->persistent && !local->borrowed) {
    if (stmt->assign.op != ASSIGN_SET) return sem_fail(sem, "comptime aggregate assignment requires '='");
    u64 count;
    if (!ct_slots(sem, local->type, local->struct_name, local->array_length, &count)) return FALSE;
    u64* tmp = ct_alloc(sem, count);
    if (!tmp || !ct_aggregate(sem, stmt->assign.value, local->type, local->struct_name, local->array_length, tmp)) return FALSE;
    memcpy(local->ct_data, tmp, (size_t)count * sizeof(u64));
    return TRUE;
  }
  if (!local || local < sem->locals + sem->global_count || local->persistent ||
      local->array_length || !ct_type(local->type))
    return sem_fail(sem, "comptime assignment requires a mutable scalar frame local");
  if (!sem_check_stmt(sem, stmt)) return FALSE;
  enum TypeKind type = local->type, amount_type = type;
  enum AssignOp op = stmt->assign.op;
  u64 amount, result;
  if (assign_is_shift(op) && !sem_infer_expr(sem, stmt->assign.value, &amount_type)) return FALSE;
  if (stmt->assign.value) {
    if (!ct_checked_expr(sem, stmt->assign.value, amount_type, &amount)) return FALSE;
  } else amount = type_is_float(type) ? ct_real_bits(1.0) : 1;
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

internal b8 ct_loop(struct Semantic* sem, struct Ast* stmt, enum CtFlow* flow, u64* out) {
  b8 is_for = stmt->kind == AST_FOR;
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
    if (condition && !ct_checked_expr(sem, condition, TYPE_BOOL, &test)) {
      valid = FALSE;
      break;
    }
    if (!test) break;
    valid = ct_scoped_stmt(sem, body, flow, out);
    if (!valid || *flow == CT_RETURN) break;
    if (*flow == CT_BREAK) { *flow = CT_NORMAL; break; }
    // Continue in a for loop still executes its increment.
    *flow = CT_NORMAL;
    if (is_for && stmt->for_stmt.increment)
      valid = ct_stmt(sem, stmt->for_stmt.increment, flow, out);
  }
  sem->loop_depth--;
  sem->locals_count = count;
  sem->scope_start = start;
  return valid;
}

internal b8 ct_stmt(struct Semantic* sem, struct Ast* stmt, enum CtFlow* flow, u64* out) {
  if (!ct_step(sem, stmt->span)) return FALSE;
  switch (stmt->kind) {
    case AST_CONST_DECL: return sem_const_decl(sem, stmt);
    case AST_RETURN:
      if (!stmt->return_value) return sem_fail(sem, "comptime requires a scalar return value");
      if (sem->ct_result) {
        if (!ct_aggregate(sem, stmt->return_value, sem->return_type, sem->return_struct_name, sem->return_shape, sem->ct_result)) return FALSE;
      } else if (!ct_checked_expr(sem, stmt->return_value, sem->return_type, out)) return FALSE;
      *flow = CT_RETURN;
      return TRUE;
    case AST_VAR_DECL: {
      if (stmt->persistent_storage || !ct_type(stmt->var_decl.type))
        return sem_fail(sem, "comptime requires nonpersistent scalar locals");
      u64 bits;
      if (!ct_checked_expr(sem, stmt->var_decl.value, stmt->var_decl.type, &bits) ||
          !sem_add_local(sem, stmt->var_decl.name, stmt->var_decl.type)) return FALSE;
      sem->locals[sem->locals_count - 1].ct_bits = bits;
      return TRUE;
    }
    case AST_ARRAY_DECL: case AST_STRUCT_VAR_DECL: {
      if (stmt->persistent_storage) return sem_fail(sem, "comptime requires nonpersistent aggregate locals");
      int before = sem->locals_count;
      if (!sem_check_stmt(sem, stmt)) return FALSE;
      struct SemanticLocal local = sem->locals[before];
      sem->locals_count = before;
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
      if (!ct_aggregate(sem, init ? init : &literal, local.type, local.struct_name, local.array_length, local.ct_data)) return FALSE;
      sem->locals[sem->locals_count++] = local;
      return TRUE;
    }
    case AST_INDEX_ASSIGN: case AST_FIELD_ASSIGN: {
      struct Ast target = {0}; target.span = stmt->span;
      struct Ast* value;
      if (stmt->kind == AST_INDEX_ASSIGN) {
        target.kind = AST_INDEX; target.index.base = stmt->index_assign.base; target.index.offset = stmt->index_assign.offset;
        value = stmt->index_assign.value;
      } else {
        target.kind = AST_FIELD; target.field.base = stmt->field_assign.base; target.field.field = stmt->field_assign.field;
        value = stmt->field_assign.value;
      }
      enum TypeKind type; const char* name; i64 shape; u64* data;
      if (!sem_check_stmt(sem, stmt) || !ct_place(sem, &target, &type, &name, &shape, &data)) return FALSE;
      if (type == TYPE_STRUCT) {
        u64 count;
        if (!ct_slots(sem, type, name, shape, &count)) return FALSE;
        u64* tmp = ct_alloc(sem, count);
        if (!tmp || !ct_aggregate(sem, value, type, name, shape, tmp)) return FALSE;
        memcpy(data, tmp, (size_t)count * sizeof(u64)); return TRUE;
      }
      return ct_checked_expr(sem, value, type, data);
    }
    case AST_ASSIGN: return ct_assign(sem, stmt);
    case AST_FOR: case AST_WHILE: return ct_loop(sem, stmt, flow, out);
    case AST_BREAK:
      if (!sem->loop_depth) return sem_fail(sem, "break outside loop");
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
      b8 valid = TRUE;
      for (int i = 0; i < stmt->block.count && valid && *flow == CT_NORMAL; i++)
        valid = ct_stmt(sem, stmt->block.statements[i], flow, out);
      sem->locals_count = count;
      sem->scope_start = start;
      return valid;
    }
    default:
      return sem_fail(sem, "unsupported statement in comptime function");
  }
}

internal b8 ct_call(struct Semantic* sem, struct Ast* expr, enum TypeKind expected, u64* out) {
  return ct_call_impl(sem, expr, expected, out, NULL);
}

internal b8 ct_call_impl(struct Semantic* sem, struct Ast* expr, enum TypeKind expected, u64* out, u64* aggregate) {
  sem->active_span = expr->span;
  if (!ct_call_target(sem, expr)) return FALSE;
  if (sem->ct_depth >= 64) return sem_fail(sem, "comptime call depth limit exceeded");
  struct Ast* fn = sem_find_function(sem, expr->call.callee)->declaration;
  if (!!aggregate != (fn->function.return_shape > 0 || fn->function.return_type == TYPE_STRUCT))
    return sem_fail(sem, "comptime aggregate result requires an aggregate context");
  if (expr->call.arg_count != fn->function.parameter_count)
    return sem_fail(sem, "incorrect comptime function argument count");
  // Keep the caller's lexical scope isolated. Compiler-side storage only;
  // this frame never appears in the compiled program.
  struct Semantic* frame = malloc(sizeof(*frame));
  if (!frame) return sem_fail(sem, "out of memory creating comptime frame");
  *frame = *sem;
  frame->locals_count = frame->scope_start = frame->global_count;
  frame->method_owner = NULL;
  frame->return_type = fn->function.return_type;
  frame->return_shape = fn->function.return_shape;
  frame->return_struct_name = NULL;
  frame->ct_result = aggregate;
  if (fn->function.return_type == TYPE_STRUCT) {
    struct StructDef* def = sem_resolve_struct(sem, fn->function.return_struct_name, fn->function.return_struct_tagged);
    if (!def) { free(frame); return FALSE; }
    frame->return_struct_name = def->name;
  }
  frame->ct_frame = TRUE;
  frame->ct_depth++;
  frame->loop_depth = 0;
  b8 valid = TRUE;
  enum CtFlow flow = CT_NORMAL;
  u64 bits = 0;
  for (int i = 0; i < fn->function.parameter_count && valid; i++) {
    struct Parameter* param = &fn->function.parameters[i];
    if (param->type == TYPE_STRUCT) {
      struct StructDef* def = sem_resolve_struct(sem, param->struct_name, param->struct_tagged);
      u64 count;
      valid = def && ct_slots(sem, TYPE_STRUCT, def->name, 0, &count);
      u64* data = valid ? ct_alloc(sem, count) : NULL;
      valid = data && ct_aggregate(sem, expr->call.args[i], TYPE_STRUCT, def->name, 0, data) &&
              sem_add_local(frame, param->name, TYPE_STRUCT);
      if (valid) {
        frame->locals[frame->locals_count - 1].ct_data = data;
        frame->locals[frame->locals_count - 1].struct_name = def->name;
      }
    } else {
      valid = ct_checked_expr(sem, expr->call.args[i], param->type, &bits) &&
              sem_add_local(frame, param->name, param->type);
      if (valid) frame->locals[frame->locals_count - 1].ct_bits = bits;
    }
  }
  struct Ast* body = fn->function.body;
  for (int i = 0; i < body->block.count && valid && flow == CT_NORMAL; i++)
    valid = ct_stmt(frame, body->block.statements[i], &flow, &bits);
  if (valid && flow != CT_RETURN) valid = sem_fail(frame, "comptime function did not return a value");
  free(frame);
  if (!valid) return FALSE;
  sem->active_span = expr->span;
  return aggregate ? TRUE : ct_convert_value(sem, bits, fn->function.return_type, expected, out);
}

internal struct Ast* ct_materialize(struct Semantic* sem, struct SourceSpan span, enum TypeKind type, const char* name, i64 shape, u64** data) {
  struct Ast* expr = sem_alloc(sem, sizeof(*expr));
  if (!expr) { sem_fail(sem, "out of memory materializing comptime aggregate"); return NULL; }
  expr->span = span;
  if (shape > 0 || type == TYPE_STRUCT) {
    struct StructDef* def = type == TYPE_STRUCT ? sem_find_struct(sem, name) : NULL;
    int count = shape > 0 ? (int)shape : def->field_count;
    expr->kind = shape > 0 ? AST_ARRAY_LITERAL : AST_STRUCT_LITERAL;
    expr->struct_literal.count = count;
    expr->struct_literal.nominal_name = name;
    expr->struct_literal.values = sem_alloc(sem, (size_t)count * sizeof(struct Ast*));
    if (!expr->struct_literal.values) { sem_release(sem, expr); sem_fail(sem, "out of memory materializing comptime aggregate"); return NULL; }
    for (int i = 0; i < count; i++) {
      enum TypeKind member_type = type; const char* member_name = name;
      if (!shape) {
        struct StructField* field = &def->fields[i]; member_type = field->type;
        member_name = member_type == TYPE_STRUCT ? sem_resolve_struct(sem, field->struct_name, field->struct_tagged)->name : NULL;
      }
      expr->struct_literal.values[i] = ct_materialize(sem, span, member_type, member_name, 0, data);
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
  struct CtAllocation* allocations = NULL;
  struct CtAllocation** previous_allocations = sem->ct_allocations;
  b8 previous_frame = sem->ct_frame;
  if (!previous_steps) { sem->ct_steps = &budget; sem->ct_allocations = &allocations; }
  sem->ct_frame = FALSE;
  b8 valid = ct_slots(sem, type, name, length, &count);
  u64* data = valid ? ct_alloc(sem, count) : NULL;
  valid = data && ct_aggregate(sem, expr->comptime.operand, type, name, length, data);
  if (valid) {
    struct Ast* folded = ct_materialize(sem, expr->span, type, name, length, &data);
    if (folded) { *expr = *folded; sem_release(sem, folded); }
    else valid = FALSE;
  }
  sem->ct_frame = previous_frame; sem->ct_steps = previous_steps; sem->ct_allocations = previous_allocations;
  ct_free_allocations(allocations);
  return valid;
}

internal b8 sem_comptime(struct Semantic* sem, struct Ast* expr, enum TypeKind* result) {
  struct Ast* operand = expr->comptime.operand;
  u64 budget = 100000, bits = 0;
  u64* previous_steps = sem->ct_steps;
  b8 previous_frame = sem->ct_frame;
  struct CtAllocation* allocations = NULL;
  struct CtAllocation** previous_allocations = sem->ct_allocations;
  if (!previous_steps) { sem->ct_steps = &budget; sem->ct_allocations = &allocations; }
  // An explicit comptime expression in a runtime function cannot capture
  // parameters, even if that function happens to be called at comptime.
  sem->ct_frame = FALSE;
  b8 valid = ct_validate(sem, operand) && sem_infer_expr(sem, operand, result);
  if (valid && !ct_type(*result)) {
    sem->active_span = expr->span;
    valid = sem_fail(sem, "unsupported comptime result type");
  }
  if (valid) valid = sem_check_expr(sem, operand, *result) && ct_eval(sem, operand, *result, &bits);
  sem->ct_frame = previous_frame;
  sem->ct_steps = previous_steps;
  sem->ct_allocations = previous_allocations;
  ct_free_allocations(allocations);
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
  if (lanes < 2 || lanes > 64 || (lanes & (lanes - 1)) || lanes * width > 512)
    return sem_fail(sem, "shuffle result lane count must be a power of two, at least 2, with total width at most 512 bits");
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
  if (!type_is_integer(type) || ct_negative(bits, type) || !bits || bits > limit)
    return sem_fail(sem, "%s", message);
  *out = bits;
  return TRUE;
}

internal b8 sem_check_vector_memory(struct Semantic* sem, struct Ast* call) {
  if (call->call.vector_memory_alignment) return TRUE;
  b8 store = strcmp(call->call.callee, "vector_store_aligned") == 0 ||
             strcmp(call->call.callee, "vector_store_unaligned") == 0;
  b8 aligned = strcmp(call->call.callee, "vector_load_aligned") == 0 ||
               strcmp(call->call.callee, "vector_store_aligned") == 0;
  int count = aligned ? 3 : 2;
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
    if (!sem_layout_integer(sem, call->call.args[1], 64,
        "vector load lane count must be a positive compile-time integer at most 64", &lanes)) return FALSE;
    unsigned width = type_is_float(element) ? (element == TYPE_R32 ? 32 : 64) : (unsigned)type_width(element);
    if (lanes < 2 || (lanes & (lanes - 1)) || lanes * width > 512)
      return sem_fail(sem, "vector load lane count must be a power of two, at least 2, with total width at most 512 bits");
    vector = type_vector(element, (unsigned)lanes);
  }
  if (length > 0 && (u64)length < lanes)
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
  call->call.signature->function.return_type = store ? TYPE_VOID : vector;
  call->call.signature->function.nodiscard = !store;
  call->call.vector_memory_type = vector;
  call->call.vector_memory_alignment = (unsigned)alignment;
  return TRUE;
}

internal b8 sem_resolve_signature_bound(struct Semantic* sem, enum TypeKind type,
    const char* name, b8 tagged, struct Ast* expr, i64* length) {
  if (!expr) return TRUE;
  u64 value;
  if (!sem_layout_integer(sem, expr, INT64_MAX,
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
  struct Semantic* scope = malloc(sizeof(*scope));
  if (!scope) return sem_fail(sem, "out of memory resolving function signature");
  *scope = *sem;
  scope->locals_count = scope->scope_start = scope->global_count;
  scope->method_owner = NULL;
  scope->ct_frame = FALSE;
  b8 ok = sem_resolve_signature_bound(scope, fn->function.return_type,
    fn->function.return_struct_name, fn->function.return_struct_tagged,
    fn->function.return_length_expr, &fn->function.return_shape);
  for (int i = 0; ok && i < fn->function.parameter_count; i++) {
    struct Parameter* param = &fn->function.parameters[i];
    ok = sem_resolve_signature_bound(scope, param->type, param->struct_name,
      param->struct_tagged, param->length_expr, &param->array_length);
  }
  free(scope);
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

internal b8 sem_infer_expr(struct Semantic* sem, struct Ast* expr,
                           enum TypeKind* result) {
  sem->active_span = expr->span;
  sem_lower_implicit_field(sem, expr);
  sem_lower_scalar_constant(sem, expr);
  sem_lower_target(sem, expr);
  switch (expr->kind) {
    case AST_COMPTIME:
      return sem_comptime(sem, expr, result);
    case AST_COMPTIME_VALUE:
      *result = expr->comptime.type;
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
      if (!sem_resolve_place(sem, expr, result, &struct_name, &array_length)) return FALSE;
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
      enum TypeKind left;
      enum TypeKind right;
      if (!sem_infer_expr(sem, expr->binary.left, &left) ||
          !sem_infer_expr(sem, expr->binary.right, &right))
        return FALSE;

      if (type_is_vector(left) || type_is_vector(right)) {
        if (left != right || !type_is_vector(left))
          return sem_fail(sem, "vector operands require identical element types and lane counts");
        if (sem_comparison(expr->binary.op) && !type_is_mask(left)) {
          *result = type_mask(type_vector_lanes(left));
          return TRUE;
        }
        if (!vector_binary_allowed(left, expr->binary.op))
          return sem_fail(sem, "unsupported vector operator");
        *result = left;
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
                (type_is_enum(left) && left == right) ||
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
  if (type_is_vector(expected)) {
    if (expr->kind == AST_STRUCT_LITERAL) {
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
    case AST_COMPTIME:
    case AST_COMPTIME_VALUE:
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
      if (!sem_resolve_place(sem, expr, &actual, &struct_name, &array_length)) return FALSE;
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
          else if (type_is_enum(left) && left == right)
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
  sem->locals_count = previous_count;
  sem->scope_start = previous_start;
  return valid;
}

internal b8 sem_storage_constant(struct Semantic* sem, struct Ast* value) {
  if ((value->kind == AST_INDEX || value->kind == AST_FIELD) && sem_const_root(sem, value)) {
    enum TypeKind type; const char* name; i64 shape;
    if (!sem_resolve_place(sem, value, &type, &name, &shape)) return FALSE;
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

internal b8 sem_check_stmt(struct Semantic* sem, struct Ast* stmt) {
  sem->active_span = stmt->span;
  if ((stmt->kind == AST_VAR_DECL || stmt->kind == AST_ARRAY_DECL || stmt->kind == AST_STRUCT_VAR_DECL) &&
      !sem_resolve_alignment(sem, stmt)) return FALSE;
  switch (stmt->kind) {
    case AST_CONST_DECL: return sem_const_decl(sem, stmt);
    case AST_VAR_DECL:
      if (!sem_check_expr(sem, stmt->var_decl.value, stmt->var_decl.type) ||
          !sem_storage_initializer(sem, stmt, stmt->var_decl.value))
        return FALSE;
      sem->active_span = stmt->span;
      if (!sem_add_local(sem, stmt->var_decl.name, stmt->var_decl.type)) return FALSE;
      sem->locals[sem->locals_count - 1].persistent = stmt->persistent_storage;
      sem->locals[sem->locals_count - 1].thread_local_storage = stmt->thread_local_storage;
      return TRUE;

    case AST_STRUCT_VAR_DECL: {
      const char* name = stmt->struct_var.struct_name;
      struct StructDef* def = sem_resolve_struct(sem, name, stmt->struct_var.tagged);
      if (!def) return FALSE;
      if (stmt->struct_var.value) {
        if (!sem_check_struct_expr(sem, stmt->struct_var.value, def->name) ||
            !sem_storage_initializer(sem, stmt, stmt->struct_var.value))
          return FALSE;
      } else {
        if (!sem_check_struct_fields(sem, def,
              stmt->struct_var.values, stmt->struct_var.value_count))
          return FALSE;
        for (int i = 0; i < stmt->struct_var.value_count; i++)
          if (!sem_storage_initializer(sem, stmt, stmt->struct_var.values[i])) return FALSE;
      }
      sem->active_span = stmt->span;
      if (!sem_add_local(sem, stmt->struct_var.name, TYPE_STRUCT)) return FALSE;
      sem->locals[sem->locals_count - 1].struct_name = def->name;
      sem->locals[sem->locals_count - 1].persistent = stmt->persistent_storage;
      sem->locals[sem->locals_count - 1].thread_local_storage = stmt->thread_local_storage;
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
      if (length > 0) return sem_fail(sem, "whole-array field assignment is not supported yet");
      if (shape_is_pointer(length))
        return sem_check_pointer(sem, stmt->field_assign.value, field_type, struct_name, length);
      return field_type == TYPE_STRUCT
        ? sem_check_struct_expr(sem, stmt->field_assign.value, struct_name)
        : sem_check_expr(sem, stmt->field_assign.value, field_type);
    }

    case AST_ARRAY_DECL: {
      if (stmt->array_decl.length_expr) {
        u64 value;
        if (!sem_layout_integer(sem, stmt->array_decl.length_expr, INT64_MAX,
              "Array length must be a positive representable integer", &value)) return FALSE;
        stmt->array_decl.length = (i64)value;
        stmt->array_decl.length_expr = NULL;
        if (!stmt->array_decl.initializer && stmt->array_decl.value_count != stmt->array_decl.length)
          return sem_fail(sem, "Array initializer must have exactly the declared number of values");
      }
      struct StructDef* def = NULL;
      if (stmt->array_decl.type == TYPE_STRUCT) {
        def = sem_resolve_struct(sem,
          stmt->array_decl.struct_name, stmt->array_decl.tagged);
        if (!def) return FALSE;
      }
      if (!sem_check_array_size(sem, stmt->array_decl.type,
          def ? def->name : NULL, stmt->array_decl.length)) return FALSE;
      if (stmt->array_decl.initializer) {
        b8 valid = shape_is_pointer(stmt->array_decl.length)
          ? sem_check_pointer(sem, stmt->array_decl.initializer,
              stmt->array_decl.type, def ? def->name : NULL, stmt->array_decl.length)
          : sem_check_array_value(sem, stmt->array_decl.initializer,
              stmt->array_decl.type, def ? def->name : NULL, stmt->array_decl.length);
        if (!valid || !sem_storage_initializer(sem, stmt, stmt->array_decl.initializer)) return FALSE;
      }
      for (int i = 0; i < stmt->array_decl.value_count; i++) {
        b8 valid = def
          ? sem_check_struct_expr(sem, stmt->array_decl.values[i], def->name)
          : sem_check_expr(sem, stmt->array_decl.values[i], stmt->array_decl.type);
        if (!valid || !sem_storage_initializer(sem, stmt, stmt->array_decl.values[i])) return FALSE;
      }
      sem->active_span = stmt->span;
      if (!sem_add_array(sem, stmt->array_decl.name,
          stmt->array_decl.type, stmt->array_decl.length)) return FALSE;
      if (def) sem->locals[sem->locals_count - 1].struct_name = def->name;
      sem->locals[sem->locals_count - 1].persistent = stmt->persistent_storage;
      sem->locals[sem->locals_count - 1].thread_local_storage = stmt->thread_local_storage;
      return TRUE;
    }

    case AST_INDEX_ASSIGN: {
      struct Ast target = {0};
      target.kind = AST_INDEX;
      target.span = stmt->span;
      target.index.base = stmt->index_assign.base;
      target.index.offset = stmt->index_assign.offset;
      enum TypeKind element;
      const char* struct_name;
      i64 length;
      if (sem_const_root(sem, &target)) return sem_fail(sem, "cannot modify constant");
      if (!sem_resolve_place(sem, &target, &element, &struct_name, &length)) return FALSE;
      if (shape_is_pointer(length))
        return sem_check_pointer(sem, stmt->index_assign.value, element, struct_name, length);
      return element == TYPE_STRUCT
        ? sem_check_struct_expr(sem, stmt->index_assign.value, struct_name)
        : sem_check_expr(sem, stmt->index_assign.value, element);
    }

    case AST_ASSIGN: {
      if (sem->method_owner && !sem_has_lexical_local(sem, stmt->assign.name) &&
          sem_find_field(sem->method_owner, stmt->assign.name)) {
        if (stmt->assign.op != ASSIGN_SET)
          return sem_fail(sem, "compound assignment to a struct field is not supported");
        struct Ast target = {0};
        target.kind = AST_IDENT;
        target.span = stmt->span;
        target.name = stmt->assign.name;
        sem_lower_implicit_field(sem, &target);
        struct Ast* value = stmt->assign.value;
        stmt->kind = AST_FIELD_ASSIGN;
        stmt->field_assign.base = target.field.base;
        stmt->field_assign.field = target.field.field;
        stmt->field_assign.value = value;
        return sem_check_stmt(sem, stmt);
      }
      struct SemanticLocal* local = sem_find_local(sem, stmt->assign.name);
      if (!local)
        return sem_fail(sem, "unknown identifier: %s", stmt->assign.name);
      if (local->immutable) return sem_fail(sem, "cannot modify constant: %s", local->name);
      if (shape_is_pointer(local->array_length)) {
        if (stmt->assign.op == ASSIGN_SET)
          return sem_check_pointer(sem, stmt->assign.value, local->type, local->struct_name, local->array_length);
        if (local->type == TYPE_VOID && local->array_length == ARRAY_RAW_POINTER)
          return sem_fail(sem, "pointer arithmetic requires a complete pointed-to type");
        if (stmt->assign.op == ASSIGN_INC || stmt->assign.op == ASSIGN_DEC) return TRUE;
        if (stmt->assign.op != ASSIGN_ADD && stmt->assign.op != ASSIGN_SUB)
          return sem_fail(sem, "invalid pointer update");
        enum TypeKind offset;
        if (!sem_infer_expr(sem, stmt->assign.value, &offset)) return FALSE;
        if (!type_is_integer(offset)) return sem_fail(sem, "pointer offset must be an integer");
        return sem_check_expr(sem, stmt->assign.value, offset);
      }
      if (local->array_length) {
        if (stmt->assign.op != ASSIGN_SET)
          return sem_fail(sem, "whole-array assignment requires '='");
        return sem_check_array_value(sem, stmt->assign.value, local->type,
                                     local->struct_name, local->array_length);
      }
      if (local->type == TYPE_STRUCT) {
        if (stmt->assign.op != ASSIGN_SET)
          return sem_fail(sem, "compound assignment requires numeric type: %s", stmt->assign.name);
        return sem_check_struct_expr(sem, stmt->assign.value, local->struct_name);
      }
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
          sem->locals_count = previous_count;
          sem->scope_start = previous_start;
          return FALSE;
        }
      }
      sem->locals_count = previous_count;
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

    case AST_WHILE:
      if (!sem_check_expr(sem, stmt->while_stmt.condition, TYPE_BOOL))
        return FALSE;
      sem->loop_depth++;
      b8 valid = sem_check_scoped(sem, stmt->while_stmt.body);
      sem->loop_depth--;
      return valid;

    case AST_FOR: {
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
      sem->locals_count = previous_count;
      sem->scope_start = previous_start;
      return valid;
    }

    case AST_BREAK:
      return sem->loop_depth > 0 || sem_fail(sem, "break outside loop");

    case AST_CONTINUE:
      return sem->loop_depth > 0 || sem_fail(sem, "continue outside loop");

    default:
      return sem_fail(sem, "stmt kind not supported: %d", stmt->kind);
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

b8 semantic_analyze(struct Ast* program) {
  return semantic_analyze_unit(program, TRUE);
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

b8 semantic_analyze_unit(struct Ast* program, b8 require_main) {
  return semantic_analyze_unit_with_layout(program, require_main, NULL, NULL);
}

internal b8 sem_analyze(struct Ast* program, b8 require_main,
                       SemanticLayoutQuery query, void* context,
                       struct Ast* condition, b8* selected,
                       struct PrefixAllocation** prefix_allocations) {
  struct Semantic sem = {0};
  sem.prefix_allocations = prefix_allocations;
  sem.layout_query = query;
  sem.layout_context = context;
  b8 found_main = FALSE;
  sem.struct_defs = program ? program->function.struct_defs : NULL;
  sem.callbacks = program ? program->function.callbacks : NULL;
  sem.enums = program ? program->function.enums : NULL;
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
    for (struct StructDef* previous = sem.struct_defs; previous != def; previous = previous->next) {
      if (strcmp(previous->name, def->name) == 0)
        return sem_fail(&sem, "duplicate struct: %s", def->name);
      if (def->alias && previous->alias && strcmp(previous->alias, def->alias) == 0)
        return sem_fail(&sem, "duplicate struct alias: %s", def->alias);
    }
    if (def->alias && strcmp(def->alias, "print") == 0)
      return sem_fail(&sem, "reserved struct alias: print");
    if (strcmp(def->name, "print") == 0)
      return sem_fail(&sem, "reserved struct name: print");
  }

  int layout_state[128] = {0};
  for (struct StructDef* def = sem.struct_defs; def; def = def->next)
    if (!sem_check_struct_layout(&sem, def, layout_state)) return FALSE;

  for (struct StructDef* def = sem.struct_defs; def; def = def->next) {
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
    if (strcmp(fn->function.name, "print") == 0 ||
        sem_find_struct(&sem, fn->function.name) ||
        sem_find_struct_alias(&sem, fn->function.name) || sem_callback_name(&sem, fn->function.name) || sem_enum_name(&sem, fn->function.name))
      return sem_fail(&sem, "duplicate function: %s", fn->function.name);

    if (fn->function.method_owner) {
      struct StructDef* owner = sem_find_struct(&sem, fn->function.method_owner);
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
    struct SemanticFunction* previous = sem_find_function(&sem, fn->function.name);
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
      if (sem.function_count == 128) return sem_fail(&sem, "too many functions");
      sem.functions[sem.function_count++] = (struct SemanticFunction){fn->function.name, fn};
    }
  }
  if (require_main && !found_main) {
    sem.active_span = program ? program->span : (struct SourceSpan){1, 1, 1};
    return sem_fail(&sem, "missing main function");
  }

  // File-scope storage is visible in every function; initializers are constant.
  for (struct Ast* decl = program->function.globals; decl; decl = decl->storage_next) {
    const char* name = (decl->kind == AST_VAR_DECL || decl->kind == AST_CONST_DECL) ? decl->var_decl.name :
      decl->kind == AST_ARRAY_DECL ? decl->array_decl.name : decl->struct_var.name;
    sem.active_span = decl->span;
    if (strcmp(name, "print") == 0 || sem_find_function(&sem, name) ||
        sem_find_struct_alias(&sem, name) || sem_callback_name(&sem, name) || sem_enum_name(&sem, name))
      return sem_fail(&sem, "duplicate file-scope name: %s", name);
    if (!sem_check_stmt(&sem, decl)) return FALSE;
    sem.global_count = sem.locals_count;
  }

  if (condition) return sem_select_condition(&sem, condition, selected);

  // Resolve every signature against file-scope constants, then compare all
  // prototypes with the canonical declaration. Calls from earlier initializers
  // may already have resolved individual signatures on demand.
  for (struct Ast* fn = program; fn; fn = fn->function.next) {
    if (!fn->function.name) continue;
    if (!sem_resolve_signature(&sem, fn)) return FALSE;
    if (fn->function.cpu_features && !sem_cpu_boundary_safe(fn)) {
      sem.active_span = fn->span;
      return sem_fail(&sem, "@cpu functions require scalar or pointer call boundaries");
    }
    struct SemanticFunction* canonical = sem_find_function(&sem, fn->function.name);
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
    sem.specialized_body = fn->function.cpu_features != NULL;
    sem.method_owner = fn->function.method_owner ? sem_find_struct(&sem, fn->function.method_owner) : NULL;
    sem.locals_count = sem.global_count;
    sem.scope_start = sem.global_count;
    sem.loop_depth = 0;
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
      sem.locals[sem.locals_count - 1].borrowed = param->array_length != 0;
      if (param->type == TYPE_STRUCT) {
        struct StructDef* def = sem_resolve_struct(&sem,
          param->struct_name, param->struct_tagged);
        if (!def) return FALSE;
        sem.locals[sem.locals_count - 1].struct_name = def->name;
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
                                    SemanticLayoutQuery query, void* context) {
  return sem_analyze(program, require_main, query, context, NULL, NULL, NULL);
}

// Conditional selection must not lower the real program's still-unresolved AST.
// Copy the parsed prefix, including all mutable child arrays and function bodies.
internal void* prefix_copy(struct PrefixAllocation** allocations, const void* source, size_t size) {
  struct PrefixAllocation* entry = malloc(sizeof(*entry) + size);
  if (!entry) { fprintf(stderr, "out of memory copying conditional prefix\n"); exit(1); }
  entry->next = *allocations;
  *allocations = entry;
  void* data = entry + 1;
  if (source) memcpy(data, source, size); else memset(data, 0, size);
  return data;
}

internal struct Ast* prefix_ast(struct PrefixAllocation** allocations, struct Ast* src);
internal struct Ast** prefix_values(struct PrefixAllocation** allocations, struct Ast** src, int count, int capacity) {
  if (!src) return NULL;
  struct Ast** dst = prefix_copy(allocations, NULL, sizeof(*dst) * (size_t)capacity);
  for (int i = 0; i < count; i++) dst[i] = prefix_ast(allocations, src[i]);
  return dst;
}

internal struct Ast* prefix_ast(struct PrefixAllocation** allocations, struct Ast* src) {
  if (!src) return NULL;
  struct Ast* dst = prefix_copy(allocations, src, sizeof(*dst));
#define CHILD(field) dst->field = prefix_ast(allocations, src->field)
#define VALUES(field, count, capacity) dst->field = prefix_values(allocations, src->field, src->count, capacity)
  switch (src->kind) {
    case AST_INDEX: CHILD(index.base); CHILD(index.offset); break;
    case AST_UNARY: CHILD(unary.operand); break;
    case AST_BINARY: CHILD(binary.left); CHILD(binary.right); break;
    case AST_COMPTIME: CHILD(comptime.operand); break;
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
      VALUES(call.args, call.arg_count, src->call.arg_count > 32 ? src->call.arg_count : 32); break;
    case AST_RETURN: CHILD(return_value); break;
    case AST_IF: case AST_COMPTIME_IF:
      CHILD(if_stmt.condition); CHILD(if_stmt.then_branch); CHILD(if_stmt.else_branch); break;
    case AST_WHILE: CHILD(while_stmt.condition); CHILD(while_stmt.body); break;
    case AST_FOR: CHILD(for_stmt.initializer); CHILD(for_stmt.condition); CHILD(for_stmt.increment); CHILD(for_stmt.body); break;
    case AST_BLOCK: VALUES(block.statements, block.count, src->block.count); break;
    case AST_FUNCTION:
      CHILD(function.body); CHILD(function.return_length_expr);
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
  struct PrefixAllocation* allocations = NULL;
  struct Ast* root = prefix_ast(&allocations, prefix);
  struct Ast** next = &root->function.next;
  for (struct Ast* fn = prefix->function.next; fn; fn = fn->function.next) {
    *next = prefix_ast(&allocations, fn); next = &(*next)->function.next;
  }
  *next = NULL;
  next = &root->function.globals;
  for (struct Ast* decl = prefix->function.globals; decl; decl = decl->storage_next) {
    *next = prefix_ast(&allocations, decl); next = &(*next)->storage_next;
  }
  *next = NULL;
  struct StructDef** def_next = &root->function.struct_defs;
  for (struct StructDef* def = prefix->function.struct_defs; def; def = def->next) {
    struct StructDef* copy = prefix_copy(&allocations, def, sizeof(*copy));
    copy->fields = prefix_copy(&allocations, def->fields, sizeof(*def->fields) * (size_t)def->field_count);
    copy->constants = prefix_copy(&allocations, def->constants, sizeof(*def->constants) * (size_t)def->constant_count);
    for (int i = 0; i < def->constant_count; i++) copy->constants[i].value = prefix_ast(&allocations, def->constants[i].value);
    *def_next = copy; def_next = &copy->next;
  }
  *def_next = NULL;
  struct CallbackType** cb_next = &root->function.callbacks;
  for (struct CallbackType* cb = prefix->function.callbacks; cb; cb = cb->next) {
    struct CallbackType* copy = prefix_copy(&allocations, cb, sizeof(*copy));
    copy->signature = prefix_ast(&allocations, cb->signature);
    *cb_next = copy; cb_next = &copy->next;
  }
  *cb_next = NULL;
  b8 valid = sem_analyze(root, FALSE, query, context, prefix_ast(&allocations, condition), selected, &allocations);
  while (allocations) {
    struct PrefixAllocation* next_allocation = allocations->next;
    free(allocations); allocations = next_allocation;
  }
  return valid;
}
