#include "compiler_native_internal.h"
#include "integer.h"
#include "numeric.h"

void codegen_shift_guard(struct Codegen* cg, LLVMValueRef invalid) {
  LLVMValueRef fn = LLVMGetBasicBlockParent(LLVMGetInsertBlock(cg->builder));
  LLVMBasicBlockRef fail = LLVMAppendBasicBlockInContext(cg->context, fn, "shift.fail");
  LLVMBasicBlockRef safe = LLVMAppendBasicBlockInContext(cg->context, fn, "shift.safe");
  LLVMBuildCondBr(cg->builder, invalid, fail, safe);
  LLVMPositionBuilderAtEnd(cg->builder, fail);
  LLVMValueRef reason = LLVMConstInt(cg->i32, 4, false);
  LLVMBuildCall2(cg->builder, cg->arithmetic_error_type, cg->arithmetic_error_fn, &reason, 1, "");
  LLVMBuildUnreachable(cg->builder);
  LLVMPositionBuilderAtEnd(cg->builder, safe);
}

// Validate the full count before narrowing it to the LLVM operand width.
LLVMValueRef codegen_shift(struct Codegen* cg, LLVMValueRef value,
    struct Ast* count, enum TypeKind type, b8 right) {
  LLVMValueRef amount = codegen_integer_offset(cg, count);
  LLVMValueRef invalid = LLVMBuildICmp(cg->builder, LLVMIntUGE, amount,
    LLVMConstInt(cg->i64, type_width(type), false), "shift.invalid");
  codegen_shift_guard(cg, invalid);
  if (type_width(type) < 64)
    amount = LLVMBuildTrunc(cg->builder, amount, codegen_type(cg, type), "shift.count");
  if (!right) return LLVMBuildShl(cg->builder, value, amount, "shift.left");
  return type_is_signed(type)
    ? LLVMBuildAShr(cg->builder, value, amount, "shift.signed")
    : LLVMBuildLShr(cg->builder, value, amount, "shift.unsigned");
}


// Comparisons produce bool, but their operands may have another type.
internal b8 is_comparison(enum BinaryOp op) {
  return op == BIN_EQUAL || op == BIN_NOT_EQUAL ||
         op == BIN_LESS || op == BIN_LESS_EQUAL ||
         op == BIN_GREATER || op == BIN_GREATER_EQUAL;
}

internal b8 is_integer_type(enum TypeKind type) {
  return type_is_integer(type);
}

// Convert only when every source value is representable by the destination.
internal LLVMValueRef codegen_widen(struct Codegen* cg, LLVMValueRef value,
                                    enum TypeKind from, enum TypeKind to) {
  if (from == to) return value;
  if (!type_can_widen(from, to)) {
    fprintf(stderr, "cannot implicitly convert %s to %s\n",
            type_name(from), type_name(to));
    exit(1);
  }
  LLVMTypeRef target = codegen_type(cg, to);
  if (type_is_float(to)) {
    if (type_is_float(from))
      return LLVMBuildFPExt(cg->builder, value, target, "widen.float");
    if (type_is_signed(from))
      return LLVMBuildSIToFP(cg->builder, value, target, "widen.int.float");
    return LLVMBuildUIToFP(cg->builder, value, target, "widen.uint.float");
  }
  if (type_is_signed(from))
    return LLVMBuildSExt(cg->builder, value, target, "widen.signed");
  return LLVMBuildZExt(cg->builder, value, target, "widen.unsigned");
}

// Infer the type of an expression used without a declared destination.
internal b8 codegen_pointer_candidate(struct Codegen* cg, struct Ast* expr) {
  if (expr->kind == AST_CAST) return shape_is_pointer(expr->type_expr.shape);
  if (expr->kind == AST_NULL ||
      (expr->kind == AST_UNARY && expr->unary.op == UN_ADDRESS_OF)) return TRUE;
  if (expr->kind == AST_BINARY &&
      (expr->binary.op == BIN_ADD || expr->binary.op == BIN_SUB))
    return codegen_pointer_candidate(cg, expr->binary.left) &&
      !(expr->binary.op == BIN_SUB && codegen_pointer_candidate(cg, expr->binary.right));
  if (expr->kind == AST_IDENT || expr->kind == AST_FIELD || expr->kind == AST_INDEX)
    return shape_is_pointer(codegen_place_type(cg, expr).array_length);
  if (expr->kind == AST_CALL) {
    struct Ast* fn = expr->call.signature;
    return fn && shape_is_pointer(fn->function.return_shape);
  }
  return FALSE;
}

internal b8 codegen_is_pointer_difference(struct Codegen* cg, struct Ast* expr) {
  return expr->binary.op == BIN_SUB &&
    codegen_pointer_candidate(cg, expr->binary.left) &&
    codegen_pointer_candidate(cg, expr->binary.right);
}

internal b8 codegen_is_pointer_comparison(struct Codegen* cg, struct Ast* expr) {
  return is_comparison(expr->binary.op) &&
    (codegen_pointer_candidate(cg, expr->binary.left) ||
     codegen_pointer_candidate(cg, expr->binary.right));
}

