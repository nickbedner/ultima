#include "semantic_internal.h"
#include "integer.h"
#include "numeric.h"
#include "target_options.h"
#include <limits.h>
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>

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

b8 sem_comparison(enum BinaryOp op) {
  return op == BIN_EQUAL || op == BIN_NOT_EQUAL ||
         op == BIN_LESS || op == BIN_LESS_EQUAL ||
         op == BIN_GREATER || op == BIN_GREATER_EQUAL;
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

b8 sem_pointer_binary(struct Semantic* sem, struct Ast* expr, b8* handled,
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
b8 sem_check_shift_amount(struct Semantic* sem, struct Ast* expr,
                                    enum TypeKind type, enum TypeKind left) {
  if (!type_is_integer(type)) return sem_fail(sem, "shift count requires integer type");
  if (expr->kind == AST_INT &&
      (expr->integer_negative || expr->integer_magnitude >= (u64)type_width(left))) {
    sem->active_span = expr->span;
    return sem_fail(sem, "shift count out of range");
  }
  return sem_check_expr(sem, expr, type);
}

b8 sem_infer_binary_values(struct Semantic* sem, struct Ast* expr,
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

b8 sem_infer_expr(struct Semantic* sem, struct Ast* expr,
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
        if (!sem_value_binary(sem, expr, result, &name)) return FALSE;
        if (*result == TYPE_STRUCT) return sem_fail(sem, "struct expression requires a struct context");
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

b8 sem_check_expr(struct Semantic* sem, struct Ast* expr,
                           enum TypeKind expected) {
  sem->active_span = expr->span;
  sem_lower_implicit_field(sem, expr);
  sem_lower_scalar_constant(sem, expr);
  sem_lower_target(sem, expr);
  if (!sem_lower_custom_operator(sem, expr)) return FALSE;
  if (expr->kind == AST_SWITCH_EXPR) return sem_check_switch_expr(sem, expr, expected, NULL);
  if (type_is_vector(expected)) {
    if (expr->kind == AST_STRUCT_LITERAL) {
      if (expr->struct_literal.designators) return sem_fail(sem, "vector initializer cannot use field designators");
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
