#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "semantic.h"
#include "integer.h"
#include "numeric.h"

// Semantic analysis only reads the AST. It does not depend on LLVM.
// Keep this phase separate so the editor can eventually reuse it.
struct SemanticFunction {
  const char* name;
  struct Ast* declaration;
};

struct SemanticLocal {
  const char* name;
  enum TypeKind type;
  i64 array_length;
  const char* struct_name;
};

struct Semantic {
  struct StructDef* struct_defs;
  struct SemanticFunction functions[128];
  int function_count;
  struct SemanticLocal locals[256];
  int locals_count;
  int scope_start;
  int loop_depth;
  enum TypeKind return_type;
  const char* return_struct_name;
  i64 return_shape;
  struct SourceSpan active_span;
};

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

internal b8 sem_add_local(struct Semantic* sem, const char* name,
                          enum TypeKind type) {
  for (int i = sem->scope_start; i < sem->locals_count; i++) {
    if (strcmp(sem->locals[i].name, name) == 0)
      return sem_fail(sem, "duplicate variable: %s", name);
  }

  if (sem->locals_count == 256)
    return sem_fail(sem, "too many local variables");

  sem->locals[sem->locals_count++] = (struct SemanticLocal){name, type, 0, NULL};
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
    if (!tagged && sem_find_struct(sem, name))
      sem_fail(sem, "struct type requires 'struct %s' unless aliased", name);
    else
      sem_fail(sem, "unknown struct type: %s", name);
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

internal b8 sem_resolve_place(struct Semantic* sem, struct Ast* expr,
    enum TypeKind* type, const char** struct_name, i64* array_length);

internal b8 sem_check_call(struct Semantic* sem, struct Ast* call);

internal b8 sem_check_cast(struct Semantic* sem, struct Ast* expr);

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
    if (!sem_resolve_place(sem, expr->unary.operand, type, name, length)) return FALSE;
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
    struct Ast* fn = sem_find_function(sem, expr->call.callee)->declaration;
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
internal b8 sem_check_array_value(struct Semantic* sem, struct Ast* expr,
    enum TypeKind type, const char* name, i64 length) {
  if (length <= 0) return sem_fail(sem, "cannot assign an array with unknown bounds");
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
    *array_length = shape_pointer(field->is_pointer);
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
  if (count != def->field_count)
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
      if (size > (u64)INT64_MAX - a || n > (u64)INT64_MAX - size - a) { *align = max_align; return INT64_MAX; }
      size = (size + a - 1) / a * a + n;
      if (a > max_align) max_align = a;
    }
    *align = max_align;
    return (size + max_align - 1) / max_align * max_align;
  }
  u64 size = type == TYPE_STR ? sizeof(void*) : type == TYPE_R64 ? 8 :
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

internal b8 sem_check_call(struct Semantic* sem, struct Ast* call) {
  sem->active_span = call->span;
  struct SemanticFunction* function = sem_find_function(sem, call->call.callee);
  if (!function)
    return sem_fail(sem, "unknown function: %s", call->call.callee);

  struct Ast* declaration = function->declaration;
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
  if (expr->kind == AST_STRUCT_LITERAL) {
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
    struct SemanticFunction* fn = sem_find_function(sem, expr->call.callee);
    if (!fn || fn->declaration->function.return_shape || fn->declaration->function.return_type != TYPE_STRUCT)
      return sem_fail(sem, "expected struct value: %s", expected_name);
    struct Ast* declaration = fn->declaration;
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
      (expr->binary.op == BIN_ADD || expr->binary.op == BIN_SUB))
    return sem_pointer_candidate(sem, expr->binary.left, result);
  if (expr->kind == AST_IDENT || expr->kind == AST_FIELD || expr->kind == AST_INDEX) {
    enum TypeKind type;
    const char* name;
    i64 length;
    if (!sem_resolve_place(sem, expr, &type, &name, &length)) return FALSE;
    *result = shape_is_pointer(length);
  }
  if (expr->kind == AST_CALL) {
    struct SemanticFunction* fn = sem_find_function(sem, expr->call.callee);
    *result = fn && shape_is_pointer(fn->declaration->function.return_shape);
  }
  return TRUE;
}

// Type queries validate the named type but never evaluate an operand.
internal b8 sem_check_type_query(struct Semantic* sem, struct Ast* expr) {
  enum TypeKind type = expr->type_expr.type;
  i64 shape = expr->type_expr.shape;
  const char* name = NULL;
  if (type == TYPE_STRUCT) {
    struct StructDef* def = sem_resolve_struct(sem, expr->type_expr.struct_name,
                                              expr->type_expr.tagged);
    if (!def) return FALSE;
    name = def->name;
  }
  if (type == TYPE_VOID && !shape_is_pointer(shape))
    return sem_fail(sem, "type query requires a complete object type");
  return sem_check_array_size(sem, type, name, shape);
}