enum TypeKind infer_expr_type(struct Codegen* cg, struct Ast* expr) {
  switch (expr->kind) {
    case AST_STRUCT_LITERAL: return expr->struct_literal.vector_type;
    case AST_SWITCH_EXPR: return expr->switch_stmt.result_type;
    case AST_COMPTIME_VALUE: return expr->comptime.type;
    case AST_FUNCTION_REF: return expr->function_ref.type;
    case AST_CALLBACK_EQUAL: return TYPE_BOOL;
    case AST_LAYOUT_SIZE: case AST_LAYOUT_ALIGNMENT: return TYPE_USIZE;
    case AST_SIZE:
    case AST_OFFSET:
    case AST_ALIGNMENT: return TYPE_U64;
    case AST_CAST: return expr->type_expr.type;
    case AST_INT:
      return integer_literal_default(expr);

    case AST_FLOAT:
      return TYPE_R64;

    case AST_CHAR:
      return TYPE_CHAR;

    case AST_STRING:
      return TYPE_STR;

    case AST_BOOL:
      return TYPE_BOOL;

    case AST_UNARY: {
      enum TypeKind operand = infer_expr_type(cg, expr->unary.operand);
      if (expr->unary.op == UN_LOGICAL_NOT) {
        if (type_is_mask(operand)) return operand;
        if (operand != TYPE_BOOL) {
          fprintf(stderr, "logical not requires bool\n");
          exit(1);
        }
        return TYPE_BOOL;
      }
      if (expr->unary.op == UN_BIT_NOT) return operand;
      if (!type_is_signed(operand) && !type_is_float(operand)) {
        fprintf(stderr, "unary negation requires integer of signed type\n");
        exit(1);
      }
      return operand;
    }

    case AST_IDENT: {
      struct Local* local = locals_find(cg, expr->name);
      if (!local) {
        fprintf(stderr, "unknown identifier: %s\n", expr->name);
        exit(1);
      }
      if (local->array_length) {
        fprintf(stderr, "array cannot be used as a value: %s\n", expr->name);
        exit(1);
      }
      return local->type;
    }

    case AST_FIELD:
    case AST_INDEX:
      return codegen_place_type(cg, expr).type;

    case AST_CALL: {
      if (!expr->call.indirect && strcmp(expr->call.callee, "print") == 0) {
        fprintf(stderr, "print cannot be used as an expression\n");
        exit(1);
      }

      return expr->call.signature->function.return_type;
    }

    case AST_BINARY: {
      if (codegen_is_pointer_difference(cg, expr)) return TYPE_ISIZE;
      if (codegen_is_pointer_comparison(cg, expr)) return TYPE_BOOL;
      enum TypeKind left = infer_expr_type(cg, expr->binary.left);
      enum TypeKind right = infer_expr_type(cg, expr->binary.right);
      if (type_is_vector(left) || type_is_vector(right)) {
        enum TypeKind vector = type_is_vector(left) ? left : right;
        return is_comparison(expr->binary.op) && !type_is_mask(vector)
          ? type_mask(type_vector_lanes(vector)) : vector;
      }

      if (expr->binary.op == BIN_LOGICAL_AND ||
          expr->binary.op == BIN_LOGICAL_OR) {
        if (left != TYPE_BOOL || right != TYPE_BOOL) {
          fprintf(stderr, "logical operators require bool\n");
          exit(1);
        }
        return TYPE_BOOL;
      }

      if (binary_is_shift(expr->binary.op)) return left;
      if (binary_is_bitwise(expr->binary.op))
        return integer_common_operand_type(expr->binary.left, left, expr->binary.right, right);
      if (is_comparison(expr->binary.op)) {
        if (expr->binary.op == BIN_EQUAL || expr->binary.op == BIN_NOT_EQUAL) {
          if ((left == TYPE_BOOL && right == TYPE_BOOL) ||
              (left == TYPE_CHAR && right == TYPE_CHAR) ||
              ((type_is_enum(left) || type_is_distinct(left)) && left == right) ||
              (type_is_numeric(left) && type_is_numeric(right)))
            return TYPE_BOOL;

          fprintf(stderr, "incompatible types in equality comparison\n");
          exit(1);
        }

        if (type_is_numeric(left) && type_is_numeric(right))
          return TYPE_BOOL;

        fprintf(stderr, "ordered comparison requires integers\n");
        exit(1);
      }

      if (!type_is_numeric(left) || !type_is_numeric(right)) {
        fprintf(stderr, "arithmetic requires integers\n");
        exit(1);
      }
      if (expr->binary.op == BIN_MOD &&
          (!is_integer_type(left) || !is_integer_type(right))) {
        fprintf(stderr, "remainder requires integer operands\n");
        exit(1);
      }

      enum TypeKind common = numeric_common_operand_type(
        expr->binary.left, left, expr->binary.right, right);
      if (common == TYPE_INVALID) {
        fprintf(stderr, "no safe common integer type\n");
        exit(1);
      }
      return common;
    }

    default:
      fprintf(stderr, "cannot infer expression type: %d\n", expr->kind);
      exit(1);
  }
}

// Guard against division by zero, and against signed MIN / -1 overflow.
// Unsigned division has no signed-overflow case and uses udiv/urem.
LLVMValueRef codegen_divrem(struct Codegen* cg, LLVMValueRef left,
                                     LLVMValueRef right, enum TypeKind type,
                                     b8 remainder) {
  LLVMTypeRef llvm_type = codegen_type(cg, type);
  LLVMValueRef zero = LLVMConstInt(llvm_type, 0, false);
  LLVMValueRef by_zero = LLVMBuildICmp(cg->builder, LLVMIntEQ,
    right, zero, "div.is_zero");
  LLVMValueRef invalid = by_zero;

  if (type_is_signed(type)) {
    u64 min_bits = 1ULL << (type_width(type) - 1);
    LLVMValueRef minimum = LLVMConstInt(llvm_type, min_bits, false);
    LLVMValueRef negative_one = LLVMConstAllOnes(llvm_type);
    LLVMValueRef min_value = LLVMBuildICmp(cg->builder, LLVMIntEQ,
      left, minimum, "div.is_min");
    LLVMValueRef by_negative_one = LLVMBuildICmp(cg->builder, LLVMIntEQ,
      right, negative_one, "div.is_negative_one");
    LLVMValueRef overflow = LLVMBuildAnd(cg->builder, min_value,
      by_negative_one, "div.overflow");
    invalid = LLVMBuildOr(cg->builder, by_zero, overflow, "div.invalid");
  }

  LLVMValueRef reason = LLVMBuildSelect(cg->builder, by_zero,
    LLVMConstInt(cg->i32, 1, false), LLVMConstInt(cg->i32, 2, false),
    "div.error_reason");
  LLVMBasicBlockRef current = LLVMGetInsertBlock(cg->builder);
  LLVMValueRef function = LLVMGetBasicBlockParent(current);
  LLVMBasicBlockRef fail_block = LLVMAppendBasicBlockInContext(cg->context,
    function, "div.fail");
  LLVMBasicBlockRef safe_block = LLVMAppendBasicBlockInContext(cg->context,
    function, "div.safe");

  LLVMBuildCondBr(cg->builder, invalid, fail_block, safe_block);
  LLVMPositionBuilderAtEnd(cg->builder, fail_block);
  LLVMValueRef args[] = {reason};
  LLVMBuildCall2(cg->builder, cg->arithmetic_error_type,
    cg->arithmetic_error_fn, args, 1, "");
  LLVMBuildUnreachable(cg->builder);

  LLVMPositionBuilderAtEnd(cg->builder, safe_block);
  if (type_is_unsigned(type))
    return remainder ? LLVMBuildURem(cg->builder, left, right, "remtmp")
                     : LLVMBuildUDiv(cg->builder, left, right, "divtmp");
  return remainder ? LLVMBuildSRem(cg->builder, left, right, "remtmp")
                   : LLVMBuildSDiv(cg->builder, left, right, "divtmp");
}


// Dynamic bounds checks are shared by reads and writes. An unsigned
// comparison also rejects negative signed indices after sign extension.
LLVMValueRef codegen_integer_offset(struct Codegen* cg, struct Ast* expr) {
  enum TypeKind type = infer_expr_type(cg, expr);
  LLVMValueRef offset = codegen_expr(cg, expr, type);
  if (type_width(type) < 64)
    offset = type_is_signed(type)
      ? LLVMBuildSExt(cg->builder, offset, cg->i64, "index.signed")
      : LLVMBuildZExt(cg->builder, offset, cg->i64, "index.unsigned");
  return offset;
}


// Array operands decay only in explicit pointer/address casts.
internal b8 codegen_cast_source_pointer(struct Codegen* cg, struct Ast* expr) {
  if (expr->kind == AST_IDENT || expr->kind == AST_FIELD || expr->kind == AST_INDEX)
    return codegen_place_type(cg, expr).array_length != 0;
  return codegen_pointer_candidate(cg, expr);
}

