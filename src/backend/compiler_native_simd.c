#include "compiler_native_internal.h"
#include "integer.h"
#include "numeric.h"

// All counts must be valid before LLVM sees the shift. Unsigned comparison
// catches negative signed counts as well as excessively large positive counts.
LLVMValueRef codegen_vector_shift(struct Codegen* cg, LLVMValueRef value,
    struct Ast* count, enum TypeKind type, b8 right) {
  enum TypeKind element = type_vector_element(type);
  enum TypeKind count_type = infer_expr_type(cg, count);
  unsigned lanes = type_vector_lanes(type);
  LLVMTypeRef target = codegen_type(cg, type);
  LLVMValueRef amount;
  if (type_is_vector(count_type)) {
    enum TypeKind count_element = type_vector_element(count_type);
    amount = codegen_expr(cg, count, count_type);
    LLVMValueRef limits[64];
    for (unsigned i = 0; i < lanes; i++)
      limits[i] = LLVMConstInt(codegen_type(cg, count_element), type_width(element), false);
    LLVMValueRef invalid = LLVMBuildICmp(cg->builder, LLVMIntUGE, amount,
      LLVMConstVector(limits, lanes), "vector.shift.invalid");
    // Any set bit in the packed i1 comparison means at least one bad lane.
    LLVMTypeRef bits_type = LLVMIntTypeInContext(cg->context, lanes);
    LLVMValueRef bits = LLVMBuildBitCast(cg->builder, invalid, bits_type, "shift.invalid.bits");
    codegen_shift_guard(cg, LLVMBuildICmp(cg->builder, LLVMIntNE, bits,
      LLVMConstNull(bits_type), "shift.invalid.any"));
    amount = codegen_numeric_cast(cg, amount, count_element, element, lanes);
  } else {
    amount = codegen_integer_offset(cg, count);
    LLVMValueRef invalid = LLVMBuildICmp(cg->builder, LLVMIntUGE, amount,
      LLVMConstInt(cg->i64, type_width(element), false), "vector.shift.invalid");
    codegen_shift_guard(cg, invalid);
    if (type_width(element) < 64)
      amount = LLVMBuildTrunc(cg->builder, amount, codegen_type(cg, element), "shift.count");
    LLVMValueRef seed = LLVMBuildInsertElement(cg->builder, LLVMGetUndef(target),
      amount, LLVMConstInt(cg->i32, 0, false), "shift.seed");
    amount = LLVMBuildShuffleVector(cg->builder, seed, LLVMGetUndef(target),
      LLVMConstNull(LLVMVectorType(cg->i32, lanes)), "shift.broadcast");
  }
  if (!right) return LLVMBuildShl(cg->builder, value, amount, "vector.shift.left");
  return type_is_signed(element)
    ? LLVMBuildAShr(cg->builder, value, amount, "vector.shift.signed")
    : LLVMBuildLShr(cg->builder, value, amount, "vector.shift.unsigned");
}

// Semantics has already checked the scalar against the vector element type.
// Evaluate once, then replicate the value into all lanes without a memory spill.
LLVMValueRef codegen_vector_operand(struct Codegen* cg, struct Ast* expr,
                                           enum TypeKind vector) {
  if (type_is_vector(infer_expr_type(cg, expr))) return codegen_expr(cg, expr, vector);
  LLVMValueRef scalar = codegen_expr(cg, expr, type_vector_element(vector));
  LLVMTypeRef type = codegen_type(cg, vector);
  LLVMValueRef seed = LLVMBuildInsertElement(cg->builder, LLVMGetUndef(type), scalar,
    LLVMConstInt(cg->i32, 0, false), "broadcast.seed");
  return LLVMBuildShuffleVector(cg->builder, seed, LLVMGetUndef(type),
    LLVMConstNull(LLVMVectorType(cg->i32, type_vector_lanes(vector))), "broadcast");
}

LLVMValueRef codegen_vector_binary(struct Codegen* cg, enum TypeKind type,
    enum BinaryOp op, LLVMValueRef a, LLVMValueRef b) {
  b8 real = type_is_float(type_vector_element(type));
  switch (op) {
    case BIN_ADD: return real ? LLVMBuildFAdd(cg->builder, a, b, "vector.add") : LLVMBuildAdd(cg->builder, a, b, "vector.add");
    case BIN_SUB: return real ? LLVMBuildFSub(cg->builder, a, b, "vector.sub") : LLVMBuildSub(cg->builder, a, b, "vector.sub");
    case BIN_MUL: return real ? LLVMBuildFMul(cg->builder, a, b, "vector.mul") : LLVMBuildMul(cg->builder, a, b, "vector.mul");
    case BIN_DIV: return LLVMBuildFDiv(cg->builder, a, b, "vector.div");
    case BIN_BIT_AND: return LLVMBuildAnd(cg->builder, a, b, "vector.and");
    case BIN_BIT_OR: return LLVMBuildOr(cg->builder, a, b, "vector.or");
    case BIN_BIT_XOR: return LLVMBuildXor(cg->builder, a, b, "vector.xor");
    default: fprintf(stderr, "unsupported vector operator\n"); exit(1);
  }
}

// A swizzle is a value selection, never a pointer into contiguous storage.
LLVMValueRef codegen_swizzle_value(struct Codegen* cg, LLVMValueRef value,
    const unsigned indices[4], unsigned count) {
  LLVMValueRef mask[4];
  for (unsigned i = 0; i < count; i++) mask[i] = LLVMConstInt(cg->i32, indices[i], false);
  return LLVMBuildShuffleVector(cg->builder, value, LLVMGetUndef(LLVMTypeOf(value)),
    LLVMConstVector(mask, count), "swizzle");
}

