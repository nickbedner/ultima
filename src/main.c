#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#include <io.h>
#else
#include <unistd.h>
#include <sys/wait.h>
#include <sys/stat.h>
#define _getcwd getcwd
#endif
#include <inttypes.h>
#include <errno.h>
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
#include "target_options.h"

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
  i64 array_length;
  const char* struct_name;
  b8 borrowed;
  struct Ast* const_decl;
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
  LLVMTypeRef union_anchor;
  LLVMTypeRef union_tail;
  b8 layout_ready;
};

struct Codegen {
  LLVMContextRef context;
  LLVMModuleRef mod;
  LLVMBuilderRef builder;
  LLVMTargetDataRef target_data;
  LLVMTargetMachineRef target_machine;
  LLVMTypeRef i1;
  LLVMTypeRef i32;
  LLVMTypeRef i64;
  LLVMValueRef cpu_supports_fn;
  LLVMTypeRef cpu_supports_type;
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
  int global_count;
  int scope_start;
  enum TypeKind current_return_type;
  const char* current_return_struct_name;
  i64 current_return_shape;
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
  local->borrowed = FALSE;
  local->struct_name = NULL;
  local->const_decl = NULL;
}

internal LLVMTypeRef codegen_type(struct Codegen* cg, enum TypeKind type) {
  if (type_is_mask(type))
    return LLVMVectorType(codegen_type(cg, TYPE_U8), type_vector_lanes(type));
  if (type_is_vector(type))
    return LLVMVectorType(codegen_type(cg, type_vector_element(type)), type_vector_lanes(type));
  type = type_representation(type);
  if (type_is_callback(type)) return LLVMPointerTypeInContext(cg->context, 0);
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

struct PlaceType {
  enum TypeKind type;
  const char* struct_name;
  i64 array_length;
};

internal struct Function* functions_find(struct Codegen* cg, const char* name);
internal struct PlaceType codegen_place_type(struct Codegen* cg, struct Ast* expr);
internal struct PlaceType codegen_pointer_type(struct Codegen* cg, struct Ast* expr) {
  if (expr->kind == AST_CAST) {
    const char* name = expr->type_expr.type == TYPE_STRUCT
      ? structs_resolve(cg, expr->type_expr.struct_name, expr->type_expr.tagged)->name : NULL;
    return (struct PlaceType){expr->type_expr.type, name, expr->type_expr.shape};
  }
  if (expr->kind == AST_BINARY) return codegen_pointer_type(cg, expr->binary.left);
  if (expr->kind == AST_UNARY && expr->unary.op == UN_ADDRESS_OF) {
    struct PlaceType result = codegen_place_type(cg, expr->unary.operand);
    result.array_length = shape_is_pointer(result.array_length) ? result.array_length - 1 : ARRAY_RAW_POINTER;
    return result;
  }
  if (expr->kind == AST_CALL) {
    struct Ast* fn = expr->call.signature;
    const char* name = fn->function.return_type == TYPE_STRUCT
      ? structs_resolve(cg, fn->function.return_struct_name,
                        fn->function.return_struct_tagged)->name : NULL;
    return (struct PlaceType){fn->function.return_type, name, fn->function.return_shape};
  }
  return codegen_place_type(cg, expr);
}

// Resolve a field/index chain without emitting code, so type inference is pure.
internal struct PlaceType codegen_place_type(struct Codegen* cg, struct Ast* expr) {
  if (expr->kind == AST_IDENT) {
    struct Local* local = locals_find(cg, expr->name);
    if (!local) { fprintf(stderr, "unknown identifier: %s\n", expr->name); exit(1); }
    return (struct PlaceType){local->type, local->struct_name, local->array_length};
  }
  if (expr->kind == AST_INDEX) {
    struct PlaceType base = codegen_pointer_type(cg, expr->index.base);
    if (!base.array_length && type_is_vector(base.type)) {
      base.type = type_vector_element(base.type);
      return base;
    }
    if (!base.array_length) { fprintf(stderr, "indexing requires an array\n"); exit(1); }
    base.array_length = shape_deref(base.array_length);
    return base;
  }
  if (expr->kind == AST_FIELD) {
    struct PlaceType base = codegen_place_type(cg, expr->field.base);
    if (base.array_length || base.type != TYPE_STRUCT) {
      fprintf(stderr, "field access requires a struct\n"); exit(1);
    }
    struct CodegenStruct* def = structs_find(cg, base.struct_name);
    if (!def) { fprintf(stderr, "unknown struct type\n"); exit(1); }
    for (int i = 0; i < def->definition->field_count; i++) {
      struct StructField* field = &def->definition->fields[i];
      if (strcmp(field->name, expr->field.field) == 0) {
        const char* nested_name = NULL;
        if (field->type == TYPE_STRUCT) {
          struct CodegenStruct* nested = structs_resolve(cg,
            field->struct_name, field->struct_tagged);
          if (!nested) { fprintf(stderr, "unknown field struct type\n"); exit(1); }
          nested_name = nested->name;
        }
        return (struct PlaceType){field->type, nested_name,
          field->array_length ? field->array_length : shape_pointer(field->is_pointer)};
      }
    }
    fprintf(stderr, "unknown struct field: %s\n", expr->field.field); exit(1);
  }
  fprintf(stderr, "not an assignable expression\n"); exit(1);
}

internal LLVMValueRef codegen_const_storage(struct Codegen* cg, struct Local* local);

// Borrowed parameters and raw pointers store an address in a local slot.
internal LLVMValueRef codegen_array_base(struct Codegen* cg, struct Local* local) {
  if (local->const_decl) return codegen_const_storage(cg, local);
  if (local->borrowed)
    return LLVMBuildLoad2(cg->builder, LLVMPointerTypeInContext(cg->context, 0),
                          local->alloca, "array.base");
  return local->alloca;
}

internal LLVMValueRef codegen_integer_offset(struct Codegen* cg, struct Ast* expr);
// Validate the full count before narrowing it to the LLVM operand width.
internal LLVMValueRef codegen_shift(struct Codegen* cg, LLVMValueRef value,
    struct Ast* count, enum TypeKind type, b8 right) {
  LLVMValueRef amount = codegen_integer_offset(cg, count);
  LLVMValueRef invalid = LLVMBuildICmp(cg->builder, LLVMIntUGE, amount,
    LLVMConstInt(cg->i64, type_width(type), false), "shift.invalid");
  LLVMValueRef fn = LLVMGetBasicBlockParent(LLVMGetInsertBlock(cg->builder));
  LLVMBasicBlockRef fail = LLVMAppendBasicBlockInContext(cg->context, fn, "shift.fail");
  LLVMBasicBlockRef safe = LLVMAppendBasicBlockInContext(cg->context, fn, "shift.safe");
  LLVMBuildCondBr(cg->builder, invalid, fail, safe);
  LLVMPositionBuilderAtEnd(cg->builder, fail);
  LLVMValueRef reason = LLVMConstInt(cg->i32, 4, false);
  LLVMBuildCall2(cg->builder, cg->arithmetic_error_type, cg->arithmetic_error_fn, &reason, 1, "");
  LLVMBuildUnreachable(cg->builder);
  LLVMPositionBuilderAtEnd(cg->builder, safe);
  if (type_width(type) < 64)
    amount = LLVMBuildTrunc(cg->builder, amount, codegen_type(cg, type), "shift.count");
  if (!right) return LLVMBuildShl(cg->builder, value, amount, "shift.left");
  return type_is_signed(type)
    ? LLVMBuildAShr(cg->builder, value, amount, "shift.signed")
    : LLVMBuildLShr(cg->builder, value, amount, "shift.unsigned");
}

internal LLVMValueRef codegen_pointer_expr(struct Codegen* cg, struct Ast* expr);
internal LLVMValueRef codegen_index_address(struct Codegen* cg,
    struct Ast* base, struct Ast* offset);
internal LLVMValueRef codegen_place_address(struct Codegen* cg, struct Ast* expr) {
  if (expr->kind == AST_IDENT) {
    struct Local* local = locals_find(cg, expr->name);
    if (!local) { fprintf(stderr, "unknown identifier: %s\n", expr->name); exit(1); }
    return local->const_decl ? codegen_const_storage(cg, local) : local->alloca;
  }
  if (expr->kind == AST_INDEX)
    return codegen_index_address(cg, expr->index.base, expr->index.offset);
  if (expr->kind == AST_FIELD) {
    struct PlaceType base = codegen_place_type(cg, expr->field.base);
    if (base.type != TYPE_STRUCT || base.array_length) {
      fprintf(stderr, "field access requires a struct\n"); exit(1);
    }
    struct CodegenStruct* def = structs_find(cg, base.struct_name);
    for (int i = 0; i < def->definition->field_count; i++)
      if (strcmp(def->definition->fields[i].name, expr->field.field) == 0) {
        LLVMValueRef address = codegen_place_address(cg, expr->field.base);
        if (def->definition->is_union) return address;
        return LLVMBuildStructGEP2(cg->builder, def->llvm_type, address, (unsigned)i, "struct.field");
      }
    fprintf(stderr, "unknown struct field\n"); exit(1);
  }
  fprintf(stderr, "not an addressable expression\n"); exit(1);
}

internal void define_struct_layout(struct Codegen* cg, struct CodegenStruct* item) {
  if (item->layout_ready) return;
  struct StructDef* def = item->definition;
  LLVMTypeRef fields[64];
  for (int i = 0; i < def->field_count; i++) {
    struct StructField* field = &def->fields[i];
    if (!field->is_pointer && field->type == TYPE_STRUCT)
      define_struct_layout(cg, structs_resolve(cg, field->struct_name, field->struct_tagged));
    fields[i] = field->is_pointer ? LLVMPointerTypeInContext(cg->context, 0) :
      codegen_declared_type(cg, field->type, field->struct_name, field->struct_tagged);
    if (field->array_length > 0) fields[i] = LLVMArrayType2(fields[i], (u64)field->array_length);
  }
  if (def->is_union) {
    unsigned max_align = 0;
    u64 max_size = 0;
    LLVMTypeRef carrier = NULL;
    for (int i = 0; i < def->field_count; i++) {
      unsigned align = LLVMABIAlignmentOfType(cg->target_data, fields[i]);
      u64 size = LLVMABISizeOfType(cg->target_data, fields[i]);
      if (align > max_align) { max_align = align; carrier = fields[i]; }
      if (size > max_size) max_size = size;
    }
    max_size = (max_size + max_align - 1) / max_align * max_align;
    LLVMTypeRef first = fields[0];
    if (!def->fields[0].is_pointer) {
      enum TypeKind type = def->fields[0].type;
      if (type == TYPE_BOOL) first = codegen_type(cg, TYPE_U8);
      if (type == TYPE_R32) first = codegen_type(cg, TYPE_U32);
      if (type == TYPE_R64) first = codegen_type(cg, TYPE_U64);
    }
    item->union_anchor = LLVMArrayType2(carrier, 0);
    item->union_tail = LLVMArrayType2(codegen_type(cg, TYPE_U8), max_size - LLVMABISizeOfType(cg->target_data, first));
    LLVMTypeRef storage[3] = {item->union_anchor, first, item->union_tail};
    LLVMStructSetBody(item->llvm_type, storage, 3, false);
  } else {
    LLVMStructSetBody(item->llvm_type, fields, (unsigned)def->field_count, false);
  }
  item->layout_ready = TRUE;
}

internal void declare_structs(struct Codegen* cg, struct StructDef* first) {
  // Register all named LLVM structs before resolving nested, forward fields.
  for (struct StructDef* def = first; def; def = def->next) {
    if (cg->struct_count == 128) { fprintf(stderr, "too many structs\n"); exit(1); }
    struct CodegenStruct* item = &cg->structs[cg->struct_count++];
    item->name = def->name;
    item->definition = def;
    item->llvm_type = LLVMStructCreateNamed(cg->context, def->name);
  }
  for (int j = 0; j < cg->struct_count; j++)
    define_struct_layout(cg, &cg->structs[j]);
}

internal u64 native_layout_amount(struct Codegen* cg, struct Ast* expr) {
  LLVMTypeRef queried = shape_is_pointer(expr->type_expr.shape)
    ? LLVMPointerTypeInContext(cg->context, 0)
    : codegen_declared_type(cg, expr->type_expr.type, expr->type_expr.struct_name,
                            expr->type_expr.tagged);
  if (expr->kind == AST_OFFSET) {
    if (structs_resolve(cg, expr->type_expr.struct_name, expr->type_expr.tagged)->definition->is_union) return 0;
    return LLVMOffsetOfElement(cg->target_data, queried, expr->type_expr.offset_index);
  }
  if (expr->type_expr.shape > 0)
    queried = LLVMArrayType2(queried, (u64)expr->type_expr.shape);
  return expr->kind == AST_SIZE
    ? LLVMABISizeOfType(cg->target_data, queried)
    : LLVMABIAlignmentOfType(cg->target_data, queried);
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

internal enum TypeKind infer_expr_type(struct Codegen* cg, struct Ast* expr) {
  switch (expr->kind) {
    case AST_COMPTIME_VALUE: return expr->comptime.type;
    case AST_FUNCTION_REF: return expr->function_ref.type;
    case AST_CALLBACK_EQUAL: return TYPE_BOOL;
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
      if (type_is_vector(left) && left == right)
        return is_comparison(expr->binary.op) && !type_is_mask(left)
          ? type_mask(type_vector_lanes(left)) : left;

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
              (type_is_enum(left) && left == right) ||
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
internal LLVMValueRef codegen_integer_offset(struct Codegen* cg, struct Ast* expr) {
  enum TypeKind type = infer_expr_type(cg, expr);
  LLVMValueRef offset = codegen_expr(cg, expr, type);
  if (type_width(type) < 64)
    offset = type_is_signed(type)
      ? LLVMBuildSExt(cg->builder, offset, cg->i64, "index.signed")
      : LLVMBuildZExt(cg->builder, offset, cg->i64, "index.unsigned");
  return offset;
}

internal LLVMValueRef codegen_pointer_expr(struct Codegen* cg, struct Ast* expr);

// Array operands decay only in explicit pointer/address casts.
internal b8 codegen_cast_source_pointer(struct Codegen* cg, struct Ast* expr) {
  if (expr->kind == AST_IDENT || expr->kind == AST_FIELD || expr->kind == AST_INDEX)
    return codegen_place_type(cg, expr).array_length != 0;
  return codegen_pointer_candidate(cg, expr);
}

// Scalar and lane-wise casts share signedness, width and range rules.
internal LLVMValueRef codegen_numeric_cast(struct Codegen* cg, LLVMValueRef value,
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

internal LLVMValueRef codegen_pointer_expr(struct Codegen* cg, struct Ast* expr) {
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
    return LLVMBuildGEP2(cg->builder, type.array_length < ARRAY_RAW_POINTER
      ? LLVMPointerTypeInContext(cg->context, 0)
      : codegen_declared_type(cg, type.type, type.struct_name, TRUE), base, &offset, 1, "pointer.offset");
  }
  if (expr->kind == AST_IDENT)
    return codegen_array_base(cg, locals_find(cg, expr->name));
  if (expr->kind == AST_FIELD && codegen_place_type(cg, expr).array_length > 0)
    return codegen_place_address(cg, expr);
  return LLVMBuildLoad2(cg->builder, LLVMPointerTypeInContext(cg->context, 0),
    codegen_place_address(cg, expr), "pointer.field");
}

internal LLVMValueRef codegen_index_address(struct Codegen* cg,
    struct Ast* base_expr, struct Ast* offset) {
  struct PlaceType place = codegen_pointer_type(cg, base_expr);
  b8 vector_lane = !place.array_length && type_is_vector(place.type);
  LLVMValueRef base = vector_lane ? codegen_place_address(cg, base_expr) : codegen_pointer_expr(cg, base_expr);
  LLVMValueRef index = codegen_integer_offset(cg, offset);
  if (vector_lane) place.array_length = (i64)type_vector_lanes(place.type);
  if (place.array_length > 0) {
    LLVMValueRef bound = LLVMConstInt(cg->i64, (u64)place.array_length, false);
    LLVMValueRef invalid = LLVMBuildICmp(cg->builder, LLVMIntUGE, index,
      bound, "array.out_of_bounds");
    LLVMValueRef fn = LLVMGetBasicBlockParent(LLVMGetInsertBlock(cg->builder));
    LLVMBasicBlockRef fail = LLVMAppendBasicBlockInContext(cg->context, fn, "array.fail");
    LLVMBasicBlockRef safe = LLVMAppendBasicBlockInContext(cg->context, fn, "array.safe");
    LLVMBuildCondBr(cg->builder, invalid, fail, safe);
    LLVMPositionBuilderAtEnd(cg->builder, fail);
    LLVMValueRef args[2] = {index, bound};
    LLVMBuildCall2(cg->builder, cg->bounds_error_type, cg->bounds_error_fn, args, 2, "");
    LLVMBuildUnreachable(cg->builder);
    LLVMPositionBuilderAtEnd(cg->builder, safe);
  }
  if (vector_lane)
    return LLVMBuildGEP2(cg->builder, codegen_type(cg, type_is_mask(place.type) ? TYPE_U8 : type_vector_element(place.type)),
      base, &index, 1, "vector.lane");
  LLVMTypeRef element_type = place.array_length < ARRAY_RAW_POINTER
    ? LLVMPointerTypeInContext(cg->context, 0)
    : codegen_declared_type(cg, place.type, place.struct_name, TRUE);
  return LLVMBuildGEP2(cg->builder, element_type, base, &index, 1, "array.element");
}

internal b8 codegen_mask_lane(struct Codegen* cg, struct Ast* expr) {
  if (expr->kind != AST_INDEX) return FALSE;
  struct PlaceType base = codegen_pointer_type(cg, expr->index.base);
  return !base.array_length && type_is_mask(base.type);
}

// Compile an expression using the destination's integer width when applicable.
internal LLVMValueRef codegen_expr(struct Codegen* cg, struct Ast* expr,
                                   enum TypeKind expected) {
  LLVMTypeRef type = codegen_type(cg, expected);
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
        enum TypeKind element = type_vector_element(operands);
        LLVMValueRef left = codegen_expr(cg, expr->binary.left, operands);
        LLVMValueRef right = codegen_expr(cg, expr->binary.right, operands);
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
      LLVMValueRef a = codegen_expr(cg, expr->binary.left, expected);
      LLVMValueRef b = codegen_expr(cg, expr->binary.right, expected);
      b8 real = type_is_float(type_vector_element(expected));
      switch (expr->binary.op) {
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
  }

  switch (expr->kind) {
    case AST_COMPTIME_VALUE: {
      enum TypeKind actual = expr->comptime.type;
      LLVMValueRef value;
      if (type_is_float(actual)) {
        double real;
        memcpy(&real, &expr->comptime.bits, sizeof(real));
        value = LLVMConstReal(codegen_type(cg, actual), real);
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
        LLVMTypeRef element = place.array_length < ARRAY_RAW_POINTER
          ? LLVMPointerTypeInContext(cg->context, 0)
          : codegen_declared_type(cg, place.type, place.struct_name, TRUE);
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
          else if (type_is_enum(left_type) && left_type == right_type)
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
// Emit an LLVM aggregate value; storing it copies the struct into its destination.
internal LLVMValueRef codegen_union_first(struct Codegen* cg, struct StructField* field, LLVMValueRef value) {
  if (!field->is_pointer) {
    if (field->type == TYPE_BOOL)
      return LLVMBuildZExt(cg->builder, value, codegen_type(cg, TYPE_U8), "union.bool");
    if (field->type == TYPE_R32 || field->type == TYPE_R64)
      return LLVMBuildBitCast(cg->builder, value, codegen_type(cg,
        field->type == TYPE_R32 ? TYPE_U32 : TYPE_U64), "union.bits");
  }
  return value;
}

internal LLVMValueRef codegen_struct_expr(struct Codegen* cg, struct Ast* expr,
                                          const char* struct_name) {
  struct CodegenStruct* expected = structs_find(cg, struct_name);
  if (!expected) { fprintf(stderr, "unknown struct type\n"); exit(1); }
  if (expr->kind == AST_STRUCT_LITERAL) {
    struct StructDef* def = expected->definition;
    int count = def->is_union ? 1 : def->field_count;
    if (expr->struct_literal.count != count) {
      fprintf(stderr, "struct initializer field count mismatch\n"); exit(1);
    }
    LLVMValueRef value = def->is_union ? LLVMConstNull(expected->llvm_type) : LLVMGetUndef(expected->llvm_type);
    for (int i = 0; i < count; i++) {
      struct StructField* field = &def->fields[i];
      LLVMValueRef member;
      if (field->is_pointer) {
        member = codegen_pointer_expr(cg, expr->struct_literal.values[i]);
      } else if (field->type == TYPE_STRUCT) {
        struct CodegenStruct* nested = structs_resolve(cg,
          field->struct_name, field->struct_tagged);
        member = codegen_struct_expr(cg, expr->struct_literal.values[i], nested->name);
      } else {
        member = codegen_expr(cg, expr->struct_literal.values[i], field->type);
      }
      if (def->is_union) member = codegen_union_first(cg, field, member);
      value = LLVMBuildInsertValue(cg->builder, value, member,
        def->is_union ? 1U : (unsigned)i, "struct.init.value");
    }
    return value;
  }
  const char* actual_name = NULL;
  LLVMValueRef value;
  if (expr->kind == AST_IDENT || expr->kind == AST_INDEX || expr->kind == AST_FIELD) {
    struct PlaceType place = codegen_place_type(cg, expr);
    if (place.type != TYPE_STRUCT || place.array_length) {
      fprintf(stderr, "expected struct value\n"); exit(1);
    }
    actual_name = place.struct_name;
    struct CodegenStruct* def = structs_find(cg, actual_name);
    value = LLVMBuildLoad2(cg->builder, def->llvm_type,
      codegen_place_address(cg, expr), "struct.copy");
  } else if (expr->kind == AST_CALL) {
    struct Ast* fn = expr->call.signature;
    if (!fn || fn->function.return_type != TYPE_STRUCT) {
      fprintf(stderr, "expected struct value\n"); exit(1);
    }
    struct CodegenStruct* def = structs_resolve(cg,
      fn->function.return_struct_name,
      fn->function.return_struct_tagged);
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

internal LLVMTypeRef codegen_signature(struct Codegen* cg, struct Ast* sig) {
  LLVMTypeRef args[32];
  for (int i = 0; i < sig->function.parameter_count; i++) {
    struct Parameter* param = &sig->function.parameters[i];
    args[i] = param->array_length ? LLVMPointerTypeInContext(cg->context, 0) :
      codegen_declared_type(cg, param->type, param->struct_name, param->struct_tagged);
  }
  LLVMTypeRef result = shape_is_pointer(sig->function.return_shape) ? LLVMPointerTypeInContext(cg->context, 0) :
    codegen_declared_type(cg, sig->function.return_type, sig->function.return_struct_name,
      sig->function.return_struct_tagged);
  if (sig->function.return_shape > 0) result = LLVMArrayType2(result, (u64)sig->function.return_shape);
  return LLVMFunctionType(result, sig->function.parameter_count ? args : NULL,
    (unsigned)sig->function.parameter_count, false);
}

internal LLVMAtomicOrdering codegen_atomic_order(enum MemoryOrder order) {
  switch (order) {
    case ORDER_RELAXED: return LLVMAtomicOrderingMonotonic;
    case ORDER_ACQUIRE: return LLVMAtomicOrderingAcquire;
    case ORDER_RELEASE: return LLVMAtomicOrderingRelease;
    case ORDER_ACQ_REL: return LLVMAtomicOrderingAcquireRelease;
    case ORDER_SEQ_CST: return LLVMAtomicOrderingSequentiallyConsistent;
  }
  abort();
}

internal LLVMValueRef codegen_atomic(struct Codegen* cg, struct Ast* call) {
  enum AtomicOp op = call->call.atomic_op;
  LLVMAtomicOrdering order = codegen_atomic_order(call->call.atomic_order);
  if (op == ATOMIC_FENCE) return LLVMBuildFence(cg->builder, order, false, "");
  enum TypeKind type = call->call.atomic_type;
  LLVMTypeRef llvm_type = call->call.atomic_pointer ? LLVMPointerTypeInContext(cg->context, 0) : codegen_type(cg, type);
  unsigned align = call->call.atomic_pointer ? (unsigned)LLVMABISizeOfType(cg->target_data, llvm_type) : (unsigned)type_width(type) / 8;
  LLVMValueRef ptr = codegen_pointer_expr(cg, call->call.args[0]);
  if (op == ATOMIC_LOAD) {
    LLVMValueRef value = LLVMBuildLoad2(cg->builder, llvm_type, ptr, "atomic.load");
    LLVMSetAlignment(value, align);
    LLVMSetOrdering(value, order);
    return value;
  }
  LLVMValueRef value = call->call.atomic_pointer ? codegen_pointer_expr(cg, call->call.args[1]) : codegen_expr(cg, call->call.args[1], type);
  if (op == ATOMIC_STORE) {
    LLVMValueRef store = LLVMBuildStore(cg->builder, value, ptr);
    LLVMSetAlignment(store, align);
    LLVMSetOrdering(store, order);
    return store;
  }
  if (op == ATOMIC_COMPARE_EXCHANGE) {
    LLVMValueRef desired = call->call.atomic_pointer ? codegen_pointer_expr(cg, call->call.args[2]) : codegen_expr(cg, call->call.args[2], type);
    LLVMValueRef pair = LLVMBuildAtomicCmpXchg(cg->builder, ptr, value, desired,
      order, codegen_atomic_order(call->call.atomic_failure_order), false);
    LLVMSetWeak(pair, false);
    LLVMSetAlignment(pair, align);
    return LLVMBuildExtractValue(cg->builder, pair, 0, "atomic.observed");
  }
  LLVMAtomicRMWBinOp operation;
  switch (op) {
    case ATOMIC_EXCHANGE: operation = LLVMAtomicRMWBinOpXchg; break;
    case ATOMIC_ADD: operation = LLVMAtomicRMWBinOpAdd; break;
    case ATOMIC_SUB: operation = LLVMAtomicRMWBinOpSub; break;
    case ATOMIC_AND: operation = LLVMAtomicRMWBinOpAnd; break;
    case ATOMIC_OR: operation = LLVMAtomicRMWBinOpOr; break;
    case ATOMIC_XOR: operation = LLVMAtomicRMWBinOpXor; break;
    default: abort();
  }
  LLVMValueRef old = LLVMBuildAtomicRMW(cg->builder, operation, ptr, value, order, false);
  LLVMSetAlignment(old, align);
  return old;
}

// Pairwise adjacent lanes, without reassociation or fused multiply-add.
internal LLVMValueRef codegen_vector_reduction(struct Codegen* cg, struct Ast* call) {
  enum VectorReduction op = call->call.vector_reduction;
  enum TypeKind source = infer_expr_type(cg, call->call.args[0]);
  enum TypeKind element = type_vector_element(source);
  unsigned lanes = type_vector_lanes(source);
  b8 real = type_is_float(element);
  LLVMValueRef value = codegen_expr(cg, call->call.args[0], source);
  if (op == VECTOR_REDUCE_DOT) {
    LLVMValueRef right = codegen_expr(cg, call->call.args[1], source);
    value = real ? LLVMBuildFMul(cg->builder, value, right, "dot.mul")
                 : LLVMBuildMul(cg->builder, value, right, "dot.mul");
    op = VECTOR_REDUCE_ADD;
  }
  while (lanes > 1) {
    unsigned half = lanes / 2;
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
    lanes = half;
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

internal LLVMValueRef codegen_math(struct Codegen* cg, struct Ast* call) {
  enum MathIntrinsic op = call->call.math_intrinsic;
  enum TypeKind type = call->call.signature->function.return_type;
  enum TypeKind element = type_is_vector(type) ? type_vector_element(type) : type;
  LLVMTypeRef llvm_type = codegen_type(cg, type);
  LLVMValueRef value = codegen_expr(cg, call->call.args[0], type);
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

internal LLVMValueRef codegen_call(struct Codegen* cg, struct Ast* call) {
  if (call->call.cpu_supports) {
    LLVMValueRef feature = codegen_expr(cg, call->call.args[0], TYPE_CPU_FEATURE);
    LLVMValueRef arg = LLVMBuildZExt(cg->builder, feature, cg->i32, "cpu.feature");
    LLVMValueRef result = LLVMBuildCall2(cg->builder, cg->cpu_supports_type,
      cg->cpu_supports_fn, &arg, 1, "cpu.supports");
    return LLVMBuildICmp(cg->builder, LLVMIntNE, result, LLVMConstInt(cg->i32, 0, false), "cpu.available");
  }
  if (call->call.math_intrinsic) return codegen_math(cg, call);
  if (call->call.atomic_op) return codegen_atomic(cg, call);
  if (call->call.fused_multiply_add) {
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
  if (call->call.vector_reduction) return codegen_vector_reduction(cg, call);
  if (call->call.vector_memory_alignment) {
    enum TypeKind type = call->call.vector_memory_type;
    LLVMValueRef ptr = codegen_pointer_expr(cg, call->call.args[0]);
    LLVMValueRef access;
    if (call->call.signature->function.return_type == TYPE_VOID) {
      LLVMValueRef value = codegen_expr(cg, call->call.args[1], type);
      access = LLVMBuildStore(cg->builder, value, ptr);
    } else {
      access = LLVMBuildLoad2(cg->builder, codegen_type(cg, type), ptr, "vector.load");
    }
    LLVMSetAlignment(access, call->call.vector_memory_alignment);
    return access;
  }
  if (call->call.vector_shuffle_sources) {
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
  if (call->call.vector_select) {
    enum TypeKind type = call->call.signature->function.return_type;
    unsigned lanes = type_vector_lanes(type);
    LLVMValueRef mask = codegen_expr(cg, call->call.args[0], type_mask(lanes));
    LLVMValueRef yes = codegen_expr(cg, call->call.args[1], type);
    LLVMValueRef no = codegen_expr(cg, call->call.args[2], type);
    LLVMValueRef bits = LLVMBuildTrunc(cg->builder, mask, LLVMVectorType(cg->i1, lanes), "mask.bits");
    return LLVMBuildSelect(cg->builder, bits, yes, no, "vector.select");
  }
  struct Ast* sig = call->call.signature;
  LLVMTypeRef fn_type;
  LLVMValueRef target;
  if (call->call.indirect) {
    target = codegen_expr(cg, call->call.indirect, call->call.callback_type);
    fn_type = codegen_signature(cg, sig);
  } else {
    struct Function* fn = functions_find(cg, call->call.callee);
    target = fn->llvm_fn;
    fn_type = fn->llvm_type;
  }
  int count = call->call.arg_count;
  LLVMValueRef args[32];
  for (int i = 0; i < count; i++) {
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
  return LLVMBuildCall2(cg->builder, fn_type, target,
    count ? args : NULL, (unsigned)count,
    sig->function.return_type == TYPE_VOID && !sig->function.return_shape ? "" : "calltmp");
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

internal LLVMValueRef codegen_local_alloca(struct Codegen* cg, LLVMTypeRef type,
                                           const char* name, u32 requested) {
  LLVMValueRef slot = codegen_alloca(cg, type, name);
  if (requested > LLVMABIAlignmentOfType(cg->target_data, type))
    LLVMSetAlignment(slot, requested);
  return slot;
}

internal LLVMValueRef codegen_storage_constant(struct Codegen* cg, struct Ast* value,
    enum TypeKind type, struct CodegenStruct* def, i64 shape) {
  if (shape_is_pointer(shape)) {
    if (value->kind == AST_UNARY)
      return locals_find(cg, value->unary.operand->name)->alloca;
    return LLVMConstNull(LLVMPointerTypeInContext(cg->context, 0));
  }
  if (def) {
    if (def->definition->is_union) {
      struct StructField* field = &def->definition->fields[0];
      LLVMValueRef member = codegen_storage_constant(cg, value->struct_literal.values[0],
        field->type, NULL, shape_pointer(field->is_pointer));
      member = codegen_union_first(cg, field, member);
      LLVMValueRef storage[3] = {LLVMConstNull(def->union_anchor), member, LLVMConstNull(def->union_tail)};
      return LLVMConstNamedStruct(def->llvm_type, storage, 3);
    }
    int count = def->definition->field_count;
    LLVMValueRef* members = malloc((size_t)count * sizeof(*members));
    if (!members) { fprintf(stderr, "out of memory for constant initializer\n"); exit(1); }
    for (int i = 0; i < count; i++) {
      struct StructField* field = &def->definition->fields[i];
      struct CodegenStruct* nested = field->type == TYPE_STRUCT
        ? structs_resolve(cg, field->struct_name, field->struct_tagged) : NULL;
      members[i] = codegen_storage_constant(cg, value->struct_literal.values[i],
        field->type, nested, shape_pointer(field->is_pointer));
    }
    LLVMValueRef constant = LLVMConstNamedStruct(def->llvm_type, members, (unsigned)count);
    free(members);
    return constant;
  }
  if (type_is_vector(type)) {
    LLVMValueRef lanes[64];
    for (int i = 0; i < value->struct_literal.count; i++) {
      lanes[i] = codegen_storage_constant(cg, value->struct_literal.values[i], type_vector_element(type), NULL, 0);
      if (type_is_mask(type)) lanes[i] = LLVMConstInt(codegen_type(cg, TYPE_U8), LLVMConstIntGetZExtValue(lanes[i]), false);
    }
    return LLVMConstVector(lanes, type_vector_lanes(type));
  }
  if (type == TYPE_STR) {
    LLVMValueRef bytes = LLVMConstStringInContext2(cg->context, value->string_value,
      strlen(value->string_value), false);
    LLVMValueRef string = LLVMAddGlobal(cg->mod, LLVMTypeOf(bytes), "$storage.string");
    LLVMSetLinkage(string, LLVMPrivateLinkage);
    LLVMSetGlobalConstant(string, true);
    LLVMSetInitializer(string, bytes);
    return string;
  }
  return codegen_expr(cg, value, type);
}

internal void codegen_persistent(struct Codegen* cg, struct Ast* stmt) {
  enum TypeKind type;
  const char* name;
  i64 shape = 0;
  struct CodegenStruct* def = NULL;
  struct Ast* value = NULL;
  struct Ast aggregate = {0};
  if (stmt->kind == AST_VAR_DECL) {
    type = stmt->var_decl.type;
    name = stmt->var_decl.name;
    value = stmt->var_decl.value;
  } else if (stmt->kind == AST_STRUCT_VAR_DECL) {
    type = TYPE_STRUCT;
    name = stmt->struct_var.name;
    def = structs_resolve(cg, stmt->struct_var.struct_name, stmt->struct_var.tagged);
    value = stmt->struct_var.value;
    if (!value) {
      aggregate.kind = AST_STRUCT_LITERAL;
      aggregate.struct_literal.values = stmt->struct_var.values;
      aggregate.struct_literal.count = stmt->struct_var.value_count;
      value = &aggregate;
    }
  } else {
    type = stmt->array_decl.type;
    name = stmt->array_decl.name;
    shape = stmt->array_decl.length;
    value = stmt->array_decl.initializer;
    if (type == TYPE_STRUCT)
      def = structs_resolve(cg, stmt->array_decl.struct_name, stmt->array_decl.tagged);
  }
  LLVMTypeRef element = shape_is_pointer(shape) ? LLVMPointerTypeInContext(cg->context, 0)
    : def ? def->llvm_type : codegen_type(cg, type);
  LLVMTypeRef storage_type = shape > 0 ? LLVMArrayType2(element, (u64)shape) : element;
  LLVMValueRef initializer;
  if (shape > 0) {
    b8 literal = value && value->kind == AST_ARRAY_LITERAL;
    LLVMValueRef fill = value && !literal ? codegen_storage_constant(cg, value, type, def, 0) : NULL;
    if (fill && LLVMIsNull(fill)) {
      initializer = LLVMConstNull(storage_type);
    } else {
      if ((u64)shape > SIZE_MAX / sizeof(LLVMValueRef)) {
        fprintf(stderr, "constant array initializer exceeds compiler addressable range\n"); exit(1);
      }
      LLVMValueRef* values = malloc((size_t)shape * sizeof(*values));
      if (!values) { fprintf(stderr, "out of memory for constant array initializer\n"); exit(1); }
      for (i64 i = 0; i < shape; i++)
        values[i] = fill ? fill : codegen_storage_constant(cg, (literal ? value->struct_literal.values[i] : stmt->array_decl.values[i]), type, def, 0);
      initializer = LLVMConstArray2(element, values, (u64)shape);
      free(values);
    }
  } else {
    initializer = codegen_storage_constant(cg, value, type, def, shape);
  }
  // LLVM uniquifies this private symbol for each declaration, including shadowed locals.
  LLVMValueRef slot = LLVMAddGlobal(cg->mod, storage_type, "$storage");
  LLVMSetLinkage(slot, LLVMInternalLinkage);
  LLVMSetInitializer(slot, initializer);
  if (stmt->thread_local_storage) LLVMSetThreadLocal(slot, 1);
  if (stmt->explicit_alignment > LLVMABIAlignmentOfType(cg->target_data, storage_type))
    LLVMSetAlignment(slot, stmt->explicit_alignment);
  locals_put(cg, name, slot, type);
  struct Local* local = &cg->locals[cg->locals_count - 1];
  local->array_length = shape;
  local->borrowed = shape_is_pointer(shape);
  local->struct_name = def ? def->name : NULL;
}

internal LLVMValueRef codegen_const_storage(struct Codegen* cg, struct Local* local) {
  if (local->alloca) return local->alloca;
  struct Ast* stmt = local->const_decl;
  enum TypeKind type = stmt->var_decl.type;
  i64 length = stmt->var_decl.length;
  struct CodegenStruct* def = type == TYPE_STRUCT ? structs_find(cg, stmt->var_decl.struct_name) : NULL;
  LLVMTypeRef element = def ? def->llvm_type : codegen_type(cg, type);
  LLVMTypeRef storage = length > 0 ? LLVMArrayType2(element, (u64)length) : element;
  struct Ast* expr = stmt->var_decl.value;
  LLVMValueRef initializer;
  if (length > 0) {
    LLVMValueRef* values = malloc((size_t)length * sizeof(*values));
    if (!values) { fprintf(stderr, "out of memory creating const array\n"); exit(1); }
    for (i64 i = 0; i < length; i++)
      values[i] = codegen_storage_constant(cg, expr->struct_literal.values[i], type, def, 0);
    initializer = LLVMConstArray2(element, values, (u64)length);
    free(values);
  } else initializer = codegen_storage_constant(cg, expr, type, def, 0);
  LLVMValueRef slot = LLVMAddGlobal(cg->mod, storage, "$const.aggregate");
  LLVMSetLinkage(slot, LLVMPrivateLinkage);
  LLVMSetGlobalConstant(slot, true);
  LLVMSetInitializer(slot, initializer);
  local->alloca = slot;
  return slot;
}

internal void codegen_const_decl(struct Codegen* cg, struct Ast* stmt) {
  if (!stmt->var_decl.constant_data) return;
  locals_put(cg, stmt->var_decl.name, NULL, stmt->var_decl.type);
  struct Local* local = &cg->locals[cg->locals_count - 1];
  local->array_length = stmt->var_decl.length;
  local->struct_name = stmt->var_decl.struct_name;
  local->const_decl = stmt;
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

// Copy complete array storage, or evaluate the fill expression once and
// broadcast it in a loop. Do not unroll large arrays into thousands of stores.
internal void codegen_array_value(struct Codegen* cg, LLVMValueRef dest,
    enum TypeKind type, const char* struct_name, i64 length, struct Ast* expr) {
  LLVMTypeRef element = codegen_declared_type(cg, type, struct_name, TRUE);
  if (expr->kind == AST_CALL && expr->call.signature->function.return_shape > 0) {
    LLVMBuildStore(cg->builder, codegen_call(cg, expr), dest);
    return;
  }
  if (expr->kind == AST_ARRAY_LITERAL) {
    LLVMValueRef* values = malloc((size_t)length * sizeof(*values));
    if (!values) { fprintf(stderr, "out of memory for constant array initializer\n"); exit(1); }
    struct CodegenStruct* def = type == TYPE_STRUCT ? structs_find(cg, struct_name) : NULL;
    for (i64 i = 0; i < length; i++) values[i] = codegen_storage_constant(cg, expr->struct_literal.values[i], type, def, 0);
    LLVMBuildStore(cg->builder, LLVMConstArray2(element, values, (u64)length), dest);
    free(values);
    return;
  }
  if (expr->kind == AST_IDENT) {
    struct Local* source = locals_find(cg, expr->name);
    if (source && source->array_length) {
      LLVMValueRef bytes = LLVMSizeOf(LLVMArrayType2(element, (u64)length));
      LLVMBuildMemMove(cg->builder, dest, 1, codegen_array_base(cg, source), 1, bytes);
      return;
    }
  }
  LLVMValueRef value = type == TYPE_STRUCT
    ? codegen_struct_expr(cg, expr, struct_name) : codegen_expr(cg, expr, type);
  LLVMBasicBlockRef entry = LLVMGetInsertBlock(cg->builder);
  LLVMValueRef fn = LLVMGetBasicBlockParent(entry);
  LLVMBasicBlockRef loop = LLVMAppendBasicBlockInContext(cg->context, fn, "array.fill");
  LLVMBasicBlockRef end = LLVMAppendBasicBlockInContext(cg->context, fn, "array.fill.end");
  LLVMBuildBr(cg->builder, loop);
  LLVMPositionBuilderAtEnd(cg->builder, loop);
  LLVMValueRef index = LLVMBuildPhi(cg->builder, cg->i64, "fill.index");
  LLVMValueRef zero = LLVMConstInt(cg->i64, 0, false);
  LLVMAddIncoming(index, &zero, &entry, 1);
  LLVMValueRef address = LLVMBuildGEP2(cg->builder, element, dest, &index, 1, "fill.element");
  LLVMBuildStore(cg->builder, value, address);
  LLVMValueRef next = LLVMBuildAdd(cg->builder, index, LLVMConstInt(cg->i64, 1, false), "fill.next");
  LLVMValueRef done = LLVMBuildICmp(cg->builder, LLVMIntEQ, next,
    LLVMConstInt(cg->i64, (u64)length, false), "fill.done");
  LLVMBuildCondBr(cg->builder, done, end, loop);
  LLVMAddIncoming(index, &next, &loop, 1);
  LLVMPositionBuilderAtEnd(cg->builder, end);
}

internal void codegen_stmt(struct Codegen* cg, struct Ast* stmt) {
  if (stmt->kind == AST_CONST_DECL) { codegen_const_decl(cg, stmt); return; }
  if ((stmt->kind == AST_VAR_DECL || stmt->kind == AST_ARRAY_DECL ||
       stmt->kind == AST_STRUCT_VAR_DECL) && stmt->persistent_storage) {
    codegen_persistent(cg, stmt);
    return;
  }
  switch (stmt->kind) {
    case AST_VAR_DECL: {
      enum TypeKind type = stmt->var_decl.type;
      LLVMTypeRef llvm_type = codegen_type(cg, type);
      LLVMValueRef value = codegen_expr(cg, stmt->var_decl.value, type);
      LLVMValueRef slot = codegen_local_alloca(cg, llvm_type, stmt->var_decl.name, stmt->explicit_alignment);
      LLVMBuildStore(cg->builder, value, slot);
      locals_put(cg, stmt->var_decl.name, slot, type);
    } break;

    case AST_STRUCT_VAR_DECL: {
      struct CodegenStruct* def = structs_resolve(cg,
        stmt->struct_var.struct_name, stmt->struct_var.tagged);
      if (!def) { fprintf(stderr, "unknown struct type\n"); exit(1); }
      LLVMValueRef slot = codegen_local_alloca(cg, def->llvm_type, stmt->struct_var.name, stmt->explicit_alignment);
      LLVMValueRef value;
      if (stmt->struct_var.value) {
        value = codegen_struct_expr(cg, stmt->struct_var.value, def->name);
      } else {
        struct Ast aggregate = {0};
        aggregate.kind = AST_STRUCT_LITERAL;
        aggregate.struct_literal.values = stmt->struct_var.values;
        aggregate.struct_literal.count = stmt->struct_var.value_count;
        value = codegen_struct_expr(cg, &aggregate, def->name);
      }
      LLVMBuildStore(cg->builder, value, slot);
      locals_put(cg, stmt->struct_var.name, slot, TYPE_STRUCT);
      cg->locals[cg->locals_count - 1].struct_name = def->name;
    } break;

    case AST_FIELD_ASSIGN: {
      struct Ast target = {0};
      target.kind = AST_FIELD;
      target.span = stmt->span;
      target.field.base = stmt->field_assign.base;
      target.field.field = stmt->field_assign.field;
      struct PlaceType field = codegen_place_type(cg, &target);
      LLVMValueRef address = codegen_place_address(cg, &target);
      LLVMValueRef value = shape_is_pointer(field.array_length)
        ? codegen_pointer_expr(cg, stmt->field_assign.value)
        : field.type == TYPE_STRUCT
        ? codegen_struct_expr(cg, stmt->field_assign.value, field.struct_name)
        : codegen_expr(cg, stmt->field_assign.value, field.type);
      LLVMBuildStore(cg->builder, value, address);
    } break;

    case AST_ARRAY_DECL: {
      enum TypeKind element = stmt->array_decl.type;
      i64 length = stmt->array_decl.length;
      struct CodegenStruct* def = element == TYPE_STRUCT
        ? structs_resolve(cg, stmt->array_decl.struct_name, stmt->array_decl.tagged)
        : NULL;
      LLVMTypeRef element_type = def ? def->llvm_type : codegen_type(cg, element);
      LLVMValueRef slot;
      if (shape_is_pointer(length)) {
        LLVMValueRef value = codegen_pointer_expr(cg, stmt->array_decl.initializer);
        slot = codegen_local_alloca(cg, LLVMPointerTypeInContext(cg->context, 0), stmt->array_decl.name, stmt->explicit_alignment);
        LLVMBuildStore(cg->builder, value, slot);
      } else {
        LLVMTypeRef array_type = LLVMArrayType2(element_type, (u64)length);
        slot = codegen_local_alloca(cg, array_type, stmt->array_decl.name, stmt->explicit_alignment);
        if (stmt->array_decl.initializer) {
          codegen_array_value(cg, slot, element, def ? def->name : NULL,
                              length, stmt->array_decl.initializer);
        } else {
          for (int i = 0; i < stmt->array_decl.value_count; i++) {
            LLVMValueRef value = def
              ? codegen_struct_expr(cg, stmt->array_decl.values[i], def->name)
              : codegen_expr(cg, stmt->array_decl.values[i], element);
            LLVMValueRef offset = LLVMConstInt(cg->i64, (u64)i, false);
            LLVMValueRef address = LLVMBuildGEP2(cg->builder, element_type,
              slot, &offset, 1, "array.initializer.element");
            LLVMBuildStore(cg->builder, value, address);
          }
        }
      }
      locals_put(cg, stmt->array_decl.name, slot, element);
      cg->locals[cg->locals_count - 1].array_length = length;
      cg->locals[cg->locals_count - 1].borrowed = shape_is_pointer(length);
      if (def) cg->locals[cg->locals_count - 1].struct_name = def->name;
    } break;

    case AST_INDEX_ASSIGN: {
      struct Ast target = {0};
      target.kind = AST_INDEX;
      target.span = stmt->span;
      target.index.base = stmt->index_assign.base;
      target.index.offset = stmt->index_assign.offset;
      struct PlaceType element = codegen_place_type(cg, &target);
      LLVMValueRef address = codegen_place_address(cg, &target);
      LLVMValueRef value = shape_is_pointer(element.array_length)
        ? codegen_pointer_expr(cg, stmt->index_assign.value)
        : element.type == TYPE_STRUCT
        ? codegen_struct_expr(cg, stmt->index_assign.value, element.struct_name)
        : codegen_expr(cg, stmt->index_assign.value, element.type);
      if (codegen_mask_lane(cg, &target))
        value = LLVMBuildZExt(cg->builder, value, codegen_type(cg, TYPE_U8), "mask.lane");
      LLVMBuildStore(cg->builder, value, address);
    } break;

    case AST_ASSIGN: {
      struct Local* local = locals_find(cg, stmt->assign.name);
      if (!local) {
        fprintf(stderr, "unknown identifier: %s\n", stmt->assign.name);
        exit(1);
      }
      if (shape_is_pointer(local->array_length)) {
        LLVMValueRef result;
        if (stmt->assign.op == ASSIGN_SET) {
          result = codegen_pointer_expr(cg, stmt->assign.value);
        } else {
          LLVMValueRef base = codegen_array_base(cg, local);
          LLVMValueRef offset = stmt->assign.value
            ? codegen_integer_offset(cg, stmt->assign.value)
            : LLVMConstInt(cg->i64, 1, false);
          if (stmt->assign.op == ASSIGN_SUB || stmt->assign.op == ASSIGN_DEC)
            offset = LLVMBuildNeg(cg->builder, offset, "pointer.negate");
          result = LLVMBuildGEP2(cg->builder, local->array_length < ARRAY_RAW_POINTER
            ? LLVMPointerTypeInContext(cg->context, 0)
            : codegen_declared_type(cg, local->type, local->struct_name, TRUE), base, &offset, 1, "pointer.update");
        }
        LLVMBuildStore(cg->builder, result, local->alloca);
        break;
      }
      if (local->array_length) {
        LLVMValueRef dest = codegen_array_base(cg, local);
        codegen_array_value(cg, dest, local->type, local->struct_name,
                            local->array_length, stmt->assign.value);
        break;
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
      if (assign_is_shift(stmt->assign.op)) {
        LLVMValueRef result = codegen_shift(cg, old_value, stmt->assign.value, local->type,
                                           stmt->assign.op == ASSIGN_SHIFT_RIGHT);
        LLVMBuildStore(cg->builder, result, local->alloca);
        break;
      }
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
      else if (stmt->assign.op == ASSIGN_BIT_AND)
        result = LLVMBuildAnd(cg->builder, old_value, amount, "bit.and");
      else if (stmt->assign.op == ASSIGN_BIT_OR)
        result = LLVMBuildOr(cg->builder, old_value, amount, "bit.or");
      else if (stmt->assign.op == ASSIGN_BIT_XOR)
        result = LLVMBuildXor(cg->builder, old_value, amount, "bit.xor");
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
      if (stmt->call.indirect || strcmp(stmt->call.callee, "print") != 0) {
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
      type = type_representation(type);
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
      if (cg->current_return_type == TYPE_VOID && !cg->current_return_shape) {
        LLVMBuildRetVoid(cg->builder);
      } else {
        LLVMValueRef value;
        if (cg->current_return_shape > 0) {
          LLVMTypeRef element = codegen_declared_type(cg, cg->current_return_type, cg->current_return_struct_name, TRUE);
          LLVMTypeRef array = LLVMArrayType2(element, (u64)cg->current_return_shape);
          struct Ast* result = stmt->return_value;
          struct Local* source = result->kind == AST_IDENT ? locals_find(cg, result->name) : NULL;
          if (result->kind == AST_CALL && result->call.signature->function.return_shape > 0) {
            value = codegen_call(cg, result);
          } else if (source && source->array_length > 0) {
            value = LLVMBuildLoad2(cg->builder, array, codegen_array_base(cg, source), "array.return.value");
          } else {
            LLVMValueRef slot = codegen_local_alloca(cg, array, "array.return", 0);
            codegen_array_value(cg, slot, cg->current_return_type, cg->current_return_struct_name, cg->current_return_shape, result);
            value = LLVMBuildLoad2(cg->builder, array, slot, "array.return.value");
          }
        } else value = cg->current_return_shape
          ? codegen_pointer_expr(cg, stmt->return_value)
          : cg->current_return_type == TYPE_STRUCT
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
  for (struct Ast* fn = program; fn; fn = fn->function.next) {
    if (fn->function.merged_declaration) continue;
    if (fn->kind != AST_FUNCTION ||
        (fn->function.body && fn->function.body->kind != AST_BLOCK)) {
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
      if (fn->function.return_type != TYPE_I64 || fn->function.return_shape || fn->function.parameter_count != 0) {
        fprintf(stderr, "main must be i64 main()\n");
        exit(1);
      }
    }

    LLVMTypeRef fn_type = codegen_signature(cg, fn);
    LLVMValueRef llvm_fn = LLVMAddFunction(cg->mod, fn->function.name, fn_type);
    if (fn->function.is_internal) LLVMSetLinkage(llvm_fn, LLVMInternalLinkage);
    if (fn->function.cpu_features) {
      char* base = LLVMGetTargetMachineFeatureString(cg->target_machine);
      char* cpu = LLVMGetTargetMachineCPU(cg->target_machine);
      size_t length = strlen(base) + strlen(fn->function.cpu_features) + 2;
      char* features = malloc(length);
      if (!features) { fprintf(stderr, "Out of memory combining function features\n"); exit(1); }
      snprintf(features, length, "%s%s%s", base, *base ? "," : "", fn->function.cpu_features);
      if (*cpu) LLVMAddAttributeAtIndex(llvm_fn, LLVMAttributeFunctionIndex,
        LLVMCreateStringAttribute(cg->context, "target-cpu", 10, cpu, (unsigned)strlen(cpu)));
      LLVMAddAttributeAtIndex(llvm_fn, LLVMAttributeFunctionIndex,
        LLVMCreateStringAttribute(cg->context, "target-features", 15, features, (unsigned)strlen(features)));
      // Preserve explicit dispatch boundaries even if IR optimization is added later.
      LLVMAddAttributeAtIndex(llvm_fn, LLVMAttributeFunctionIndex,
        LLVMCreateEnumAttribute(cg->context, LLVMGetEnumAttributeKindForName("noinline", 8), 0));
      free(features);
      LLVMDisposeMessage(cpu);
      LLVMDisposeMessage(base);
    }

    struct Function* registered = &cg->functions[cg->function_count++];
    registered->name = fn->function.name;
    registered->ast = fn;
    registered->return_type = fn->function.return_type;
    registered->llvm_type = fn_type;
    registered->llvm_fn = llvm_fn;
  }

}

internal void codegen_function(struct Codegen* cg, struct Function* fn) {
  struct Ast* ast = fn->ast;
  cg->locals_count = cg->global_count;
  cg->scope_start = cg->global_count;
  cg->loop_continue = NULL;
  cg->loop_break = NULL;
  cg->current_return_type = fn->return_type;
  cg->current_return_shape = ast->function.return_shape;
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
    LLVMTypeRef param_type = param->array_length ? LLVMPointerTypeInContext(cg->context, 0)
      : codegen_declared_type(cg, param->type, param->struct_name, param->struct_tagged);
    LLVMValueRef slot = codegen_alloca(cg, param_type, param->name);
    LLVMBuildStore(cg->builder, value, slot);
    locals_put(cg, param->name, slot, param->type);
    cg->locals[cg->locals_count - 1].array_length = param->array_length;
    cg->locals[cg->locals_count - 1].borrowed = param->array_length != 0;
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
    if (fn->return_type == TYPE_VOID && !ast->function.return_shape) {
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

internal void codegen_module_from_ast(struct Codegen* layout, struct Ast* program) {
  struct Codegen cg = *layout;
  LLVMContextRef context = cg.context;
  LLVMModuleRef mod = cg.mod;
  cg.builder = LLVMCreateBuilderInContext(context);

  LLVMTypeRef cpu_supports_args[] = {cg.i32};
  cg.cpu_supports_type = LLVMFunctionType(cg.i32, cpu_supports_args, 1, false);
  cg.cpu_supports_fn = LLVMAddFunction(mod, "rt_cpu_supports", cg.cpu_supports_type);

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

  declare_functions(&cg, program);
  for (struct Ast* decl = program->function.globals; decl; decl = decl->storage_next)
    if (decl->kind == AST_CONST_DECL) codegen_const_decl(&cg, decl);
    else codegen_persistent(&cg, decl);
  cg.global_count = cg.locals_count;

  for (int i = 0; i < cg.function_count; i++)
    if (cg.functions[i].ast->function.body)
      codegen_function(&cg, &cg.functions[i]);

  LLVMDisposeBuilder(cg.builder);
}

struct TargetOptions {
  const char* cpu;
  const char* features;
};

internal b8 target_options_supported(const struct TargetOptions* options) {
  if (!options->cpu && !options->features) return TRUE;
  char* triple = LLVMGetDefaultTargetTriple();
  b8 x64 = strncmp(triple, "x86_64-", 7) == 0 || strncmp(triple, "x86_64h-", 8) == 0;
  b8 arm64 = strncmp(triple, "aarch64-", 8) == 0 || strncmp(triple, "arm64-", 6) == 0 ||
             strncmp(triple, "arm64e-", 7) == 0;
  LLVMDisposeMessage(triple);
  const char* cpu = options->cpu;
  if (cpu && strcmp(cpu, "generic") != 0 && strcmp(cpu, "native") != 0) {
    if (!x64 || (strcmp(cpu, "x86-64") != 0 && strcmp(cpu, "x86-64-v2") != 0 &&
                 strcmp(cpu, "x86-64-v3") != 0 && strcmp(cpu, "x86-64-v4") != 0)) {
      fprintf(stderr, "Unsupported --cpu profile for native target: %s\n", cpu);
      return FALSE;
    }
  }
  if (!options->features) return TRUE;
  const char* bad = target_unsupported_feature(options->features, x64, arm64);
  if (bad) {
    fprintf(stderr, "Unsupported --features flag for native target: %.*s\n", (int)strcspn(bad, ","), bad);
    return FALSE;
  }
  return TRUE;
}

static inline LLVMTargetMachineRef create_target_machine(LLVMModuleRef mod,
                                                         const struct TargetOptions* options) {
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
  const char* cpu = options->cpu ? options->cpu : "";
  const char* features = options->features ? options->features : "";
  char* host_cpu = NULL;
  char* host_features = NULL;
  char* combined_features = NULL;
  if (strcmp(cpu, "generic") == 0) cpu = "";
  if (strcmp(cpu, "native") == 0) {
    host_cpu = LLVMGetHostCPUName();
    host_features = LLVMGetHostCPUFeatures();
    if (!host_cpu || !*host_cpu || !host_features) {
      fprintf(stderr, "Unable to detect native CPU or features\n");
      exit(1);
    }
    cpu = host_cpu;
    if (*host_features && *features) {
      size_t length = strlen(host_features) + strlen(features) + 2;
      combined_features = malloc(length);
      if (!combined_features) {
        fprintf(stderr, "Out of memory combining target features\n");
        exit(1);
      }
      snprintf(combined_features, length, "%s,%s", host_features, features);
      features = combined_features;
    } else if (*host_features) {
      features = host_features;
    }
  }
  LLVMTargetMachineRef tm = LLVMCreateTargetMachine(target, triple, cpu, features,
                                                   LLVMCodeGenLevelDefault, reloc, LLVMCodeModelDefault);
  free(combined_features);
  if (host_cpu) LLVMDisposeMessage(host_cpu);
  if (host_features) LLVMDisposeMessage(host_features);
  if (!tm) {
    fprintf(stderr, "Unable to create LLVM target machine\n");
    exit(1);
  }
  LLVMSetTarget(mod, triple);

  LLVMDisposeMessage(triple);
  return tm;
}

struct NativeCompilation {
  struct TargetOptions options;
  struct Codegen layout;
  LLVMTargetMachineRef machine;
};

internal void native_prepare(struct NativeCompilation* native, struct StructDef* structs) {
  if (native->machine) return;
  LLVMInitializeNativeTarget();
  LLVMInitializeNativeAsmPrinter();
  LLVMInitializeNativeAsmParser();
  struct Codegen* cg = &native->layout;
  cg->context = LLVMContextCreate();
  cg->mod = LLVMModuleCreateWithNameInContext("ultima_module", cg->context);
  native->machine = create_target_machine(cg->mod, &native->options);
  cg->target_machine = native->machine;
  cg->target_data = LLVMCreateTargetDataLayout(native->machine);
  LLVMSetModuleDataLayout(cg->mod, cg->target_data);
  cg->i1 = LLVMInt1TypeInContext(cg->context);
  cg->i32 = LLVMInt32TypeInContext(cg->context);
  cg->i64 = LLVMInt64TypeInContext(cg->context);
  declare_structs(cg, structs);
}

internal u64 native_query(void* context, struct StructDef* structs, struct Ast* query) {
  struct NativeCompilation* native = context;
  native_prepare(native, structs);
  return native_layout_amount(&native->layout, query);
}

internal void native_dispose(struct NativeCompilation* native) {
  if (!native->machine) return;
  LLVMDisposeTargetData(native->layout.target_data);
  LLVMDisposeTargetMachine(native->machine);
  LLVMDisposeModule(native->layout.mod);
  LLVMContextDispose(native->layout.context);
}

internal b8 native_select_condition(void* context, struct Ast* prefix, struct Ast* condition, b8* selected) {
  // A prefix may not yet contain the final unit's structures; never cache its LLVM types in the final module.
  struct NativeCompilation native = {0};
  if (context) native.options = *(const struct TargetOptions*)context;
  b8 valid = semantic_select_file_condition(prefix, condition, native_query, &native, selected);
  native_dispose(&native);
  return valid;
}

static inline void emit_object_file(LLVMTargetMachineRef tm, LLVMModuleRef mod, char* obj_path) {
  char* error = NULL;
  if (LLVMTargetMachineEmitToFile(tm, mod, obj_path, LLVMObjectFile, &error)) {
    fprintf(stderr, "Emit error: %s\n", error);
    LLVMDisposeMessage(error);
    exit(1);
  }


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

#ifdef _WIN32
// The CRT spawn functions concatenate arguments into a Windows command line.
// Quote each argument and escape backslashes before quotes and closing quotes.
internal char* quote_windows_argument(const char* arg) {
  char* result = malloc(strlen(arg) * 2 + 3);
  char* out = result;
  *out++ = '"';
  while (*arg) {
    size_t slashes = 0;
    while (*arg == '\\') { slashes++; arg++; }
    size_t count = (*arg == '"' || !*arg) ? slashes * 2 : slashes;
    while (count--) *out++ = '\\';
    if (*arg == '"') *out++ = '\\';
    if (*arg) *out++ = *arg++;
  }
  *out++ = '"';
  *out = 0;
  return result;
}
#endif

internal b8 valid_library_name(const char* name) {
  if (!*name || *name == '-') return FALSE;
  for (; *name; name++) {
    char c = *name;
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
          (c >= '0' && c <= '9') || c == '_' || c == '-' ||
          c == '.' || c == '+')) return FALSE;
  }
  return TRUE;
}

internal void link_executable(const char* clang_path, const char* obj_path,
                              const char* runtime_c, const char* out_exe,
                              const char** inputs, int input_count) {
  const char** args = calloc((size_t)input_count + 7, sizeof(*args));
  int count = 0;
  args[count++] = clang_path;
  args[count++] = obj_path;
  args[count++] = runtime_c;
  for (int i = 0; i < input_count; i++) args[count++] = inputs[i];
#ifndef _WIN32
  // LLVM lowers explicit FMA to libm calls on targets without hardware FMA.
  args[count++] = "-lm";
#endif
  args[count++] = "-o";
  args[count++] = out_exe;
  printf("Link:");
  for (int i = 0; i < count; i++) printf(" [%s]", args[i]);
  printf("\n");
  fflush(stdout);
#ifdef _WIN32
  const char** quoted = calloc((size_t)count + 1, sizeof(*quoted));
  for (int i = 0; i < count; i++) quoted[i] = quote_windows_argument(args[i]);
  intptr_t rc = _spawnv(_P_WAIT, clang_path, quoted);
  for (int i = 0; i < count; i++) free((void*)quoted[i]);
  free(quoted);
#else
  // Pass arguments directly rather than constructing a shell command.
  int rc = -1;
  pid_t pid = fork();
  if (pid == 0) {
    execv(clang_path, (char* const*)args);
    perror("could not start linker");
    _exit(127);
  } else if (pid > 0) {
    int status;
    pid_t waited;
    do { waited = waitpid(pid, &status, 0); } while (waited < 0 && errno == EINTR);
    if (waited == pid && WIFEXITED(status)) rc = WEXITSTATUS(status);
  }
#endif
  free(args);
  if (rc != 0) {
    fprintf(stderr, "link failed (code=%d)\n", (int)rc);
    exit(1);
  }
}

struct DependencyList {
  char** paths;
  size_t count;
  size_t capacity;
};

internal void dependency_add(void* context, const char* path) {
  struct DependencyList* deps = context;
  for (size_t i = 0; i < deps->count; i++)
    if (strcmp(deps->paths[i], path) == 0) return;
  if (deps->count == deps->capacity) {
    size_t capacity = deps->capacity ? deps->capacity * 2 : 16;
    char** paths = realloc(deps->paths, capacity * sizeof(*paths));
    if (!paths) { fprintf(stderr, "Out of memory recording dependencies\n"); exit(1); }
    deps->paths = paths;
    deps->capacity = capacity;
  }
  char* copy = malloc(strlen(path) + 1);
  if (!copy) { fprintf(stderr, "Out of memory recording dependencies\n"); exit(1); }
  strcpy(copy, path);
  deps->paths[deps->count++] = copy;
}

internal void dependency_dispose(struct DependencyList* deps) {
  for (size_t i = 0; i < deps->count; i++) free(deps->paths[i]);
  free(deps->paths);
}

internal b8 dependency_same_file(const char* a, const char* b) {
  if (strcmp(a, b) == 0) return TRUE;
#ifdef _WIN32
  HANDLE first = CreateFileA(a, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                             NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
  HANDLE second = CreateFileA(b, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
  BY_HANDLE_FILE_INFORMATION x, y;
  b8 same = first != INVALID_HANDLE_VALUE && second != INVALID_HANDLE_VALUE &&
    GetFileInformationByHandle(first, &x) && GetFileInformationByHandle(second, &y) &&
    x.dwVolumeSerialNumber == y.dwVolumeSerialNumber &&
    x.nFileIndexHigh == y.nFileIndexHigh && x.nFileIndexLow == y.nFileIndexLow;
  if (first != INVALID_HANDLE_VALUE) CloseHandle(first);
  if (second != INVALID_HANDLE_VALUE) CloseHandle(second);
  return same;
#else
  struct stat x, y;
  return stat(a, &x) == 0 && stat(b, &y) == 0 && x.st_dev == y.st_dev && x.st_ino == y.st_ino;
#endif
}

internal b8 dependency_validate(const struct DependencyList* deps, const char* path, const char* object) {
  if (dependency_same_file(path, object)) {
    fprintf(stderr, "Dependency file must not overwrite object output: %s\n", path);
    return FALSE;
  }
  for (size_t i = 0; i < deps->count; i++) {
    if (dependency_same_file(path, deps->paths[i])) {
      fprintf(stderr, "Dependency file must not overwrite source: %s\n", path);
      return FALSE;
    }
    if (dependency_same_file(object, deps->paths[i])) {
      fprintf(stderr, "Object output must not overwrite source: %s\n", object);
      return FALSE;
    }
  }
  return TRUE;
}

internal b8 dependency_path_supported(const char* path) {
  if (!*path || path[strlen(path)-1] == ' ') return FALSE;
  for (size_t i = 0; path[i]; i++) {
    unsigned char c = (unsigned char)path[i];
    if (c < 32 || c == 127 || c == ';' || c == '|' || c == '%' ||
        c == '*' || c == '?' || c == '[' || c == ']' || c == '~' || c == '=') return FALSE;
#ifdef _WIN32
    if (c == ':' && !(i == 1 && ((path[0] >= 'A' && path[0] <= 'Z') ||
                                  (path[0] >= 'a' && path[0] <= 'z')))) return FALSE;
#else
    if (c == '\\' || c == ':') return FALSE;
#endif
  }
  return TRUE;
}

internal b8 dependency_write_path(FILE* out, const char* path) {
  for (; *path; path++) {
    char c = *path;
#ifdef _WIN32
    if (c == '\\') c = '/';
#endif
    if ((c == ' ' || c == '#') && fputc('\\', out) == EOF) return FALSE;
    if (c == '$' && fputc('$', out) == EOF) return FALSE;
    if (fputc(c, out) == EOF) return FALSE;
  }
  return TRUE;
}

internal b8 dependency_validate_paths(const struct DependencyList* deps, const char* object) {
  if (!dependency_path_supported(object)) {
    fprintf(stderr, "Unsupported dependency output path: %s\n", object);
    return FALSE;
  }
  for (size_t i = 0; i < deps->count; i++) {
    if (!dependency_path_supported(deps->paths[i])) {
      fprintf(stderr, "Unsupported dependency source path: %s\n", deps->paths[i]);
      return FALSE;
    }
  }
  return TRUE;
}

internal b8 dependency_write(const struct DependencyList* deps, const char* path, const char* object) {
  // Recheck after object creation: a previously absent path may alias the output.
  if (!dependency_validate(deps, path, object)) return FALSE;
  size_t length = strlen(path);
  char* temp = malloc(length + 64);
  if (!temp) { fprintf(stderr, "Out of memory writing dependency file\n"); return FALSE; }
#ifdef _WIN32
  unsigned long pid = GetCurrentProcessId();
#else
  unsigned long pid = (unsigned long)getpid();
#endif
  FILE* out = NULL;
  for (unsigned attempt = 0; attempt < 100; attempt++) {
    snprintf(temp, length + 64, "%s.tmp.%lu.%u", path, pid, attempt);
    out = fopen(temp, "wbx");
    if (out || errno != EEXIST) break;
  }
  if (!out) {
    fprintf(stderr, "Cannot create dependency file: %s\n", path);
    free(temp);
    return FALSE;
  }
  b8 ok = dependency_write_path(out, object) && fputc(':', out) != EOF;
  for (size_t i = 0; ok && i < deps->count; i++)
    ok = fputc(' ', out) != EOF && dependency_write_path(out, deps->paths[i]);
  if (ok) ok = fputc('\n', out) != EOF;
  if (fclose(out) != 0) ok = FALSE;
  if (ok) {
#ifdef _WIN32
    ok = MoveFileExA(temp, path, MOVEFILE_REPLACE_EXISTING) != 0;
#else
    ok = rename(temp, path) == 0;
#endif
  }
  if (!ok) {
    fprintf(stderr, "Cannot write dependency file: %s\n", path);
    remove(temp);
  }
  free(temp);
  return ok;
}

int main(int argc, char** argv) {
  b8 check_only = FALSE;
  b8 object_only = FALSE;
  const char* source_path = NULL;
  const char* depfile = NULL;
  const char* header_cache = NULL;
  b8 cache_stats = FALSE;
  struct TargetOptions target_options = {0};
  struct DependencyList dependencies = {0};
  b8 json_format = FALSE;
  const char* input_file = NULL;
  const char* out_exe = NULL;
  const char** link_inputs = calloc((size_t)argc, sizeof(*link_inputs));
  int link_count = 0;

  for (int i = 1; i < argc; i++) {
    if (strcmp(argv[i], "--check") == 0) {
      check_only = TRUE;
    } else if (strcmp(argv[i], "-c") == 0) {
      object_only = TRUE;
    } else if (strcmp(argv[i], "--cpu") == 0 && !target_options.cpu && i + 1 < argc) {
      target_options.cpu = argv[++i];
      if (!target_cpu_valid(target_options.cpu)) {
        fprintf(stderr, "Invalid --cpu name: %s\n", target_options.cpu);
        return 2;
      }
    } else if (strcmp(argv[i], "--features") == 0 && !target_options.features && i + 1 < argc) {
      target_options.features = argv[++i];
      if (!target_features_valid(target_options.features)) {
        fprintf(stderr, "Invalid --features list (expected +feature,-feature): %s\n", target_options.features);
        return 2;
      }
    } else if (strcmp(argv[i], "--header-cache") == 0 && !header_cache && i + 1 < argc) {
      header_cache = argv[++i];
    } else if (strcmp(argv[i], "--header-cache-stats") == 0 && !cache_stats) {
      cache_stats = TRUE;
    } else if (strcmp(argv[i], "--depfile") == 0 && !depfile && i + 1 < argc) {
      depfile = argv[++i];
    } else if (strcmp(argv[i], "--source-path") == 0 && i + 1 < argc) {
      source_path = argv[++i];
    } else if (strcmp(argv[i], "--diagnostic-format=json") == 0) {
      json_format = TRUE;
    } else if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) {
      out_exe = argv[++i];
    } else if (strcmp(argv[i], "--link") == 0 && i + 1 < argc) {
      const char* path = argv[++i];
      if (!*path || *path == '-' || *path == '@') {
        fprintf(stderr, "Invalid --link path: %s\n", path);
        return 2;
      }
      link_inputs[link_count++] = path;
    } else if (strcmp(argv[i], "--library") == 0 && i + 1 < argc) {
      const char* name = argv[++i];
      if (!valid_library_name(name)) {
        fprintf(stderr, "Invalid --library name: %s\n", name);
        return 2;
      }
      link_inputs[link_count++] = "-l";
      link_inputs[link_count++] = name;
    } else if (!input_file && argv[i][0] != '-') {
      input_file = argv[i];
    } else {
      fprintf(stderr, "Unknown or duplicate argument: %s\n", argv[i]);
      return 2;
    }
  }

  if (!input_file || (json_format && !check_only) || (object_only && link_count) ||
      (source_path && !check_only) || (depfile && (!object_only || check_only || !*depfile)) ||
      (header_cache && !*header_cache) || (cache_stats && !header_cache)) {
    fprintf(stderr,
            "Usage: ultima [--check] [--diagnostic-format=json] [-c] <file.ult> [-o output] [--source-path path] [--depfile path] [--header-cache directory] [--header-cache-stats] [--cpu name] [--features +name,-name] [--link path] [--library name]\n"
            "The JSON diagnostic format requires --check. --depfile requires object compilation (-c, without --check).\n");
    return 2;
  }

  if (!target_options_supported(&target_options)) return 2;

  diagnostic_set_format(json_format
    ? DIAGNOSTIC_FORMAT_JSON : DIAGNOSTIC_FORMAT_TEXT);

  if (!out_exe) out_exe = object_only ? "main.obj" : "hello.exe";
  char* source = read_file(input_file);
  diagnostic_set_source(source_path ? source_path : input_file, source);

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
  parser.input_path = input_file;
  parser.allow_empty_unit = object_only;
  parser.condition = native_select_condition;
  parser.condition_context = &target_options;
  parser.header_cache = header_cache;
  if (depfile) {
    parser.dependency = dependency_add;
    parser.dependency_context = &dependencies;
  }

  struct Ast* program = parse_program(&parser);
  if (cache_stats)
    fprintf(stderr, "Header token cache: %zu hits, %zu misses, %zu writes\n",
            parser.cache_stats.hits, parser.cache_stats.misses, parser.cache_stats.writes);

  // Initialize the target lazily if semantic evaluation needs its layout.
  struct NativeCompilation native = {0};
  native.options = target_options;
  if (!semantic_analyze_unit_with_layout(program, !object_only, native_query, &native)) {
    native_dispose(&native);
    free(source);
    return 1;
  }

  // Check mode may query ABI metadata, but never generates code or links.
  if (check_only) {
    if (target_options.cpu || target_options.features)
      native_prepare(&native, program->function.struct_defs);
    diagnostic_check_success();
    native_dispose(&native);
    free(source);
    return 0;
  }

  if (depfile && (!dependency_validate(&dependencies, depfile, out_exe) ||
                  !dependency_validate_paths(&dependencies, out_exe))) {
    dependency_dispose(&dependencies);
    native_dispose(&native);
    free(source);
    return 1;
  }
  native_prepare(&native, program->function.struct_defs);
  LLVMModuleRef mod = native.layout.mod;
  codegen_module_from_ast(&native.layout, program);

  char cwd[1024];
  _getcwd(cwd, sizeof(cwd));
  printf("CWD: %s\n", cwd);

  verify_llvm(mod);
  char* obj_path = object_only ? (char*)out_exe : "main.obj";
  const char* runtime_path = ULTIMA_RUNTIME_PATH;
  emit_object_file(native.machine, mod, obj_path);
  native_dispose(&native);

  if (object_only) {
    b8 ok = !depfile || dependency_write(&dependencies, depfile, out_exe);
    dependency_dispose(&dependencies);
    free(link_inputs);
    if (!ok) return 1;
    printf("Built object: %s\n", out_exe);
    return 0;
  }

  // Link step to turn obj in exe
  link_executable(ULTIMA_CLANG_PATH, obj_path, runtime_path, out_exe,
                  link_inputs, link_count);
  free(link_inputs);

  printf("Built: %s\n", out_exe);

  return 0;
}
