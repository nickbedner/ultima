#ifdef _WIN32
#include <direct.h>
#else
#include <unistd.h>
#define _getcwd getcwd
#endif
#include <inttypes.h>
#include <llvm-c/Analysis.h>
#include <llvm-c/BitWriter.h>
#include <llvm-c/Core.h>
#include <llvm-c/ExecutionEngine.h>
#include <llvm-c/Target.h>
#include <llvm-c/TargetMachine.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <process.h>
#endif

#include "ultima_base.h"
#include "ast.h"
#include "integer.h"
#include "numeric.h"
#include "parser.h"
#include "semantic.h"
#include "token.h"

#ifndef ULTIMA_CLANG_PATH
#define ULTIMA_CLANG_PATH "C:\\LLVM-dev\\bin\\clang.exe"
#endif
#ifndef ULTIMA_RUNTIME_PATH
#define ULTIMA_RUNTIME_PATH "..\\src\\runtime.c"
#endif

static inline void verify_llvm(LLVMModuleRef mod) {
  char* error = NULL;
  if (LLVMVerifyModule(mod, LLVMAbortProcessAction, &error)) {
    fprintf(stderr, "LLVM verify error: %s\n", error);
    LLVMDisposeMessage(error);
    exit(1);
  }
}

struct Local {
  const char* name;
  LLVMValueRef alloca;
  enum TypeKind type;
  int array_length;
  const char* struct_name;
};

struct Function {
  const char* name;
  struct Ast* ast;
  enum TypeKind return_type;
  LLVMTypeRef llvm_type;
  LLVMValueRef llvm_fn;
};

struct CodegenStruct {
  const char* name;
  struct StructDef* definition;
  LLVMTypeRef llvm_type;
};

struct Codegen {
  LLVMContextRef context;
  LLVMModuleRef mod;
  LLVMBuilderRef builder;
  LLVMTypeRef i1;
  LLVMTypeRef i32;
  LLVMTypeRef i64;
  LLVMValueRef print_i32_fn;
  LLVMTypeRef print_i32_type;
  LLVMValueRef print_i64_fn;
  LLVMTypeRef print_i64_type;
  LLVMValueRef print_u64_fn;
  LLVMTypeRef print_u64_type;
  LLVMValueRef print_char_fn;
  LLVMTypeRef print_char_type;
  LLVMValueRef print_str_fn;
  LLVMTypeRef print_str_type;
  LLVMValueRef print_bool_fn;
  LLVMTypeRef print_bool_type;
  LLVMValueRef print_r32_fn;
  LLVMTypeRef print_r32_type;
  LLVMValueRef print_r64_fn;
  LLVMTypeRef print_r64_type;
  LLVMValueRef arithmetic_error_fn;
  LLVMTypeRef arithmetic_error_type;
  LLVMValueRef bounds_error_fn;
  LLVMTypeRef bounds_error_type;
  struct CodegenStruct structs[128];
  int struct_count;
  struct Local locals[256];
  int locals_count;
  int scope_start;
  enum TypeKind current_return_type;
  const char* current_return_struct_name;
  struct Function functions[128];
  int function_count;
  LLVMBasicBlockRef loop_continue;
  LLVMBasicBlockRef loop_break;
};

internal struct Local* locals_find(struct Codegen* cg, const char* name) {
  for (int i = cg->locals_count - 1; i >= 0; i--) {
    if (strcmp(cg->locals[i].name, name) == 0)
      return &cg->locals[i];
  }

  return NULL;
}

internal void locals_put(struct Codegen* cg, const char* name,
                         LLVMValueRef alloca, enum TypeKind type) {
  for (int i = cg->scope_start; i < cg->locals_count; i++) {
    if (strcmp(cg->locals[i].name, name) == 0) {
      fprintf(stderr, "duplicate variable: %s\n", name);
      exit(1);
    }
  }

  if (cg->locals_count >= 256) {
    fprintf(stderr, "too many local variables\n");
    exit(1);
  }

  struct Local* local = &cg->locals[cg->locals_count++];
  local->name = name;
  local->alloca = alloca;
  local->type = type;
  local->array_length = 0;
  local->struct_name = NULL;
}

internal LLVMTypeRef codegen_type(struct Codegen* cg, enum TypeKind type) {
  if (type_is_integer(type))
    return LLVMIntTypeInContext(cg->context, (unsigned)type_width(type));
  switch (type) {
    case TYPE_I32:
      return cg->i32;
    case TYPE_I64:
      return cg->i64;
    case TYPE_R32:
      return LLVMFloatTypeInContext(cg->context);
    case TYPE_R64:
      return LLVMDoubleTypeInContext(cg->context);
    case TYPE_CHAR:
      return LLVMIntTypeInContext(cg->context, 8);
    case TYPE_STR:
      return LLVMPointerTypeInContext(cg->context, 0);
    case TYPE_BOOL:
      return cg->i1;
    case TYPE_VOID:
      return LLVMVoidTypeInContext(cg->context);
    default:
      fprintf(stderr, "type not supported by codegen: %d\n", type);
      exit(1);
  }
}

internal struct CodegenStruct* structs_find(struct Codegen* cg, const char* name) {
  for (int i = 0; i < cg->struct_count; i++)
    if (strcmp(cg->structs[i].name, name) == 0) return &cg->structs[i];
  return NULL;
}

internal struct CodegenStruct* structs_resolve(struct Codegen* cg,
    const char* name, b8 tagged) {
  if (tagged) return structs_find(cg, name);
  for (int i = 0; i < cg->struct_count; i++) {
    struct StructDef* def = cg->structs[i].definition;
    if (def->alias && strcmp(def->alias, name) == 0)
      return &cg->structs[i];
  }
  return NULL;
}

internal LLVMTypeRef codegen_declared_type(struct Codegen* cg,
    enum TypeKind type, const char* struct_name, b8 tagged) {
  if (type != TYPE_STRUCT) return codegen_type(cg, type);
  struct CodegenStruct* def = structs_resolve(cg, struct_name, tagged);
  if (!def) { fprintf(stderr, "unknown struct type: %s\n", struct_name); exit(1); }
  return def->llvm_type;
}