void codegen_swizzle_update(struct Codegen* cg, struct Ast* target,
    enum TypeKind selected_type, enum AssignOp op, struct Ast* rhs) {
  struct PlaceType base = codegen_place_type(cg, target->field.base);
  unsigned indices[4];
  unsigned count = type_vector_swizzle(base.type, target->field.field, indices);
  if (!count) { fprintf(stderr, "invalid swizzle destination\n"); exit(1); }
  LLVMValueRef address = NULL, split[4];
  b8 scattered = ast_is_split_vector(target->field.base);
  if (scattered) codegen_split_vector_addresses(cg, target->field.base, split);
  else address = codegen_place_address(cg, target->field.base);
  LLVMValueRef result;
  if (op == ASSIGN_SET) result = codegen_expr(cg, rhs, selected_type);
  else {
    enum BinaryOp binary;
    if (!assign_binary_op(op, &binary)) { fprintf(stderr, "unsupported swizzle compound operator\n"); exit(1); }
    LLVMValueRef whole = scattered ? codegen_split_vector_gather(cg, base.type, split)
      : LLVMBuildLoad2(cg->builder, codegen_type(cg, base.type), address, "swizzle.old");
    LLVMValueRef old = codegen_swizzle_value(cg, whole, indices, count);
    if (binary_is_shift(binary))
      result = codegen_vector_shift(cg, old, rhs, selected_type, binary == BIN_SHIFT_RIGHT);
    else {
      LLVMValueRef amount = codegen_vector_operand(cg, rhs, selected_type);
      result = codegen_vector_binary(cg, selected_type, binary, old, amount);
    }
  }
  // Finish evaluating the RHS before any writes. Only store selected lanes:
  // unselected lanes may have been changed by a call on the RHS.
  LLVMTypeRef element = codegen_type(cg, type_vector_element(base.type));
  for (unsigned i = 0; i < count; i++) {
    LLVMValueRef index = LLVMConstInt(cg->i64, indices[i], false);
    LLVMValueRef lane = LLVMBuildExtractElement(cg->builder, result, LLVMConstInt(cg->i32, i, false), "swizzle.lane");
    LLVMValueRef dest = scattered ? split[indices[i]]
      : LLVMBuildGEP2(cg->builder, element, address, &index, 1, "swizzle.dest");
    LLVMBuildStore(cg->builder, lane, dest);
  }
}

void codegen_vector_update(struct Codegen* cg, LLVMValueRef address,
    enum TypeKind type, enum AssignOp op, struct Ast* rhs) {
  enum BinaryOp binary;
  if (!assign_binary_op(op, &binary)) {
    fprintf(stderr, "unsupported vector compound operator\n"); exit(1);
  }
  LLVMValueRef old = LLVMBuildLoad2(cg->builder, codegen_type(cg, type), address, "vector.old");
  LLVMValueRef result;
  if (binary_is_shift(binary))
    result = codegen_vector_shift(cg, old, rhs, type, binary == BIN_SHIFT_RIGHT);
  else {
    LLVMValueRef amount = codegen_vector_operand(cg, rhs, type);
    result = codegen_vector_binary(cg, type, binary, old, amount);
  }
  LLVMBuildStore(cg->builder, result, address);
}

// Pairwise adjacent lanes, without reassociation or fused multiply-add.
internal LLVMValueRef codegen_reduce_value(struct Codegen* cg, LLVMValueRef value,
    enum TypeKind element, unsigned lanes, enum VectorReduction op) {
  b8 real = type_is_float(element);
  while (lanes > 1) {
    unsigned half = lanes / 2;
    unsigned tail = lanes & 1;
    LLVMValueRef last = tail ? LLVMBuildExtractElement(cg->builder, value,
      LLVMConstInt(cg->i32, lanes - 1, false), "reduce.tail") : NULL;
    LLVMValueRef even[32], odd[32];
    for (unsigned i = 0; i < half; i++) {
      even[i] = LLVMConstInt(cg->i32, 2*i, false);
      odd[i] = LLVMConstInt(cg->i32, 2*i+1, false);
    }
    LLVMTypeRef vt = codegen_type(cg, type_vector(element, lanes));
    LLVMValueRef undef = LLVMGetUndef(vt);
    LLVMValueRef a = LLVMBuildShuffleVector(cg->builder, value, undef, LLVMConstVector(even, half), "reduce.even");
    LLVMValueRef b = LLVMBuildShuffleVector(cg->builder, value, undef, LLVMConstVector(odd, half), "reduce.odd");
    if (op == VECTOR_REDUCE_ADD)
      value = real ? LLVMBuildFAdd(cg->builder, a, b, "reduce.add") : LLVMBuildAdd(cg->builder, a, b, "reduce.add");
    else if (op == VECTOR_REDUCE_ANY)
      value = LLVMBuildOr(cg->builder, a, b, "reduce.any");
    else if (op == VECTOR_REDUCE_ALL)
      value = LLVMBuildAnd(cg->builder, a, b, "reduce.all");
    else {
      b8 min = op == VECTOR_REDUCE_MIN;
      if (real) {
        LLVMValueRef choose = LLVMBuildFCmp(cg->builder, min ? LLVMRealOLT : LLVMRealOGT, a, b, "reduce.compare");
        value = LLVMBuildSelect(cg->builder, choose, a, b, "reduce.extreme");
        // Equal non-NaN values have identical bits except for signed zero.
        // OR chooses -0 for min; AND chooses +0 for max.
        LLVMTypeRef bits = LLVMVectorType(codegen_type(cg, element == TYPE_R32 ? TYPE_U32 : TYPE_U64), half);
        LLVMValueRef ai = LLVMBuildBitCast(cg->builder, a, bits, "reduce.bits");
        LLVMValueRef bi = LLVMBuildBitCast(cg->builder, b, bits, "reduce.bits");
        LLVMValueRef tie = min ? LLVMBuildOr(cg->builder, ai, bi, "reduce.tie")
                               : LLVMBuildAnd(cg->builder, ai, bi, "reduce.tie");
        tie = LLVMBuildBitCast(cg->builder, tie, LLVMVectorType(codegen_type(cg, element), half), "reduce.equal");
        LLVMValueRef equal = LLVMBuildFCmp(cg->builder, LLVMRealOEQ, a, b, "reduce.equal.test");
        value = LLVMBuildSelect(cg->builder, equal, tie, value, "reduce.signed.zero");
        // The ordered comparison already selects b when b is NaN.
        // Explicitly propagate a NaN in a as well.
        LLVMValueRef nan = LLVMBuildFCmp(cg->builder, LLVMRealUNE, a, a, "reduce.nan");
        value = LLVMBuildSelect(cg->builder, nan, a, value, "reduce.propagate.nan");
      } else {
        LLVMIntPredicate pred = type_is_unsigned(element)
          ? (min ? LLVMIntULT : LLVMIntUGT) : (min ? LLVMIntSLT : LLVMIntSGT);
        LLVMValueRef choose = LLVMBuildICmp(cg->builder, pred, a, b, "reduce.compare");
        value = LLVMBuildSelect(cg->builder, choose, a, b, "reduce.extreme");
      }
    }
    if (tail) {
      // Carry the unpaired lane forward unchanged; do not pad with an
      // arithmetic identity (which could change signed zero or NaN behavior).
      LLVMValueRef indices[33];
      for (unsigned i = 0; i < half; i++)
        indices[i] = LLVMConstInt(cg->i32, i, false);
      indices[half] = LLVMGetUndef(cg->i32);
      value = LLVMBuildShuffleVector(cg->builder, value, LLVMGetUndef(LLVMTypeOf(value)),
        LLVMConstVector(indices, half + 1), "reduce.carry");
      value = LLVMBuildInsertElement(cg->builder, value, last,
        LLVMConstInt(cg->i32, half, false), "reduce.append");
    }
    lanes = half + tail;
  }
  LLVMValueRef result = LLVMBuildExtractElement(cg->builder, value, LLVMConstInt(cg->i32, 0, false), "reduce.result");
  return element == TYPE_BOOL ? LLVMBuildTrunc(cg->builder, result, cg->i1, "reduce.bool") : result;
}

