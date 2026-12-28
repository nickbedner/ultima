#include "compiler_native_internal.h"

// Enum IDs include their representation in the low five bits. Index by
// declaration ordinal, including the parser's two built-in enums. Create
// potentially large enumerator lists only when a type is actually referenced.
internal LLVMMetadataRef codegen_debug_enum(struct Codegen* cg, enum TypeKind type) {
  size_t ordinal = (size_t)(type - TYPE_ENUM_BASE) / 32;
  if (ordinal >= cg->debug_enum_count) return NULL;
  struct CodegenDebugEnum* item = &cg->debug_enums[ordinal];
  struct EnumDef* def = item->definition;
  if (!def || def->type != type) return NULL;
  if (item->type) return item->type;
  enum TypeKind underlying = type_representation(type);
  LLVMMetadataRef local_buffer[64];
  struct CompilerArenaMark mark = compiler_arena_mark(cg->scratch);
  LLVMMetadataRef* members = def->member_count <= 64 ? local_buffer :
    compiler_storage_alloc(cg->scratch, (size_t)def->member_count, sizeof(*members), FALSE);
  for (int i = 0; i < def->member_count; i++)
    members[i] = compiler_debug_enumerator(&cg->debug, def->members[i].name,
      underlying, def->members[i].bits);
  unsigned align = LLVMABIAlignmentOfType(cg->target_data, codegen_type(cg, underlying));
  item->type = compiler_debug_enum(&cg->debug, def->name, def->span, underlying,
    align * 8, members, (unsigned)def->member_count);
  compiler_arena_rewind(cg->scratch, mark);
  return item->type;
}