internal LLVMValueRef codegen_field_pointer(struct Codegen* cg,
    const char* object, const char* field, enum TypeKind* field_type) {
  struct Local* local = locals_find(cg, object);
  if (!local || local->type != TYPE_STRUCT) {
    fprintf(stderr, "field access requires a struct: %s\n", object);
    exit(1);
  }
  struct CodegenStruct* def = structs_find(cg, local->struct_name);
  if (!def) { fprintf(stderr, "unknown struct: %s\n", local->struct_name); exit(1); }
  for (int i = 0; i < def->definition->field_count; i++) {
    if (strcmp(def->definition->fields[i].name, field) == 0) {
      *field_type = def->definition->fields[i].type;
      return LLVMBuildStructGEP2(cg->builder, def->llvm_type,
        local->alloca, (unsigned)i, "struct.field");
    }
  }
  fprintf(stderr, "unknown struct field: %s\n", field);
  exit(1);
}

internal void declare_structs(struct Codegen* cg, struct StructDef* first) {
  for (struct StructDef* def = first; def; def = def->next) {
    if (cg->struct_count == 128) { fprintf(stderr, "too many structs\n"); exit(1); }
    struct CodegenStruct* item = &cg->structs[cg->struct_count++];
    item->name = def->name;
    item->definition = def;
    item->llvm_type = LLVMStructCreateNamed(cg->context, def->name);
    LLVMTypeRef fields[64];
    for (int i = 0; i < def->field_count; i++)
      fields[i] = codegen_type(cg, def->fields[i].type);
    LLVMStructSetBody(item->llvm_type, fields, (unsigned)def->field_count, false);
  }
}

internal struct Function* functions_find(struct Codegen* cg, const char* name) {
  for (int i = 0; i < cg->function_count; i++) {
    if (strcmp(cg->functions[i].name, name) == 0)
      return &cg->functions[i];
  }
  return NULL;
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
internal enum TypeKind infer_expr_type(struct Codegen* cg, struct Ast* expr) {
  switch (expr->kind) {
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
        if (operand != TYPE_BOOL) {
          fprintf(stderr, "logical not requires bool\n");
          exit(1);
        }
        return TYPE_BOOL;
      }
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

    case AST_FIELD: {
      struct Local* local = locals_find(cg, expr->field.object);
      if (!local || local->type != TYPE_STRUCT) {
        fprintf(stderr, "field access requires a struct: %s\n", expr->field.object);
        exit(1);
      }
      struct CodegenStruct* def = structs_find(cg, local->struct_name);
      if (!def) { fprintf(stderr, "unknown struct type\n"); exit(1); }
      for (int i = 0; i < def->definition->field_count; i++)
        if (strcmp(def->definition->fields[i].name, expr->field.field) == 0)
          return def->definition->fields[i].type;
      fprintf(stderr, "unknown struct field: %s\n", expr->field.field);
      exit(1);
    }

    case AST_INDEX: {
      struct Local* local = locals_find(cg, expr->index.name);
      if (!local || !local->array_length) {
        fprintf(stderr, "indexing requires an array: %s\n", expr->index.name);
        exit(1);
      }
      return local->type;
    }

    case AST_CALL: {
      if (strcmp(expr->call.callee, "print") == 0) {
        fprintf(stderr, "print cannot be used as an expression\n");
        exit(1);
      }

      struct Function* fn = functions_find(cg, expr->call.callee);
      if (!fn) {
        fprintf(stderr, "unknown function: %s\n", expr->call.callee);
        exit(1);
      }
      return fn->return_type;
    }