internal LLVMValueRef codegen_unary_math(struct Codegen* cg, const char* name,
    LLVMTypeRef type, LLVMValueRef value, b8 overloaded) {
  unsigned id = LLVMLookupIntrinsicID(name, strlen(name));
  LLVMValueRef fn = LLVMGetIntrinsicDeclaration(cg->mod, id, overloaded ? &type : NULL, overloaded ? 1 : 0);
  LLVMTypeRef fn_type = LLVMFunctionType(type, &type, 1, false);
  return LLVMBuildCall2(cg->builder, fn_type, fn, &value, 1, "math.result");
}

internal LLVMValueRef codegen_scalar_splat(struct Codegen* cg, LLVMTypeRef type,
    unsigned lanes, LLVMValueRef scalar) {
  LLVMValueRef seed = LLVMBuildInsertElement(cg->builder, LLVMGetUndef(type), scalar,
    LLVMConstInt(cg->i32, 0, false), "splat.seed");
  return LLVMBuildShuffleVector(cg->builder, seed, LLVMGetUndef(type),
    LLVMConstNull(LLVMVectorType(cg->i32, lanes)), "splat.vector");
}

LLVMValueRef codegen_vector_reduction(struct Codegen* cg, struct Ast* call) {
  enum VectorReduction op = call->call.vector_reduction;
  enum TypeKind source = infer_expr_type(cg, call->call.args[0]);
  enum TypeKind element = type_vector_element(source);
  unsigned lanes = type_vector_lanes(source);
  LLVMValueRef a = codegen_expr(cg, call->call.args[0], source), b = NULL;
  if (op == VECTOR_REDUCE_DOT) b = codegen_expr(cg, call->call.args[1], source);
  if (op == VECTOR_REDUCE_DOT) {
    LLVMValueRef product = type_is_float(element) ? LLVMBuildFMul(cg->builder, a, b, "dot.mul")
      : LLVMBuildMul(cg->builder, a, b, "dot.mul");
    return codegen_reduce_value(cg, product, element, lanes, VECTOR_REDUCE_ADD);
  }
  return codegen_reduce_value(cg, a, element, lanes, op);
}

// Match the reduction extrema contract, including NaNs and signed zeros.
internal LLVMValueRef codegen_limit_pair(struct Codegen* cg, enum TypeKind e,
    unsigned lanes, b8 min, LLVMValueRef a, LLVMValueRef b) {
  if (!type_is_float(e)) {
    LLVMIntPredicate pred = type_is_unsigned(e) ? (min ? LLVMIntULT : LLVMIntUGT)
      : (min ? LLVMIntSLT : LLVMIntSGT);
    return LLVMBuildSelect(cg->builder, LLVMBuildICmp(cg->builder, pred, a, b, "limit.compare"), a, b, "limit.extreme");
  }
  LLVMValueRef choose = LLVMBuildFCmp(cg->builder, min ? LLVMRealOLT : LLVMRealOGT, a, b, "limit.compare");
  LLVMValueRef value = LLVMBuildSelect(cg->builder, choose, a, b, "limit.extreme");
  LLVMTypeRef bits = codegen_type(cg, e == TYPE_R32 ? TYPE_U32 : TYPE_U64);
  if (lanes) bits = LLVMVectorType(bits, lanes);
  LLVMValueRef ai = LLVMBuildBitCast(cg->builder, a, bits, "limit.bits");
  LLVMValueRef bi = LLVMBuildBitCast(cg->builder, b, bits, "limit.bits");
  LLVMValueRef tie = min ? LLVMBuildOr(cg->builder, ai, bi, "limit.tie")
    : LLVMBuildAnd(cg->builder, ai, bi, "limit.tie");
  tie = LLVMBuildBitCast(cg->builder, tie, LLVMTypeOf(a), "limit.equal");
  value = LLVMBuildSelect(cg->builder, LLVMBuildFCmp(cg->builder, LLVMRealOEQ, a, b, "limit.equal.test"), tie, value, "limit.signed.zero");
  return LLVMBuildSelect(cg->builder, LLVMBuildFCmp(cg->builder, LLVMRealUNE, a, a, "limit.nan"), a, value, "limit.propagate.nan");
}

internal LLVMValueRef codegen_limits(struct Codegen* cg, struct Ast* call, enum TypeKind type) {
  enum MathIntrinsic op = call->call.math_intrinsic;
  unsigned lanes = type_is_vector(type) ? type_vector_lanes(type) : 0;
  enum TypeKind e = lanes ? type_vector_element(type) : type;
  LLVMValueRef args[3];
  for (int i = 0; i < call->call.arg_count; i++)
    args[i] = lanes ? codegen_vector_operand(cg, call->call.args[i], type)
                    : codegen_expr(cg, call->call.args[i], type);
  if (op == MATH_MIN || op == MATH_MAX)
    return codegen_limit_pair(cg, e, lanes, op == MATH_MIN, args[0], args[1]);
  if (op == MATH_SATURATE) {
    LLVMTypeRef et = codegen_type(cg, e);
    args[1] = LLVMConstNull(codegen_type(cg, type));
    args[2] = type_is_float(e) ? LLVMConstReal(et, 1.0) : LLVMConstInt(et, 1, false);
    if (lanes) args[2] = codegen_scalar_splat(cg, codegen_type(cg, type), lanes, args[2]);
  }
  LLVMValueRef lower = codegen_limit_pair(cg, e, lanes, FALSE, args[0], args[1]);
  return codegen_limit_pair(cg, e, lanes, TRUE, lower, args[2]);
}