// Scalar and lane-wise casts share signedness, width and range rules.
LLVMValueRef codegen_numeric_cast(struct Codegen* cg, LLVMValueRef value,
    enum TypeKind from, enum TypeKind to, unsigned lanes) {
  if (from == to) return value;
  LLVMTypeRef target = codegen_type(cg, lanes ? type_vector(to, lanes) : to);
  if (type_is_integer(from) && type_is_integer(to)) {
    if (type_width(from) == type_width(to)) return value;
    if (type_width(from) > type_width(to))
      return LLVMBuildTrunc(cg->builder, value, target, "cast.truncate");
    return type_is_signed(from)
      ? LLVMBuildSExt(cg->builder, value, target, "cast.signed")
      : LLVMBuildZExt(cg->builder, value, target, "cast.unsigned");
  }
  if (type_is_float(from) && type_is_float(to))
    return from == TYPE_R32
      ? LLVMBuildFPExt(cg->builder, value, target, "cast.extend")
      : LLVMBuildFPTrunc(cg->builder, value, target, "cast.round");
  if (type_is_integer(from))
    return type_is_signed(from)
      ? LLVMBuildSIToFP(cg->builder, value, target, "cast.signed.float")
      : LLVMBuildUIToFP(cg->builder, value, target, "cast.unsigned.float");

  // Guard the conversion before LLVM's fptosi/fptoui can produce poison.
  // Compare in double precision so small integer boundaries are exact.
  LLVMTypeRef real = codegen_type(cg, TYPE_R64);
  if (lanes) real = LLVMVectorType(real, lanes);
  LLVMValueRef wide = from == TYPE_R32
    ? LLVMBuildFPExt(cg->builder, value, real, "cast.check.extend") : value;
  double power = (double)(1ULL << (type_width(to) - 1));
  double minimum = type_is_signed(to) ? -power : 0.0;
  double maximum_exclusive = type_is_signed(to) ? power : power * 2.0;
  double lower_exclusive = minimum - 1.0;
  LLVMValueRef lower = LLVMConstReal(codegen_type(cg, TYPE_R64), lower_exclusive);
  LLVMValueRef upper = LLVMConstReal(codegen_type(cg, TYPE_R64), maximum_exclusive);
  if (lanes) {
    LLVMValueRef lower_lanes[64], upper_lanes[64];
    for (unsigned i = 0; i < lanes; i++) {
      lower_lanes[i] = lower;
      upper_lanes[i] = upper;
    }
    lower = LLVMConstVector(lower_lanes, lanes);
    upper = LLVMConstVector(upper_lanes, lanes);
  }
  LLVMValueRef low = LLVMBuildFCmp(cg->builder,
    lower_exclusive == minimum ? LLVMRealOGE : LLVMRealOGT,
    wide, lower, "cast.lower");
  LLVMValueRef high = LLVMBuildFCmp(cg->builder, LLVMRealOLT,
    wide, upper, "cast.upper");
  LLVMValueRef valid = LLVMBuildAnd(cg->builder, low, high, "cast.valid");
  if (lanes) {
    LLVMValueRef all = LLVMConstInt(LLVMInt1TypeInContext(cg->context), 1, false);
    for (unsigned i = 0; i < lanes; i++) {
      LLVMValueRef lane = LLVMBuildExtractElement(cg->builder, valid,
        LLVMConstInt(cg->i32, i, false), "cast.valid.lane");
      all = LLVMBuildAnd(cg->builder, all, lane, "cast.valid.all");
    }
    valid = all;
  }
  LLVMValueRef fn = LLVMGetBasicBlockParent(LLVMGetInsertBlock(cg->builder));
  LLVMBasicBlockRef safe = LLVMAppendBasicBlockInContext(cg->context, fn, "cast.safe");
  LLVMBasicBlockRef fail = LLVMAppendBasicBlockInContext(cg->context, fn, "cast.fail");
  LLVMBuildCondBr(cg->builder, valid, safe, fail);
  LLVMPositionBuilderAtEnd(cg->builder, fail);
  LLVMValueRef reason = LLVMConstInt(cg->i32, 3, false);
  LLVMBuildCall2(cg->builder, cg->arithmetic_error_type, cg->arithmetic_error_fn, &reason, 1, "");
  LLVMBuildUnreachable(cg->builder);
  LLVMPositionBuilderAtEnd(cg->builder, safe);
  return type_is_signed(to)
    ? LLVMBuildFPToSI(cg->builder, value, target, "cast.float.signed")
    : LLVMBuildFPToUI(cg->builder, value, target, "cast.float.unsigned");
}

internal LLVMValueRef codegen_cast(struct Codegen* cg, struct Ast* expr) {
  struct Ast* operand = expr->type_expr.operand;
  enum TypeKind to = expr->type_expr.type;
  if (expr->type_expr.reinterpret_bits) {
    enum TypeKind from = infer_expr_type(cg, operand);
    LLVMValueRef value = codegen_expr(cg, operand, from);
    return LLVMBuildBitCast(cg->builder, value, codegen_type(cg, to), "bitcast");
  }
  if (codegen_cast_source_pointer(cg, operand)) {
    LLVMValueRef value = codegen_pointer_expr(cg, operand);
    // LLVM opaque pointers already have the same representation.
    if (expr->type_expr.shape) return value;
    return LLVMBuildPtrToInt(cg->builder, value, codegen_type(cg, to), "cast.address");
  }
  enum TypeKind from = infer_expr_type(cg, operand);
  LLVMValueRef value = codegen_expr(cg, operand, from);
  if (expr->type_expr.shape)
    return LLVMBuildIntToPtr(cg->builder, value,
      LLVMPointerTypeInContext(cg->context, 0), "cast.pointer");
  from = type_representation(from);
  to = type_representation(to);
  if (type_is_mask(to)) return value;
  if (type_is_vector(to)) {
    unsigned lanes = type_vector_lanes(to);
    enum TypeKind element = type_vector_element(to);
    if (type_is_vector(from))
      return codegen_numeric_cast(cg, value, type_vector_element(from), element, lanes);
    value = codegen_numeric_cast(cg, value, from, element, 0);
    LLVMValueRef seed = LLVMBuildInsertElement(cg->builder,
      LLVMGetUndef(codegen_type(cg, to)), value, LLVMConstInt(cg->i32, 0, false), "broadcast.seed");
    LLVMValueRef mask = LLVMConstNull(LLVMVectorType(cg->i32, lanes));
    return LLVMBuildShuffleVector(cg->builder, seed, LLVMGetUndef(codegen_type(cg, to)), mask, "broadcast");
  }
  return codegen_numeric_cast(cg, value, from, to, 0);
}

