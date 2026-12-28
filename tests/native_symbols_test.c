#include "compiler_native_internal.h"
#include <llvm-c/Analysis.h>

#define CHECK(test) do { if (!(test)) { fprintf(stderr, "native symbol check failed at line %d\n", __LINE__); return 1; } } while (0)

static int bindings(void) {
  struct CompilerArena arena = {0};
  struct Codegen cg = {.scratch = &arena};
  char names[400][24];
  for (unsigned i = 0; i < 7; i++) {
    snprintf(names[i], sizeof(names[i]), "local_%u", i);
    locals_put(&cg, names[i], NULL, TYPE_I32);
  }
  CHECK(!cg.local_slots && !locals_find(&cg, "absent"));
  struct Local* first = locals_find(&cg, names[0]);
  first->array_length = 17;
  cg.scope_start = 7;
  locals_put(&cg, names[0], NULL, TYPE_U64);
  CHECK(cg.local_slots && locals_find(&cg, names[0])->type == TYPE_U64);
  struct Local* shadow = locals_find(&cg, names[0]);
  for (unsigned i = 7; i < 400; i++) {
    snprintf(names[i], sizeof(names[i]), "local_%u", i);
    locals_put(&cg, names[i], NULL, TYPE_U32);
  }
  CHECK(cg.local_chunk_capacity > 4 && cg.local_slots_capacity >= 802);
  CHECK(locals_at(&cg, 0) == first && first->array_length == 17);
  CHECK(locals_find(&cg, names[0]) == shadow);
  for (unsigned i = 7; i < 400; i++)
    CHECK(locals_find(&cg, names[i]) == locals_at(&cg, (int)i + 1));
  // A defer sees only the bindings that were live at its declaration.
  cg.cleanup_visible_plus_one = 8;
  CHECK(locals_find(&cg, names[0]) == first && !locals_find(&cg, names[7]));
  cg.cleanup_visible_plus_one = 9;
  CHECK(locals_find(&cg, names[0]) == shadow && !locals_find(&cg, names[7]));
  cg.cleanup_visible_plus_one = 0;
  locals_restore(&cg, 8);
  CHECK(locals_find(&cg, names[0]) == shadow);
  for (unsigned i = 7; i < 400; i++) CHECK(!locals_find(&cg, names[i]));
  locals_restore(&cg, 7);
  CHECK(locals_find(&cg, names[0]) == first && first->type == TYPE_I32);
  for (unsigned i = 0; i < 7; i++) CHECK(locals_find(&cg, names[i]) == locals_at(&cg, (int)i));
  // Reuse the previously allocated chunks and index after popping bindings.
  for (unsigned i = 7; i < 400; i++) locals_put(&cg, names[i], NULL, TYPE_U8);
  for (unsigned i = 0; i < 400; i++) CHECK(locals_find(&cg, names[i]) == locals_at(&cg, (int)i));
  locals_restore(&cg, 0);
  for (unsigned i = 0; i < 400; i++) CHECK(!locals_find(&cg, names[i]));
  compiler_arena_dispose(&arena);
  return 0;
}

static int functions(void) {
  struct CompilerArena arena = {0};
  struct Codegen cg = {.scratch = &arena};
  struct Function records[128] = {0};
  char names[128][24];
  cg.functions = records;
  cg.function_slots_capacity = backend_index_capacity(128);
  cg.function_slots = compiler_storage_alloc(&arena, cg.function_slots_capacity, sizeof(*cg.function_slots), TRUE);
  CHECK(!functions_find(&cg, "missing"));
  for (unsigned i = 0; i < 128; i++) {
    snprintf(names[i], sizeof(names[i]), "function_%u", i);
    records[i].name = names[i];
    cg.function_count++;
    backend_index_append(cg.function_slots, cg.function_slots_capacity, records, sizeof(*records), offsetof(struct Function, name), cg.function_count);
    for (unsigned j = 0; j <= i; j++) CHECK(functions_find(&cg, names[j]) == &records[j]);
    CHECK(!functions_find(&cg, "missing"));
  }
  compiler_arena_dispose(&arena);
  return 0;
}

static int stack(void) {
  struct Codegen cg = {0};
  cg.context = LLVMContextCreate();
  cg.mod = LLVMModuleCreateWithNameInContext("native_symbols_test", cg.context);
  cg.builder = LLVMCreateBuilderInContext(cg.context);
  cg.target_data = LLVMCreateTargetData("e-p:64:64-i64:64-n8:16:32:64-S128");
  LLVMTypeRef fn_type = LLVMFunctionType(LLVMVoidTypeInContext(cg.context), NULL, 0, 0);
  LLVMValueRef fn = LLVMAddFunction(cg.mod, "test_stack", fn_type);
  LLVMBasicBlockRef entry = LLVMAppendBasicBlockInContext(cg.context, fn, "entry");
  LLVMBasicBlockRef body = LLVMAppendBasicBlockInContext(cg.context, fn, "body");
  LLVMPositionBuilderAtEnd(cg.builder, entry);
  LLVMTypeRef type = LLVMIntTypeInContext(cg.context, 32);
  LLVMValueRef first = codegen_alloca(&cg, type, "first");
  LLVMValueRef branch = LLVMBuildBr(cg.builder, body);
  LLVMPositionBuilderAtEnd(cg.builder, body);
  LLVMValueRef aligned = codegen_local_alloca(&cg, type, "aligned", 32);
  LLVMValueRef natural = codegen_local_alloca(&cg, type, "natural", 1);
  CHECK(LLVMGetInsertBlock(cg.builder) == body);
  CHECK(LLVMGetInstructionParent(first) == entry && LLVMGetInstructionParent(aligned) == entry && LLVMGetInstructionParent(natural) == entry);
  CHECK(LLVMGetFirstInstruction(entry) == natural && LLVMGetNextInstruction(natural) == aligned);
  CHECK(LLVMGetNextInstruction(aligned) == first && LLVMGetNextInstruction(first) == branch);
  CHECK(LLVMGetAlignment(aligned) == 32 && LLVMGetAlignment(natural) == LLVMABIAlignmentOfType(cg.target_data, type));
  LLVMBuildRetVoid(cg.builder);
  CHECK(!LLVMVerifyModule(cg.mod, LLVMReturnStatusAction, NULL));
  LLVMDisposeBuilder(cg.builder);
  LLVMDisposeModule(cg.mod);
  LLVMDisposeTargetData(cg.target_data);
  LLVMContextDispose(cg.context);
  return 0;
}