// Use the baseline runtime C ABI for libm operations, even on targets where
// LLVM has no vector transcendental intrinsic. Arguments are evaluated once.
internal LLVMValueRef codegen_real_math(struct Codegen* cg, struct Ast* call, enum TypeKind type) {
  enum MathIntrinsic op = call->call.math_intrinsic;
  unsigned lanes = type_is_vector(type) ? type_vector_lanes(type) : 0;
  enum TypeKind e = lanes ? type_vector_element(type) : type;
  LLVMTypeRef et = codegen_type(cg, e), vt = codegen_type(cg, type);
  LLVMValueRef args[2];
  int count = call->call.arg_count;
  for (int i = 0; i < count; i++)
    args[i] = lanes ? codegen_vector_operand(cg, call->call.args[i], type)
                    : codegen_expr(cg, call->call.args[i], type);
  if (op == MATH_RADIANS || op == MATH_DEGREES) {
    LLVMValueRef factor = LLVMConstReal(et, op == MATH_RADIANS
      ? 0.017453292519943295769236907684886 : 57.295779513082320876798154814105);
    if (lanes) factor = codegen_scalar_splat(cg, vt, lanes, factor);
    return LLVMBuildFMul(cg->builder, args[0], factor, "angle.convert");
  }
  const char* name = NULL;
  switch (op) {
    case MATH_SIN: name = e == TYPE_R32 ? "rt_math_sin_f32" : "rt_math_sin_f64"; break;
    case MATH_COS: name = e == TYPE_R32 ? "rt_math_cos_f32" : "rt_math_cos_f64"; break;
    case MATH_TAN: name = e == TYPE_R32 ? "rt_math_tan_f32" : "rt_math_tan_f64"; break;
    case MATH_ASIN: name = e == TYPE_R32 ? "rt_math_asin_f32" : "rt_math_asin_f64"; break;
    case MATH_ACOS: name = e == TYPE_R32 ? "rt_math_acos_f32" : "rt_math_acos_f64"; break;
    case MATH_ATAN: name = e == TYPE_R32 ? "rt_math_atan_f32" : "rt_math_atan_f64"; break;
    case MATH_EXP: name = e == TYPE_R32 ? "rt_math_exp_f32" : "rt_math_exp_f64"; break;
    case MATH_EXP2: name = e == TYPE_R32 ? "rt_math_exp2_f32" : "rt_math_exp2_f64"; break;
    case MATH_LOG: name = e == TYPE_R32 ? "rt_math_log_f32" : "rt_math_log_f64"; break;
    case MATH_LOG2: name = e == TYPE_R32 ? "rt_math_log2_f32" : "rt_math_log2_f64"; break;
    case MATH_ATAN2: name = e == TYPE_R32 ? "rt_math_atan2_f32" : "rt_math_atan2_f64"; break;
    case MATH_POW: name = e == TYPE_R32 ? "rt_math_pow_f32" : "rt_math_pow_f64"; break;
    default: fprintf(stderr, "unsupported real math intrinsic\n"); exit(1);
  }
  LLVMTypeRef params[] = {et, et};
  LLVMTypeRef fn_type = LLVMFunctionType(et, params, count, false);
  LLVMValueRef fn = LLVMGetNamedFunction(cg->mod, name);
  if (!fn) fn = LLVMAddFunction(cg->mod, name, fn_type);
  if (!lanes) return LLVMBuildCall2(cg->builder, fn_type, fn, args, count, "real.math");
  LLVMValueRef result = LLVMGetUndef(vt);
  for (unsigned i = 0; i < lanes; i++) {
    LLVMValueRef index = LLVMConstInt(cg->i32, i, false), scalar[2];
    for (int j = 0; j < count; j++)
      scalar[j] = LLVMBuildExtractElement(cg->builder, args[j], index, "math.lane");
    LLVMValueRef value = LLVMBuildCall2(cg->builder, fn_type, fn, scalar, count, "real.math");
    result = LLVMBuildInsertElement(cg->builder, result, value, index, "math.result");
  }
  return result;
}