LLVMValueRef codegen_pointer_expr(struct Codegen* cg, struct Ast* expr) {
  if (expr->kind == AST_CAST) return codegen_cast(cg, expr);
  if (expr->kind == AST_CALL) return codegen_call(cg, expr);
  if (expr->kind == AST_NULL)
    return LLVMConstNull(LLVMPointerTypeInContext(cg->context, 0));
  if (expr->kind == AST_UNARY && expr->unary.op == UN_ADDRESS_OF)
    return codegen_place_address(cg, expr->unary.operand);
  if (expr->kind == AST_BINARY) {
    struct PlaceType type = codegen_pointer_type(cg, expr->binary.left);
    LLVMValueRef base = codegen_pointer_expr(cg, expr->binary.left);
    LLVMValueRef offset = codegen_integer_offset(cg, expr->binary.right);
    if (expr->binary.op == BIN_SUB)
      offset = LLVMBuildNeg(cg->builder, offset, "pointer.negate");
    return LLVMBuildGEP2(cg->builder, codegen_pointer_element(cg, type.type, type.struct_name, type.array_length), base, &offset, 1, "pointer.offset");
  }
  if (expr->kind == AST_IDENT)
    return codegen_array_base(cg, locals_find(cg, expr->name));
  if ((expr->kind == AST_FIELD || expr->kind == AST_INDEX) && codegen_place_type(cg, expr).array_length > 0)
    return codegen_place_address(cg, expr);
  return LLVMBuildLoad2(cg->builder, LLVMPointerTypeInContext(cg->context, 0),
    codegen_place_address(cg, expr), "pointer.field");
}

// A pointer-valued place is a slot containing an address, not its pointee.
void codegen_pointer_update(struct Codegen* cg, LLVMValueRef address,
    enum TypeKind type, const char* name, i64 shape, enum AssignOp op, struct Ast* rhs) {
  LLVMTypeRef pointer = LLVMPointerTypeInContext(cg->context, 0);
  LLVMValueRef base = LLVMBuildLoad2(cg->builder, pointer, address, "pointer.old");
  LLVMValueRef offset = rhs ? codegen_integer_offset(cg, rhs) : LLVMConstInt(cg->i64, 1, false);
  if (op == ASSIGN_SUB || op == ASSIGN_DEC)
    offset = LLVMBuildNeg(cg->builder, offset, "pointer.negate");
  LLVMTypeRef element = codegen_pointer_element(cg, type, name, shape);
  LLVMValueRef result = LLVMBuildGEP2(cg->builder, element, base, &offset, 1, "pointer.update");
  LLVMBuildStore(cg->builder, result, address);
}

// Evaluate a numeric scalar place's address and old value once.
void codegen_component_update(struct Codegen* cg, LLVMValueRef address,
    enum TypeKind type, enum AssignOp op, struct Ast* rhs) {
  LLVMValueRef old = LLVMBuildLoad2(cg->builder, codegen_type(cg, type), address, "component.old");
  LLVMValueRef result;
  if (assign_is_shift(op))
    result = codegen_shift(cg, old, rhs, type, op == ASSIGN_SHIFT_RIGHT);
  else {
    LLVMTypeRef scalar = codegen_type(cg, type);
    LLVMValueRef amount = rhs ? codegen_expr(cg, rhs, type) : type_is_float(type)
      ? LLVMConstReal(scalar, 1.0) : LLVMConstInt(scalar, 1, false);
    switch (op) {
      case ASSIGN_INC: case ASSIGN_ADD: result = type_is_float(type) ? LLVMBuildFAdd(cg->builder, old, amount, "component.add") : LLVMBuildAdd(cg->builder, old, amount, "component.add"); break;
      case ASSIGN_DEC: case ASSIGN_SUB: result = type_is_float(type) ? LLVMBuildFSub(cg->builder, old, amount, "component.sub") : LLVMBuildSub(cg->builder, old, amount, "component.sub"); break;
      case ASSIGN_MUL: result = type_is_float(type) ? LLVMBuildFMul(cg->builder, old, amount, "component.mul") : LLVMBuildMul(cg->builder, old, amount, "component.mul"); break;
      case ASSIGN_DIV: result = type_is_float(type) ? LLVMBuildFDiv(cg->builder, old, amount, "component.div") : codegen_divrem(cg, old, amount, type, FALSE); break;
      case ASSIGN_MOD: result = codegen_divrem(cg, old, amount, type, TRUE); break;
      case ASSIGN_BIT_AND: result = LLVMBuildAnd(cg->builder, old, amount, "component.and"); break;
      case ASSIGN_BIT_OR: result = LLVMBuildOr(cg->builder, old, amount, "component.or"); break;
      case ASSIGN_BIT_XOR: result = LLVMBuildXor(cg->builder, old, amount, "component.xor"); break;
      default: fprintf(stderr, "unsupported component compound operator\n"); exit(1);
    }
  }
  LLVMBuildStore(cg->builder, result, address);
}