static int types(void) {
  struct Codegen cg = {0};
  cg.context = LLVMContextCreate();
  cg.i1 = LLVMInt1TypeInContext(cg.context);
  cg.i32 = LLVMInt32TypeInContext(cg.context);
  cg.i64 = LLVMInt64TypeInContext(cg.context);
  const enum TypeKind integers[] = {
    TYPE_I8, TYPE_I16, TYPE_I32, TYPE_I64,
    TYPE_U8, TYPE_U16, TYPE_U32, TYPE_U64
  };
  for (unsigned i = 0; i < sizeof(integers) / sizeof(*integers); i++) {
    enum TypeKind t = integers[i];
    LLVMTypeRef expected = LLVMIntTypeInContext(cg.context, (unsigned)type_width(t));
    CHECK(codegen_type(&cg, t) == expected);
    CHECK(codegen_type(&cg, type_enum(2, t)) == expected);
    CHECK(codegen_type(&cg, type_distinct(0, t)) == expected);
    CHECK(codegen_type(&cg, type_vector(t, 4)) == LLVMVectorType(expected, 4));
  }
  CHECK(codegen_type(&cg, TYPE_I32) == cg.i32);
  CHECK(codegen_type(&cg, TYPE_I64) == cg.i64);
  CHECK(codegen_type(&cg, TYPE_BOOL) == cg.i1);
  CHECK(codegen_type(&cg, TYPE_R32) == LLVMFloatTypeInContext(cg.context));
  CHECK(codegen_type(&cg, TYPE_R64) == LLVMDoubleTypeInContext(cg.context));
  CHECK(codegen_type(&cg, TYPE_CHAR) == LLVMInt8TypeInContext(cg.context));
  CHECK(codegen_type(&cg, TYPE_STR) == LLVMPointerTypeInContext(cg.context, 0));
  CHECK(codegen_type(&cg, type_callback(0)) == LLVMPointerTypeInContext(cg.context, 0));
  CHECK(codegen_type(&cg, TYPE_VOID) == LLVMVoidTypeInContext(cg.context));
  CHECK(codegen_type(&cg, type_mask(8)) == LLVMVectorType(LLVMInt8TypeInContext(cg.context), 8));
  // Every supported floating/integer SIMD width and mask storage width.
  const enum TypeKind elements[] = {
    TYPE_I8, TYPE_I16, TYPE_I32, TYPE_I64, TYPE_U8, TYPE_U16,
    TYPE_U32, TYPE_U64, TYPE_R32, TYPE_R64
  };
  for (unsigned lanes = 2; lanes <= 64; lanes++) {
    if (!type_valid_vector_lanes(lanes)) continue;
    CHECK(codegen_type(&cg, type_mask(lanes)) == LLVMVectorType(LLVMInt8TypeInContext(cg.context), lanes));
    for (unsigned i = 0; i < sizeof(elements) / sizeof(*elements); i++) {
      enum TypeKind element = elements[i];
      unsigned bits = element == TYPE_R32 ? 32 : element == TYPE_R64 ? 64 : (unsigned)type_width(element);
      if (bits * lanes > 512) continue;
      LLVMTypeRef scalar = element == TYPE_R32 ? LLVMFloatTypeInContext(cg.context) :
        element == TYPE_R64 ? LLVMDoubleTypeInContext(cg.context) : LLVMIntTypeInContext(cg.context, bits);
      CHECK(codegen_type(&cg, type_vector(element, lanes)) == LLVMVectorType(scalar, lanes));
    }
  }
  // Layout state is copied by value for module generation. Separate requests
  // must never reuse handles owned by a different LLVM context.
  struct Codegen copy = cg;
  CHECK(codegen_type(&copy, TYPE_U32) == cg.i32);
  CHECK(codegen_type(&copy, type_distinct(0, TYPE_I64)) == cg.i64);
  struct Codegen other = {0};
  other.context = LLVMContextCreate();
  other.i1 = LLVMInt1TypeInContext(other.context);
  other.i32 = LLVMInt32TypeInContext(other.context);
  other.i64 = LLVMInt64TypeInContext(other.context);
  CHECK(codegen_type(&other, TYPE_U32) == other.i32 && other.i32 != cg.i32);
  CHECK(codegen_type(&other, type_enum(2, TYPE_U64)) == other.i64 && other.i64 != cg.i64);
  CHECK(LLVMGetTypeContext(codegen_type(&other, type_vector(TYPE_I32, 4))) == other.context);
  CHECK(LLVMGetTypeContext(codegen_type(&cg, type_vector(TYPE_I32, 4))) == cg.context);
  LLVMContextDispose(other.context);
  LLVMContextDispose(cg.context);
  return 0;
}

int main(int argc, char** argv) {
  CHECK(argc == 2);
  if (!strcmp(argv[1], "bindings")) return bindings();
  if (!strcmp(argv[1], "functions")) return functions();
  if (!strcmp(argv[1], "stack")) return stack();
  if (!strcmp(argv[1], "types")) return types();
  return 1;
}