LLVMValueRef codegen_math(struct Codegen* cg, struct Ast* call) {
  enum MathIntrinsic op = call->call.math_intrinsic;
  enum TypeKind type = call->call.signature->function.return_type;
  if (op >= MATH_MIN && op <= MATH_SATURATE) return codegen_limits(cg, call, type);
  if (op >= MATH_SIN && op <= MATH_POW) return codegen_real_math(cg, call, type);
  enum TypeKind element = type_is_vector(type) ? type_vector_element(type) : type;
  LLVMTypeRef llvm_type = codegen_type(cg, type);
  LLVMValueRef value = codegen_expr(cg, call->call.args[0], type);
  if (op == MATH_CLZ || op == MATH_CTZ) {
    const char* name = op == MATH_CLZ ? "llvm.ctlz" : "llvm.cttz";
    unsigned id = LLVMLookupIntrinsicID(name, strlen(name));
    LLVMValueRef fn = LLVMGetIntrinsicDeclaration(cg->mod, id, &llvm_type, 1);
    LLVMTypeRef params[] = {llvm_type, cg->i1};
    LLVMValueRef args[] = {value, LLVMConstInt(cg->i1, 0, false)};
    LLVMTypeRef fn_type = LLVMFunctionType(llvm_type, params, 2, false);
    return LLVMBuildCall2(cg->builder, fn_type, fn, args, 2, "bit.count");
  }
  if (op == MATH_POPCOUNT || op == MATH_BITREVERSE || op == MATH_BSWAP) {
    if (op == MATH_BSWAP && type_width(element) == 8) return value;
    const char* name = op == MATH_POPCOUNT ? "llvm.ctpop" :
      op == MATH_BITREVERSE ? "llvm.bitreverse" : "llvm.bswap";
    return codegen_unary_math(cg, name, llvm_type, value, TRUE);
  }
  if (op == MATH_ROTATE_LEFT || op == MATH_ROTATE_RIGHT) {
    struct Ast* count = call->call.args[1];
    enum TypeKind count_type = infer_expr_type(cg, count);
    LLVMValueRef amount = codegen_expr(cg, count, count_type);
    unsigned lanes = type_is_vector(type) ? type_vector_lanes(type) : 0;
    // Funnel shifts reduce counts modulo the element width. Because all
    // integer widths are powers of two, narrowing preserves that remainder.
    if (type_is_vector(count_type)) {
      amount = codegen_numeric_cast(cg, amount, type_vector_element(count_type), element, lanes);
    } else {
      amount = codegen_numeric_cast(cg, amount, count_type, element, 0);
      if (lanes) {
        LLVMValueRef seed = LLVMBuildInsertElement(cg->builder, LLVMGetUndef(llvm_type),
          amount, LLVMConstInt(cg->i32, 0, false), "rotate.seed");
        amount = LLVMBuildShuffleVector(cg->builder, seed, LLVMGetUndef(llvm_type),
          LLVMConstNull(LLVMVectorType(cg->i32, lanes)), "rotate.broadcast");
      }
    }
    const char* name = op == MATH_ROTATE_LEFT ? "llvm.fshl" : "llvm.fshr";
    unsigned id = LLVMLookupIntrinsicID(name, strlen(name));
    LLVMValueRef fn = LLVMGetIntrinsicDeclaration(cg->mod, id, &llvm_type, 1);
    LLVMTypeRef params[] = {llvm_type, llvm_type, llvm_type};
    LLVMValueRef args[] = {value, value, amount};
    LLVMTypeRef fn_type = LLVMFunctionType(llvm_type, params, 3, false);
    return LLVMBuildCall2(cg->builder, fn_type, fn, args, 3, "rotate.result");
  }
  if (op == MATH_SATURATING_ADD || op == MATH_SATURATING_SUB) {
    const char* name = op == MATH_SATURATING_ADD
      ? (type_is_unsigned(element) ? "llvm.uadd.sat" : "llvm.sadd.sat")
      : (type_is_unsigned(element) ? "llvm.usub.sat" : "llvm.ssub.sat");
    LLVMValueRef args[] = {value, codegen_expr(cg, call->call.args[1], type)};
    unsigned id = LLVMLookupIntrinsicID(name, strlen(name));
    LLVMValueRef fn = LLVMGetIntrinsicDeclaration(cg->mod, id, &llvm_type, 1);
    LLVMTypeRef params[] = {llvm_type, llvm_type};
    LLVMTypeRef fn_type = LLVMFunctionType(llvm_type, params, 2, false);
    return LLVMBuildCall2(cg->builder, fn_type, fn, args, 2, "saturating.result");
  }
  if (op == MATH_ABS && type_is_integer(element)) {
    if (type_is_unsigned(element)) return value;
    LLVMValueRef negative = LLVMBuildICmp(cg->builder, LLVMIntSLT, value, LLVMConstNull(llvm_type), "abs.negative");
    return LLVMBuildSelect(cg->builder, negative, LLVMBuildNeg(cg->builder, value, "abs.negate"), value, "abs.result");
  }
  if (op == MATH_RECIPROCAL_APPROX || op == MATH_RSQRT_APPROX) {
    const char* triple = LLVMGetTarget(cg->mod);
    unsigned lanes = type_is_vector(type) ? type_vector_lanes(type) : 1;
    // SSE is mandatory for the x86-64 profiles; never require AVX for estimates.
    if (strncmp(triple, "x86_64-", 7) == 0 || strncmp(triple, "x86_64h-", 8) == 0) {
      LLVMTypeRef packed = codegen_type(cg, type_vector(TYPE_R32, 4));
      const char* name = op == MATH_RECIPROCAL_APPROX ? "llvm.x86.sse.rcp.ps" : "llvm.x86.sse.rsqrt.ps";
      if (lanes == 4) return codegen_unary_math(cg, name, packed, value, FALSE);
      LLVMValueRef result = LLVMGetUndef(llvm_type);
      for (unsigned base = 0; base < lanes; base += 4) {
        LLVMValueRef chunk = LLVMConstNull(packed);
        for (unsigned i = 0; i < 4 && base+i < lanes; i++) {
          LLVMValueRef lane = lanes == 1 ? value : LLVMBuildExtractElement(cg->builder, value,
            LLVMConstInt(cg->i32, base+i, false), "estimate.input");
          chunk = LLVMBuildInsertElement(cg->builder, chunk, lane, LLVMConstInt(cg->i32, i, false), "estimate.pack");
        }
        chunk = codegen_unary_math(cg, name, packed, chunk, FALSE);
        for (unsigned i = 0; i < 4 && base+i < lanes; i++) {
          LLVMValueRef lane = LLVMBuildExtractElement(cg->builder, chunk, LLVMConstInt(cg->i32, i, false), "estimate.output");
          if (lanes == 1) return lane;
          result = LLVMBuildInsertElement(cg->builder, result, lane, LLVMConstInt(cg->i32, base+i, false), "estimate.result");
        }
      }
      return result;
    }
    // Portable fallback: no approximation instruction is assumed.
    if (op == MATH_RSQRT_APPROX) value = codegen_unary_math(cg, "llvm.sqrt", llvm_type, value, TRUE);
    LLVMValueRef one = LLVMConstReal(codegen_type(cg, TYPE_R32), 1.0);
    if (lanes > 1) {
      LLVMValueRef ones[64];
      for (unsigned i = 0; i < lanes; i++) ones[i] = one;
      one = LLVMConstVector(ones, lanes);
    }
    return LLVMBuildFDiv(cg->builder, one, value, "estimate.fallback");
  }
  const char* name = op == MATH_SQRT ? "llvm.sqrt" : op == MATH_ABS ? "llvm.fabs" :
    op == MATH_FLOOR ? "llvm.floor" : op == MATH_CEIL ? "llvm.ceil" :
    op == MATH_TRUNC ? "llvm.trunc" : "llvm.round";
  return codegen_unary_math(cg, name, llvm_type, value, TRUE);
}

// Masks have byte lanes in Ultima storage, but x86 k registers contain
// one bit per lane. Use at least 16 bits for AVX512F's KMOVW; the wider
// types require AVX512BW. Native x86-64 is little-endian (lane 0 = bit 0).
LLVMValueRef codegen_fma(struct Codegen* cg, struct Ast* call) {
  enum TypeKind type = call->call.signature->function.return_type;
  LLVMTypeRef llvm_type = codegen_type(cg, type);
  LLVMValueRef args[3];
  for (int i = 0; i < 3; i++)
    args[i] = codegen_expr(cg, call->call.args[i], type);
  unsigned id = LLVMLookupIntrinsicID("llvm.fma", sizeof("llvm.fma") - 1);
  LLVMValueRef fn = LLVMGetIntrinsicDeclaration(cg->mod, id, &llvm_type, 1);
  LLVMTypeRef params[] = {llvm_type, llvm_type, llvm_type};
  LLVMTypeRef fn_type = LLVMFunctionType(llvm_type, params, 3, false);
  return LLVMBuildCall2(cg->builder, fn_type, fn, args, 3, "fused.multiply.add");
}