internal b8 sem_check_cast(struct Semantic* sem, struct Ast* expr) {
  struct Ast* operand = expr->type_expr.operand;
  enum TypeKind target = expr->type_expr.type;
  i64 shape = expr->type_expr.shape;
  if (shape > 0 || (!shape && !type_is_numeric(target)))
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
  if (!type_is_numeric(source)) return sem_fail(sem, "numeric cast requires a numeric source");
  return TRUE;
}

internal b8 sem_pointer_equality(struct Semantic* sem, struct Ast* expr, b8* handled) {
  *handled = FALSE;
  if (expr->binary.op != BIN_EQUAL && expr->binary.op != BIN_NOT_EQUAL) return TRUE;
  struct Ast* left = expr->binary.left;
  struct Ast* right = expr->binary.right;
  b8 lp, rp;
  if (!sem_pointer_candidate(sem, left, &lp) ||
      !sem_pointer_candidate(sem, right, &rp)) return FALSE;
  if (!lp && !rp) return TRUE;
  *handled = TRUE;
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

internal b8 sem_infer_expr(struct Semantic* sem, struct Ast* expr,
                           enum TypeKind* result) {
  sem->active_span = expr->span;
  switch (expr->kind) {
    case AST_SIZEOF:
    case AST_ALIGNOF:
      if (!sem_check_type_query(sem, expr)) return FALSE;
      *result = TYPE_U64;
      return TRUE;
    case AST_CAST:
      if (!sem_check_cast(sem, expr)) return FALSE;
      if (expr->type_expr.shape) return sem_fail(sem, "pointer cannot be used as a scalar value");
      *result = expr->type_expr.type;
      return TRUE;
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
      if (strcmp(expr->call.callee, "print") == 0)
        return sem_fail(sem, "print cannot be used as an expression");
      if (!sem_check_call(sem, expr))
        return FALSE;
      if (sem_find_function(sem, expr->call.callee)->declaration->function.return_shape)
        return sem_fail(sem, "pointer cannot be used as a scalar value");
      *result = sem_find_function(sem, expr->call.callee)->declaration->function.return_type;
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
      if (!sem_pointer_equality(sem, expr, &handled)) return FALSE;
      if (handled) { *result = TYPE_BOOL; return TRUE; }
      enum TypeKind left;
      enum TypeKind right;
      if (!sem_infer_expr(sem, expr->binary.left, &left) ||
          !sem_infer_expr(sem, expr->binary.right, &right))
        return FALSE;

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
internal b8 sem_check_expr(struct Semantic* sem, struct Ast* expr,
                           enum TypeKind expected) {
  sem->active_span = expr->span;
  // Aggregate assignments and calls use sem_check_struct_expr with a nominal type.
  if (expected == TYPE_STRUCT)
    return sem_fail(sem, "struct cannot be used as a whole value");
  switch (expr->kind) {
    case AST_SIZEOF:
    case AST_ALIGNOF:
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
      if (strcmp(expr->call.callee, "print") == 0)
        return sem_fail(sem, "print cannot be used as an expression");
      if (!sem_check_call(sem, expr))
        return FALSE;
      if (sem_find_function(sem, expr->call.callee)->declaration->function.return_shape)
        return sem_fail(sem, "pointer cannot be used as a scalar value");
      enum TypeKind actual = sem_find_function(sem, expr->call.callee)
        ->declaration->function.return_type;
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
      if (!sem_pointer_equality(sem, expr, &handled)) return FALSE;
      if (handled) return expected == TYPE_BOOL ? TRUE :
        sem_fail(sem, "cannot implicitly convert bool to integer");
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

internal b8 sem_check_stmt(struct Semantic* sem, struct Ast* stmt);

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

internal b8 sem_check_stmt(struct Semantic* sem, struct Ast* stmt) {
  sem->active_span = stmt->span;
  switch (stmt->kind) {
    case AST_VAR_DECL:
      if (!sem_check_expr(sem, stmt->var_decl.value, stmt->var_decl.type))
        return FALSE;
      sem->active_span = stmt->span;
      return sem_add_local(sem, stmt->var_decl.name, stmt->var_decl.type);

    case AST_STRUCT_VAR_DECL: {
      const char* name = stmt->struct_var.struct_name;
      struct StructDef* def = sem_resolve_struct(sem, name, stmt->struct_var.tagged);
      if (!def) return FALSE;
      if (stmt->struct_var.value) {
        if (!sem_check_struct_expr(sem, stmt->struct_var.value, def->name))
          return FALSE;
      } else {
        if (!sem_check_struct_fields(sem, def,
              stmt->struct_var.values, stmt->struct_var.value_count))
          return FALSE;
      }
      sem->active_span = stmt->span;
      if (!sem_add_local(sem, stmt->struct_var.name, TYPE_STRUCT)) return FALSE;
      sem->locals[sem->locals_count - 1].struct_name = def->name;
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
      if (!sem_resolve_place(sem, &target, &field_type, &struct_name, &length)) return FALSE;
      if (shape_is_pointer(length))
        return sem_check_pointer(sem, stmt->field_assign.value, field_type, struct_name, length);
      return field_type == TYPE_STRUCT
        ? sem_check_struct_expr(sem, stmt->field_assign.value, struct_name)
        : sem_check_expr(sem, stmt->field_assign.value, field_type);
    }

    case AST_ARRAY_DECL: {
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
        if (!valid) return FALSE;
      }
      for (int i = 0; i < stmt->array_decl.value_count; i++) {
        b8 valid = def
          ? sem_check_struct_expr(sem, stmt->array_decl.values[i], def->name)
          : sem_check_expr(sem, stmt->array_decl.values[i], stmt->array_decl.type);
        if (!valid) return FALSE;
      }
      sem->active_span = stmt->span;
      if (!sem_add_array(sem, stmt->array_decl.name,
          stmt->array_decl.type, stmt->array_decl.length)) return FALSE;
      if (def) sem->locals[sem->locals_count - 1].struct_name = def->name;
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
      if (!sem_resolve_place(sem, &target, &element, &struct_name, &length)) return FALSE;
      if (shape_is_pointer(length))
        return sem_check_pointer(sem, stmt->index_assign.value, element, struct_name, length);
      return element == TYPE_STRUCT
        ? sem_check_struct_expr(sem, stmt->index_assign.value, struct_name)
        : sem_check_expr(sem, stmt->index_assign.value, element);
    }

    case AST_ASSIGN: {
      struct SemanticLocal* local = sem_find_local(sem, stmt->assign.name);
      if (!local)
        return sem_fail(sem, "unknown identifier: %s", stmt->assign.name);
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
      if (strcmp(stmt->call.callee, "print") == 0) {
        if (stmt->call.arg_count != 1)
          return sem_fail(sem, "print expects one argument");
        enum TypeKind arg_type;
        if (!sem_infer_expr(sem, stmt->call.args[0], &arg_type))
          return FALSE;
        return sem_check_expr(sem, stmt->call.args[0], arg_type);
      }
      return sem_check_call(sem, stmt);

    case AST_RETURN:
      if (sem->return_type == TYPE_VOID && !sem->return_shape) {
        if (stmt->return_value)
          return sem_fail(sem, "void function cannot return a value");
        return TRUE;
      }
      if (!stmt->return_value)
        return sem_fail(sem, "non-void function must return a value");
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
         type == TYPE_I64 || type == TYPE_U64 || type_is_float(type);
}

b8 semantic_analyze(struct Ast* program) {
  struct Semantic sem = {0};
  b8 found_main = FALSE;
  sem.struct_defs = program ? program->function.struct_defs : NULL;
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

  // Pass 1: register every signature so forward calls and recursion work.
  for (struct Ast* fn = program; fn; fn = fn->function.next) {
    sem.active_span = fn->span;
    if (fn->kind != AST_FUNCTION ||
        (!fn->function.is_external && (!fn->function.body ||
         fn->function.body->kind != AST_BLOCK)))
      return sem_fail(&sem, "expected function declaration");
    if (sem.function_count == 128)
      return sem_fail(&sem, "too many functions");
    if (strncmp(fn->function.name, "rt_", 3) == 0)
      return sem_fail(&sem, "reserved runtime function name: %s", fn->function.name);
    if (strcmp(fn->function.name, "print") == 0 ||
        sem_find_function(&sem, fn->function.name) ||
        sem_find_struct(&sem, fn->function.name) ||
        sem_find_struct_alias(&sem, fn->function.name))
      return sem_fail(&sem, "duplicate function: %s", fn->function.name);

    if (strcmp(fn->function.name, "main") == 0) {
      if (fn->function.is_external)
        return sem_fail(&sem, "main cannot be external");
      found_main = TRUE;
      if (fn->function.return_type != TYPE_I64 || fn->function.return_shape || fn->function.parameter_count != 0)
        return sem_fail(&sem, "main must be i64 main()");
    }

    if (fn->function.return_type == TYPE_STRUCT &&
        !sem_resolve_struct(&sem, fn->function.return_struct_name,
                            fn->function.return_struct_tagged))
      return FALSE;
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
    sem.functions[sem.function_count++] =
      (struct SemanticFunction){fn->function.name, fn};
  }
  if (!found_main) {
    sem.active_span = program ? program->span : (struct SourceSpan){1, 1, 1};
    return sem_fail(&sem, "missing main function");
  }

  // Pass 2: check all function bodies before LLVM module creation.
  for (int f = 0; f < sem.function_count; f++) {
    struct Ast* fn = sem.functions[f].declaration;
    if (fn->function.is_external) continue;
    sem.locals_count = 0;
    sem.scope_start = 0;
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
