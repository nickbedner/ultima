#pragma once

#include <float.h>
#include <math.h>
#include "integer.h"

// Decimal literals have type r64 when no destination provides context.
// A float literal may be used at r32 precision when the destination is r32.
static inline enum TypeKind numeric_common_operand_type(
    struct Ast* left_expr, enum TypeKind left,
    struct Ast* right_expr, enum TypeKind right) {
  if (type_is_integer(left) && type_is_integer(right))
    return integer_common_operand_type(left_expr, left, right_expr, right);
  if (!type_is_numeric(left) || !type_is_numeric(right)) return TYPE_INVALID;
  if (left_expr->kind == AST_FLOAT && type_is_float(right) &&
      right_expr->kind != AST_FLOAT)
    return fabs(left_expr->float_value) <= FLT_MAX ? right : TYPE_R64;
  if (right_expr->kind == AST_FLOAT && type_is_float(left) &&
      left_expr->kind != AST_FLOAT)
    return fabs(right_expr->float_value) <= FLT_MAX ? left : TYPE_R64;
  if (left_expr->kind == AST_INT && type_is_float(right)) {
    u64 limit = right == TYPE_R32 ? (1ULL << 24) : (1ULL << 53);
    if (left_expr->integer_magnitude <= limit) return right;
  }
  if (right_expr->kind == AST_INT && type_is_float(left)) {
    u64 limit = left == TYPE_R32 ? (1ULL << 24) : (1ULL << 53);
    if (right_expr->integer_magnitude <= limit) return left;
  }
  if (type_can_widen(left, right)) return right;
  if (type_can_widen(right, left)) return left;
  return TYPE_INVALID;
}

static inline b8 numeric_literal_fits_float(struct Ast* expr,
                                             enum TypeKind type) {
  if (expr->kind == AST_FLOAT)
    return type == TYPE_R64 ||
           (type == TYPE_R32 && fabs(expr->float_value) <= FLT_MAX);
  if (expr->kind == AST_INT) {
    // Conservative: these integer magnitudes are exact in every value.
    u64 limit = type == TYPE_R32 ? (1ULL << 24) : (1ULL << 53);
    return type_is_float(type) && expr->integer_magnitude <= limit;
  }
  return FALSE;
}