// The semantic pass has checked the flattened lane count. Use SSA values,
// not temporary storage, and evaluate arguments once in source order.
LLVMValueRef codegen_vector_constructor(struct Codegen* cg, struct Ast* call) {
  enum TypeKind target = call->call.signature->function.return_type;
  enum TypeKind element = type_vector_element(target);
  unsigned lanes = type_vector_lanes(target), at = 0;
  LLVMTypeRef llvm_type = codegen_type(cg, target);
  LLVMValueRef result = LLVMGetUndef(llvm_type);
  for (int i = 0; i < call->call.arg_count; i++) {
    struct Ast* arg = call->call.args[i];
    enum TypeKind source = infer_expr_type(cg, arg);
    LLVMValueRef value = codegen_expr(cg, arg, source);
    if (type_is_vector(source)) {
      unsigned width = type_vector_lanes(source);
      // Full-width conversion can use the native vector cast directly.
      if (call->call.arg_count == 1 && width == lanes)
        return codegen_numeric_cast(cg, value, type_vector_element(source), element, lanes);
      for (unsigned j = 0; j < width && at < lanes; j++, at++) {
        LLVMValueRef lane = LLVMBuildExtractElement(cg->builder, value,
          LLVMConstInt(cg->i32, j, false), "constructor.extract");
        lane = codegen_numeric_cast(cg, lane, type_vector_element(source), element, 0);
        result = LLVMBuildInsertElement(cg->builder, result, lane,
          LLVMConstInt(cg->i32, at, false), "constructor.insert");
      }
    } else {
      value = codegen_numeric_cast(cg, value, source, element, 0);
      result = LLVMBuildInsertElement(cg->builder, result, value,
        LLVMConstInt(cg->i32, at++, false), "constructor.insert");
      if (call->call.arg_count == 1)
        return LLVMBuildShuffleVector(cg->builder, result, LLVMGetUndef(llvm_type),
          LLVMConstNull(LLVMVectorType(cg->i32, lanes)), "constructor.splat");
    }
  }
  return result;
}