    case AST_BINARY: {
      enum TypeKind left = infer_expr_type(cg, expr->binary.left);
      enum TypeKind right = infer_expr_type(cg, expr->binary.right);

      if (expr->binary.op == BIN_LOGICAL_AND ||
          expr->binary.op == BIN_LOGICAL_OR) {
        if (left != TYPE_BOOL || right != TYPE_BOOL) {
          fprintf(stderr, "logical operators require bool\n");
          exit(1);
        }
        return TYPE_BOOL;
      }

      if (is_comparison(expr->binary.op)) {
        if (expr->binary.op == BIN_EQUAL || expr->binary.op == BIN_NOT_EQUAL) {
          if ((left == TYPE_BOOL && right == TYPE_BOOL) ||
              (left == TYPE_CHAR && right == TYPE_CHAR) ||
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
internal LLVMValueRef codegen_divrem(struct Codegen* cg, LLVMValueRef left,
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

internal LLVMValueRef codegen_call(struct Codegen* cg, struct Ast* call);
internal LLVMValueRef codegen_struct_expr(struct Codegen* cg, struct Ast* expr,
                                          const char* struct_name);
internal LLVMValueRef codegen_expr(struct Codegen* cg, struct Ast* expr,
                                   enum TypeKind expected);

// Dynamic bounds checks are shared by reads and writes. An unsigned
// comparison also rejects negative signed indices after sign extension.
internal LLVMValueRef codegen_array_element(struct Codegen* cg,
                                            struct Local* local,
                                            struct Ast* offset) {
  enum TypeKind index_type = infer_expr_type(cg, offset);
  if (!type_is_integer(index_type)) {
    fprintf(stderr, "array index must be an integer\n");
    exit(1);
  }
  LLVMValueRef index = codegen_expr(cg, offset, index_type);
  if (type_width(index_type) < 64)
    index = type_is_signed(index_type)
      ? LLVMBuildSExt(cg->builder, index, cg->i64, "array.sign_index")
      : LLVMBuildZExt(cg->builder, index, cg->i64, "array.zero_index");

  LLVMValueRef invalid = LLVMBuildICmp(cg->builder, LLVMIntUGE, index,
    LLVMConstInt(cg->i64, (unsigned)local->array_length, false), "array.out_of_bounds");
  LLVMValueRef fn = LLVMGetBasicBlockParent(LLVMGetInsertBlock(cg->builder));
  LLVMBasicBlockRef fail = LLVMAppendBasicBlockInContext(cg->context, fn, "array.fail");
  LLVMBasicBlockRef safe = LLVMAppendBasicBlockInContext(cg->context, fn, "array.safe");
  LLVMBuildCondBr(cg->builder, invalid, fail, safe);
  LLVMPositionBuilderAtEnd(cg->builder, fail);
  LLVMValueRef args[2] = {index,
    LLVMConstInt(cg->i64, (unsigned)local->array_length, false)};
  LLVMBuildCall2(cg->builder, cg->bounds_error_type, cg->bounds_error_fn, args, 2, "");
  LLVMBuildUnreachable(cg->builder);
  LLVMPositionBuilderAtEnd(cg->builder, safe);

  LLVMTypeRef array_type = LLVMArrayType2(codegen_type(cg, local->type),
    (uint64_t)local->array_length);
  LLVMValueRef offsets[2] = {LLVMConstInt(cg->i64, 0, false), index};
  return LLVMBuildInBoundsGEP2(cg->builder, array_type, local->alloca,
    offsets, 2, "array.element");
}

// Compile an expression using the destination's integer width when applicable.
internal LLVMValueRef codegen_expr(struct Codegen* cg, struct Ast* expr,
                                   enum TypeKind expected) {
  LLVMTypeRef type = codegen_type(cg, expected);

  switch (expr->kind) {
    case AST_CALL: {
      if (strcmp(expr->call.callee, "print") == 0) {
        fprintf(stderr, "print cannot be used as an expression\n");
        exit(1);
      }

      struct Function* fn = functions_find(cg, expr->call.callee);
      if (!fn) {
        fprintf(stderr, "unknown function: %s\n", expr->call.callee);
        exit(1);
      }

      LLVMValueRef value = codegen_call(cg, expr);
      if (fn->return_type == expected)
        return value;
      if (type_can_widen(fn->return_type, expected))
        return codegen_widen(cg, value, fn->return_type, expected);
      if (fn->return_type == TYPE_BOOL || expected == TYPE_BOOL) {
        fprintf(stderr, "cannot implicitly convert bool and integer\n");
        exit(1);
      }
      fprintf(stderr, "cannot implicitly convert %s to %s\n",
        type_name(fn->return_type), type_name(expected));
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

    case AST_FIELD: {
      enum TypeKind field_type;
      LLVMValueRef address = codegen_field_pointer(cg, expr->field.object,
        expr->field.field, &field_type);
      LLVMValueRef value = LLVMBuildLoad2(cg->builder,
        codegen_type(cg, field_type), address, "struct.load");
      if (field_type == expected) return value;
      return codegen_widen(cg, value, field_type, expected);
    }

    case AST_INDEX: {
      struct Local* local = locals_find(cg, expr->index.name);
      if (!local || !local->array_length) {
        fprintf(stderr, "indexing requires an array: %s\n", expr->index.name);
        exit(1);
      }
      LLVMValueRef pointer = codegen_array_element(cg, local, expr->index.offset);
      LLVMValueRef value = LLVMBuildLoad2(cg->builder,
        codegen_type(cg, local->type), pointer, "array.load");
      if (local->type == expected) return value;
      return codegen_widen(cg, value, local->type, expected);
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
        codegen_type(cg, local->type), local->alloca, expr->name);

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
// Emit an LLVM aggregate value; storing it copies the struct into its destination.
internal LLVMValueRef codegen_struct_expr(struct Codegen* cg, struct Ast* expr,
                                          const char* struct_name) {
  const char* actual_name = NULL;
  LLVMValueRef value;
  if (expr->kind == AST_IDENT) {
    struct Local* local = locals_find(cg, expr->name);
    if (!local || local->type != TYPE_STRUCT || local->array_length) {
      fprintf(stderr, "expected struct value\n"); exit(1);
    }
    actual_name = local->struct_name;
    struct CodegenStruct* def = structs_find(cg, actual_name);
    value = LLVMBuildLoad2(cg->builder, def->llvm_type, local->alloca, "struct.copy");
  } else if (expr->kind == AST_CALL) {
    struct Function* fn = functions_find(cg, expr->call.callee);
    if (!fn || fn->return_type != TYPE_STRUCT) {
      fprintf(stderr, "expected struct value\n"); exit(1);
    }
    struct CodegenStruct* def = structs_resolve(cg,
      fn->ast->function.return_struct_name,
      fn->ast->function.return_struct_tagged);
    actual_name = def->name;
    value = codegen_call(cg, expr);
  } else {
    fprintf(stderr, "expected struct value\n"); exit(1);
  }
  if (strcmp(actual_name, struct_name) != 0) {
    fprintf(stderr, "incompatible struct types\n"); exit(1);
  }
  return value;
}

internal LLVMValueRef codegen_call(struct Codegen* cg, struct Ast* call) {
  struct Function* fn = functions_find(cg, call->call.callee);
  if (!fn) {
    fprintf(stderr, "unknown function: %s\n", call->call.callee);
    exit(1);
  }

  int count = call->call.arg_count;
  if (count != fn->ast->function.parameter_count) {
    fprintf(stderr, "wrong number of arguments to %s\n", call->call.callee);
    exit(1);
  }

  LLVMValueRef args[32];
  for (int i = 0; i < count; i++) {
    struct Parameter* param = &fn->ast->function.parameters[i];
    if (param->type == TYPE_STRUCT) {
      struct CodegenStruct* def = structs_resolve(cg,
        param->struct_name, param->struct_tagged);
      args[i] = codegen_struct_expr(cg, call->call.args[i], def->name);
    } else {
      args[i] = codegen_expr(cg, call->call.args[i], param->type);
    }
  }

  return LLVMBuildCall2(cg->builder, fn->llvm_type, fn->llvm_fn,
                        count ? args : NULL, (unsigned)count,
                        fn->return_type == TYPE_VOID ? "" : "calltmp");
}

// Allocate fixed-size local storage in the function entry block.
// Allocas inside a loop body would otherwise consume more stack each iteration.
internal LLVMValueRef codegen_alloca(struct Codegen* cg, LLVMTypeRef type,
                                     const char* name) {
  LLVMBasicBlockRef current = LLVMGetInsertBlock(cg->builder);
  LLVMValueRef fn = LLVMGetBasicBlockParent(current);
  LLVMBasicBlockRef entry = LLVMGetEntryBasicBlock(fn);

  LLVMBuilderRef builder = LLVMCreateBuilderInContext(cg->context);
  LLVMValueRef first = LLVMGetFirstInstruction(entry);
  if (first)
    LLVMPositionBuilderBefore(builder, first);
  else
    LLVMPositionBuilderAtEnd(builder, entry);

  LLVMValueRef slot = LLVMBuildAlloca(builder, type, name);
  LLVMDisposeBuilder(builder);
  return slot;
}

internal void codegen_stmt(struct Codegen* cg, struct Ast* stmt);

// Each block has a local symbol scope. The storage instructions remain in
// their LLVM basic blocks, but local names are invisible outside the block.
internal void codegen_block(struct Codegen* cg, struct Ast* block) {
  int previous_count = cg->locals_count;
  int previous_scope_start = cg->scope_start;
  cg->scope_start = previous_count;

  for (int i = 0; i < block->block.count; i++) {
    if (LLVMGetBasicBlockTerminator(LLVMGetInsertBlock(cg->builder)))
      break;

    codegen_stmt(cg, block->block.statements[i]);
  }

  cg->locals_count = previous_count;
  cg->scope_start = previous_scope_start;
}

// A bare if/while body also has its own lexical scope. Braced bodies already
// handle their own scope; an extra boundary here is harmless and consistent.
internal void codegen_scoped_stmt(struct Codegen* cg, struct Ast* stmt) {
  int previous_count = cg->locals_count;
  int previous_scope_start = cg->scope_start;
  cg->scope_start = previous_count;

  codegen_stmt(cg, stmt);

  cg->locals_count = previous_count;
  cg->scope_start = previous_scope_start;
}

internal void codegen_stmt(struct Codegen* cg, struct Ast* stmt) {
  switch (stmt->kind) {
    case AST_VAR_DECL: {
      enum TypeKind type = stmt->var_decl.type;
      LLVMTypeRef llvm_type = codegen_type(cg, type);
      LLVMValueRef value = codegen_expr(cg, stmt->var_decl.value, type);
      LLVMValueRef slot = codegen_alloca(cg, llvm_type, stmt->var_decl.name);
      LLVMBuildStore(cg->builder, value, slot);
      locals_put(cg, stmt->var_decl.name, slot, type);
    } break;

    case AST_STRUCT_VAR_DECL: {
      struct CodegenStruct* def = structs_resolve(cg,
        stmt->struct_var.struct_name, stmt->struct_var.tagged);
      if (!def) { fprintf(stderr, "unknown struct type\n"); exit(1); }
      LLVMValueRef slot = codegen_alloca(cg, def->llvm_type, stmt->struct_var.name);
      if (stmt->struct_var.value) {
        LLVMValueRef value = codegen_struct_expr(cg, stmt->struct_var.value, def->name);
        LLVMBuildStore(cg->builder, value, slot);
      } else {
        for (int i = 0; i < def->definition->field_count; i++) {
          enum TypeKind field_type = def->definition->fields[i].type;
          LLVMValueRef value = codegen_expr(cg, stmt->struct_var.values[i], field_type);
          LLVMValueRef address = LLVMBuildStructGEP2(cg->builder,
            def->llvm_type, slot, (unsigned)i, "struct.init.field");
          LLVMBuildStore(cg->builder, value, address);
        }
      }
      locals_put(cg, stmt->struct_var.name, slot, TYPE_STRUCT);
      cg->locals[cg->locals_count - 1].struct_name = def->name;
    } break;

    case AST_FIELD_ASSIGN: {
      enum TypeKind field_type;
      LLVMValueRef address = codegen_field_pointer(cg, stmt->field_assign.object,
        stmt->field_assign.field, &field_type);
      LLVMValueRef value = codegen_expr(cg, stmt->field_assign.value, field_type);
      LLVMBuildStore(cg->builder, value, address);
    } break;

    case AST_ARRAY_DECL: {
      enum TypeKind element = stmt->array_decl.type;
      int length = stmt->array_decl.length;
      LLVMTypeRef element_type = codegen_type(cg, element);
      LLVMTypeRef array_type = LLVMArrayType2(element_type, (uint64_t)length);
      LLVMValueRef slot = codegen_alloca(cg, array_type, stmt->array_decl.name);
      // Initialize each element at the declaration, including on every loop iteration.
      for (int i = 0; i < length; i++) {
        LLVMValueRef value = codegen_expr(cg, stmt->array_decl.values[i], element);
        LLVMValueRef offsets[2] = {
          LLVMConstInt(cg->i64, 0, false),
          LLVMConstInt(cg->i64, (unsigned)i, false)
        };
        LLVMValueRef address = LLVMBuildInBoundsGEP2(cg->builder, array_type,
          slot, offsets, 2, "array.initializer.element");
        LLVMBuildStore(cg->builder, value, address);
      }
      locals_put(cg, stmt->array_decl.name, slot, element);
      cg->locals[cg->locals_count - 1].array_length = length;
    } break;

    case AST_INDEX_ASSIGN: {
      struct Local* local = locals_find(cg, stmt->index_assign.name);
      if (!local || !local->array_length) {
        fprintf(stderr, "indexing requires an array: %s\n", stmt->index_assign.name);
        exit(1);
      }
      LLVMValueRef pointer = codegen_array_element(cg, local,
        stmt->index_assign.offset);
      LLVMValueRef value = codegen_expr(cg, stmt->index_assign.value, local->type);
      LLVMBuildStore(cg->builder, value, pointer);
    } break;

    case AST_ASSIGN: {
      struct Local* local = locals_find(cg, stmt->assign.name);
      if (!local) {
        fprintf(stderr, "unknown identifier: %s\n", stmt->assign.name);
        exit(1);
      }
      if (local->array_length) {
        fprintf(stderr, "cannot assign to an entire array: %s\n", stmt->assign.name);
        exit(1);
      }
      if (local->type == TYPE_STRUCT) {
        if (stmt->assign.op != ASSIGN_SET) {
          fprintf(stderr, "compound assignment requires numeric type\n"); exit(1);
        }
        LLVMValueRef value = codegen_struct_expr(cg, stmt->assign.value,
                                                   local->struct_name);
        LLVMBuildStore(cg->builder, value, local->alloca);
        break;
      }

      // Ordinary assignment supports bool. Arithmetic updates require numeric types.
      if (stmt->assign.op == ASSIGN_SET) {
        LLVMValueRef value = codegen_expr(cg, stmt->assign.value, local->type);
        LLVMBuildStore(cg->builder, value, local->alloca);
        break;
      }

      if (!type_is_numeric(local->type)) {
        fprintf(stderr, "update requires integer variable: %s\n", local->name);
        exit(1);
      }

      LLVMTypeRef type = codegen_type(cg, local->type);
      LLVMValueRef old_value = LLVMBuildLoad2(cg->builder, type, local->alloca, local->name);
      LLVMValueRef amount = stmt->assign.value
        ? codegen_expr(cg, stmt->assign.value, local->type)
        : type_is_float(local->type)
          ? LLVMConstReal(type, 1.0) : LLVMConstInt(type, 1, false);
      LLVMValueRef result;

      if (type_is_float(local->type)) {
        switch (stmt->assign.op) {
          case ASSIGN_ADD: case ASSIGN_INC:
            result = LLVMBuildFAdd(cg->builder, old_value, amount, "faddtmp"); break;
          case ASSIGN_SUB: case ASSIGN_DEC:
            result = LLVMBuildFSub(cg->builder, old_value, amount, "fsubtmp"); break;
          case ASSIGN_MUL:
            result = LLVMBuildFMul(cg->builder, old_value, amount, "fmultmp"); break;
          case ASSIGN_DIV:
            result = LLVMBuildFDiv(cg->builder, old_value, amount, "fdivtmp"); break;
          default:
            fprintf(stderr, "remainder requires integer operands\n"); exit(1);
        }
        LLVMBuildStore(cg->builder, result, local->alloca);
        break;
      }

      if (stmt->assign.op == ASSIGN_ADD || stmt->assign.op == ASSIGN_INC)
        result = LLVMBuildAdd(cg->builder, old_value, amount, "addtmp");
      else if (stmt->assign.op == ASSIGN_SUB || stmt->assign.op == ASSIGN_DEC)
        result = LLVMBuildSub(cg->builder, old_value, amount, "subtmp");
      else if (stmt->assign.op == ASSIGN_MUL)
        result = LLVMBuildMul(cg->builder, old_value, amount, "multmp");
      else if (stmt->assign.op == ASSIGN_DIV || stmt->assign.op == ASSIGN_MOD)
        result = codegen_divrem(cg, old_value, amount, local->type,
                                stmt->assign.op == ASSIGN_MOD);
      else {
        fprintf(stderr, "unknown assignment operator\n");
        exit(1);
      }

      LLVMBuildStore(cg->builder, result, local->alloca);
    } break;

    case AST_CALL: {
      if (strcmp(stmt->call.callee, "print") != 0) {
        codegen_call(cg, stmt);
        break;
      }

      if (stmt->call.arg_count != 1) {
        fprintf(stderr, "print expects one argument\n");
        exit(1);
      }

      struct Ast* arg = stmt->call.args[0];
      enum TypeKind type = infer_expr_type(cg, arg);
      LLVMValueRef value = codegen_expr(cg, arg, type);
      LLVMValueRef fn;
      LLVMTypeRef fn_type;

      if (type == TYPE_CHAR) {
        value = LLVMBuildZExt(cg->builder, value, cg->i32, "chararg");
        fn = cg->print_char_fn;
        fn_type = cg->print_char_type;
      } else if (type == TYPE_STR) {
        fn = cg->print_str_fn;
        fn_type = cg->print_str_type;
      } else if (type == TYPE_BOOL) {
        value = LLVMBuildZExt(cg->builder, value, cg->i32, "boolarg");
        fn = cg->print_bool_fn;
        fn_type = cg->print_bool_type;
      } else if (type == TYPE_R32) {
        fn = cg->print_r32_fn;
        fn_type = cg->print_r32_type;
      } else if (type == TYPE_R64) {
        fn = cg->print_r64_fn;
        fn_type = cg->print_r64_type;
      } else if (type == TYPE_U64) {
        fn = cg->print_u64_fn;
        fn_type = cg->print_u64_type;
      } else if (type == TYPE_I64 || type == TYPE_U32) {
        if (type == TYPE_U32)
          value = LLVMBuildZExt(cg->builder, value, cg->i64, "print.u32");
        fn = cg->print_i64_fn;
        fn_type = cg->print_i64_type;
      } else {
        if (type_width(type) < 32)
          value = type_is_signed(type)
            ? LLVMBuildSExt(cg->builder, value, cg->i32, "print.signed")
            : LLVMBuildZExt(cg->builder, value, cg->i32, "print.unsigned");
        fn = cg->print_i32_fn;
        fn_type = cg->print_i32_type;
      }

      LLVMBuildCall2(cg->builder, fn_type, fn, &value, 1, "");
    } break;

    case AST_RETURN: {
      if (cg->current_return_type == TYPE_VOID) {
        LLVMBuildRetVoid(cg->builder);
      } else {
        LLVMValueRef value = cg->current_return_type == TYPE_STRUCT
          ? codegen_struct_expr(cg, stmt->return_value, cg->current_return_struct_name)
          : codegen_expr(cg, stmt->return_value, cg->current_return_type);
        LLVMBuildRet(cg->builder, value);
      }
    } break;

    case AST_BLOCK:
      codegen_block(cg, stmt);
      break;

    case AST_WHILE: {
      LLVMValueRef fn = LLVMGetBasicBlockParent(LLVMGetInsertBlock(cg->builder));
      LLVMBasicBlockRef condition_block = LLVMAppendBasicBlockInContext(cg->context, fn, "while.condition");
      LLVMBasicBlockRef body_block = LLVMAppendBasicBlockInContext(cg->context, fn, "while.body");
      LLVMBasicBlockRef end_block = LLVMAppendBasicBlockInContext(cg->context, fn, "while.end");

      // Nested loops override the targets only while generating their body.
      LLVMBasicBlockRef previous_continue = cg->loop_continue;
      LLVMBasicBlockRef previous_break = cg->loop_break;
      cg->loop_continue = condition_block;
      cg->loop_break = end_block;

      // First enter the condition. The body jumps back here after each iteration.
      LLVMBuildBr(cg->builder, condition_block);

      LLVMPositionBuilderAtEnd(cg->builder, condition_block);
      LLVMValueRef condition = codegen_expr(cg, stmt->while_stmt.condition, TYPE_BOOL);
      LLVMBuildCondBr(cg->builder, condition, body_block, end_block);

      LLVMPositionBuilderAtEnd(cg->builder, body_block);
      codegen_scoped_stmt(cg, stmt->while_stmt.body);

      // A break, continue, or return already terminated the current block.
      if (!LLVMGetBasicBlockTerminator(LLVMGetInsertBlock(cg->builder)))
        LLVMBuildBr(cg->builder, condition_block);

      cg->loop_continue = previous_continue;
      cg->loop_break = previous_break;
      LLVMPositionBuilderAtEnd(cg->builder, end_block);
    } break;

    case AST_FOR: {
      int previous_count = cg->locals_count;
      int previous_scope_start = cg->scope_start;
      cg->scope_start = previous_count;

      // The initializer executes once before checking the condition.
      if (stmt->for_stmt.initializer)
        codegen_stmt(cg, stmt->for_stmt.initializer);

      LLVMValueRef fn = LLVMGetBasicBlockParent(LLVMGetInsertBlock(cg->builder));
      LLVMBasicBlockRef condition_block = LLVMAppendBasicBlockInContext(cg->context, fn, "for.condition");
      LLVMBasicBlockRef body_block = LLVMAppendBasicBlockInContext(cg->context, fn, "for.body");
      LLVMBasicBlockRef increment_block = LLVMAppendBasicBlockInContext(
        cg->context, fn, "for.increment");
      LLVMBasicBlockRef end_block = LLVMAppendBasicBlockInContext(cg->context, fn, "for.end");

      LLVMBasicBlockRef previous_continue = cg->loop_continue;
      LLVMBasicBlockRef previous_break = cg->loop_break;
      cg->loop_continue = increment_block;
      cg->loop_break = end_block;

      LLVMBuildBr(cg->builder, condition_block);
      LLVMPositionBuilderAtEnd(cg->builder, condition_block);

      if (stmt->for_stmt.condition) {
        LLVMValueRef condition = codegen_expr(cg, stmt->for_stmt.condition, TYPE_BOOL);
        LLVMBuildCondBr(cg->builder, condition, body_block, end_block);
      } else {
        LLVMBuildBr(cg->builder, body_block);
      }

      LLVMPositionBuilderAtEnd(cg->builder, body_block);
      codegen_scoped_stmt(cg, stmt->for_stmt.body);

      if (!LLVMGetBasicBlockTerminator(LLVMGetInsertBlock(cg->builder)))
        LLVMBuildBr(cg->builder, increment_block);

      // Continue branches here, ensuring the increment is not skipped.
      LLVMPositionBuilderAtEnd(cg->builder, increment_block);
      if (stmt->for_stmt.increment)
        codegen_stmt(cg, stmt->for_stmt.increment);
      LLVMBuildBr(cg->builder, condition_block);

      cg->loop_continue = previous_continue;
      cg->loop_break = previous_break;
      cg->locals_count = previous_count;
      cg->scope_start = previous_scope_start;
      LLVMPositionBuilderAtEnd(cg->builder, end_block);
    } break;

    case AST_BREAK:
      if (!cg->loop_break) {
        fprintf(stderr, "break outside loop\n");
        exit(1);
      }
      LLVMBuildBr(cg->builder, cg->loop_break);
      break;

    case AST_CONTINUE:
      if (!cg->loop_continue) {
        fprintf(stderr, "continue outside loop\n");
        exit(1);
      }
      LLVMBuildBr(cg->builder, cg->loop_continue);
      break;

    case AST_IF: {
      // A condition must already have the bool (LLVM i1) type.
      LLVMValueRef condition = codegen_expr(cg, stmt->if_stmt.condition, TYPE_BOOL);
      LLVMValueRef fn = LLVMGetBasicBlockParent(LLVMGetInsertBlock(cg->builder));

      LLVMBasicBlockRef then_block = LLVMAppendBasicBlockInContext(cg->context, fn, "if.then");
      LLVMBasicBlockRef else_block = LLVMAppendBasicBlockInContext(cg->context, fn,
        stmt->if_stmt.else_branch ? "if.else" : "if.end");
      LLVMBuildCondBr(cg->builder, condition, then_block, else_block);

      LLVMPositionBuilderAtEnd(cg->builder, then_block);
      codegen_scoped_stmt(cg, stmt->if_stmt.then_branch);
      LLVMBasicBlockRef then_end = LLVMGetInsertBlock(cg->builder);
      b8 then_open = LLVMGetBasicBlockTerminator(then_end) == NULL;

      if (!stmt->if_stmt.else_branch) {
        if (then_open)
          LLVMBuildBr(cg->builder, else_block);
        LLVMPositionBuilderAtEnd(cg->builder, else_block);
        break;
      }

      LLVMPositionBuilderAtEnd(cg->builder, else_block);
      codegen_scoped_stmt(cg, stmt->if_stmt.else_branch);
      LLVMBasicBlockRef else_end = LLVMGetInsertBlock(cg->builder);
      b8 else_open = LLVMGetBasicBlockTerminator(else_end) == NULL;

      if (then_open || else_open) {
        LLVMBasicBlockRef merge_block = LLVMAppendBasicBlockInContext(cg->context, fn, "if.end");

        if (then_open) {
          LLVMPositionBuilderAtEnd(cg->builder, then_end);
          LLVMBuildBr(cg->builder, merge_block);
        }

        if (else_open) {
          LLVMPositionBuilderAtEnd(cg->builder, else_end);
          LLVMBuildBr(cg->builder, merge_block);
        }

        LLVMPositionBuilderAtEnd(cg->builder, merge_block);
      }
      // If both branches returned, leave the insertion point terminated.
    } break;

    default:
      fprintf(stderr, "stmt kind not supported: %d\n", stmt->kind);
      exit(1);
  }
}

// First register every function so later declarations and recursion work.
internal void declare_functions(struct Codegen* cg, struct Ast* program) {
  b8 found_main = FALSE;

  for (struct Ast* fn = program; fn; fn = fn->function.next) {
    if (fn->kind != AST_FUNCTION || fn->function.body->kind != AST_BLOCK) {
      fprintf(stderr, "expected function declaration\n");
      exit(1);
    }
    if (cg->function_count == 128) {
      fprintf(stderr, "too many functions\n");
      exit(1);
    }
    if (strcmp(fn->function.name, "print") == 0 ||
        functions_find(cg, fn->function.name)) {
      fprintf(stderr, "duplicate function: %s\n", fn->function.name);
      exit(1);
    }

    if (strcmp(fn->function.name, "main") == 0) {
      found_main = TRUE;
      if (fn->function.return_type != TYPE_I64 || fn->function.parameter_count != 0) {
        fprintf(stderr, "main must be i64 main()\n");
        exit(1);
      }
    }

    LLVMTypeRef arg_types[32];
    for (int i = 0; i < fn->function.parameter_count; i++) {
      struct Parameter* param = &fn->function.parameters[i];
      arg_types[i] = codegen_declared_type(cg, param->type,
        param->struct_name, param->struct_tagged);
    }

    LLVMTypeRef fn_type = LLVMFunctionType(
      codegen_declared_type(cg, fn->function.return_type,
        fn->function.return_struct_name, fn->function.return_struct_tagged),
      fn->function.parameter_count ? arg_types : NULL,
      (unsigned)fn->function.parameter_count, false);
    LLVMValueRef llvm_fn = LLVMAddFunction(cg->mod, fn->function.name, fn_type);

    struct Function* registered = &cg->functions[cg->function_count++];
    registered->name = fn->function.name;
    registered->ast = fn;
    registered->return_type = fn->function.return_type;
    registered->llvm_type = fn_type;
    registered->llvm_fn = llvm_fn;
  }

  if (!found_main) {
    fprintf(stderr, "missing main function\n");
    exit(1);
  }
}

internal void codegen_function(struct Codegen* cg, struct Function* fn) {
  struct Ast* ast = fn->ast;
  cg->locals_count = 0;
  cg->scope_start = 0;
  cg->loop_continue = NULL;
  cg->loop_break = NULL;
  cg->current_return_type = fn->return_type;
  cg->current_return_struct_name = NULL;
  if (fn->return_type == TYPE_STRUCT) {
    struct CodegenStruct* def = structs_resolve(cg,
      ast->function.return_struct_name, ast->function.return_struct_tagged);
    cg->current_return_struct_name = def->name;
  }

  LLVMBasicBlockRef entry = LLVMAppendBasicBlockInContext(cg->context, fn->llvm_fn, "entry");
  LLVMPositionBuilderAtEnd(cg->builder, entry);

  // Store the incoming LLVM parameters in ordinary Ultima local variables.
  for (int i = 0; i < ast->function.parameter_count; i++) {
    struct Parameter* param = &ast->function.parameters[i];
    LLVMValueRef value = LLVMGetParam(fn->llvm_fn, (unsigned)i);
    LLVMValueRef slot = codegen_alloca(cg, codegen_declared_type(cg,
      param->type, param->struct_name, param->struct_tagged), param->name);
    LLVMBuildStore(cg->builder, value, slot);
    locals_put(cg, param->name, slot, param->type);
    if (param->type == TYPE_STRUCT) {
      struct CodegenStruct* def = structs_resolve(cg,
        param->struct_name, param->struct_tagged);
      cg->locals[cg->locals_count - 1].struct_name = def->name;
    }
  }

  // Parameters and top-level locals share a scope, so same-name declarations fail.
  struct Ast* block = ast->function.body;
  for (int i = 0; i < block->block.count; i++) {
    if (LLVMGetBasicBlockTerminator(LLVMGetInsertBlock(cg->builder)))
      break;
    codegen_stmt(cg, block->block.statements[i]);
  }

  if (!LLVMGetBasicBlockTerminator(LLVMGetInsertBlock(cg->builder))) {
    // Void functions may fall off the end; main keeps its implicit return 0.
    if (fn->return_type == TYPE_VOID) {
      LLVMBuildRetVoid(cg->builder);
      return;
    }
    if (strcmp(ast->function.name, "main") != 0) {
      fprintf(stderr, "missing return in function: %s\n", ast->function.name);
      exit(1);
    }
    LLVMBuildRet(cg->builder, LLVMConstInt(cg->i64, 0, false));
  }
}

internal void codegen_module_from_ast(LLVMContextRef context, LLVMModuleRef mod,
                                     struct Ast* program) {
  struct Codegen cg = {0};
  cg.context = context;
  cg.mod = mod;
  cg.builder = LLVMCreateBuilderInContext(context);
  cg.i1 = LLVMInt1TypeInContext(context);
  cg.i32 = LLVMInt32TypeInContext(context);
  cg.i64 = LLVMInt64TypeInContext(context);

  LLVMTypeRef print_i32_args[] = {cg.i32};
  cg.print_i32_type = LLVMFunctionType(
    LLVMVoidTypeInContext(context), print_i32_args, 1, false);
  cg.print_i32_fn = LLVMAddFunction(mod, "rt_print_i32", cg.print_i32_type);

  LLVMTypeRef print_i64_args[] = {cg.i64};
  cg.print_i64_type = LLVMFunctionType(
    LLVMVoidTypeInContext(context), print_i64_args, 1, false);
  cg.print_i64_fn = LLVMAddFunction(mod, "rt_print_i64", cg.print_i64_type);

  LLVMTypeRef print_u64_args[] = {cg.i64};
  cg.print_u64_type = LLVMFunctionType(
    LLVMVoidTypeInContext(context), print_u64_args, 1, false);
  cg.print_u64_fn = LLVMAddFunction(mod, "rt_print_u64", cg.print_u64_type);

  LLVMTypeRef print_char_args[] = {cg.i32};
  cg.print_char_type = LLVMFunctionType(
    LLVMVoidTypeInContext(context), print_char_args, 1, false);
  cg.print_char_fn = LLVMAddFunction(mod, "rt_print_char", cg.print_char_type);

  LLVMTypeRef print_str_args[] = {LLVMPointerTypeInContext(context, 0)};
  cg.print_str_type = LLVMFunctionType(
    LLVMVoidTypeInContext(context), print_str_args, 1, false);
  cg.print_str_fn = LLVMAddFunction(mod, "rt_print_str", cg.print_str_type);

  LLVMTypeRef print_bool_args[] = {cg.i32};
  cg.print_bool_type = LLVMFunctionType(
    LLVMVoidTypeInContext(context), print_bool_args, 1, false);
  cg.print_bool_fn = LLVMAddFunction(mod, "rt_print_bool", cg.print_bool_type);

  LLVMTypeRef print_r32_args[] = {LLVMFloatTypeInContext(context)};
  cg.print_r32_type = LLVMFunctionType(
    LLVMVoidTypeInContext(context), print_r32_args, 1, false);
  cg.print_r32_fn = LLVMAddFunction(mod, "rt_print_r32", cg.print_r32_type);

  LLVMTypeRef print_r64_args[] = {LLVMDoubleTypeInContext(context)};
  cg.print_r64_type = LLVMFunctionType(
    LLVMVoidTypeInContext(context), print_r64_args, 1, false);
  cg.print_r64_fn = LLVMAddFunction(mod, "rt_print_r64", cg.print_r64_type);

  LLVMTypeRef arithmetic_error_args[] = {cg.i32};
  cg.arithmetic_error_type = LLVMFunctionType(
    LLVMVoidTypeInContext(context), arithmetic_error_args, 1, false);
  cg.arithmetic_error_fn = LLVMAddFunction(mod, "rt_arithmetic_error",
                                            cg.arithmetic_error_type);

  LLVMTypeRef bounds_args[2] = {cg.i64, cg.i64};
  cg.bounds_error_type = LLVMFunctionType(
    LLVMVoidTypeInContext(context), bounds_args, 2, false);
  cg.bounds_error_fn = LLVMAddFunction(mod, "rt_bounds_error", cg.bounds_error_type);

  declare_structs(&cg, program->function.struct_defs);
  declare_functions(&cg, program);

  for (int i = 0; i < cg.function_count; i++)
    codegen_function(&cg, &cg.functions[i]);

  LLVMDisposeBuilder(cg.builder);
}

static inline void emit_object_file(LLVMModuleRef mod, char* obj_path) {
  char* error = NULL;
  char* triple = LLVMGetDefaultTargetTriple();

  LLVMTargetRef target;
  if (LLVMGetTargetFromTriple(triple, &target, &error)) {
    fprintf(stderr, "Target error: %s\n", error);
    LLVMDisposeMessage(error);
    exit(1);
  }

  // Position-independent objects are needed for global string data when
  // linking with the default PIE toolchain on Unix-like systems.
#ifdef _WIN32
  LLVMRelocMode reloc = LLVMRelocDefault;
#else
  LLVMRelocMode reloc = LLVMRelocPIC;
#endif
  LLVMTargetMachineRef tm = LLVMCreateTargetMachine(target, triple, "", "", LLVMCodeGenLevelDefault, reloc, LLVMCodeModelDefault);
  LLVMSetTarget(mod, triple);

  if (LLVMTargetMachineEmitToFile(tm, mod, obj_path, LLVMObjectFile, &error)) {
    fprintf(stderr, "Emit error: %s\n", error);
    LLVMDisposeMessage(error);
    exit(1);
  }

  LLVMDisposeTargetMachine(tm);
  LLVMDisposeMessage(triple);
}

static inline char* read_file(const char* path) {
  FILE* f = fopen(path, "rb");
  if (!f) {
    fprintf(stderr, "Failed to open %s\n", path);
    exit(1);
  }

  fseek(f, 0, SEEK_END);
  long size = ftell(f);
  rewind(f);

  char* buffer = malloc(size + 1);
  fread(buffer, 1, size, f);
  buffer[size] = 0;

  fclose(f);
  return buffer;
}

static inline void link_executable(const char* clang_path, const char* obj_path, const char* runtime_c, const char* out_exe) {
#ifdef _WIN32
  const char* args[] = {clang_path, obj_path, runtime_c, "-o", out_exe, NULL};

  printf("Link: %s %s %s -o %s\n", clang_path, obj_path, runtime_c, out_exe);

  int rc = _spawnv(_P_WAIT, clang_path, args);
  if (rc != 0) {
    fprintf(stderr, "link failed (code=%d)\n", rc);
    exit(1);
  }
#else
  char cmd[4096];
  snprintf(cmd, sizeof(cmd), "\"%s\" \"%s\" \"%s\" -o \"%s\"", clang_path, obj_path, runtime_c, out_exe);
  printf("Link: %s\n", cmd);
  int rc = system(cmd);
  if (rc != 0) {
    fprintf(stderr, "link failed (code=%d)\n", rc);
    exit(1);
  }
#endif
}

int main(int argc, char** argv) {
  b8 check_only = FALSE;
  b8 json_format = FALSE;
  const char* input_file = NULL;
  const char* out_exe = "hello.exe";

  for (int i = 1; i < argc; i++) {
    if (strcmp(argv[i], "--check") == 0) {
      check_only = TRUE;
    } else if (strcmp(argv[i], "--diagnostic-format=json") == 0) {
      json_format = TRUE;
    } else if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) {
      out_exe = argv[++i];
    } else if (!input_file && argv[i][0] != '-') {
      input_file = argv[i];
    } else {
      fprintf(stderr, "Unknown or duplicate argument: %s\n", argv[i]);
      return 2;
    }
  }

  if (!input_file || (json_format && !check_only)) {
    fprintf(stderr,
            "Usage: ultima [--check] [--diagnostic-format=json] <file.ult> [-o output]\n"
            "The JSON diagnostic format requires --check.\n");
    return 2;
  }

  diagnostic_set_format(json_format
    ? DIAGNOSTIC_FORMAT_JSON : DIAGNOSTIC_FORMAT_TEXT);

  char* source = read_file(input_file);
  diagnostic_set_source(input_file, source);

  struct Lexer l;
  init_lexer(&l, source);

  // Keep --check quiet and fast for editor diagnostics.
  if (!check_only) {
    while (true) {
      struct Token t = next_token(&l);
      printf("Token kind: %d, text: %.*s\n", t.kind, t.length, t.start);
      if (t.kind == TOK_EOF)
        break;
    }
  }

  struct Parser parser;
  parser_init(&parser, source);
  diagnostic_set_source(input_file, source);

  struct Ast* program = parse_program(&parser);

  // Catch name, scope, type and call errors before creating LLVM IR.
  if (!semantic_analyze(program)) {
    free(source);
    return 1;
  }

  // An editor or build script can validate source without invoking LLVM/linking.
  if (check_only) {
    diagnostic_check_success();
    free(source);
    return 0;
  }

  LLVMInitializeNativeTarget();
  LLVMInitializeNativeAsmPrinter();
  LLVMInitializeNativeAsmParser();

  // All LLVM objects for this compilation belong to one explicit context.
  LLVMContextRef context = LLVMContextCreate();
  LLVMModuleRef mod = LLVMModuleCreateWithNameInContext("ultima_module", context);
  codegen_module_from_ast(context, mod, program);

  char cwd[1024];
  _getcwd(cwd, sizeof(cwd));
  printf("CWD: %s\n", cwd);

  verify_llvm(mod);
  char obj_path[] = "main.obj";
  const char* runtime_path = ULTIMA_RUNTIME_PATH;
  emit_object_file(mod, obj_path);

  // Dispose the module before its owning context.
  LLVMDisposeModule(mod);
  LLVMContextDispose(context);

  // Link step to turn obj in exe
  link_executable(ULTIMA_CLANG_PATH, obj_path, runtime_path, out_exe);

  printf("Built: %s\n", out_exe);

  return 0;
}