// Debug types describe the source-level aggregate, not the synthetic LLVM
// carrier used for unions. Only emit members whose source type is supported.
LLVMMetadataRef codegen_debug_type(struct Codegen* cg, enum TypeKind type,
    const char* name, b8 tagged, i64 shape, b8 borrowed) {
  unsigned pointer_bits = LLVMPointerSize(cg->target_data) * 8;
  if (type_is_enum(type))
    return compiler_debug_shape(&cg->debug, codegen_debug_enum(cg, type), FALSE,
      shape, borrowed, pointer_bits);
  if (type_is_callback(type)) {
    size_t ordinal = (size_t)(type - TYPE_CALLBACK_BASE);
    LLVMMetadataRef base = ordinal < cg->debug_callback_count ? cg->debug_callbacks[ordinal] : NULL;
    return compiler_debug_shape_sized(&cg->debug, base, FALSE, shape, borrowed,
      pointer_bits, pointer_bits);
  }
  if (type_is_vector(type)) {
    LLVMTypeRef storage = codegen_type(cg, type);
    u64 bytes = LLVMABISizeOfType(cg->target_data, storage);
    unsigned align = LLVMABIAlignmentOfType(cg->target_data, storage);
    if (bytes > UINT64_MAX / 8 || align > UINT32_MAX / 8) return NULL;
    LLVMMetadataRef base = compiler_debug_vector(&cg->debug, type, bytes * 8, align * 8);
    return compiler_debug_shape_sized(&cg->debug, base, FALSE, shape, borrowed,
      pointer_bits, bytes * 8);
  }
  if (type != TYPE_STRUCT)
    return compiler_debug_type(&cg->debug, type_representation(type), shape, borrowed, pointer_bits);
  struct CodegenStruct* def = structs_resolve(cg, name, tagged);
  LLVMMetadataRef base = def ? (def->debug_forward ? def->debug_forward : def->debug_type) : NULL;
  return compiler_debug_shape(&cg->debug, base, FALSE, shape, borrowed, pointer_bits);
}
internal void codegen_debug_nominals(struct Codegen* cg, struct AstProgram* program) {
  for (struct EnumDef* def = program->enums; def; def = def->next) cg->debug_enum_count++;
  if (cg->debug_enum_count) {
    cg->debug_enums = compiler_storage_alloc(cg->scratch, cg->debug_enum_count, sizeof(*cg->debug_enums), TRUE);
    for (struct EnumDef* def = program->enums; def; def = def->next) {
      size_t ordinal = (size_t)(def->type - TYPE_ENUM_BASE) / 32;
      if (ordinal < cg->debug_enum_count) cg->debug_enums[ordinal].definition = def;
    }
  }
  for (struct CallbackType* cb = program->callbacks; cb; cb = cb->next) cg->debug_callback_count++;
  if (!cg->debug_callback_count) return;
  cg->debug_callbacks = compiler_storage_alloc(cg->scratch, cg->debug_callback_count,
    sizeof(*cg->debug_callbacks), TRUE);
  struct CompilerArenaMark outer = compiler_arena_mark(cg->scratch);
  struct CallbackType** ordered = compiler_storage_alloc(cg->scratch, cg->debug_callback_count,
    sizeof(*ordered), TRUE);
  for (struct CallbackType* cb = program->callbacks; cb; cb = cb->next) {
    size_t ordinal = (size_t)(cb->type - TYPE_CALLBACK_BASE);
    if (ordinal < cg->debug_callback_count) ordered[ordinal] = cb;
  }
  LLVMTypeRef pointer = LLVMPointerTypeInContext(cg->context, 0);
  unsigned pointer_bits = LLVMPointerSize(cg->target_data) * 8;
  unsigned align_bits = LLVMABIAlignmentOfType(cg->target_data, pointer) * 8;
  // Callback signatures can reference only previously declared callbacks.
  // Struct forward debug references already exist, including structures
  // that themselves contain a callback of this type.
  for (size_t i = 0; i < cg->debug_callback_count; i++) {
    struct CallbackType* cb = ordered[i];
    if (!cb) continue;
    struct Ast* sig = cb->signature;
    unsigned count = (unsigned)sig->function.parameter_count + 1;
    LLVMMetadataRef local_buffer[33];
    struct CompilerArenaMark mark = compiler_arena_mark(cg->scratch);
    LLVMMetadataRef* types = count <= 33 ? local_buffer :
      compiler_storage_alloc(cg->scratch, count, sizeof(*types), FALSE);
    types[0] = codegen_debug_type(cg, sig->function.return_type, sig->function.return_struct_name,
      sig->function.return_struct_tagged, sig->function.return_shape, FALSE);
    b8 complete = types[0] || (sig->function.return_type == TYPE_VOID && !sig->function.return_shape);
    for (unsigned j = 1; j < count && complete; j++) {
      struct Parameter* param = &sig->function.parameters[j - 1];
      types[j] = codegen_debug_type(cg, param->type, param->struct_name,
        param->struct_tagged, param->array_length, TRUE);
      if (!types[j]) complete = FALSE;
    }
    if (complete)
      cg->debug_callbacks[i] = compiler_debug_callback(&cg->debug, cb->name, sig->span,
        types, count, pointer_bits, align_bits);
    compiler_arena_rewind(cg->scratch, mark);
  }
  compiler_arena_rewind(cg->scratch, outer);
}
void codegen_debug_composites(struct Codegen* cg, struct AstProgram* program) {
  // All native layouts have been defined before the debug builder starts.
  // Establish a reference for every tag before walking fields, without
  // recursing through the type graph (which may contain pointer cycles).
  for (int i = 0; i < cg->struct_count; i++) {
    struct CodegenStruct* item = &cg->structs[i];
    struct StructDef* def = item->definition;
    u64 bytes = LLVMABISizeOfType(cg->target_data, item->llvm_type);
    unsigned align = LLVMABIAlignmentOfType(cg->target_data, item->llvm_type);
    if (bytes > UINT64_MAX / 8 || align > UINT32_MAX / 8) continue;
    item->debug_forward = compiler_debug_composite_forward(&cg->debug, def->name,
      def->span, def->is_union, bytes * 8, align * 8);
  }
  codegen_debug_nominals(cg, program);
  for (int i = 0; i < cg->struct_count; i++) {
    struct CodegenStruct* item = &cg->structs[i];
    struct StructDef* def = item->definition;
    if (!item->debug_forward) continue;
    LLVMMetadataRef local_buffer[64];
    struct CompilerArenaMark mark = compiler_arena_mark(cg->scratch);
    LLVMMetadataRef* members = def->field_count <= 64 ? local_buffer :
      compiler_storage_alloc(cg->scratch, (size_t)def->field_count, sizeof(*members), FALSE);
    unsigned count = 0;
    for (int j = 0; j < def->field_count; j++) {
      struct StructField* field = &def->fields[j];
      i64 shape = field->array_length ? field->array_length : shape_pointer(field->is_pointer);
      LLVMMetadataRef type = codegen_debug_type(cg, field->type, field->struct_name,
        field->struct_tagged, shape, FALSE);
      if (!type) continue;
      LLVMTypeRef storage = (field->is_pointer || shape_is_pointer_array(field->array_length)) ? LLVMPointerTypeInContext(cg->context, 0) :
        codegen_declared_type(cg, field->type, field->struct_name, field->struct_tagged);
      if (field->array_length > 0) storage = codegen_shaped_array(storage, field->array_length);
      u64 bytes = LLVMABISizeOfType(cg->target_data, storage);
      unsigned align = LLVMABIAlignmentOfType(cg->target_data, storage);
      if (field->explicit_alignment > align) align = field->explicit_alignment;
      u64 offset = def->is_union ? 0 : LLVMOffsetOfElement(cg->target_data, item->llvm_type,
        codegen_field_index(def, (unsigned)j));
      if (bytes > UINT64_MAX / 8 || offset > UINT64_MAX / 8 || align > UINT32_MAX / 8) continue;
      members[count++] = compiler_debug_member(&cg->debug, item->debug_forward, field->name,
        field->span, type, bytes * 8, align * 8, offset * 8);
    }
    item->debug_type = compiler_debug_composite(&cg->debug, def->name, def->span, def->is_union,
      LLVMABISizeOfType(cg->target_data, item->llvm_type) * 8,
      LLVMABIAlignmentOfType(cg->target_data, item->llvm_type) * 8, members, count);
    compiler_arena_rewind(cg->scratch, mark);
  }
  // Resolve only after all member arrays have been consumed by LLVM. No
  // caller retains a temporary type or an untracked reference to a member.
  for (int i = 0; i < cg->struct_count; i++) {
    struct CodegenStruct* item = &cg->structs[i];
    if (!item->debug_forward) continue;
    compiler_debug_resolve_composite(item->debug_forward, item->debug_type);
    item->debug_forward = NULL;
  }
}