LLVMValueRef codegen_vector_memory(struct Codegen* cg, struct Ast* call) {
  enum TypeKind type = call->call.vector_memory_type;
  LLVMValueRef ptr = codegen_pointer_expr(cg, call->call.args[0]);
  LLVMValueRef access;
  b8 compress = strcmp(call->call.callee, "vector_compress_store") == 0;
  b8 expand = strcmp(call->call.callee, "vector_expand_load") == 0;
  if (compress || expand) {
    unsigned lanes = type_vector_lanes(type);
    LLVMTypeRef vec = codegen_type(cg, type);
    // Evaluate address, optional value, then mask exactly once.
    LLVMValueRef value = compress ? codegen_expr(cg, call->call.args[1], type) : LLVMConstNull(vec);
    LLVMValueRef mask = codegen_expr(cg, call->call.args[compress ? 2 : 1], type_mask(lanes));
    LLVMValueRef bits = LLVMBuildTrunc(cg->builder, mask, LLVMVectorType(cg->i1, lanes), "compact.memory.bits");
    LLVMTypeRef packed = LLVMIntTypeInContext(cg->context, lanes);
    LLVMValueRef packed_mask = LLVMBuildBitCast(cg->builder, bits, packed, "compact.memory.packed");
    const char* pop_name = "llvm.ctpop";
    LLVMValueRef pop = LLVMGetIntrinsicDeclaration(cg->mod,
      LLVMLookupIntrinsicID(pop_name, strlen(pop_name)), &packed, 1);
    LLVMValueRef count = LLVMBuildCall2(cg->builder, LLVMGlobalGetValueType(pop),
      pop, &packed_mask, 1, "compact.memory.count");
    i64 bound = codegen_pointer_type(cg, call->call.args[0]).array_length;
    if (bound > 0 && (u64)bound < lanes) {
      // A dense prefix of popcount(mask) elements is accessed, not the
      // original active lane positions. Validate before the first access.
      LLVMValueRef invalid = LLVMBuildICmp(cg->builder, LLVMIntUGT, count,
        LLVMConstInt(packed, (u64)bound, false), "compact.memory.invalid");
      codegen_index_guard(cg, LLVMBuildSelect(cg->builder, invalid,
        LLVMConstInt(cg->i64, (u64)bound, false), LLVMConstNull(cg->i64),
        "compact.memory.checked"), (u64)bound);
    }
    const char* intrinsic = compress ? "llvm.masked.compressstore" : "llvm.masked.expandload";
    LLVMValueRef fn = LLVMGetIntrinsicDeclaration(cg->mod,
      LLVMLookupIntrinsicID(intrinsic, strlen(intrinsic)), &vec, 1);
    LLVMValueRef args[3];
    if (compress) { args[0] = value; args[1] = ptr; args[2] = bits; }
    else { args[0] = ptr; args[1] = bits; args[2] = value; }
    access = LLVMBuildCall2(cg->builder, LLVMGlobalGetValueType(fn), fn,
      args, 3, compress ? "" : "vector.expand.load");
    unsigned align = LLVMGetEnumAttributeKindForName("align", 5);
    LLVMAddCallSiteAttribute(access, compress ? 2 : 1,
      LLVMCreateEnumAttribute(cg->context, align, 1));
    if (!compress) return access;
    LLVMTypeRef usize_type = codegen_type(cg, TYPE_USIZE);
    if (lanes == LLVMGetIntTypeWidth(usize_type)) return count;
    return lanes < LLVMGetIntTypeWidth(usize_type)
      ? LLVMBuildZExt(cg->builder, count, usize_type, "compress.store.count")
      : LLVMBuildTrunc(cg->builder, count, usize_type, "compress.store.count");
  }
  b8 store = call->call.signature->function.return_type == TYPE_VOID;
  b8 masked_indexed = strcmp(call->call.callee, "vector_gather_masked") == 0 ||
                      strcmp(call->call.callee, "vector_scatter_masked") == 0;
  if (masked_indexed || strcmp(call->call.callee, "vector_gather") == 0 ||
      strcmp(call->call.callee, "vector_scatter") == 0) {
    unsigned lanes = type_vector_lanes(type);
    LLVMTypeRef vec = codegen_type(cg, type);
    LLVMTypeRef element = codegen_type(cg, type_vector_element(type));
    enum TypeKind index_type = infer_expr_type(cg, call->call.args[1]);
    enum TypeKind index_element = type_vector_element(index_type);
    LLVMValueRef indices = codegen_expr(cg, call->call.args[1], index_type);
    // All arguments are evaluated in source order before any indexed access.
    LLVMValueRef value = store ? codegen_expr(cg, call->call.args[2], type) : NULL;
    LLVMTypeRef bits_type = LLVMVectorType(cg->i1, lanes);
    LLVMValueRef bits = LLVMConstAllOnes(bits_type);
    if (masked_indexed) {
      LLVMValueRef mask = codegen_expr(cg, call->call.args[store ? 3 : 2], type_mask(lanes));
      bits = LLVMBuildTrunc(cg->builder, mask, bits_type, "indexed.memory.mask");
    }
    LLVMTypeRef wide_type = LLVMVectorType(cg->i64, lanes);
    if (type_width(index_element) < 64)
      indices = type_is_signed(index_element)
        ? LLVMBuildSExt(cg->builder, indices, wide_type, "indexed.memory.signed")
        : LLVMBuildZExt(cg->builder, indices, wide_type, "indexed.memory.unsigned");
    // Reject negative and unrepresentable offsets even for raw pointers.
    // Sign-extended negatives fail the unsigned comparison. Known bounds
    // are checked for every active lane before a gather or the first scatter store.
    u64 stride = LLVMABISizeOfType(cg->target_data, element);
    u64 limit = (u64)PTRDIFF_MAX / stride;
    i64 bound = codegen_pointer_type(cg, call->call.args[0]).array_length;
    if (bound > 0 && (u64)bound < limit) limit = (u64)bound;
    LLVMValueRef limits[64];
    for (unsigned i = 0; i < lanes; i++) limits[i] = LLVMConstInt(cg->i64, limit, false);
    LLVMValueRef invalid_lanes = LLVMBuildICmp(cg->builder, LLVMIntUGE, indices,
      LLVMConstVector(limits, lanes), "indexed.memory.invalid.lanes");
    if (masked_indexed)
      invalid_lanes = LLVMBuildAnd(cg->builder, invalid_lanes, bits, "indexed.memory.active.invalid");
    LLVMTypeRef packed = LLVMIntTypeInContext(cg->context, lanes);
    LLVMValueRef invalid = LLVMBuildICmp(cg->builder, LLVMIntNE,
      LLVMBuildBitCast(cg->builder, invalid_lanes, packed, "indexed.memory.packed"),
      LLVMConstNull(packed), "indexed.memory.invalid");
    codegen_index_guard(cg, LLVMBuildSelect(cg->builder, invalid,
      LLVMConstInt(cg->i64, limit, false), LLVMConstNull(cg->i64),
      "indexed.memory.checked"), limit);
    if (store) {
      // Deliberately ordered stores: for duplicate indices the highest
      // numbered lane wins. Do not promise unordered hardware scatter.
      LLVMValueRef last = NULL;
      for (unsigned i = 0; i < lanes; i++) {
        LLVMValueRef lane = LLVMConstInt(cg->i32, i, false);
        LLVMBasicBlockRef next = NULL;
        if (masked_indexed) {
          LLVMValueRef fn = LLVMGetBasicBlockParent(LLVMGetInsertBlock(cg->builder));
          LLVMBasicBlockRef active = LLVMAppendBasicBlockInContext(cg->context, fn, "scatter.active");
          next = LLVMAppendBasicBlockInContext(cg->context, fn, "scatter.next");
          LLVMValueRef enabled = LLVMBuildExtractElement(cg->builder, bits, lane, "scatter.enabled");
          LLVMBuildCondBr(cg->builder, enabled, active, next);
          LLVMPositionBuilderAtEnd(cg->builder, active);
        }
        LLVMValueRef index = LLVMBuildExtractElement(cg->builder, indices, lane, "scatter.index");
        LLVMValueRef dest = LLVMBuildGEP2(cg->builder, element, ptr, &index, 1, "scatter.address");
        LLVMValueRef scalar = LLVMBuildExtractElement(cg->builder, value, lane, "scatter.value");
        last = LLVMBuildStore(cg->builder, scalar, dest);
        LLVMSetAlignment(last, 1);
        if (masked_indexed) {
          LLVMBuildBr(cg->builder, next);
          LLVMPositionBuilderAtEnd(cg->builder, next);
        }
      }
      return masked_indexed ? NULL : last; // void statement; conditional stores produce no SSA result
    }
    // Do not form offsets from arbitrary inactive indices. Non-inbounds
    // GEP permits a null base with an empty mask; no load then occurs.
    if (masked_indexed)
      indices = LLVMBuildSelect(cg->builder, bits, indices, LLVMConstNull(wide_type), "gather.active.indices");
    // A vector of scalar element pointers, not a vector-sized GEP stride.
    LLVMValueRef pointers = LLVMBuildGEP2(cg->builder, element, ptr, &indices, 1, "gather.addresses");
    const char* intrinsic = "llvm.masked.gather";
    LLVMTypeRef overloads[] = {vec, LLVMTypeOf(pointers)};
    LLVMValueRef fn = LLVMGetIntrinsicDeclaration(cg->mod,
      LLVMLookupIntrinsicID(intrinsic, strlen(intrinsic)), overloads, 2);
    LLVMValueRef args[4]; unsigned n = 0;
    args[n++] = pointers;
    if (LLVMCountParams(fn) == 4) args[n++] = LLVMConstInt(cg->i32, 1, false);
    args[n++] = bits;
    args[n++] = LLVMConstNull(vec);
    LLVMValueRef gathered = LLVMBuildCall2(cg->builder, LLVMGlobalGetValueType(fn),
      fn, args, n, "vector.gather");
    if (LLVMCountParams(fn) == 3) {
      unsigned align = LLVMGetEnumAttributeKindForName("align", 5);
      LLVMAddCallSiteAttribute(gathered, 1,
        LLVMCreateEnumAttribute(cg->context, align, 1));
    }
    return gathered;
  }
  if (strcmp(call->call.callee, "vector_load_masked") == 0 ||
      strcmp(call->call.callee, "vector_store_masked") == 0) {
    unsigned lanes = type_vector_lanes(type);
    LLVMTypeRef vec = codegen_type(cg, type);
    LLVMValueRef value = store ? codegen_expr(cg, call->call.args[1], type) : LLVMConstNull(vec);
    LLVMValueRef mask = codegen_expr(cg, call->call.args[store ? 2 : 1], type_mask(lanes));
    LLVMValueRef bits = LLVMBuildTrunc(cg->builder, mask, LLVMVectorType(cg->i1, lanes), "masked.memory.bits");
    // Check every active lane of a known bounded array before any memory access.
    // Raw pointers and unsized arrays retain their existing caller guarantees.
    i64 bound = codegen_pointer_type(cg, call->call.args[0]).array_length;
    if (bound > 0 && (u64)bound < lanes) {
      LLVMValueRef outside[64];
      for (unsigned i = 0; i < lanes; i++)
        outside[i] = LLVMConstInt(cg->i1, i >= (u64)bound, false);
      LLVMValueRef invalid_bits = LLVMBuildAnd(cg->builder, bits,
        LLVMConstVector(outside, lanes), "masked.memory.outside");
      LLVMTypeRef packed = LLVMIntTypeInContext(cg->context, lanes);
      LLVMValueRef invalid = LLVMBuildICmp(cg->builder, LLVMIntNE,
        LLVMBuildBitCast(cg->builder, invalid_bits, packed, "masked.memory.packed"),
        LLVMConstNull(packed), "masked.memory.invalid");
      // The bound itself is a representative invalid lane for diagnostics.
      codegen_index_guard(cg, LLVMBuildSelect(cg->builder, invalid,
        LLVMConstInt(cg->i64, (u64)bound, false), LLVMConstNull(cg->i64),
        "masked.memory.checked"), (u64)bound);
    }
    // LLVM masked memory intrinsics guarantee that inactive lanes do not
    // access memory. Older LLVM versions encode alignment as an immediate;
    // newer versions encode it as an attribute on the pointer argument.
    const char* intrinsic = store ? "llvm.masked.store" : "llvm.masked.load";
    LLVMTypeRef overloads[] = {vec, LLVMTypeOf(ptr)};
    LLVMValueRef fn = LLVMGetIntrinsicDeclaration(cg->mod,
      LLVMLookupIntrinsicID(intrinsic, strlen(intrinsic)), overloads, 2);
    LLVMTypeRef signature = LLVMGlobalGetValueType(fn);
    LLVMValueRef args[4]; unsigned n = 0;
    if (store) args[n++] = value;
    args[n++] = ptr;
    if (LLVMCountParams(fn) == 4) args[n++] = LLVMConstInt(cg->i32, 1, false);
    args[n++] = bits;
    if (!store) args[n++] = value;
    access = LLVMBuildCall2(cg->builder, signature, fn, args, n,
      store ? "" : "vector.masked.load");
    if (LLVMCountParams(fn) == 3) {
      unsigned align = LLVMGetEnumAttributeKindForName("align", 5);
      LLVMAddCallSiteAttribute(access, store ? 2 : 1,
        LLVMCreateEnumAttribute(cg->context, align, 1));
    }
    return access;
  }
  if (store) {
    LLVMValueRef value = codegen_expr(cg, call->call.args[1], type);
    access = LLVMBuildStore(cg->builder, value, ptr);
  } else {
    access = LLVMBuildLoad2(cg->builder, codegen_type(cg, type), ptr, "vector.load");
  }
  LLVMSetAlignment(access, call->call.vector_memory_alignment);
  return access;
}

