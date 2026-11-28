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
  int array_length;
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
                          enum TypeKind type, int length) {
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

internal struct StructField* sem_find_field(struct StructDef* def, const char* name) {
  for (int i = 0; i < def->field_count; i++)
    if (strcmp(def->fields[i].name, name) == 0) return &def->fields[i];
  return NULL;
}

internal b8 sem_resolve_field(struct Semantic* sem, const char* object,
                               const char* field, enum TypeKind* type) {
  struct SemanticLocal* local = sem_find_local(sem, object);
  if (!local) return sem_fail(sem, "unknown identifier: %s", object);
  if (local->type != TYPE_STRUCT)
    return sem_fail(sem, "field access requires a struct: %s", object);
  struct StructDef* def = sem_find_struct(sem, local->struct_name);
  struct StructField* found = def ? sem_find_field(def, field) : NULL;
  if (!found) return sem_fail(sem, "unknown struct field: %s", field);
  *type = found->type;
  return TRUE;
}

internal b8 sem_check_expr(struct Semantic* sem, struct Ast* expr,
                           enum TypeKind expected);
internal b8 sem_infer_expr(struct Semantic* sem, struct Ast* expr,
                           enum TypeKind* result);

internal b8 sem_check_index(struct Semantic* sem, const char* name,
                            struct Ast* offset, enum TypeKind* element_type) {
  struct SemanticLocal* local = sem_find_local(sem, name);
  sem->active_span = offset->span;
  if (!local)
    return sem_fail(sem, "unknown identifier: %s", name);
  if (!local->array_length)
    return sem_fail(sem, "indexing requires an array: %s", name);

  enum TypeKind offset_type;
  if (!sem_infer_expr(sem, offset, &offset_type)) return FALSE;
  if (!type_is_integer(offset_type)) {
    sem->active_span = offset->span;
    return sem_fail(sem, "array index must be an integer");
  }
  if (!sem_check_expr(sem, offset, offset_type)) return FALSE;
  if (offset->kind == AST_INT &&
      (offset->integer_negative && offset->integer_magnitude != 0 ||
       offset->integer_magnitude >= (u64)local->array_length)) {
    sem->active_span = offset->span;
    return sem_fail(sem, "array index out of bounds");
  }
  *element_type = local->type;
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
    if (param->type == TYPE_STRUCT) {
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
  const char* actual_name = NULL;
  if (expr->kind == AST_IDENT) {
    struct SemanticLocal* local = sem_find_local(sem, expr->name);
    if (!local) return sem_fail(sem, "unknown identifier: %s", expr->name);
    if (local->array_length || local->type != TYPE_STRUCT)
      return sem_fail(sem, "expected struct value: %s", expected_name);
    actual_name = local->struct_name;
  } else if (expr->kind == AST_CALL) {
    if (!sem_check_call(sem, expr)) return FALSE;
    struct SemanticFunction* fn = sem_find_function(sem, expr->call.callee);
    if (!fn || fn->declaration->function.return_type != TYPE_STRUCT)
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

// Inference is used for print() and for selecting comparison operand widths.
// Ordinary arithmetic assignments keep Ultima's existing destination-width rule.
internal b8 sem_infer_expr(struct Semantic* sem, struct Ast* expr,
                           enum TypeKind* result) {
  sem->active_span = expr->span;
  switch (expr->kind) {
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
      return sem_check_index(sem, expr->index.name, expr->index.offset, result);

    case AST_FIELD:
      return sem_resolve_field(sem, expr->field.object, expr->field.field, result);

    case AST_CALL: {
      if (strcmp(expr->call.callee, "print") == 0)
        return sem_fail(sem, "print cannot be used as an expression");
      if (!sem_check_call(sem, expr))
        return FALSE;
      *result = sem_find_function(sem, expr->call.callee)->declaration->function.return_type;
      if (*result == TYPE_VOID) {
        sem->active_span = expr->span;
        return sem_fail(sem, "void function cannot be used as a value: %s", expr->call.callee);
      }
      return TRUE;
    }

    case AST_UNARY: {
      enum TypeKind operand;
      if (!sem_infer_expr(sem, expr->unary.operand, &operand))
        return FALSE;
      if (expr->unary.op == UN_LOGICAL_NOT) {
        if (operand != TYPE_BOOL)
          return sem_fail(sem, "logical not requires bool");
        *result = TYPE_BOOL;
        return TRUE;
      }
      if (!type_is_signed(operand) && !type_is_float(operand))
        return sem_fail(sem, "unary negation requires integer of signed type");
      *result = operand;
      return TRUE;
    }

    case AST_BINARY: {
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

    case AST_FIELD: {
      enum TypeKind field_type;
      if (!sem_resolve_field(sem, expr->field.object, expr->field.field, &field_type))
        return FALSE;
      if (field_type == expected || type_can_widen(field_type, expected))
        return TRUE;
      sem->active_span = expr->span;
      return sem_bad_integer_conversion(sem, field_type, expected);
    }

    case AST_INDEX: {
      enum TypeKind element;
      if (!sem_check_index(sem, expr->index.name, expr->index.offset, &element))
        return FALSE;
      if (element == expected || type_can_widen(element, expected))
        return TRUE;
      sem->active_span = expr->span;
      return sem_bad_integer_conversion(sem, element, expected);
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
        if (stmt->struct_var.value_count != def->field_count)
          return sem_fail(sem, "struct initializer field count mismatch: %s", def->name);
        for (int i = 0; i < def->field_count; i++)
          if (!sem_check_expr(sem, stmt->struct_var.values[i], def->fields[i].type))
            return FALSE;
      }
      sem->active_span = stmt->span;
      if (!sem_add_local(sem, stmt->struct_var.name, TYPE_STRUCT)) return FALSE;
      sem->locals[sem->locals_count - 1].struct_name = def->name;
      return TRUE;
    }

    case AST_FIELD_ASSIGN: {
      enum TypeKind field_type;
      if (!sem_resolve_field(sem, stmt->field_assign.object,
                             stmt->field_assign.field, &field_type))
        return FALSE;
      return sem_check_expr(sem, stmt->field_assign.value, field_type);
    }

    case AST_ARRAY_DECL: {
      for (int i = 0; i < stmt->array_decl.value_count; i++)
        if (!sem_check_expr(sem, stmt->array_decl.values[i], stmt->array_decl.type))
          return FALSE;
      sem->active_span = stmt->span;
      return sem_add_array(sem, stmt->array_decl.name,
                           stmt->array_decl.type, stmt->array_decl.length);
    }

    case AST_INDEX_ASSIGN: {
      enum TypeKind element;
      if (!sem_check_index(sem, stmt->index_assign.name,
                           stmt->index_assign.offset, &element))
        return FALSE;
      return sem_check_expr(sem, stmt->index_assign.value, element);
    }

    case AST_ASSIGN: {
      struct SemanticLocal* local = sem_find_local(sem, stmt->assign.name);
      if (!local)
        return sem_fail(sem, "unknown identifier: %s", stmt->assign.name);
      if (local->array_length)
        return sem_fail(sem, "cannot assign to an entire array: %s", stmt->assign.name);
      if (local->type == TYPE_STRUCT) {
        if (stmt->assign.op != ASSIGN_SET)
          return sem_fail(sem, "compound assignment requires numeric type: %s", stmt->assign.name);
        return sem_check_struct_expr(sem, stmt->assign.value, local->struct_name);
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
      if (sem->return_type == TYPE_VOID) {
        if (stmt->return_value)
          return sem_fail(sem, "void function cannot return a value");
        return TRUE;
      }
      if (!stmt->return_value)
        return sem_fail(sem, "non-void function must return a value");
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

  // Pass 1: register every signature so forward calls and recursion work.
  for (struct Ast* fn = program; fn; fn = fn->function.next) {
    sem.active_span = fn->span;
    if (fn->kind != AST_FUNCTION || !fn->function.body ||
        fn->function.body->kind != AST_BLOCK)
      return sem_fail(&sem, "expected function declaration");
    if (sem.function_count == 128)
      return sem_fail(&sem, "too many functions");
    if (strcmp(fn->function.name, "print") == 0 ||
        sem_find_function(&sem, fn->function.name) ||
        sem_find_struct(&sem, fn->function.name) ||
        sem_find_struct_alias(&sem, fn->function.name))
      return sem_fail(&sem, "duplicate function: %s", fn->function.name);

    if (strcmp(fn->function.name, "main") == 0) {
      found_main = TRUE;
      if (fn->function.return_type != TYPE_I64 || fn->function.parameter_count != 0)
        return sem_fail(&sem, "main must be i64 main()");
    }

    if (fn->function.return_type == TYPE_STRUCT &&
        !sem_resolve_struct(&sem, fn->function.return_struct_name,
                            fn->function.return_struct_tagged))
      return FALSE;
    for (int i = 0; i < fn->function.parameter_count; i++) {
      struct Parameter* param = &fn->function.parameters[i];
      if (param->type == TYPE_STRUCT &&
          !sem_resolve_struct(&sem, param->struct_name, param->struct_tagged))
        return FALSE;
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
    sem.locals_count = 0;
    sem.scope_start = 0;
    sem.loop_depth = 0;
    sem.return_type = fn->function.return_type;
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
      if (!sem_add_local(&sem, param->name, param->type))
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

    if (fn->function.return_type != TYPE_VOID &&
        strcmp(fn->function.name, "main") != 0 && !sem_guarantees_return(body)) {
      sem.active_span = fn->span;
      return sem_fail(&sem, "missing return in function: %s", fn->function.name);
    }
  }

  return TRUE;
}