// Compile an expression using the destination's integer width when applicable.
LLVMValueRef codegen_expr(struct Codegen* cg, struct Ast* expr,
                                   enum TypeKind expected) {
  LLVMTypeRef type = codegen_type(cg, expected);
  if (expr->kind == AST_SWITCH_EXPR) {
    enum TypeKind actual = expr->switch_stmt.result_type;
    LLVMValueRef value = codegen_switch(cg, expr, codegen_type(cg, actual), NULL);
    return actual == expected ? value : codegen_widen(cg, value, actual, expected);
  }
  if (type_is_vector(expected)) {
    if (type_is_mask(expected) && expr->kind == AST_UNARY && expr->unary.op == UN_LOGICAL_NOT) {
      LLVMValueRef operand = codegen_expr(cg, expr->unary.operand, expected);
      LLVMTypeRef bits_type = LLVMVectorType(cg->i1, type_vector_lanes(expected));
      LLVMValueRef bits = LLVMBuildTrunc(cg->builder, operand, bits_type, "mask.bits");
      return LLVMBuildZExt(cg->builder, LLVMBuildNot(cg->builder, bits, "mask.not"), type, "mask.bytes");
    }
    if (expr->kind == AST_STRUCT_LITERAL) {
      LLVMValueRef value = LLVMGetUndef(type);
      for (int i = 0; i < expr->struct_literal.count; i++) {
        LLVMValueRef lane = codegen_expr(cg, expr->struct_literal.values[i], type_vector_element(expected));
        if (type_is_mask(expected)) lane = LLVMBuildZExt(cg->builder, lane, codegen_type(cg, TYPE_U8), "mask.lane");
        value = LLVMBuildInsertElement(cg->builder, value, lane, LLVMConstInt(cg->i32, (unsigned)i, false), "vector.insert");
      }
      return value;
    }
    if (expr->kind == AST_BINARY) {
      if (type_is_mask(expected) && is_comparison(expr->binary.op)) {
        enum TypeKind operands = infer_expr_type(cg, expr->binary.left);
        if (!type_is_vector(operands)) operands = infer_expr_type(cg, expr->binary.right);
        enum TypeKind element = type_vector_element(operands);
        LLVMValueRef left = codegen_vector_operand(cg, expr->binary.left, operands);
        LLVMValueRef right = codegen_vector_operand(cg, expr->binary.right, operands);
        LLVMValueRef bits;
        if (type_is_float(element)) {
          LLVMRealPredicate pred;
          switch (expr->binary.op) {
            case BIN_EQUAL: pred = LLVMRealOEQ; break;
            case BIN_NOT_EQUAL: pred = LLVMRealUNE; break;
            case BIN_LESS: pred = LLVMRealOLT; break;
            case BIN_LESS_EQUAL: pred = LLVMRealOLE; break;
            case BIN_GREATER: pred = LLVMRealOGT; break;
            case BIN_GREATER_EQUAL: pred = LLVMRealOGE; break;
            default: abort();
          }
          bits = LLVMBuildFCmp(cg->builder, pred, left, right, "mask.compare");
        } else {
          LLVMIntPredicate pred;
          b8 u = type_is_unsigned(element);
          switch (expr->binary.op) {
            case BIN_EQUAL: pred = LLVMIntEQ; break;
            case BIN_NOT_EQUAL: pred = LLVMIntNE; break;
            case BIN_LESS: pred = u ? LLVMIntULT : LLVMIntSLT; break;
            case BIN_LESS_EQUAL: pred = u ? LLVMIntULE : LLVMIntSLE; break;
            case BIN_GREATER: pred = u ? LLVMIntUGT : LLVMIntSGT; break;
            case BIN_GREATER_EQUAL: pred = u ? LLVMIntUGE : LLVMIntSGE; break;
            default: abort();
          }
          bits = LLVMBuildICmp(cg->builder, pred, left, right, "mask.compare");
        }
        return LLVMBuildZExt(cg->builder, bits, type, "mask.bytes");
      }
      LLVMValueRef a = codegen_vector_operand(cg, expr->binary.left, expected);
      if (binary_is_shift(expr->binary.op))
        return codegen_vector_shift(cg, a, expr->binary.right, expected,
          expr->binary.op == BIN_SHIFT_RIGHT);
      LLVMValueRef b = codegen_vector_operand(cg, expr->binary.right, expected);
      return codegen_vector_binary(cg, expected, expr->binary.op, a, b);
    }
  }

  switch (expr->kind) {
    case AST_COMPTIME_VALUE: {
      enum TypeKind actual = expr->comptime.type;
      LLVMValueRef value;
      if (type_is_float(actual)) {
        LLVMTypeRef integer = codegen_type(cg, actual == TYPE_R32 ? TYPE_U32 : TYPE_U64);
        value = LLVMConstBitCast(LLVMConstInt(integer, expr->comptime.bits, false),
                                codegen_type(cg, actual));
      } else value = LLVMConstInt(codegen_type(cg, actual), expr->comptime.bits, false);
      return codegen_widen(cg, value, actual, expected);
    }
    case AST_FUNCTION_REF:
      return functions_find(cg, expr->function_ref.name)->llvm_fn;
    case AST_NULL:
      if (type_is_callback(expected)) return LLVMConstNull(type);
      fprintf(stderr, "null requires a pointer context\n"); exit(1);
    case AST_CALLBACK_EQUAL: {
      LLVMValueRef left = codegen_expr(cg, expr->binary.left, expr->binary.callback_type);
      LLVMValueRef right = codegen_expr(cg, expr->binary.right, expr->binary.callback_type);
      return LLVMBuildICmp(cg->builder, expr->binary.op == BIN_EQUAL ? LLVMIntEQ : LLVMIntNE,
        left, right, "callback.compare");
    }
    case AST_LAYOUT_SIZE: case AST_LAYOUT_ALIGNMENT: {
      struct Ast query = *expr;
      query.kind = expr->kind == AST_LAYOUT_SIZE ? AST_SIZE : AST_ALIGNMENT;
      query.type_expr.operand = NULL;
      query.type_expr.length_expr = NULL;
      LLVMTypeRef usize_type = codegen_type(cg, TYPE_USIZE);
      struct CodegenStruct* view = query.type_expr.type == TYPE_STRUCT
        ? structs_find(cg, query.type_expr.struct_name) : NULL;
      if (view && struct_is_split_view(view->definition)) {
        struct CodegenStruct* record = structs_find(cg, split_view_record_tag(view->definition));
        LLVMValueRef value;
        if (expr->kind == AST_LAYOUT_ALIGNMENT)
          value = LLVMConstInt(usize_type, codegen_split_view_alignment(cg, view, record), false);
        else {
          LLVMValueRef length = codegen_expr(cg, expr->type_expr.length_expr, TYPE_USIZE), valid;
          LLVMValueRef bytes = codegen_split_view_size(cg, view, record, length, -1, NULL, &valid, NULL);
          value = LLVMBuildSelect(cg->builder, valid, bytes, LLVMConstNull(usize_type), "soa.layout.checked.bytes");
        }
        return codegen_widen(cg, value, TYPE_USIZE, expected);
      }
      u64 amount = native_layout_amount(cg, &query);
      LLVMValueRef value = LLVMConstInt(usize_type, amount, false);
      if (expr->kind == AST_LAYOUT_SIZE) {
        LLVMValueRef length = codegen_expr(cg, expr->type_expr.length_expr, TYPE_USIZE);
        LLVMValueRef fits = LLVMBuildICmp(cg->builder, LLVMIntULE, length,
          LLVMConstInt(usize_type, amount ? (u64)PTRDIFF_MAX / amount : 0, false), "layout.fits");
        LLVMValueRef bytes = LLVMBuildMul(cg->builder, length, value, "layout.bytes");
        value = LLVMBuildSelect(cg->builder, fits, bytes, LLVMConstNull(usize_type), "layout.checked.bytes");
      }
      return codegen_widen(cg, value, TYPE_USIZE, expected);
    }
    case AST_OFFSET: case AST_SIZE: case AST_ALIGNMENT: {
      u64 amount = native_layout_amount(cg, expr);
      return codegen_widen(cg, LLVMConstInt(cg->i64, amount, false), TYPE_U64, expected);
    }
    case AST_CAST:
      return codegen_widen(cg, codegen_cast(cg, expr), expr->type_expr.type, expected);
    case AST_CALL: {
      if (!expr->call.indirect && strcmp(expr->call.callee, "print") == 0) {
        fprintf(stderr, "print cannot be used as an expression\n");
        exit(1);
      }

      enum TypeKind actual = expr->call.signature->function.return_type;
      LLVMValueRef value = codegen_call(cg, expr);
      if (actual == expected)
        return value;
      if (type_can_widen(actual, expected))
        return codegen_widen(cg, value, actual, expected);
      if (actual == TYPE_BOOL || expected == TYPE_BOOL) {
        fprintf(stderr, "cannot implicitly convert bool and integer\n");
        exit(1);
      }
      fprintf(stderr, "cannot implicitly convert %s to %s\n",
        type_name(actual), type_name(expected));
      exit(1);
    }

    case AST_CHAR:
      if (expected != TYPE_CHAR) {
        fprintf(stderr, "cannot implicitly convert char to %s\n", type_name(expected));
        exit(1);
      }
      return LLVMConstInt(type, expr->char_value, false);

    case AST_STRING:
      if (expected != TYPE_STR) {
        fprintf(stderr, "cannot implicitly convert str to %s\n", type_name(expected));
        exit(1);
      }
      return LLVMBuildGlobalStringPtr(cg->builder, expr->string_value, "str.literal");

    case AST_FLOAT:
      if (!type_is_float(expected) ||
          !numeric_literal_fits_float(expr, expected)) {
        fprintf(stderr, "floating-point literal does not fit in %s\n",
                type_name(expected));
        exit(1);
      }
      return LLVMConstReal(type, expr->float_value);

    case AST_BOOL:
      if (expected != TYPE_BOOL) {
        fprintf(stderr, "cannot implicitly convert bool to integer\n");
        exit(1);
      }
      return LLVMConstInt(cg->i1, expr->bool_value, false);

    case AST_INT:
      if (type_is_float(expected)) {
        if (!numeric_literal_fits_float(expr, expected)) {
          fprintf(stderr, "integer literal is not exactly representable in %s\n",
                  type_name(expected));
          exit(1);
        }
        double number = (double)expr->integer_magnitude;
        return LLVMConstReal(type, expr->integer_negative ? -number : number);
      }
      if (!type_is_numeric(expected)) {
        fprintf(stderr, "cannot implicitly convert numeric expression to %s\n",
                type_name(expected));
        exit(1);
      }
      if (!type_literal_fits(expected, expr->integer_magnitude,
                             expr->integer_negative)) {
        fprintf(stderr, "integer literal does not fit in %s\n",
                type_name(expected));
        exit(1);
      }
      // Mask to the LLVM integer width (LLVM 23 asserts otherwise).
      u64 bits = expr->integer_negative
        ? (u64)(0 - expr->integer_magnitude) : expr->integer_magnitude;
      int width = type_width(expected);
      if (width < 64)
        bits &= (1ULL << width) - 1;
      return LLVMConstInt(type, bits, false);

    case AST_UNARY: {
      if (expr->unary.op == UN_BIT_NOT) {
        enum TypeKind actual = infer_expr_type(cg, expr);
        LLVMValueRef operand = codegen_expr(cg, expr->unary.operand, actual);
        return codegen_widen(cg, LLVMBuildNot(cg->builder, operand, "bit.not"), actual, expected);
      }
      if (expr->unary.op == UN_LOGICAL_NOT) {
        if (expected != TYPE_BOOL ||
            infer_expr_type(cg, expr->unary.operand) != TYPE_BOOL) {
          fprintf(stderr, "logical not requires bool\n");
          exit(1);
        }
        LLVMValueRef value = codegen_expr(cg, expr->unary.operand, TYPE_BOOL);
        return LLVMBuildNot(cg->builder, value, "nottmp");
      }
      if (!(type_is_signed(expected) || type_is_float(expected)) ||
          !(type_is_signed(infer_expr_type(cg, expr->unary.operand)) ||
            type_is_float(infer_expr_type(cg, expr->unary.operand)))) {
        fprintf(stderr, "unary negation requires integer of signed type\n");
        exit(1);
      }

      if (expr->unary.op == UN_NEGATE) {
        LLVMValueRef value = codegen_expr(cg, expr->unary.operand, expected);
        return type_is_float(expected)
          ? LLVMBuildFNeg(cg->builder, value, "fnegtmp")
          : LLVMBuildNeg(cg->builder, value, "negtmp");
      }

      fprintf(stderr, "unknown unary operator\n");
      exit(1);
    }

    case AST_FIELD:
    case AST_INDEX: {
      struct PlaceType place = codegen_place_type(cg, expr);
      if (place.type == TYPE_STRUCT) {
        fprintf(stderr, "struct cannot be used as a whole value\n"); exit(1);
      }
      enum TypeKind source = expr->kind == AST_FIELD ? expr->field.value_source : expr->index.value_source;
      if (source) {
        struct Ast* base = expr->kind == AST_FIELD ? expr->field.base : expr->index.base;
        LLVMValueRef whole = codegen_expr(cg, base, source);
        LLVMValueRef value;
        if (expr->kind == AST_FIELD && expr->field.ordinal == AST_FIELD_SWIZZLE_ORDINAL) {
          unsigned indices[4];
          unsigned count = type_vector_swizzle(source, expr->field.field, indices);
          value = codegen_swizzle_value(cg, whole, indices, count);
        } else {
          LLVMValueRef index;
          if (expr->kind == AST_FIELD) {
            index = LLVMConstInt(cg->i32, (unsigned)type_vector_component(source, expr->field.field), false);
          } else {
            index = codegen_integer_offset(cg, expr->index.offset);
            codegen_index_guard(cg, index, type_vector_lanes(source));
            index = LLVMBuildTrunc(cg->builder, index, cg->i32, "vector.index");
          }
          value = LLVMBuildExtractElement(cg->builder, whole, index, "vector.select");
          if (type_is_mask(source)) value = LLVMBuildTrunc(cg->builder, value, cg->i1, "mask.lane");
        }
        return place.type == expected ? value : codegen_widen(cg, value, place.type, expected);
      }
      if (ast_is_split_vector(expr)) {
        LLVMValueRef addresses[4];
        codegen_split_vector_addresses(cg, expr, addresses);
        return codegen_split_vector_gather(cg, place.type, addresses);
      }
      LLVMValueRef address = codegen_place_address(cg, expr);
      b8 mask_lane = codegen_mask_lane(cg, expr);
      LLVMValueRef value = LLVMBuildLoad2(cg->builder,
        codegen_type(cg, mask_lane ? TYPE_U8 : place.type), address, "aggregate.load");
      if (mask_lane) value = LLVMBuildTrunc(cg->builder, value, cg->i1, "mask.lane");
      if (place.type == expected) return value;
      return codegen_widen(cg, value, place.type, expected);
    }

    case AST_IDENT: {
      struct Local* local = locals_find(cg, expr->name);
      if (!local) {
        fprintf(stderr, "unknown identifier: %s\n", expr->name);
        exit(1);
      }
      if (local->array_length) {
        fprintf(stderr, "array cannot be used as a value: %s\n", expr->name);
        exit(1);
      }

      LLVMValueRef value = LLVMBuildLoad2(cg->builder,
        codegen_type(cg, local->type), local->const_decl ? codegen_const_storage(cg, local) : local->alloca, expr->name);

      if (local->type == expected)
        return value;

      if (type_can_widen(local->type, expected))
        return codegen_widen(cg, value, local->type, expected);

      if (local->type == TYPE_BOOL || expected == TYPE_BOOL) {
        fprintf(stderr, "cannot implicitly convert bool and integer: %s\n", expr->name);
        exit(1);
      }

      fprintf(stderr, "cannot implicitly convert %s to %s: %s\n",
        type_name(local->type), type_name(expected), expr->name);
      exit(1);
    }

    case AST_BINARY: {
      if (binary_is_bitwise(expr->binary.op)) {
        enum TypeKind actual = infer_expr_type(cg, expr);
        LLVMValueRef left = codegen_expr(cg, expr->binary.left, actual);
        LLVMValueRef result;
        if (binary_is_shift(expr->binary.op)) {
          result = codegen_shift(cg, left, expr->binary.right, actual,
                                 expr->binary.op == BIN_SHIFT_RIGHT);
        } else {
          LLVMValueRef right = codegen_expr(cg, expr->binary.right, actual);
          if (expr->binary.op == BIN_BIT_AND) result = LLVMBuildAnd(cg->builder, left, right, "bit.and");
          else if (expr->binary.op == BIN_BIT_OR) result = LLVMBuildOr(cg->builder, left, right, "bit.or");
          else result = LLVMBuildXor(cg->builder, left, right, "bit.xor");
        }
        return codegen_widen(cg, result, actual, expected);
      }
      if (expr->binary.op == BIN_LOGICAL_AND ||
          expr->binary.op == BIN_LOGICAL_OR) {
        if (expected != TYPE_BOOL ||
            infer_expr_type(cg, expr->binary.left) != TYPE_BOOL ||
            infer_expr_type(cg, expr->binary.right) != TYPE_BOOL) {
          fprintf(stderr, "logical operators require bool\n");
          exit(1);
        }

        // The left side always runs. The right side runs only when needed.
        LLVMValueRef left = codegen_expr(cg, expr->binary.left, TYPE_BOOL);
        LLVMBasicBlockRef left_block = LLVMGetInsertBlock(cg->builder);
        LLVMValueRef fn = LLVMGetBasicBlockParent(left_block);
        LLVMBasicBlockRef right_block = LLVMAppendBasicBlockInContext(
          cg->context, fn, "logical.rhs");
        LLVMBasicBlockRef end_block = LLVMAppendBasicBlockInContext(
          cg->context, fn, "logical.end");
        b8 is_and = expr->binary.op == BIN_LOGICAL_AND;

        LLVMBuildCondBr(cg->builder, left,
          is_and ? right_block : end_block,
          is_and ? end_block : right_block);

        LLVMPositionBuilderAtEnd(cg->builder, right_block);
        LLVMValueRef right = codegen_expr(cg, expr->binary.right, TYPE_BOOL);
        // RHS may contain nested logical operators; capture its actual exit block.
        LLVMBasicBlockRef right_exit = LLVMGetInsertBlock(cg->builder);
        LLVMBuildBr(cg->builder, end_block);

        LLVMPositionBuilderAtEnd(cg->builder, end_block);
        LLVMValueRef result = LLVMBuildPhi(cg->builder, cg->i1, "logical.result");
        LLVMValueRef values[2] = {
          LLVMConstInt(cg->i1, is_and ? 0 : 1, false), right
        };
        LLVMBasicBlockRef predecessors[2] = {left_block, right_exit};
        LLVMAddIncoming(result, values, predecessors, 2);
        return result;
      }

      if (codegen_is_pointer_difference(cg, expr)) {
        struct PlaceType place = codegen_pointer_type(cg, expr->binary.left);
        LLVMTypeRef element = codegen_pointer_element(cg, place.type, place.struct_name, place.array_length);
        LLVMTypeRef native = codegen_type(cg, TYPE_ISIZE);
        LLVMValueRef left = codegen_pointer_expr(cg, expr->binary.left);
        LLVMValueRef right = codegen_pointer_expr(cg, expr->binary.right);
        left = LLVMBuildPtrToInt(cg->builder, left, native, "pointer.left.address");
        right = LLVMBuildPtrToInt(cg->builder, right, native, "pointer.right.address");
        // Divide the unsigned magnitude before applying the sign. This avoids
        // losing a representable element count when the byte distance is large.
        LLVMValueRef negative = LLVMBuildICmp(cg->builder, LLVMIntULT, left, right, "pointer.negative");
        LLVMValueRef forward = LLVMBuildSub(cg->builder, left, right, "pointer.forward");
        LLVMValueRef backward = LLVMBuildSub(cg->builder, right, left, "pointer.backward");
        LLVMValueRef bytes = LLVMBuildSelect(cg->builder, negative, backward, forward, "pointer.bytes");
        LLVMValueRef stride = LLVMConstInt(native, LLVMABISizeOfType(cg->target_data, element), false);
        LLVMValueRef count = LLVMBuildUDiv(cg->builder, bytes, stride, "pointer.elements");
        LLVMValueRef negated = LLVMBuildNeg(cg->builder, count, "pointer.negative.elements");
        LLVMValueRef result = LLVMBuildSelect(cg->builder, negative, negated, count, "pointer.difference");
        return codegen_widen(cg, result, TYPE_ISIZE, expected);
      }
      if (codegen_is_pointer_comparison(cg, expr)) {
        LLVMValueRef left = codegen_pointer_expr(cg, expr->binary.left);
        LLVMValueRef right = codegen_pointer_expr(cg, expr->binary.right);
        LLVMIntPredicate predicate;
        switch (expr->binary.op) {
          case BIN_EQUAL: predicate = LLVMIntEQ; break;
          case BIN_NOT_EQUAL: predicate = LLVMIntNE; break;
          case BIN_LESS: predicate = LLVMIntULT; break;
          case BIN_LESS_EQUAL: predicate = LLVMIntULE; break;
          case BIN_GREATER: predicate = LLVMIntUGT; break;
          case BIN_GREATER_EQUAL: predicate = LLVMIntUGE; break;
          default: fprintf(stderr, "invalid pointer comparison\n"); exit(1);
        }
        return LLVMBuildICmp(cg->builder, predicate, left, right, "pointer.compare");
      }
      if (is_comparison(expr->binary.op)) {
        // Validate operands independently of the requested destination type.
        enum TypeKind left_type = infer_expr_type(cg, expr->binary.left);
        enum TypeKind right_type = infer_expr_type(cg, expr->binary.right);
        enum TypeKind operand_type;

        if (expr->binary.op == BIN_EQUAL || expr->binary.op == BIN_NOT_EQUAL) {
          if (left_type == TYPE_BOOL && right_type == TYPE_BOOL)
            operand_type = TYPE_BOOL;
          else if (left_type == TYPE_CHAR && right_type == TYPE_CHAR)
            operand_type = TYPE_CHAR;
          else if ((type_is_enum(left_type) || type_is_distinct(left_type)) && left_type == right_type)
            operand_type = left_type;
          else if (type_is_numeric(left_type) && type_is_numeric(right_type))
            operand_type = numeric_common_operand_type(
              expr->binary.left, left_type, expr->binary.right, right_type);
          else {
            fprintf(stderr, "incompatible types in equality comparison\n");
            exit(1);
          }
        } else {
          if (!type_is_numeric(left_type) || !type_is_numeric(right_type)) {
            fprintf(stderr, "ordered comparison requires integers\n");
            exit(1);
          }
          operand_type = numeric_common_operand_type(
            expr->binary.left, left_type, expr->binary.right, right_type);
        }

        if (operand_type == TYPE_INVALID) {
          fprintf(stderr, "no safe common integer type\n");
          exit(1);
        }
        if (expected != TYPE_BOOL) {
          fprintf(stderr, "cannot implicitly convert bool to integer\n");
          exit(1);
        }

        LLVMValueRef left = codegen_expr(cg, expr->binary.left, operand_type);
        LLVMValueRef right = codegen_expr(cg, expr->binary.right, operand_type);
        if (type_is_float(operand_type)) {
          LLVMRealPredicate predicate;
          switch (expr->binary.op) {
            case BIN_EQUAL:         predicate = LLVMRealOEQ; break;
            case BIN_NOT_EQUAL:     predicate = LLVMRealUNE; break;
            case BIN_LESS:          predicate = LLVMRealOLT; break;
            case BIN_LESS_EQUAL:    predicate = LLVMRealOLE; break;
            case BIN_GREATER:       predicate = LLVMRealOGT; break;
            case BIN_GREATER_EQUAL: predicate = LLVMRealOGE; break;
            default: fprintf(stderr, "invalid float comparison\n"); exit(1);
          }
          return LLVMBuildFCmp(cg->builder, predicate, left, right, "fcmp");
        }

        LLVMIntPredicate predicate;

        b8 unsigned_operands = type_is_unsigned(operand_type);
        switch (expr->binary.op) {
          case BIN_EQUAL:         predicate = LLVMIntEQ; break;
          case BIN_NOT_EQUAL:     predicate = LLVMIntNE; break;
          case BIN_LESS:          predicate = unsigned_operands ? LLVMIntULT : LLVMIntSLT; break;
          case BIN_LESS_EQUAL:    predicate = unsigned_operands ? LLVMIntULE : LLVMIntSLE; break;
          case BIN_GREATER:       predicate = unsigned_operands ? LLVMIntUGT : LLVMIntSGT; break;
          case BIN_GREATER_EQUAL: predicate = unsigned_operands ? LLVMIntUGE : LLVMIntSGE; break;
          default: fprintf(stderr, "invalid comparison\n"); exit(1);
        }

        return LLVMBuildICmp(cg->builder, predicate, left, right, "cmptmp");
      }

      if (!type_is_numeric(expected)) {
        fprintf(stderr, "cannot implicitly convert numeric expression to %s\n",
                type_name(expected));
        exit(1);
      }

      LLVMValueRef left = codegen_expr(cg, expr->binary.left, expected);
      LLVMValueRef right = codegen_expr(cg, expr->binary.right, expected);

      if (type_is_float(expected)) {
        switch (expr->binary.op) {
          case BIN_ADD: return LLVMBuildFAdd(cg->builder, left, right, "faddtmp");
          case BIN_SUB: return LLVMBuildFSub(cg->builder, left, right, "fsubtmp");
          case BIN_MUL: return LLVMBuildFMul(cg->builder, left, right, "fmultmp");
          case BIN_DIV: return LLVMBuildFDiv(cg->builder, left, right, "fdivtmp");
          default: fprintf(stderr, "floating-point operator not supported\n"); exit(1);
        }
      }

      switch (expr->binary.op) {
        case BIN_ADD:
          return LLVMBuildAdd(cg->builder, left, right, "addtmp");
        case BIN_SUB:
          return LLVMBuildSub(cg->builder, left, right, "subtmp");
        case BIN_MUL:
          return LLVMBuildMul(cg->builder, left, right, "multmp");
        case BIN_DIV:
          return codegen_divrem(cg, left, right, expected, FALSE);
        case BIN_MOD:
          return codegen_divrem(cg, left, right, expected, TRUE);
        default:
          fprintf(stderr, "unknown binary operator\n");
          exit(1);
      }
    }

    default:
      fprintf(stderr, "expr kind not supported: %d\n", expr->kind);
      exit(1);
  }
}