LLVMValueRef codegen_vector_shuffle(struct Codegen* cg, struct Ast* call) {
  unsigned sources = call->call.vector_shuffle_sources;
  enum TypeKind source = infer_expr_type(cg, call->call.args[0]);
  LLVMValueRef first = codegen_expr(cg, call->call.args[0], source);
  LLVMValueRef second = sources == 2 ? codegen_expr(cg, call->call.args[1], source)
    : LLVMGetUndef(codegen_type(cg, source));
  unsigned lanes = (unsigned)call->call.arg_count - sources;
  LLVMValueRef indices[64];
  for (unsigned i = 0; i < lanes; i++)
    indices[i] = LLVMConstInt(cg->i32, call->call.args[sources + i]->comptime.bits, false);
  return LLVMBuildShuffleVector(cg->builder, first, second, LLVMConstVector(indices, lanes), "vector.shuffle");
}

LLVMValueRef codegen_tail_mask(struct Codegen* cg, struct Ast* call) {
  enum TypeKind result = call->call.signature->function.return_type;
  unsigned lanes = type_vector_lanes(result);
  LLVMTypeRef count_type = codegen_type(cg, TYPE_USIZE);
  LLVMTypeRef count_vector = LLVMVectorType(count_type, lanes);
  LLVMValueRef remaining = codegen_expr(cg, call->call.args[1], TYPE_USIZE);
  LLVMValueRef counts = codegen_scalar_splat(cg, count_vector, lanes, remaining);
  LLVMValueRef indices[64];
  for (unsigned i = 0; i < lanes; i++) indices[i] = LLVMConstInt(count_type, i, false);
  LLVMValueRef bits = LLVMBuildICmp(cg->builder, LLVMIntULT,
    LLVMConstVector(indices, lanes), counts, "tail.mask.bits");
  return LLVMBuildZExt(cg->builder, bits, codegen_type(cg, result), "tail.mask");
}

LLVMValueRef codegen_vector_compaction(struct Codegen* cg, struct Ast* call) {
  enum TypeKind type = call->call.signature->function.return_type;
  unsigned lanes = type_vector_lanes(type);
  LLVMTypeRef vec = codegen_type(cg, type);
  LLVMValueRef input = codegen_expr(cg, call->call.args[0], type);
  LLVMValueRef mask = codegen_expr(cg, call->call.args[1], type_mask(lanes));
  LLVMValueRef bits = LLVMBuildTrunc(cg->builder, mask, LLVMVectorType(cg->i1, lanes), "compaction.mask");
  LLVMValueRef result = LLVMConstNull(vec);
  LLVMValueRef pos = LLVMConstInt(cg->i32, 0, false);
  // At iteration i, pos <= i < lanes, so every dynamic index is valid,
  // including when the mask is all true. No stack buffer or memory access.
  for (unsigned i = 0; i < lanes; i++) {
    LLVMValueRef lane = LLVMConstInt(cg->i32, i, false);
    LLVMValueRef active = LLVMBuildExtractElement(cg->builder, bits, lane, "compaction.active");
    if (call->call.vector_compaction == 1) {
      LLVMValueRef value = LLVMBuildExtractElement(cg->builder, input, lane, "compress.value");
      LLVMValueRef next = LLVMBuildInsertElement(cg->builder, result, value, pos, "compress.insert");
      result = LLVMBuildSelect(cg->builder, active, next, result, "compress.select");
    } else {
      LLVMValueRef value = LLVMBuildExtractElement(cg->builder, input, pos, "expand.value");
      LLVMValueRef zero = LLVMConstNull(LLVMGetElementType(vec));
      value = LLVMBuildSelect(cg->builder, active, value, zero, "expand.select");
      result = LLVMBuildInsertElement(cg->builder, result, value, lane, "expand.insert");
    }
    pos = LLVMBuildAdd(cg->builder, pos, LLVMBuildZExt(cg->builder, active, cg->i32, "compaction.step"), "compaction.position");
  }
  return result;
}

LLVMValueRef codegen_vector_select(struct Codegen* cg, struct Ast* call) {
  enum TypeKind type = call->call.signature->function.return_type;
  unsigned lanes = type_vector_lanes(type);
  LLVMValueRef mask = codegen_expr(cg, call->call.args[0], type_mask(lanes));
  LLVMValueRef yes = codegen_expr(cg, call->call.args[1], type);
  LLVMValueRef no = codegen_expr(cg, call->call.args[2], type);
  LLVMValueRef bits = LLVMBuildTrunc(cg->builder, mask, LLVMVectorType(cg->i1, lanes), "mask.bits");
  return LLVMBuildSelect(cg->builder, bits, yes, no, "vector.select");
}
