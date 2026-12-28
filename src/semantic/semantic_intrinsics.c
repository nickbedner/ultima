#include "semantic_internal.h"
#include "integer.h"
#include "numeric.h"
#include "target_options.h"
#include <limits.h>
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>

internal b8 sem_atomic_order(struct Semantic* sem, struct Ast* expr, enum MemoryOrder* order) {
  if (!sem_check_expr(sem, expr, TYPE_MEMORY_ORDER)) return FALSE;
  sem->active_span = expr->span;
  if (expr->kind != AST_COMPTIME_VALUE || expr->comptime.bits > ORDER_SEQ_CST)
    return sem_fail(sem, "atomic memory order must be a valid compile-time memory_order constant");
  *order = (enum MemoryOrder)expr->comptime.bits;
  return TRUE;
}

b8 sem_check_atomic(struct Semantic* sem, struct Ast* call, enum AtomicOp op) {
  int count = op == ATOMIC_FENCE ? 1 : op == ATOMIC_LOAD ? 2 : op == ATOMIC_COMPARE_EXCHANGE ? 5 : 3;
  if (call->call.arg_count != count)
    return sem_fail(sem, "wrong number of arguments to %s", call->call.callee);
  enum TypeKind type = TYPE_VOID;
  const char* name = NULL;
  i64 value_shape = ARRAY_SCALAR;
  if (op != ATOMIC_FENCE) {
    i64 shape;
    if (!sem_pointer_expr(sem, call->call.args[0], &type, &name, &shape)) return FALSE;
    if (shape_is_array_pointer(shape))
      return sem_fail(sem, "atomic operation requires a scalar or pointer slot, not an array");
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

b8 sem_check_vector_select(struct Semantic* sem, struct Ast* call) {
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

b8 sem_check_vector_compaction(struct Semantic* sem, struct Ast* call) {
  if (call->call.arg_count != 2)
    return sem_fail(sem, "%s expects a vector and a mask", call->call.callee);
  enum TypeKind vector, mask;
  if (!sem_infer_expr(sem, call->call.args[0], &vector) ||
      !sem_infer_expr(sem, call->call.args[1], &mask)) return FALSE;
  if (!type_is_vector(vector) || type_is_mask(vector) ||
      !type_is_mask(mask) || type_vector_lanes(vector) != type_vector_lanes(mask))
    return sem_fail(sem, "%s requires a numeric vector and matching mask", call->call.callee);
  if (!sem_check_expr(sem, call->call.args[0], vector) ||
      !sem_check_expr(sem, call->call.args[1], mask)) return FALSE;
  if (!call->call.signature) {
    call->call.signature = sem_alloc(sem, sizeof(struct Ast));
    if (!call->call.signature) return sem_fail(sem, "out of memory resolving vector compaction");
    call->call.signature->kind = AST_FUNCTION;
  }
  call->call.signature->function.return_type = vector;
  call->call.signature->function.nodiscard = TRUE;
  call->call.vector_compaction = strcmp(call->call.callee, "vector_compress") == 0 ? 1 : 2;
  return TRUE;
}

b8 vector_memory_op(const char* name) {
  if (!name) return FALSE;
  return strcmp(name, "vector_load_aligned") == 0 ||
         strcmp(name, "vector_load_unaligned") == 0 ||
         strcmp(name, "vector_store_aligned") == 0 ||
         strcmp(name, "vector_store_unaligned") == 0 ||
         strcmp(name, "vector_load_masked") == 0 ||
         strcmp(name, "vector_store_masked") == 0 ||
         strcmp(name, "vector_compress_store") == 0 ||
         strcmp(name, "vector_expand_load") == 0 ||
         strcmp(name, "vector_gather") == 0 ||
         strcmp(name, "vector_scatter") == 0 ||
         strcmp(name, "vector_gather_masked") == 0 ||
         strcmp(name, "vector_scatter_masked") == 0;
}

enum VectorReduction vector_reduction_op(const char* name) {
  if (!name) return VECTOR_REDUCE_NONE;
  if (strcmp(name, "reduce_add") == 0) return VECTOR_REDUCE_ADD;
  if (strcmp(name, "reduce_min") == 0) return VECTOR_REDUCE_MIN;
  if (strcmp(name, "reduce_max") == 0) return VECTOR_REDUCE_MAX;
  if (strcmp(name, "any") == 0) return VECTOR_REDUCE_ANY;
  if (strcmp(name, "all") == 0) return VECTOR_REDUCE_ALL;
  if (strcmp(name, "dot") == 0) return VECTOR_REDUCE_DOT;
  return VECTOR_REDUCE_NONE;
}

b8 sem_check_vector_reduction(struct Semantic* sem, struct Ast* call, enum VectorReduction op) {
  int count = op == VECTOR_REDUCE_DOT ? 2 : 1;
  if (call->call.arg_count != count)
    return sem_fail(sem, "%s requires %d argument(s)", call->call.callee, count);
  enum TypeKind source;
  if (!sem_infer_expr(sem, call->call.args[0], &source)) return FALSE;
  b8 mask = op == VECTOR_REDUCE_ANY || op == VECTOR_REDUCE_ALL;
  if (mask ? !type_is_mask(source) : (!type_is_vector(source) || type_is_mask(source)))
    return sem_fail(sem, mask ? "mask reduction requires a mask" : "numeric reduction requires a numeric vector");
  if (count >= 2) {
    enum TypeKind second;
    if (!sem_infer_expr(sem, call->call.args[1], &second)) return FALSE;
    if (source != second) return sem_fail(sem, "%s requires identical numeric vector types", call->call.callee);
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

// The runtime calls the C math ABI. Internal language functions may shadow
// intrinsic names, but exporting a definition with one of these native
// symbols could interpose on runtime calls from unrelated source units.
b8 real_math_native_symbol(const char* name) {
  static const char* const symbols[] = {
    "sin", "sinf", "cos", "cosf", "tan", "tanf", "asin", "asinf", "acos", "acosf", "atan", "atanf",
    "atan2", "atan2f", "exp", "expf", "exp2", "exp2f", "log", "logf", "log2", "log2f", "pow", "powf"
  };
  for (unsigned i = 0; i < sizeof(symbols)/sizeof(symbols[0]); i++)
    if (strcmp(name, symbols[i]) == 0) return TRUE;
  return FALSE;
}

enum MathIntrinsic math_intrinsic_op(const char* name) {
  if (strcmp(name, "sqrt") == 0) return MATH_SQRT;
  if (strcmp(name, "abs") == 0) return MATH_ABS;
  if (strcmp(name, "floor") == 0) return MATH_FLOOR;
  if (strcmp(name, "ceil") == 0) return MATH_CEIL;
  if (strcmp(name, "trunc") == 0) return MATH_TRUNC;
  if (strcmp(name, "round") == 0) return MATH_ROUND;
  if (strcmp(name, "reciprocal_approx") == 0) return MATH_RECIPROCAL_APPROX;
  if (strcmp(name, "rsqrt_approx") == 0) return MATH_RSQRT_APPROX;
  if (strcmp(name, "saturating_add") == 0) return MATH_SATURATING_ADD;
  if (strcmp(name, "saturating_sub") == 0) return MATH_SATURATING_SUB;
  if (strcmp(name, "rotate_left") == 0) return MATH_ROTATE_LEFT;
  if (strcmp(name, "rotate_right") == 0) return MATH_ROTATE_RIGHT;
  if (strcmp(name, "popcount") == 0) return MATH_POPCOUNT;
  if (strcmp(name, "count_leading_zeros") == 0) return MATH_CLZ;
  if (strcmp(name, "count_trailing_zeros") == 0) return MATH_CTZ;
  if (strcmp(name, "reverse_bits") == 0) return MATH_BITREVERSE;
  if (strcmp(name, "byte_swap") == 0) return MATH_BSWAP;
  if (strcmp(name, "min") == 0) return MATH_MIN;
  if (strcmp(name, "max") == 0) return MATH_MAX;
  if (strcmp(name, "clamp") == 0) return MATH_CLAMP;
  if (strcmp(name, "saturate") == 0) return MATH_SATURATE;
  if (strcmp(name, "sin") == 0) return MATH_SIN;
  if (strcmp(name, "cos") == 0) return MATH_COS;
  if (strcmp(name, "tan") == 0) return MATH_TAN;
  if (strcmp(name, "asin") == 0) return MATH_ASIN;
  if (strcmp(name, "acos") == 0) return MATH_ACOS;
  if (strcmp(name, "atan") == 0) return MATH_ATAN;
  if (strcmp(name, "radians") == 0) return MATH_RADIANS;
  if (strcmp(name, "degrees") == 0) return MATH_DEGREES;
  if (strcmp(name, "exp") == 0) return MATH_EXP;
  if (strcmp(name, "exp2") == 0) return MATH_EXP2;
  if (strcmp(name, "log") == 0) return MATH_LOG;
  if (strcmp(name, "log2") == 0) return MATH_LOG2;
  if (strcmp(name, "atan2") == 0) return MATH_ATAN2;
  if (strcmp(name, "pow") == 0) return MATH_POW;
  return MATH_NONE;
}

internal b8 sem_check_saturating(struct Semantic* sem, struct Ast* call, enum MathIntrinsic op) {
  if (call->call.arg_count != 2) return sem_fail(sem, "saturating arithmetic requires 2 arguments");
  enum TypeKind types[2];
  for (int i = 0; i < 2; i++) {
    if (!sem_infer_expr(sem, call->call.args[i], &types[i])) return FALSE;
    enum TypeKind element = type_is_vector(types[i]) ? type_vector_element(types[i]) : types[i];
    if (!type_is_integer(element))
      return sem_fail(sem, "saturating arithmetic requires integer scalars or vectors");
  }
  enum TypeKind type = types[0];
  // A scalar integer literal may adopt the other scalar operand's type.
  if (type_is_integer(types[1]) && call->call.args[0]->kind == AST_INT &&
      call->call.args[1]->kind != AST_INT) type = types[1];
  for (int i = 0; i < 2; i++) {
    if (types[i] != type && !(type_is_integer(type) && call->call.args[i]->kind == AST_INT))
      return sem_fail(sem, "saturating arithmetic requires identical integer operand types");
    if (!sem_check_expr(sem, call->call.args[i], type)) return FALSE;
  }
  if (!call->call.signature) {
    call->call.signature = sem_alloc(sem, sizeof(struct Ast));
    if (!call->call.signature) return sem_fail(sem, "out of memory resolving saturating arithmetic");
    call->call.signature->kind = AST_FUNCTION;
  }
  call->call.signature->function.return_type = type;
  call->call.signature->function.nodiscard = TRUE;
  call->call.math_intrinsic = op;
  return TRUE;
}

internal b8 sem_check_rotate(struct Semantic* sem, struct Ast* call, enum MathIntrinsic op) {
  if (call->call.arg_count != 2) return sem_fail(sem, "rotation requires 2 arguments");
  enum TypeKind type, count;
  if (!sem_infer_expr(sem, call->call.args[0], &type) ||
      !sem_infer_expr(sem, call->call.args[1], &count)) return FALSE;
  enum TypeKind element = type_is_vector(type) ? type_vector_element(type) : type;
  enum TypeKind count_element = type_is_vector(count) ? type_vector_element(count) : count;
  if (!type_is_integer(element) || !type_is_integer(count_element))
    return sem_fail(sem, "rotation requires integer values and counts");
  if (type_is_vector(count) && (!type_is_vector(type) ||
      type_vector_lanes(type) != type_vector_lanes(count)))
    return sem_fail(sem, "rotation counts require matching lane counts");
  if (!sem_check_expr(sem, call->call.args[0], type) ||
      !sem_check_expr(sem, call->call.args[1], count)) return FALSE;
  if (!call->call.signature) {
    call->call.signature = sem_alloc(sem, sizeof(struct Ast));
    if (!call->call.signature) return sem_fail(sem, "out of memory resolving rotation");
    call->call.signature->kind = AST_FUNCTION;
  }
  call->call.signature->function.return_type = type;
  call->call.signature->function.nodiscard = TRUE;
  call->call.math_intrinsic = op;
  return TRUE;
}

// A vector fixes the result shape and element precision. Otherwise typed
// scalar arguments agree, with literals adopting that type when they fit.
internal b8 sem_check_limits(struct Semantic* sem, struct Ast* call, enum MathIntrinsic op) {
  int count = op == MATH_CLAMP ? 3 : op == MATH_SATURATE ? 1 : 2;
  if (call->call.arg_count != count)
    return sem_fail(sem, "%s requires %d argument(s)", call->call.callee, count);
  enum TypeKind types[3], vector = TYPE_INVALID, scalar = TYPE_INVALID;
  for (int i = 0; i < count; i++) {
    struct Ast* arg = call->call.args[i];
    if (!sem_infer_expr(sem, arg, types+i)) return FALSE;
    if (type_is_vector(types[i]) && !type_is_mask(types[i])) {
      if (vector != TYPE_INVALID && vector != types[i])
        return sem_fail(sem, "%s requires identical SIMD vector types", call->call.callee);
      vector = types[i];
    } else if (!type_is_numeric(types[i])) {
      return sem_fail(sem, "%s requires numeric scalars or vectors", call->call.callee);
    }
  }
  if (vector == TYPE_INVALID) {
    for (int i = 0; i < count; i++) {
      struct Ast* arg = call->call.args[i];
      if (arg->kind == AST_INT || arg->kind == AST_FLOAT) continue;
      if (scalar != TYPE_INVALID && scalar != types[i])
        return sem_fail(sem, "%s requires identical typed scalar operands", call->call.callee);
      scalar = types[i];
    }
    if (scalar == TYPE_INVALID) {
      // All-literal calls default to f64 if any operand is decimal;
      // otherwise find the common integer range.
      for (int i = 0; i < count; i++)
        if (type_is_float(types[i])) scalar = TYPE_R64;
      if (scalar == TYPE_INVALID) {
        scalar = types[0];
        for (int i = 1; i < count; i++) {
          scalar = type_common(scalar, types[i]);
          if (scalar == TYPE_INVALID)
            return sem_fail(sem, "%s has no common integer operand type", call->call.callee);
        }
      }
    }
  } else scalar = type_vector_element(vector);
  for (int i = 0; i < count; i++)
    if (!sem_check_expr(sem, call->call.args[i], type_is_vector(types[i]) ? vector : scalar)) return FALSE;
  if (!call->call.signature) {
    call->call.signature = sem_alloc(sem, sizeof(struct Ast));
    if (!call->call.signature) return sem_fail(sem, "out of memory resolving numeric limits");
    call->call.signature->kind = AST_FUNCTION;
  }
  call->call.signature->function.return_type = vector == TYPE_INVALID ? scalar : vector;
  call->call.signature->function.nodiscard = TRUE;
  call->call.math_intrinsic = op;
  return TRUE;
}

// Binary real intrinsics accept matching vector shapes and scalar splats.
internal b8 sem_check_real_pair(struct Semantic* sem, struct Ast* call, enum MathIntrinsic op) {
  if (call->call.arg_count != 2) return sem_fail(sem, "%s requires 2 arguments", call->call.callee);
  enum TypeKind types[2], vector = TYPE_INVALID, scalar = TYPE_INVALID;
  for (int i = 0; i < 2; i++) {
    struct Ast* arg = call->call.args[i];
    if (!sem_infer_expr(sem, arg, types+i)) return FALSE;
    enum TypeKind e = type_is_vector(types[i]) ? type_vector_element(types[i]) : types[i];
    if (!type_is_float(e)) return sem_fail(sem, "%s requires floating-point operands", call->call.callee);
    if (type_is_vector(types[i])) {
      if (vector != TYPE_INVALID && vector != types[i])
        return sem_fail(sem, "%s requires identical SIMD vector types", call->call.callee);
      vector = types[i];
    }
  }
  if (vector == TYPE_INVALID) {
    for (int i = 0; i < 2; i++) {
      if (call->call.args[i]->kind == AST_FLOAT) continue;
      if (scalar != TYPE_INVALID && scalar != types[i])
        return sem_fail(sem, "%s requires identical typed scalar operands", call->call.callee);
      scalar = types[i];
    }
    if (scalar == TYPE_INVALID) scalar = TYPE_R64;
  } else scalar = type_vector_element(vector);
  for (int i = 0; i < 2; i++)
    if (!sem_check_expr(sem, call->call.args[i], type_is_vector(types[i]) ? vector : scalar)) return FALSE;
  if (!call->call.signature) {
    call->call.signature = sem_alloc(sem, sizeof(struct Ast));
    if (!call->call.signature) return sem_fail(sem, "out of memory resolving real intrinsic");
    call->call.signature->kind = AST_FUNCTION;
  }
  call->call.signature->function.return_type = vector == TYPE_INVALID ? scalar : vector;
  call->call.signature->function.nodiscard = TRUE;
  call->call.math_intrinsic = op;
  return TRUE;
}

b8 sem_check_math(struct Semantic* sem, struct Ast* call, enum MathIntrinsic op) {
  if (call->call.math_intrinsic) return TRUE;
  if (op >= MATH_MIN && op <= MATH_SATURATE) return sem_check_limits(sem, call, op);
  if (op == MATH_ATAN2 || op == MATH_POW) return sem_check_real_pair(sem, call, op);
  if (op == MATH_ROTATE_LEFT || op == MATH_ROTATE_RIGHT)
    return sem_check_rotate(sem, call, op);
  if (op == MATH_SATURATING_ADD || op == MATH_SATURATING_SUB)
    return sem_check_saturating(sem, call, op);
  if (call->call.arg_count != 1) return sem_fail(sem, "math intrinsic requires 1 argument");
  enum TypeKind type;
  if (!sem_infer_expr(sem, call->call.args[0], &type)) return FALSE;
  enum TypeKind element = type_is_vector(type) ? type_vector_element(type) : type;
  if (op == MATH_POPCOUNT || op == MATH_CLZ || op == MATH_CTZ ||
      op == MATH_BITREVERSE || op == MATH_BSWAP) {
    if (!type_is_integer(element)) return sem_fail(sem, "bit intrinsic requires integer scalars or vectors");
  } else if (op == MATH_RECIPROCAL_APPROX || op == MATH_RSQRT_APPROX) {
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

b8 sem_check_fma(struct Semantic* sem, struct Ast* call) {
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

b8 sem_check_cpu_supports(struct Semantic* sem, struct Ast* call) {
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

b8 sem_cpu_boundary_safe(struct Ast* fn) {
  if (fn->function.return_shape > 0 || (!fn->function.return_shape &&
      (type_is_vector(fn->function.return_type) || fn->function.return_type == TYPE_STRUCT))) return FALSE;
  for (int i = 0; i < fn->function.parameter_count; i++) {
    struct Parameter* p = &fn->function.parameters[i];
    if (!p->array_length && (type_is_vector(p->type) || p->type == TYPE_STRUCT)) return FALSE;
  }
  return TRUE;
}

// Initially expose only scalar ABI classes with unambiguous native register
// widths and raw pointers. Aggregate/vector ABI rules differ across targets.
b8 sem_naked_abi_type(enum TypeKind type, i64 shape) {
  return shape_is_pointer(shape) || (!shape && (type_is_float(type) ||
    (type_is_integer(type) && type_width(type) >= 32)));
}

// Register aliases share a group, so fixed inputs, outputs and clobbers
// cannot accidentally overlap. Stack/frame pointers are not exposed.
internal int asm_register(const char* name, size_t len, unsigned* width) {
  static const char* const regs[][2] = {
    {"eax","rax"}, {"ebx","rbx"}, {"ecx","rcx"}, {"edx","rdx"},
    {"esi","rsi"}, {"edi","rdi"}, {"r8d","r8"}, {"r9d","r9"},
    {"r10d","r10"}, {"r11d","r11"}, {"r12d","r12"}, {"r13d","r13"},
    {"r14d","r14"}, {"r15d","r15"}
  };
  for (int i = 0; i < 14; i++) for (int j = 0; j < 2; j++) {
    if (strlen(regs[i][j]) == len && !strncmp(regs[i][j], name, len)) {
      *width = j ? 64 : 32;
      return i;
    }
  }
  // XMM, YMM and ZMM names alias the same physical register.
  static const char* const prefixes[] = {"xmm", "ymm", "zmm"};
  for (int i = 0; i < 16; i++) for (int j = 0; j < 3; j++) {
    char reg[8];
    snprintf(reg, sizeof(reg), "%s%d", prefixes[j], i);
    if (strlen(reg) == len && !strncmp(reg, name, len)) {
      *width = 128u << j;
      return 14 + i;
    }
  }
  if (len == 2 && name[0] == 'k' && name[1] >= '0' && name[1] <= '7') {
    *width = 0; // Mask register width is determined by operand type.
    return 30 + name[1] - '0';
  }
  return -1;
}

// AArch64 W/X and S/D/Q/V aliases share physical register groups.
// Exclude platform register x18 and frame/link/stack registers from bindings.
internal int asm_arm_register(const char* name, size_t len, unsigned* width) {
  if (len < 2 || len > 3) return -1;
  if (len == 3 && name[1] == '0') return -1;
  unsigned number = 0;
  for (size_t i = 1; i < len; i++) {
    if (name[i] < '0' || name[i] > '9') return -1;
    number = number * 10 + (unsigned)(name[i] - '0');
  }
  if (name[0] == 'w' || name[0] == 'x') {
    if (number >= 29 || number == 18) return -1;
    *width = name[0] == 'w' ? 32 : 64;
    return (int)number;
  }
  if (number >= 32) return -1;
  switch (name[0]) {
    case 's': *width = 32; break;
    case 'd': *width = 64; break;
    case 'q': *width = 128; break;
    case 'v': *width = 0; break; // vector width determined by operand
    default: return -1;
  }
  return 32 + (int)number;
}

internal unsigned asm_simd_width(enum TypeKind t) {
  if (type_is_float(t)) return 128;
  if (!type_is_vector(t) || type_is_mask(t)) return 0;
  enum TypeKind element = type_vector_element(t);
  unsigned width = type_is_float(element) ? (element == TYPE_R32 ? 32 : 64) : (unsigned)type_width(element);
  width *= type_vector_lanes(t);
  return width == 128 || width == 256 || width == 512 ||
    (target_native_arch() == NATIVE_ARCH_ARM64 && width == 64) ? width : 0;
}

internal b8 sem_asm_width(struct Semantic* sem, unsigned width) {
  if (target_native_arch() == NATIVE_ARCH_ARM64)
    return width <= 128 ? TRUE : sem_fail(sem, "asm ARM64 SIMD registers require 64- or 128-bit vectors");
  if (width <= (sem->asm_width & TARGET_ASM_WIDTH_MASK) || width <= 128) return TRUE;
  return sem_fail(sem, width == 512 ? "asm 512-bit registers require AVX512F enabled" :
                                      "asm 256-bit registers require AVX enabled");
}

internal b8 sem_asm_mask(struct Semantic* sem, enum TypeKind operand) {
  if (target_native_arch() == NATIVE_ARCH_ARM64) return sem_fail(sem, "asm k mask registers are x86-64 only");
  if (!type_is_mask(operand)) return sem_fail(sem, "asm k constraint requires a mask operand");
  if ((sem->asm_width & TARGET_ASM_WIDTH_MASK) < 512)
    return sem_fail(sem, "asm mask registers require AVX512F enabled");
  if (type_vector_lanes(operand) > 16 && !(sem->asm_width & TARGET_ASM_BW))
    return sem_fail(sem, "asm 32- and 64-lane mask registers require AVX512BW enabled");
  return TRUE;
}

b8 sem_check_asm(struct Semantic* sem, struct Ast* call) {
  if (sem->ct_frame) return sem_fail(sem, "inline assembly cannot execute at compile time");
  b8 arm = target_native_arch() == NATIVE_ARCH_ARM64;
  if (!arm && target_native_arch() != NATIVE_ARCH_X64)
    return sem_fail(sem, "inline assembly requires native x86-64 or ARM64");
  if (call->call.receiver || call->call.indirect)
    return sem_fail(sem, "asm is not a method or callback");
  if (call->call.assembly && call->call.assembly->constraints) return TRUE;
  call->call.assembly = sem_alloc(sem, sizeof(struct AstAssembly));
  if (!call->call.assembly) return sem_fail(sem, "out of memory resolving asm metadata");
  enum TypeKind result = call->call.asm_type;
  if (result != TYPE_VOID && !type_is_integer(result) && !asm_simd_width(result) && !type_is_mask(result))
    return sem_fail(sem, "asm result must be an integer, floating scalar, 128-, 256-, or 512-bit numeric vector, mask, or void");
  if (call->call.arg_count < 2 || call->call.args[0]->kind != AST_STRING ||
      call->call.args[1]->kind != AST_STRING)
    return sem_fail(sem, "asm requires literal instruction and constraint strings");
  const char* constraints = call->call.args[1]->string_value;
  int output_count = result != TYPE_VOID ? 1 : 0;
  enum TypeKind outputs[8] = {result};
  if (call->call.asm_outputs) {
    // Output constraints are the leading contiguous group; destinations
    // precede ordinary inputs in the source argument list.
    const char* p = constraints;
    while (*p == '=' || *p == '+') {
      if (output_count == 8) return sem_fail(sem, "asm_outputs supports at most eight outputs");
      size_t n = strcspn(p, ",");
      if (n == 2 && p[1] == 'm') {
        call->call.assembly->memory_outputs |= 1u << output_count;
        if (*p == '+') call->call.assembly->readwrite_outputs |= 1u << output_count;
      }
      output_count++;
      p += n;
      if (*p) p++;
    }
    if (!output_count) return sem_fail(sem, "asm_outputs requires at least one output constraint");
    if (call->call.arg_count - 2 < output_count) return sem_fail(sem, "asm constraint/input count mismatch");
    for (int i = 0; i < output_count; i++) {
      struct Ast* dest = call->call.args[i+2];
      const char* name;
      i64 shape;
      if (!sem_pointer_expr(sem, dest, &outputs[i], &name, &shape)) return FALSE;
      if (shape != ARRAY_RAW_POINTER || (!type_is_integer(outputs[i]) && !asm_simd_width(outputs[i]) && !type_is_mask(outputs[i])))
        return sem_fail(sem, "asm output destination must be a raw pointer to an integer, floating scalar, or 128-, 256-, or 512-bit numeric vector, or mask");
      if (type_is_mask(outputs[i]) && (call->call.assembly->memory_outputs & (1u << i)))
        return sem_fail(sem, "asm memory outputs do not support masks");
    }
  }
  int dest_count = call->call.asm_outputs ? output_count : 0;
  int argc = call->call.arg_count - 2 - dest_count;
  // The assembly metadata uses bit masks and bounded backend operand arrays.
  if (argc < 0 || argc > 30 - dest_count) return sem_fail(sem, "too many assembly operands");
  enum TypeKind* types = sem_alloc(sem, (size_t)(argc ? argc : 1) * sizeof(*types));
  if (!types) return sem_fail(sem, "out of memory resolving asm");
  // Classify memory operands before ordinary expression inference: an m
  // operand denotes the address of a place, not its loaded value.
  int constraint_index = 0;
  for (const char* p = constraints; *p;) {
    size_t n = strcspn(p, ",");
    if (*p == '~') break;
    int input = constraint_index++ - output_count;
    if (input >= 0 && input < argc && n == 1 && *p == 'm')
      call->call.assembly->memory_inputs |= 1u << input;
    p += n;
    if (*p) p++;
  }
  for (int i = 0; i < argc; i++) {
    struct Ast* arg = call->call.args[i+2+dest_count];
    if (call->call.assembly->memory_inputs & (1u << i)) {
      const char* name;
      i64 shape;
      if (arg->kind != AST_IDENT && arg->kind != AST_INDEX && arg->kind != AST_FIELD)
        return sem_fail(sem, "unsupported asm constraint operand: m requires an addressable place");
      if (sem_const_root(sem, arg)) return sem_fail(sem, "asm m cannot address constant storage");
      if (!sem_resolve_place(sem, arg, &types[i], &name, &shape)) return FALSE;
      if (arg->kind == AST_FIELD && arg->field.ordinal == AST_FIELD_SWIZZLE_ORDINAL)
        return sem_fail(sem, "asm m cannot address a vector swizzle");
      if (shape || (!type_is_integer(types[i]) && !asm_simd_width(types[i])))
        return sem_fail(sem, "asm m requires a numeric scalar or supported numeric vector place");
      continue;
    }
    b8 pointer;
    if (!sem_pointer_candidate(sem, arg, &pointer)) return FALSE;
    if (pointer) {
      enum TypeKind t; const char* name; i64 shape;
      if (arg->kind != AST_NULL && !sem_pointer_expr(sem, arg, &t, &name, &shape)) return FALSE;
      types[i] = TYPE_INVALID;
    } else {
      if (!sem_infer_expr(sem, arg, &types[i])) return FALSE;
      if (!type_is_integer(types[i]) && !asm_simd_width(types[i]) && !type_is_mask(types[i])) return sem_fail(sem, "asm inputs must be integer scalars, pointers, floating scalars, 128-, 256-, or 512-bit numeric vectors, or masks");
      if (!sem_check_expr(sem, arg, types[i])) return FALSE;
    }
  }
  sem->active_span = call->span;
  int operands = 0, inputs = 0;
  u64 used_regs = 0;
  b8 clobbers = FALSE;
  unsigned tied = 0;
  for (const char* p = constraints; *p;) {
    size_t n = strcspn(p, ",");
    const char* c = p;
    b8 output = operands < output_count && !clobbers;
    b8 clobber = n >= 2 && c[0] == '~';
    if (clobber) {
      clobbers = TRUE;
      c++; n--;
    } else if (clobbers) return sem_fail(sem, "asm register clobbers must follow operands");
    if (!clobber && output) {
      if (!n || (*c != '=' && !(*c == '+' && call->call.asm_outputs && n == 2 && c[1] == 'm'))) return sem_fail(sem, "asm requires one output constraint first");
      c++; n--;
      if (n && *c == '&') { c++; n--; }
    } else if (!clobber && inputs >= argc) return sem_fail(sem, "asm constraint/input count mismatch");
    enum TypeKind operand = clobber ? TYPE_VOID : output ? outputs[operands] : types[inputs];
    unsigned simd_width = asm_simd_width(operand);
    unsigned width = operand == TYPE_INVALID ? 64 : type_is_integer(operand) ? (unsigned)type_width(operand) : 0;
    if (!clobber && n == 1 && *c == 'm') {
      if (output && !(call->call.assembly->memory_outputs & (1u << operands)))
        return sem_fail(sem, "asm memory outputs require asm_outputs and a destination pointer");
    } else if (!clobber && n == 1 && *c == 'r') {
      if (!width) return sem_fail(sem, "asm r constraint requires an integer or pointer");
      if (arm && width != 32 && width != 64) return sem_fail(sem, "asm ARM64 r constraint requires a 32- or 64-bit integer or pointer");
    } else if (!clobber && !output && n == 1 && *c == 'i') {
      struct Ast* arg = call->call.args[inputs+2+dest_count];
      sem->active_span = arg->span;
      if (!type_is_integer(operand))
        return sem_fail(sem, "asm i constraint requires a compile-time integer scalar");
      struct Ast folded = {0};
      folded.kind = AST_COMPTIME;
      folded.span = arg->span;
      folded.comptime.operand = arg;
      enum TypeKind immediate_type;
      if (!sem_comptime(sem, &folded, &immediate_type)) return FALSE;
      if (!type_is_integer(immediate_type))
        return sem_fail(sem, "asm i constraint requires a compile-time integer scalar");
      // LLVM prints integer immediates as signed values. Extend narrow
      // operands according to their language type before printing, so e.g.
      // (u8)255 becomes 255 rather than -1 in a wider instruction.
      folded.comptime.bits = ct_convert(folded.comptime.bits, immediate_type, TYPE_U64);
      folded.comptime.type = TYPE_U64;
      types[inputs] = TYPE_U64;
      *arg = folded;
      sem->active_span = call->span;
    } else if (!clobber && n == 1 && *c == 'k') {
      if (!sem_asm_mask(sem, operand)) return FALSE;
    } else if (!clobber && n == 1 && *c == 'w' && arm) {
      if (!simd_width) return sem_fail(sem, "asm ARM64 w constraint requires a floating scalar or 64- or 128-bit numeric vector");
      if (!sem_asm_width(sem, simd_width)) return FALSE;
    } else if (!clobber && n == 1 && *c == 'x' && !arm) {
      if (!simd_width) return sem_fail(sem, "asm x constraint requires a floating scalar or 128-, 256-, or 512-bit numeric vector");
      if (!sem_asm_width(sem, simd_width)) return FALSE;
    } else if (!clobber && !output && n == 1 && *c >= '0' && *c <= '9') {
      unsigned index = (unsigned)(*c - '0');
      if (index >= (unsigned)output_count || (call->call.assembly->memory_outputs & (1u << index)) || (tied & (1u << index)) || operand == TYPE_INVALID ||
          (operand != outputs[index] && !(type_is_integer(operand) && type_is_integer(outputs[index]) && width == (unsigned)type_width(outputs[index]))))
        return sem_fail(sem, "asm tied input must match an output type or integer width and may only be specified once per output");
      tied |= 1u << index;
    } else if (n >= 3 && c[0] == '{' && c[n-1] == '}') {
      unsigned reg_width = 0;
      int reg = arm ? asm_arm_register(c+1, n-2, &reg_width) : asm_register(c+1, n-2, &reg_width);
      if (reg < 0) return sem_fail(sem, "unsupported asm register constraint");
      if (arm) {
        if (!clobber) {
          b8 matches;
          if (reg < 32) matches = reg_width == width;
          else if (c[1] == 'v') matches = type_is_vector(operand) && !type_is_mask(operand) && (simd_width == 64 || simd_width == 128);
          else if (c[1] == 's') matches = operand == TYPE_R32;
          else if (c[1] == 'd') matches = operand == TYPE_R64 || (type_is_vector(operand) && simd_width == 64);
          else matches = type_is_vector(operand) && simd_width == 128;
          if (!matches) return sem_fail(sem, "asm fixed register width mismatch");
        }
      } else if (reg >= 30) {
        if (!sem_asm_mask(sem, clobber ? type_mask(16) : operand)) return FALSE;
      } else {
        if (!clobber && (reg >= 14 ? simd_width != reg_width : reg_width != width)) return sem_fail(sem, "asm fixed register width mismatch");
        if (reg >= 14 && !sem_asm_width(sem, reg_width)) return FALSE;
      }
      if (used_regs & (1ULL << reg)) return sem_fail(sem, "overlapping asm fixed register or clobber");
      used_regs |= 1ULL << reg;
    } else return sem_fail(sem, "unsupported asm constraint");
    if (!clobber) { operands++; if (!output) inputs++; }
    p += strcspn(p, ",");
    if (*p && !*++p) return sem_fail(sem, "empty asm constraint");
  }
  if (inputs != argc || operands != argc + output_count)
    return sem_fail(sem, "asm constraint/input count mismatch");
  // Only register-result assembly can opt out of the sideeffect bit and
  // memory barrier. Explicit memory constraints and pointer inputs are
  // deliberately excluded in this first, narrow purity contract.
  if (call->call.asm_pure) {
    if (!output_count) return sem_fail(sem, "@pure asm requires at least one register output");
    if (call->call.assembly->memory_inputs || call->call.assembly->memory_outputs)
      return sem_fail(sem, "@pure asm does not support memory operands");
    for (int i = 0; i < argc; i++) if (types[i] == TYPE_INVALID)
      return sem_fail(sem, "@pure asm does not support pointer inputs");
  }
  // Flags remain conservatively clobbered even for pure arithmetic.
  const char* tail = arm ? (call->call.asm_pure ? "~{cc}" : "~{memory},~{cc}")
    : (call->call.asm_pure ? "~{flags},~{dirflag},~{fpsr}" : "~{memory},~{flags},~{dirflag},~{fpsr}");
  size_t length = strlen(constraints) * 4 + 8 * 3 + strlen(tail) + 4;
  char* combined = sem_alloc(sem, length);
  if (!combined) return sem_fail(sem, "out of memory resolving asm constraints");
  // LLVM indirect memory operands require *m and an elementtype attribute.
  // A read/write memory output is represented by =*m plus an additional
  // *m input at the end, preserving user-visible operand numbering.
  char* write = combined;
  const char* p = constraints;
  while (*p && *p != '~') {
    size_t n = strcspn(p, ",");
    if (n == 1 && *p == 'm') { memcpy(write, "*m", 2); write += 2; }
    else if (n == 2 && (p[0] == '=' || p[0] == '+') && p[1] == 'm') {
      memcpy(write, "=*m", 3); write += 3;
    } else if (p[n-1] == 'k' && (n == 1 || (n == 2 && p[0] == '=') ||
               (n == 3 && p[0] == '=' && p[1] == '&'))) {
      // LLVM's multi-character constraint ^Yk excludes k0 (unmasked).
      memcpy(write, p, n-1); write += n-1;
      memcpy(write, "^Yk", 3); write += 3;
    } else { memcpy(write, p, n); write += n; }
    *write++ = ',';
    p += n;
    if (*p) p++;
  }
  for (int i = 0; i < output_count; i++) if (call->call.assembly->readwrite_outputs & (1u << i)) {
    memcpy(write, "*m,", 3); write += 3;
  }
  if (*p) { size_t n = strlen(p); memcpy(write, p, n); write += n; *write++ = ','; }
  strcpy(write, tail);
  if (!call->call.signature) {
    call->call.signature = sem_alloc(sem, sizeof(struct Ast));
    if (!call->call.signature) return sem_fail(sem, "out of memory resolving asm");
    call->call.signature->kind = AST_FUNCTION;
  }
  call->call.signature->function.return_type = result;
  call->call.signature->function.nodiscard = result != TYPE_VOID;
  if (call->call.asm_outputs) {
    call->call.assembly->output_types = sem_alloc(sem, (size_t)output_count * sizeof(*outputs));
    if (!call->call.assembly->output_types) return sem_fail(sem, "out of memory resolving asm outputs");
    memcpy(call->call.assembly->output_types, outputs, (size_t)output_count * sizeof(*outputs));
    call->call.assembly->output_count = output_count;
  }
  call->call.assembly->arg_types = types;
  call->call.assembly->constraints = combined;
  return TRUE;
}

// Constructor spellings are contextual call fallbacks, like other intrinsics.
// Explicit nominal aliases and ordinary callable names take precedence.
enum TypeKind sem_vector_constructor_type(struct Semantic* sem, struct Ast* call) {
  if (call->call.receiver || call->call.indirect || !call->call.callee) return TYPE_INVALID;
  if (call->call.vector_constructor) return call->call.signature->function.return_type;
  const char* name = call->call.callee;
  struct TypeAlias* alias = sem_type_alias(sem, name);
  enum TypeKind type = alias ? (!alias->shape && type_is_vector(alias->type) && !type_is_mask(alias->type)
    ? alias->type : TYPE_INVALID) : TYPE_INVALID;
  if (type == TYPE_INVALID || sem_find_function(sem, name) || sem_find_local(sem, name) ||
      sem_find_struct_alias(sem, name) || sem_callback_name(sem, name) || sem_enum_name(sem, name) ||
      (sem->method_owner && sem_find_field(sem->method_owner, name))) return TYPE_INVALID;
  return type;
}

b8 sem_check_vector_constructor(struct Semantic* sem, struct Ast* call, enum TypeKind target) {
  unsigned lanes = type_vector_lanes(target), total = 0;
  int count = call->call.arg_count;
  if (count < 1 || count > (int)lanes)
    return sem_fail(sem, "vector constructor requires one to %u arguments", lanes);
  for (int i = 0; i < count; i++) {
    struct Ast* arg = call->call.args[i];
    enum TypeKind source;
    if (!sem_infer_expr(sem, arg, &source)) return FALSE;
    if (!(type_is_numeric(source) || (type_is_vector(source) && !type_is_mask(source))))
      return sem_fail(sem, "vector constructor requires numeric scalar or vector arguments");
    if (!sem_check_expr(sem, arg, source)) return FALSE;
    unsigned width = type_is_vector(source) ? type_vector_lanes(source) : 1;
    // One scalar splats; one wider vector keeps its leading lanes.
    total += count == 1 && (width == 1 || width >= lanes) ? lanes : width;
  }
  if (total != lanes)
    return sem_fail(sem, "vector constructor requires exactly %u lanes (or one scalar or wider vector)", lanes);
  if (!call->call.signature) {
    call->call.signature = sem_alloc(sem, sizeof(struct Ast));
    if (!call->call.signature) return sem_fail(sem, "out of memory resolving vector constructor");
    call->call.signature->kind = AST_FUNCTION;
  }
  call->call.signature->function.return_type = target;
  call->call.signature->function.nodiscard = TRUE;
  call->call.vector_constructor = TRUE;
  return TRUE;
}

b8 sem_is_view_bind(struct Semantic* sem, struct Ast* call) {
  const char* name = call->call.callee;
  return !call->call.receiver && !call->call.indirect && name &&
    strcmp(name, "layout_bind") == 0 && !sem_find_function(sem, name) &&
    !sem_find_local(sem, name) &&
    !(sem->method_owner && sem_find_field(sem->method_owner, name));
}

b8 sem_check_view_bind(struct Semantic* sem, struct Ast* call) {
  if (call->call.arg_count != 4)
    return sem_fail(sem, "layout_bind requires a view address, memory, available bytes and extent");
  struct Ast* dest = call->call.args[0];
  if (dest->kind != AST_IDENT && (dest->kind != AST_UNARY ||
      dest->unary.op != UN_ADDRESS_OF || (dest->unary.operand->kind != AST_IDENT &&
      dest->unary.operand->kind != AST_FIELD && dest->unary.operand->kind != AST_INDEX)))
    return sem_fail(sem, "layout_bind requires a named view pointer or the address of an addressable view");
  enum TypeKind type; const char* name; i64 shape;
  if (!sem_pointer_expr(sem, dest, &type, &name, &shape)) return FALSE;
  struct StructDef* def = type == TYPE_STRUCT && shape == ARRAY_RAW_POINTER
    ? sem_find_struct(sem, name) : NULL;
  if (!struct_is_any_view(def))
    return sem_fail(sem, "layout_bind requires a named view pointer or the address of an addressable view");
  struct Ast* source = call->call.args[1];
  if (source->kind != AST_NULL) {
    enum TypeKind source_type; const char* source_name; i64 source_shape;
    if (!sem_pointer_expr(sem, source, &source_type, &source_name, &source_shape)) return FALSE;
    struct StructField* element = &def->fields[0];
    if (struct_is_split_view(def)) {
      if (!((source_type == TYPE_VOID && source_shape == ARRAY_RAW_POINTER) ||
            (source_type == TYPE_U8 && (source_shape == ARRAY_RAW_POINTER || source_shape == ARRAY_UNSIZED || source_shape > 0))))
        return sem_fail(sem, "split view binding requires void* or mutable byte storage");
    } else if (source_shape < ARRAY_RAW_POINTER ||
        (!(source_type == TYPE_VOID && source_shape == ARRAY_RAW_POINTER) &&
         !sem_same_element(element->type, element->struct_name, source_type, source_name)))
      return sem_fail(sem, "layout_bind requires void* or matching element storage");
  }
  if (!sem_check_expr(sem, call->call.args[2], TYPE_USIZE) ||
      !sem_check_expr(sem, call->call.args[3], TYPE_USIZE)) return FALSE;
  if (!call->call.signature) {
    call->call.signature = sem_alloc(sem, sizeof(struct Ast));
    if (!call->call.signature) return sem_fail(sem, "out of memory resolving layout_bind");
    call->call.signature->kind = AST_FUNCTION;
  }
  call->call.signature->function.return_type = TYPE_BOOL;
  call->call.signature->function.nodiscard = TRUE;
  call->call.view_bind = TRUE;
  return TRUE;
}

b8 sem_is_view_copy(struct Semantic* sem, struct Ast* call) {
  const char* name = call->call.callee;
  return !call->call.receiver && !call->call.indirect && name &&
    strcmp(name, "layout_copy") == 0 && !sem_find_function(sem, name) &&
    !sem_find_local(sem, name) &&
    !(sem->method_owner && sem_find_field(sem->method_owner, name));
}

b8 sem_check_view_copy(struct Semantic* sem, struct Ast* call) {
  if (call->call.arg_count != 2)
    return sem_fail(sem, "layout_copy requires destination and source views");
  enum TypeKind elements[2]; const char* names[2];
  for (unsigned i = 0; i < 2; i++) {
    struct Ast* arg = call->call.args[i];
    if (arg->kind != AST_IDENT && arg->kind != AST_FIELD && arg->kind != AST_INDEX)
      return sem_fail(sem, "layout_copy requires addressable views");
    enum TypeKind type; const char* name; i64 shape;
    if (!sem_resolve_place(sem, arg, &type, &name, &shape)) return FALSE;
    struct StructDef* def = type == TYPE_STRUCT && !shape ? sem_find_struct(sem, name) : NULL;
    if (!struct_is_any_view(def))
      return sem_fail(sem, "layout_copy requires addressable views");
    if (i == 0 && sem_const_root(sem, arg))
      return sem_fail(sem, "layout_copy destination must be mutable");
    elements[i] = struct_is_split_view(def) ? TYPE_STRUCT : def->fields[0].type;
    names[i] = struct_is_split_view(def) ? split_view_record_tag(def) : def->fields[0].struct_name;
  }
  if (!sem_same_element(elements[0], names[0], elements[1], names[1]))
    return sem_fail(sem, "layout_copy requires matching nominal element types");
  if (!call->call.signature) {
    call->call.signature = sem_alloc(sem, sizeof(struct Ast));
    if (!call->call.signature) return sem_fail(sem, "out of memory resolving layout_copy");
    call->call.signature->kind = AST_FUNCTION;
  }
  call->call.signature->function.return_type = TYPE_BOOL;
  call->call.signature->function.nodiscard = TRUE;
  call->call.view_copy = TRUE;
  return TRUE;
}

b8 sem_check_tail_mask(struct Semantic* sem, struct Ast* call) {
  if (call->call.arg_count != 2)
    return sem_fail(sem, "tail_mask requires a lane count and remaining extent");
  if (!call->call.tail_mask) {
    u64 lanes;
    if (!sem_layout_integer(sem, call->call.args[0], 64,
        "tail_mask lane count must be a positive compile-time integer at most 64", &lanes)) return FALSE;
    if (!type_valid_vector_lanes(lanes))
      return sem_fail(sem, "tail_mask lane count must be 3 or a power of two from 2 to 64");
    if (!call->call.signature) {
      call->call.signature = sem_alloc(sem, sizeof(struct Ast));
      if (!call->call.signature) return sem_fail(sem, "out of memory resolving tail_mask");
      call->call.signature->kind = AST_FUNCTION;
    }
    call->call.signature->function.return_type = type_mask((unsigned)lanes);
    call->call.signature->function.nodiscard = TRUE;
    call->call.tail_mask = TRUE;
  }
  return sem_check_expr(sem, call->call.args[1], TYPE_USIZE);
}

b8 sem_check_vector_shuffle(struct Semantic* sem, struct Ast* call) {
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
  if (!type_valid_vector_lanes(lanes) || lanes * width > 512)
    return sem_fail(sem, "shuffle result lane count must be 3 or a power of two from 2 to 64, with total width at most 512 bits");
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

// Indexed operations share the runtime-only memory marker and signature.
internal b8 sem_check_vector_indexed_memory(struct Semantic* sem, struct Ast* call, b8 store, b8 masked) {
  int count = (store ? 3 : 2) + (masked ? 1 : 0);
  if (call->call.arg_count != count)
    return sem_fail(sem, "%s requires %d argument(s)", call->call.callee, count);
  enum TypeKind element, indices;
  const char* name;
  i64 length;
  if (!sem_pointer_expr(sem, call->call.args[0], &element, &name, &length)) return FALSE;
  if (length < ARRAY_RAW_POINTER || !type_is_numeric(element))
    return sem_fail(sem, "indexed vector memory requires a numeric scalar pointer or array");
  if (!sem_infer_expr(sem, call->call.args[1], &indices)) return FALSE;
  if (!type_is_vector(indices) || !type_is_integer(type_vector_element(indices)))
    return sem_fail(sem, "indexed vector memory requires an integer SIMD index vector");
  unsigned lanes = type_vector_lanes(indices);
  unsigned width = type_is_float(element) ? (element == TYPE_R32 ? 32 : 64) : (unsigned)type_width(element);
  if (!type_valid_vector_lanes(lanes) || lanes * width > 512)
    return sem_fail(sem, "indexed vector memory result exceeds the supported SIMD width");
  enum TypeKind vector = type_vector(element, lanes);
  if (!sem_check_expr(sem, call->call.args[1], indices)) return FALSE;
  if (store) {
    enum TypeKind actual;
    if (!sem_infer_expr(sem, call->call.args[2], &actual)) return FALSE;
    if (actual != vector)
      return sem_fail(sem, "vector scatter requires matching value type and index lane count");
    if (!sem_check_expr(sem, call->call.args[2], vector)) return FALSE;
  }
  if (masked) {
    struct Ast* arg = call->call.args[count - 1];
    enum TypeKind mask;
    if (!sem_infer_expr(sem, arg, &mask)) return FALSE;
    if (mask != type_mask(lanes))
      return sem_fail(sem, "masked indexed vector memory requires a mask matching the index lane count");
    if (!sem_check_expr(sem, arg, mask)) return FALSE;
  }
  if (!call->call.signature) {
    call->call.signature = sem_alloc(sem, sizeof(struct Ast));
    if (!call->call.signature) return sem_fail(sem, "out of memory resolving indexed vector memory");
    call->call.signature->kind = AST_FUNCTION;
  }
  call->call.signature->function.return_type = store ? TYPE_VOID : vector;
  call->call.signature->function.nodiscard = !store;
  call->call.vector_memory_type = vector;
  call->call.vector_memory_alignment = 1;
  return TRUE;
}

b8 sem_check_vector_memory(struct Semantic* sem, struct Ast* call) {
  if (call->call.vector_memory_alignment) return TRUE;
  b8 masked_indexed = strcmp(call->call.callee, "vector_gather_masked") == 0 ||
                      strcmp(call->call.callee, "vector_scatter_masked") == 0;
  if (masked_indexed || strcmp(call->call.callee, "vector_gather") == 0 ||
      strcmp(call->call.callee, "vector_scatter") == 0)
    return sem_check_vector_indexed_memory(sem, call,
      strcmp(call->call.callee, "vector_scatter") == 0 ||
      strcmp(call->call.callee, "vector_scatter_masked") == 0, masked_indexed);
  b8 compress = strcmp(call->call.callee, "vector_compress_store") == 0;
  b8 expand = strcmp(call->call.callee, "vector_expand_load") == 0;
  b8 masked = compress || expand || strcmp(call->call.callee, "vector_load_masked") == 0 ||
              strcmp(call->call.callee, "vector_store_masked") == 0;
  b8 store = compress || strcmp(call->call.callee, "vector_store_aligned") == 0 ||
             strcmp(call->call.callee, "vector_store_unaligned") == 0 ||
             strcmp(call->call.callee, "vector_store_masked") == 0;
  b8 aligned = strcmp(call->call.callee, "vector_load_aligned") == 0 ||
               strcmp(call->call.callee, "vector_store_aligned") == 0;
  int count = (aligned || (masked && store)) ? 3 : 2;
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
    if (masked) {
      enum TypeKind mask;
      if (!sem_infer_expr(sem, call->call.args[1], &mask)) return FALSE;
      if (!type_is_mask(mask)) return sem_fail(sem, "masked vector load requires a mask");
      lanes = type_vector_lanes(mask);
    } else if (!sem_layout_integer(sem, call->call.args[1], 64,
        "vector load lane count must be a positive compile-time integer at most 64", &lanes)) return FALSE;
    unsigned width = type_is_float(element) ? (element == TYPE_R32 ? 32 : 64) : (unsigned)type_width(element);
    if (!type_valid_vector_lanes(lanes) || lanes * width > 512)
      return sem_fail(sem, "vector load lane count must be 3 or a power of two from 2 to 64, with total width at most 512 bits");
    vector = type_vector(element, (unsigned)lanes);
  }
  if (masked) {
    struct Ast* arg = call->call.args[store ? 2 : 1];
    enum TypeKind mask;
    if (!sem_infer_expr(sem, arg, &mask)) return FALSE;
    if (mask != type_mask((unsigned)lanes))
      return sem_fail(sem, "masked vector memory requires a mask matching the vector lane count");
    if (!sem_check_expr(sem, arg, mask)) return FALSE;
  } else if (length > 0 && (u64)length < lanes)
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
  call->call.signature->function.return_type = compress ? TYPE_USIZE : store ? TYPE_VOID : vector;
  call->call.signature->function.nodiscard = compress || !store;
  call->call.vector_memory_type = vector;
  call->call.vector_memory_alignment = (unsigned)alignment;
  return TRUE;
}