// Calls are resolved using declarations registered before function bodies.
// All arguments are evaluated left-to-right into the callee's expected types.
LLVMTypeRef codegen_signature(struct Codegen* cg, struct Ast* sig) {
  LLVMTypeRef small_args[32];
  int count = sig->function.parameter_count;
  struct CompilerArenaMark mark = compiler_arena_mark(cg->scratch);
  LLVMTypeRef* args = count <= 32 ? small_args :
    compiler_storage_alloc(cg->scratch, (size_t)count, sizeof(*args), FALSE);
  for (int i = 0; i < count; i++) {
    struct Parameter* param = &sig->function.parameters[i];
    args[i] = param->array_length ? LLVMPointerTypeInContext(cg->context, 0) :
      codegen_declared_type(cg, param->type, param->struct_name, param->struct_tagged);
  }
  LLVMTypeRef result = shape_is_pointer(sig->function.return_shape) ? LLVMPointerTypeInContext(cg->context, 0) :
    codegen_declared_type(cg, sig->function.return_type, sig->function.return_struct_name,
      sig->function.return_struct_tagged);
  if (sig->function.return_shape > 0) result = LLVMArrayType2(result, (u64)sig->function.return_shape);
  LLVMTypeRef signature = LLVMFunctionType(result, count ? args : NULL, (unsigned)count, false);
  if (count > 32) compiler_arena_rewind(cg->scratch, mark);
  return signature;
}

