#include "compiler_debug.h"
#include "ast.h"
#include <llvm-c/Analysis.h>
#include <stdio.h>
#include <string.h>

#define CHECK(condition) do { if (!(condition)) { \
  fprintf(stderr, "debug fixture failed at line %d: %s\n", __LINE__, #condition); return 1; \
} } while (0)

int main(void) {
  LLVMContextRef context = LLVMContextCreate();
  LLVMModuleRef module = LLVMModuleCreateWithNameInContext("debug_fixture", context);
  LLVMBuilderRef builder = LLVMCreateBuilderInContext(context);
  struct CompilerDebug debug = {0};
  compiler_debug_begin(&debug, module, context, "main.ult", ".", FALSE, FALSE);
  const enum TypeKind kinds[] = {TYPE_I8, TYPE_I16, TYPE_I32, TYPE_I64,
    TYPE_U8, TYPE_U16, TYPE_U32, TYPE_U64, TYPE_R32, TYPE_R64, TYPE_BOOL, TYPE_CHAR};
  const char* names[] = {"i8", "i16", "i32", "i64", "u8", "u16", "u32", "u64",
    "f32", "f64", "bool", "char"};
  for (unsigned i = 0; i < sizeof(kinds)/sizeof(kinds[0]); i++) {
    LLVMMetadataRef ty = compiler_debug_scalar(&debug, kinds[i]);
    CHECK(ty && ty == compiler_debug_scalar(&debug, kinds[i]));
  }
  CHECK(!compiler_debug_scalar(&debug, TYPE_VOID));
  CHECK(!compiler_debug_scalar(&debug, TYPE_STRUCT));
  CHECK(!compiler_debug_scalar(&debug, TYPE_STR));
  CHECK(!compiler_debug_scalar(&debug, type_callback(0)));
  CHECK(!compiler_debug_scalar(&debug, TYPE_MEMORY_ORDER));
  LLVMTypeRef integer = LLVMInt32TypeInContext(context);
  LLVMTypeRef signature = LLVMFunctionType(integer, &integer, 1, 0);
  const struct SourceSpan constant_span = {1, 1, 1, "helper.hult", NULL};
  compiler_debug_constant(&debug, builder, "DEBUG_LIMIT", TYPE_U64,
    compiler_debug_scalar(&debug, TYPE_U64), UINT64_MAX, constant_span);
  compiler_debug_constant(&debug, builder, "DEBUG_NEGATIVE", TYPE_I8,
    compiler_debug_scalar(&debug, TYPE_I8), 128, constant_span);
  compiler_debug_constant(&debug, builder, "DEBUG_FLOAT", TYPE_R32,
    compiler_debug_scalar(&debug, TYPE_R32), UINT64_C(0x3fc00000), constant_span);
  LLVMValueRef global_slot = LLVMAddGlobal(module, integer, ".ultima.storage");
  LLVMSetInitializer(global_slot, LLVMConstInt(integer, 42, 0));
  LLVMSetLinkage(global_slot, LLVMInternalLinkage);
  compiler_debug_storage(&debug, global_slot, "engine_count",
    compiler_debug_scalar(&debug, TYPE_U32), (struct SourceSpan){1, 1, 1, "helper.hult", NULL}, NULL, 32);
  LLVMValueRef thread_slot = LLVMAddGlobal(module, integer, ".ultima.storage");
  LLVMSetInitializer(thread_slot, LLVMConstInt(integer, 7, 0));
  LLVMSetLinkage(thread_slot, LLVMInternalLinkage);
  LLVMSetThreadLocal(thread_slot, 1);
  compiler_debug_storage(&debug, thread_slot, "worker_index",
    compiler_debug_scalar(&debug, TYPE_U32), (struct SourceSpan){1, 1, 1, "main.ult", NULL}, NULL, 32);
  LLVMValueRef fn = LLVMAddFunction(module, "calculate", signature);
  LLVMPositionBuilderAtEnd(builder, LLVMAppendBasicBlockInContext(context, fn, "entry"));
  struct SourceSpan span = {2, 1, 1, "helper.hult", NULL};
  LLVMMetadataRef types[] = {compiler_debug_scalar(&debug, TYPE_U32), compiler_debug_scalar(&debug, TYPE_U32)};
  compiler_debug_function(&debug, builder, fn, "calculate", span, FALSE, types, 2);
  LLVMValueRef parameter = LLVMBuildAlloca(builder, integer, "parameter");
  LLVMBuildStore(builder, LLVMGetParam(fn, 0), parameter);
  compiler_debug_variable(&debug, builder, parameter, "incoming", TYPE_U32, span, 1);
  LLVMMetadataRef old_scope = compiler_debug_enter_scope(&debug, builder, (struct SourceSpan){3, 3, 1, "helper.hult", NULL});
  CHECK(debug.scope != old_scope);
  CHECK(debug.function_scope == old_scope);
  compiler_debug_constant(&debug, builder, "debug_local_const", TYPE_I32,
    compiler_debug_scalar(&debug, TYPE_I32), (u64)-42, span);
  compiler_debug_constant(&debug, builder, "debug_local_const_float", TYPE_R64,
    compiler_debug_scalar(&debug, TYPE_R64), UINT64_C(0x8000000000000000), span);
  compiler_debug_constant(&debug, builder, "debug_local_const_bool", TYPE_BOOL,
    compiler_debug_scalar(&debug, TYPE_BOOL), 1, span);

  for (unsigned i = 0; i < 2; i++) {
    LLVMValueRef persistent_slot = LLVMAddGlobal(module, integer, ".ultima.storage");
    LLVMSetInitializer(persistent_slot, LLVMConstInt(integer, i, 0));
    LLVMSetLinkage(persistent_slot, LLVMInternalLinkage);
    LLVMSetAlignment(persistent_slot, 32);
    compiler_debug_storage(&debug, persistent_slot, "frame_count",
      compiler_debug_scalar(&debug, TYPE_U32),
      (struct SourceSpan){4 + (int)i, 3, 1, "helper.hult", NULL}, debug.function_scope, 256);
  }

  for (unsigned i = 0; i < sizeof(kinds)/sizeof(kinds[0]); i++) {
    enum TypeKind kind = kinds[i];
    LLVMTypeRef storage = kind == TYPE_R32 ? LLVMFloatTypeInContext(context) :
      kind == TYPE_R64 ? LLVMDoubleTypeInContext(context) :
      LLVMIntTypeInContext(context, kind == TYPE_BOOL ? 1 : kind == TYPE_CHAR ? 8 : (unsigned)type_width(kind));
    LLVMValueRef slot = LLVMBuildAlloca(builder, storage, "scalar");
    LLVMBuildStore(builder, LLVMConstNull(storage), slot);
    compiler_debug_variable(&debug, builder, slot, names[i], kind,
      (struct SourceSpan){4 + (int)i, 3, 1, "helper.hult", NULL}, 0);
  }
  LLVMMetadataRef pointer = compiler_debug_type(&debug, TYPE_U32, ARRAY_RAW_POINTER, FALSE, 64);
  LLVMMetadataRef double_pointer = compiler_debug_type(&debug, TYPE_U32, shape_pointer(2), FALSE, 64);
  LLVMMetadataRef void_pointer = compiler_debug_type(&debug, TYPE_VOID, ARRAY_RAW_POINTER, FALSE, 64);
  LLVMMetadataRef fixed = compiler_debug_type(&debug, TYPE_U32, 4, FALSE, 64);
  LLVMMetadataRef boolean_array = compiler_debug_type(&debug, TYPE_BOOL, 7, FALSE, 64);
  LLVMMetadataRef bounded = compiler_debug_type(&debug, TYPE_U32, 4, TRUE, 64);
  LLVMMetadataRef unsized = compiler_debug_type(&debug, TYPE_U32, ARRAY_UNSIZED, TRUE, 64);
  CHECK(pointer && double_pointer && void_pointer && fixed && boolean_array);
  CHECK(pointer != double_pointer && bounded == pointer && unsized == pointer);
  CHECK(LLVMDITypeGetSizeInBits(pointer) == 64 && LLVMDITypeGetSizeInBits(fixed) == 128);
  CHECK(LLVMDITypeGetSizeInBits(boolean_array) == 56);
  CHECK(LLVMDITypeGetSizeInBits(compiler_debug_type(&debug, TYPE_U32, ARRAY_RAW_POINTER, FALSE, 32)) == 32);
  CHECK(compiler_debug_type(&debug, TYPE_U32, shape_pointer(300), FALSE, 64));
  CHECK(!compiler_debug_type(&debug, TYPE_U64, INT64_MAX, FALSE, 64));
  CHECK(!compiler_debug_type(&debug, TYPE_STRUCT, ARRAY_RAW_POINTER, FALSE, 64));
  CHECK(!compiler_debug_type(&debug, TYPE_U32, ARRAY_UNSIZED, FALSE, 64));
  CHECK(!compiler_debug_type(&debug, TYPE_VOID, 4, FALSE, 64));
  LLVMTypeRef raw = LLVMPointerTypeInContext(context, 0);
  LLVMTypeRef array = LLVMArrayType2(integer, 4);
  LLVMTypeRef bools = LLVMArrayType2(LLVMIntTypeInContext(context, 1), 7);
  LLVMMetadataRef shapes[] = {pointer, double_pointer, void_pointer, fixed, boolean_array};
  LLVMTypeRef storage_types[] = {raw, raw, raw, array, bools};
  const char* shape_names[] = {"raw_pointer", "double_pointer", "void_pointer", "fixed_array", "boolean_array"};
  for (unsigned i = 0; i < 5; i++) {
    LLVMValueRef slot = LLVMBuildAlloca(builder, storage_types[i], "shape");
    LLVMBuildStore(builder, LLVMConstNull(storage_types[i]), slot);
    compiler_debug_typed_variable(&debug, builder, slot, shape_names[i], shapes[i], span, 0);
  }
  // Construct a mutually recursive graph, including a union array of
  // aggregates. Use native x64 layout values for the metadata fixture.
  struct SourceSpan decl = {20, 1, 1, "types.hult", NULL};
  LLVMMetadataRef node_fwd = compiler_debug_composite_forward(&debug, "debug_node", decl, FALSE, 192, 64);
  LLVMMetadataRef edge_fwd = compiler_debug_composite_forward(&debug, "debug_edge", decl, FALSE, 64, 64);
  LLVMMetadataRef union_fwd = compiler_debug_composite_forward(&debug, "debug_payload", decl, TRUE, 384, 64);
  LLVMMetadataRef node_fields[] = {
    compiler_debug_member(&debug, node_fwd, "tag", decl, compiler_debug_scalar(&debug, TYPE_U8), 8, 8, 0),
    compiler_debug_member(&debug, node_fwd, "next", decl, compiler_debug_shape(&debug, node_fwd, FALSE, ARRAY_RAW_POINTER, FALSE, 64), 64, 64, 64),
    compiler_debug_member(&debug, node_fwd, "edge", decl, compiler_debug_shape(&debug, edge_fwd, FALSE, ARRAY_SCALAR, FALSE, 64), 64, 64, 128)
  };
  LLVMMetadataRef edge_fields[] = {
    compiler_debug_member(&debug, edge_fwd, "owner", decl, compiler_debug_shape(&debug, node_fwd, FALSE, ARRAY_RAW_POINTER, FALSE, 64), 64, 64, 0)
  };
  LLVMMetadataRef union_fields[] = {
    compiler_debug_member(&debug, union_fwd, "first", decl, compiler_debug_scalar(&debug, TYPE_U8), 8, 8, 0),
    compiler_debug_member(&debug, union_fwd, "nodes", decl, compiler_debug_shape(&debug, node_fwd, FALSE, 2, FALSE, 64), 384, 64, 0)
  };
  LLVMMetadataRef node_ty = compiler_debug_composite(&debug, "debug_node", decl, FALSE, 192, 64, node_fields, 3);
  LLVMMetadataRef edge_ty = compiler_debug_composite(&debug, "debug_edge", decl, FALSE, 64, 64, edge_fields, 1);
  LLVMMetadataRef union_ty = compiler_debug_composite(&debug, "debug_payload", decl, TRUE, 384, 64, union_fields, 2);
  compiler_debug_resolve_composite(node_fwd, node_ty);
  compiler_debug_resolve_composite(edge_fwd, edge_ty);
  compiler_debug_resolve_composite(union_fwd, union_ty);
  CHECK(LLVMDITypeGetSizeInBits(node_ty) == 192 && LLVMDITypeGetSizeInBits(union_ty) == 384);
  LLVMTypeRef native_edge = LLVMStructTypeInContext(context, &raw, 1, 0);
  LLVMTypeRef native_fields[] = {LLVMIntTypeInContext(context, 8), raw, native_edge};
  LLVMTypeRef native_node = LLVMStructTypeInContext(context, native_fields, 3, 0);
  LLVMTypeRef native_union = LLVMArrayType2(native_node, 2);
  LLVMMetadataRef composite_types[] = {node_ty, union_ty,
    compiler_debug_shape(&debug, node_ty, FALSE, 2, FALSE, 64),
    compiler_debug_shape(&debug, node_ty, FALSE, shape_pointer(2), FALSE, 64)};
  LLVMTypeRef composite_storage[] = {native_node, native_union, LLVMArrayType2(native_node, 2), raw};
  const char* composite_names[] = {"node_value", "union_value", "node_array", "node_indirect"};
  for (unsigned i = 0; i < 4; i++) {
    LLVMValueRef slot = LLVMBuildAlloca(builder, composite_storage[i], "composite");
    LLVMBuildStore(builder, LLVMConstNull(composite_storage[i]), slot);
    compiler_debug_typed_variable(&debug, builder, slot, composite_names[i], composite_types[i], decl, 0);
  }
  LLVMMetadataRef negative_members[] = {
    compiler_debug_enumerator(&debug, "NEGATIVE", TYPE_I8, 255),
    compiler_debug_enumerator(&debug, "LOWEST", TYPE_I8, 128),
    compiler_debug_enumerator(&debug, "POSITIVE", TYPE_I8, 42),
    compiler_debug_enumerator(&debug, "ALIAS", TYPE_I8, 42)
  };
  LLVMMetadataRef wide_members[] = {
    compiler_debug_enumerator(&debug, "HIGHEST", TYPE_U64, UINT64_MAX),
    compiler_debug_enumerator(&debug, "HIGH_BIT", TYPE_U64, 1ULL << 63)
  };
  LLVMMetadataRef signed_enum = compiler_debug_enum(&debug, "debug_signed", decl, TYPE_I8, 8, negative_members, 4);
  LLVMMetadataRef wide_enum = compiler_debug_enum(&debug, "debug_unsigned", decl, TYPE_U64, 64, wide_members, 2);
  CHECK(LLVMDITypeGetSizeInBits(signed_enum) == 8 && LLVMDITypeGetSizeInBits(wide_enum) == 64);
  LLVMMetadataRef cycle = compiler_debug_composite_forward(&debug, "debug_callback_owner", decl, FALSE, 64, 64);
  LLVMMetadataRef cb_types[] = {compiler_debug_scalar(&debug, TYPE_U32),
    compiler_debug_shape(&debug, cycle, FALSE, ARRAY_RAW_POINTER, FALSE, 64),
    compiler_debug_scalar(&debug, TYPE_R32)};
  LLVMMetadataRef cb = compiler_debug_callback(&debug, "debug_handler", decl, cb_types, 3, 64, 64);
  LLVMMetadataRef next_cb_types[] = {NULL, cb};
  LLVMMetadataRef next_cb = compiler_debug_callback(&debug, "debug_consumer", decl, next_cb_types, 2, 64, 64);
  LLVMMetadataRef cycle_members[] = {compiler_debug_member(&debug, cycle, "handler_field", decl, cb, 64, 64, 0)};
  LLVMMetadataRef cycle_complete = compiler_debug_composite(&debug, "debug_callback_owner", decl, FALSE, 64, 64, cycle_members, 1);
  compiler_debug_resolve_composite(cycle, cycle_complete);
  LLVMMetadataRef cb_array = compiler_debug_shape_sized(&debug, cb, FALSE, 3, FALSE, 64, 64);
  CHECK(cb && next_cb && cb_array && LLVMDITypeGetSizeInBits(cb_array) == 192);
  LLVMMetadataRef nominal_types[] = {signed_enum, wide_enum, cb, next_cb, cb_array, cycle_complete};
  LLVMTypeRef nominal_storage[] = {LLVMIntTypeInContext(context, 8), LLVMIntTypeInContext(context, 64),
    raw, raw, LLVMArrayType2(raw, 3), LLVMStructTypeInContext(context, &raw, 1, 0)};
  const char* nominal_names[] = {"signed_value", "unsigned_value", "handler_value", "consumer_value", "handler_array", "owner_value"};
  for (unsigned i = 0; i < 6; i++) {
    LLVMValueRef slot = LLVMBuildAlloca(builder, nominal_storage[i], "nominal");
    LLVMBuildStore(builder, LLVMConstNull(nominal_storage[i]), slot);
    compiler_debug_typed_variable(&debug, builder, slot, nominal_names[i], nominal_types[i], decl, 0);
  }
  // Cover every supported enum storage width and signedness independently.
  const enum TypeKind enum_reps[] = {TYPE_I8, TYPE_U8, TYPE_I16, TYPE_U16,
    TYPE_I32, TYPE_U32, TYPE_I64, TYPE_U64};
  const char* enum_names[] = {"enum_i8", "enum_u8", "enum_i16", "enum_u16",
    "enum_i32", "enum_u32", "enum_i64", "enum_u64"};
  for (unsigned i = 0; i < 8; i++) {
    enum TypeKind rep = enum_reps[i];
    unsigned width = (unsigned)type_width(rep);
    u64 bits = type_is_signed(rep) ? 1ULL << (width - 1) :
      width == 64 ? UINT64_MAX : (1ULL << width) - 1;
    LLVMMetadataRef enumerator = compiler_debug_enumerator(&debug, "LIMIT", rep, bits);
    LLVMMetadataRef ty = compiler_debug_enum(&debug, enum_names[i], decl, rep, width,
      &enumerator, 1);
    CHECK(ty && LLVMDITypeGetSizeInBits(ty) == width);
    LLVMTypeRef storage = LLVMIntTypeInContext(context, width);
    LLVMValueRef slot = LLVMBuildAlloca(builder, storage, "enum_limit");
    LLVMBuildStore(builder, LLVMConstInt(storage, bits, 0), slot);
    compiler_debug_typed_variable(&debug, builder, slot, enum_names[i], ty, decl, 0);
  }
  // Exercise every numeric lane kind and legal lane count, plus all masks.
  const enum TypeKind lane_kinds[] = {TYPE_I8, TYPE_U8, TYPE_I16, TYPE_U16,
    TYPE_I32, TYPE_U32, TYPE_I64, TYPE_U64, TYPE_R32, TYPE_R64, TYPE_BOOL};
  for (unsigned i = 0; i < sizeof(lane_kinds)/sizeof(lane_kinds[0]); i++) {
    enum TypeKind lane = lane_kinds[i];
    unsigned width = lane == TYPE_BOOL ? 8 : lane == TYPE_R32 ? 32 : lane == TYPE_R64 ? 64 : (unsigned)type_width(lane);
    for (unsigned count = 2; count <= 64 && width * count <= 512; count *= 2) {
      enum TypeKind kind = type_vector(lane, count);
      LLVMMetadataRef ty = compiler_debug_vector(&debug, kind, width * count, width * count);
      CHECK(ty && LLVMDITypeGetSizeInBits(ty) == width * count);
      LLVMTypeRef element = lane == TYPE_R32 ? LLVMFloatTypeInContext(context) :
        lane == TYPE_R64 ? LLVMDoubleTypeInContext(context) : LLVMIntTypeInContext(context, width);
      LLVMTypeRef storage = LLVMVectorType(element, count);
      LLVMValueRef slot = LLVMBuildAlloca(builder, storage, "simd");
      LLVMBuildStore(builder, LLVMConstNull(storage), slot);
      char name[48]; snprintf(name, sizeof(name), "debug_%s_%u", lane == TYPE_BOOL ? "mask" : lane == TYPE_R32 ? "f32" : lane == TYPE_R64 ? "f64" : type_name(lane), count);
      compiler_debug_typed_variable(&debug, builder, slot, name, ty, decl, 0);
    }
  }
  CHECK(!compiler_debug_vector(&debug, TYPE_U32, 32, 32));
  LLVMMetadataRef vec3 = compiler_debug_vector(&debug, type_vector(TYPE_U32, 3), 128, 128);
  CHECK(vec3 && LLVMDITypeGetSizeInBits(vec3) == 128);
  CHECK(!compiler_debug_vector(&debug, type_vector(TYPE_U32, 3), 64, 128));
  CHECK(!compiler_debug_vector(&debug, type_mask(8), 8, 8));
  LLVMMetadataRef vec = compiler_debug_vector(&debug, type_vector(TYPE_R32, 4), 128, 128);
  LLVMMetadataRef vec_array = compiler_debug_shape_sized(&debug, vec, FALSE, 3, FALSE, 64, 128);
  CHECK(vec_array && LLVMDITypeGetSizeInBits(vec_array) == 384);
  LLVMTypeRef vec_storage = LLVMVectorType(LLVMFloatTypeInContext(context), 4);
  LLVMTypeRef vec_array_storage = LLVMArrayType2(vec_storage, 3);
  LLVMValueRef vec_slot = LLVMBuildAlloca(builder, vec_array_storage, "vec_array");
  LLVMBuildStore(builder, LLVMConstNull(vec_array_storage), vec_slot);
  compiler_debug_typed_variable(&debug, builder, vec_slot, "vector_array", vec_array, decl, 0);
  debug.scope = old_scope;
  compiler_debug_location(&debug, builder, (struct SourceSpan){18, 3, 1, "helper.hult", NULL});
  LLVMBuildRet(builder, LLVMBuildLoad2(builder, integer, parameter, "result"));
  compiler_debug_finish(&debug, builder);
  char* error = NULL;
  if (LLVMVerifyModule(module, LLVMReturnStatusAction, &error)) {
    fprintf(stderr, "%s\n", error); LLVMDisposeMessage(error); return 1;
  }
  LLVMDisposeMessage(error);
  char* ir = LLVMPrintModuleToString(module);
  CHECK(strstr(ir, "DILexicalBlock") && strstr(ir, "arg: 1") && strstr(ir, "DILocalVariable"));
  CHECK(strstr(ir, "DW_ATE_boolean") && strstr(ir, "DW_ATE_float") && strstr(ir, "DW_ATE_unsigned_char"));
  for (unsigned i = 0; i < sizeof(kinds)/sizeof(kinds[0]); i++) {
    char expected[80]; snprintf(expected, sizeof(expected), "!DIBasicType(name: \"%s\"", names[i]);
    CHECK(strstr(ir, expected));
  }
  CHECK(strstr(ir, "DW_TAG_pointer_type") && strstr(ir, "DW_TAG_array_type"));
  CHECK(strstr(ir, "!DISubrange(count: 4") && strstr(ir, "!DISubrange(count: 7"));
  for (unsigned i = 0; i < 5; i++) CHECK(strstr(ir, shape_names[i]));
  CHECK(strstr(ir, "DW_TAG_structure_type") && strstr(ir, "DW_TAG_union_type"));
  CHECK(strstr(ir, "name: \"debug_node\"") && strstr(ir, "name: \"debug_edge\""));
  CHECK(strstr(ir, "offset: 128") && strstr(ir, "size: 384"));
  CHECK(!strstr(ir, "<temporary!") && !strstr(ir, "DIFlagFwdDecl"));
  for (unsigned i = 0; i < 4; i++) CHECK(strstr(ir, composite_names[i]));
  CHECK(strstr(ir, "DW_TAG_enumeration_type") && strstr(ir, "DW_TAG_typedef"));
  CHECK(strstr(ir, "name: \"NEGATIVE\", value: -1") && strstr(ir, "name: \"LOWEST\", value: -128"));
  CHECK(strstr(ir, "name: \"HIGHEST\", value: 18446744073709551615, isUnsigned: true"));
  CHECK(strstr(ir, "name: \"HIGH_BIT\", value: 9223372036854775808, isUnsigned: true"));
  CHECK(strstr(ir, "name: \"debug_handler\"") && strstr(ir, "name: \"debug_consumer\""));
  for (unsigned i = 0; i < 6; i++) CHECK(strstr(ir, nominal_names[i]));
  CHECK(strstr(ir, "DIFlagVector") && strstr(ir, "debug_mask_64") && strstr(ir, "debug_f32_16"));
  CHECK(strstr(ir, "vector_array"));
  CHECK(strstr(ir, "DIGlobalVariableExpression") && strstr(ir, "thread_local global"));
  CHECK(strstr(ir, "name: \"engine_count\"") && strstr(ir, "name: \"worker_index\""));
  const char* first_persistent = strstr(ir, "name: \"frame_count\"");
  CHECK(first_persistent && strstr(first_persistent + 1, "name: \"frame_count\""));
  CHECK(strstr(ir, "linkageName: \".ultima.storage.2\"") && strstr(ir, "linkageName: \".ultima.storage.3\""));
  CHECK(strstr(ir, "align: 256"));
  CHECK(strstr(ir, "DW_TAG_const_type") && strstr(ir, "DW_OP_consts, 18446744073709551488, DW_OP_stack_value"));
  CHECK(strstr(ir, "DEBUG_LIMIT") && strstr(ir, "DEBUG_FLOAT"));
  CHECK(strstr(ir, "debug_local_const") && strstr(ir, "#dbg_value(i32 -42"));
  CHECK(strstr(ir, "debug_local_const_float") && strstr(ir, "debug_local_const_bool"));
  CHECK(!strstr(ir, "@DEBUG_LIMIT") && !strstr(ir, "@DEBUG_NEGATIVE") && !strstr(ir, "@DEBUG_FLOAT"));

  LLVMDisposeMessage(ir);
  LLVMDisposeBuilder(builder); LLVMDisposeModule(module); LLVMContextDispose(context);
  return 0;
}
