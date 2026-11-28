#pragma once

#include "ast.h"
#include "type.h"

// A literal is untyped until its context is known. Prefer the type of the
// other operand when that literal fits, then fall back to safe widening.
static inline enum TypeKind integer_common_operand_type(
    struct Ast* left_expr, enum TypeKind left,
    struct Ast* right_expr, enum TypeKind right) {
  if (!type_is_integer(left) || !type_is_integer(right))
    return TYPE_INVALID;
  if (left_expr->kind == AST_INT && right_expr->kind != AST_INT &&
      type_literal_fits(right, left_expr->integer_magnitude,
                        left_expr->integer_negative))
    return right;
  if (right_expr->kind == AST_INT && left_expr->kind != AST_INT &&
      type_literal_fits(left, right_expr->integer_magnitude,
                        right_expr->integer_negative))
    return left;
  return type_common(left, right);
}

static inline enum TypeKind integer_literal_default(struct Ast* expr) {
  if (expr->integer_negative)
    return expr->int_value < INT32_MIN ? TYPE_I64 : TYPE_I32;
  if (expr->integer_magnitude <= INT32_MAX) return TYPE_I32;
  if (expr->integer_magnitude <= INT64_MAX) return TYPE_I64;
  return TYPE_U64;
}