LLVMValueRef codegen_call(struct Codegen* cg, struct Ast* call) {
  if (call->call.view_copy) return codegen_view_copy(cg, call);
  if (call->call.view_bind) return codegen_view_bind(cg, call);
  if (call->call.vector_constructor) return codegen_vector_constructor(cg, call);
  if (call->call.asm_type) return codegen_inline_asm(cg, call);
  if (call->call.cpu_supports) return codegen_cpu_supports(cg, call);
  if (call->call.math_intrinsic) return codegen_math(cg, call);
  if (call->call.atomic_op) return codegen_atomic(cg, call);
  if (call->call.fused_multiply_add) return codegen_fma(cg, call);
  if (call->call.vector_reduction) return codegen_vector_reduction(cg, call);
  if (call->call.vector_memory_alignment) return codegen_vector_memory(cg, call);
  if (call->call.vector_shuffle_sources) return codegen_vector_shuffle(cg, call);
  if (call->call.tail_mask) return codegen_tail_mask(cg, call);
  if (call->call.vector_compaction) return codegen_vector_compaction(cg, call);
  if (call->call.vector_select) return codegen_vector_select(cg, call);
  struct Ast* sig = call->call.signature;
  LLVMTypeRef fn_type;
  LLVMValueRef target;
  if (call->call.indirect) {
    target = codegen_expr(cg, call->call.indirect, call->call.callback_type);
    fn_type = codegen_signature(cg, sig);
  } else {
    struct Function* fn = functions_find(cg, sig->function_link_name ? sig->function_link_name : call->call.callee);
    target = fn->llvm_fn;
    fn_type = fn->llvm_type;
  }
  int count = call->call.arg_count;
  LLVMValueRef small_args[32];
  struct CompilerArenaMark mark = compiler_arena_mark(cg->scratch);
  LLVMValueRef* args = count <= 32 ? small_args :
    compiler_storage_alloc(cg->scratch, (size_t)count, sizeof(*args), FALSE);
  for (int step = 0; step < count; step++) {
    int i = call->call.reverse_operator ? count - 1 - step : step;
    struct Parameter* param = &sig->function.parameters[i];
    if (param->array_length) {
      args[i] = codegen_pointer_expr(cg, call->call.args[i]);
    } else if (param->type == TYPE_STRUCT) {
      struct CodegenStruct* def = structs_resolve(cg,
        param->struct_name, param->struct_tagged);
      args[i] = codegen_struct_expr(cg, call->call.args[i], def->name);
    } else {
      args[i] = codegen_expr(cg, call->call.args[i], param->type);
    }
  }
  LLVMValueRef value = LLVMBuildCall2(cg->builder, fn_type, target,
    count ? args : NULL, (unsigned)count,
    sig->function.return_type == TYPE_VOID && !sig->function.return_shape ? "" : "calltmp");
  if (count > 32) compiler_arena_rewind(cg->scratch, mark);
  return value;
}
