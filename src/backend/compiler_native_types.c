#include "compiler_native_internal.h"

LLVMTypeRef codegen_type(struct Codegen* cg, enum TypeKind type) {
  if (type_is_vector(type)) {
    enum TypeKind element = type_vector_element(type);
    // Masks use byte lanes in storage, not LLVM's one-bit predicate lanes.
    if (element == TYPE_BOOL) element = TYPE_U8;
    return LLVMVectorType(codegen_type(cg, element), type_vector_lanes(type));
  }
  if (type >= TYPE_DISTINCT_BASE) {
    if (type_is_callback(type)) return LLVMPointerTypeInContext(cg->context, 0);
    type = type_representation(type);
  }
  switch (type) {
    case TYPE_I8: case TYPE_U8: case TYPE_CHAR:
      return LLVMInt8TypeInContext(cg->context);
    case TYPE_I16: case TYPE_U16:
      return LLVMInt16TypeInContext(cg->context);
    case TYPE_I32: case TYPE_U32:
      return cg->i32;
    case TYPE_I64: case TYPE_U64:
      return cg->i64;
    case TYPE_R32:
      return LLVMFloatTypeInContext(cg->context);
    case TYPE_R64:
      return LLVMDoubleTypeInContext(cg->context);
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

struct CodegenStruct* structs_find(struct Codegen* cg, const char* name) {
  int index = backend_find(cg->struct_tags, cg->struct_slots_capacity, cg->structs, sizeof(cg->structs[0]),
    offsetof(struct CodegenStruct, name), cg->struct_count, name);
  return index < 0 ? NULL : &cg->structs[index];
}

struct CodegenStruct* structs_resolve(struct Codegen* cg,
    const char* name, b8 tagged) {
  if (tagged) return structs_find(cg, name);
  int index = backend_find(cg->struct_aliases, cg->struct_slots_capacity, cg->structs, sizeof(cg->structs[0]),
    offsetof(struct CodegenStruct, alias), cg->struct_count, name);
  return index < 0 ? NULL : &cg->structs[index];
}

LLVMTypeRef codegen_declared_type(struct Codegen* cg,
    enum TypeKind type, const char* struct_name, b8 tagged) {
  if (type != TYPE_STRUCT) return codegen_type(cg, type);
  struct CodegenStruct* def = structs_resolve(cg, struct_name, tagged);
  if (!def) { fprintf(stderr, "unknown struct type: %s\n", struct_name); exit(1); }
  return def->llvm_type;
}

LLVMTypeRef codegen_shaped_array(LLVMTypeRef element, i64 shape) {
  if (shape_is_multi_array(shape)) element = codegen_shaped_array(element, shape_deref(shape));
  return LLVMArrayType2(element, (u64)shape_array_count(shape));
}

LLVMTypeRef codegen_pointer_element(struct Codegen* cg, enum TypeKind type,
    const char* name, i64 shape) {
  if (shape_is_array_pointer(shape))
    return codegen_shaped_array(codegen_declared_type(cg, type, name, TRUE), shape_deref(shape));
  return shape < ARRAY_RAW_POINTER ? LLVMPointerTypeInContext(cg->context, 0)
    : codegen_declared_type(cg, type, name, TRUE);
}

// A zero-element array retains its element ABI alignment without consuming
// storage. Verify the carrier on the actual target rather than assuming that
// all targets support the same vector alignment.
internal LLVMTypeRef codegen_alignment_anchor(struct Codegen* cg, unsigned requested, unsigned natural) {
  LLVMTypeRef byte = codegen_type(cg, TYPE_U8);
  if (natural >= requested) return LLVMArrayType2(byte, 0);
  LLVMTypeRef carrier = LLVMVectorType(byte, requested);
  if (LLVMABIAlignmentOfType(cg->target_data, carrier) != requested) {
    fprintf(stderr, "target ABI cannot represent requested aggregate alignment %u\n", requested);
    exit(1);
  }
  return LLVMArrayType2(carrier, 0);
}

internal void define_struct_layout(struct Codegen* cg, struct CodegenStruct* item) {
  if (item->layout_ready) return;
  struct StructDef* def = item->definition;
  LLVMTypeRef small_fields[64];
  struct CompilerArenaMark mark = compiler_arena_mark(cg->scratch);
  LLVMTypeRef* fields = def->field_count <= 64 ? small_fields :
    compiler_storage_alloc(cg->scratch, (size_t)def->field_count, sizeof(*fields), FALSE);
  for (int i = 0; i < def->field_count; i++) {
    struct StructField* field = &def->fields[i];
    if (!field->is_pointer && !shape_is_pointer_array(field->array_length) && field->type == TYPE_STRUCT)
      define_struct_layout(cg, structs_resolve(cg, field->struct_name, field->struct_tagged));
    fields[i] = (field->is_pointer || shape_is_pointer_array(field->array_length)) ? LLVMPointerTypeInContext(cg->context, 0) :
      codegen_declared_type(cg, field->type, field->struct_name, field->struct_tagged);
    if (field->array_length > 0) fields[i] = codegen_shaped_array(fields[i], field->array_length);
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
    unsigned count = (unsigned)def->field_count;
    unsigned extra = def->explicit_alignment ? 1 : 0;
    for (unsigned i = 0; i < count; i++) if (def->fields[i].explicit_alignment) extra++;
    if (!extra) LLVMStructSetBody(item->llvm_type, fields, count, false);
    else {
      if (count > UINT_MAX - extra) { fprintf(stderr, "aligned struct field count overflow\n"); exit(1); }
      LLVMTypeRef* body = compiler_storage_alloc(cg->scratch, count + extra, sizeof(*body), FALSE);
      unsigned n = 0, max_align = 1;
      for (unsigned i = 0; i < count; i++) {
        unsigned natural = LLVMABIAlignmentOfType(cg->target_data, fields[i]);
        unsigned requested = def->fields[i].explicit_alignment;
        if (requested) body[n++] = codegen_alignment_anchor(cg, requested, natural);
        body[n++] = fields[i];
        if (natural > max_align) max_align = natural;
        if (requested > max_align) max_align = requested;
      }
      if (def->explicit_alignment)
        body[n++] = codegen_alignment_anchor(cg, def->explicit_alignment, max_align);
      LLVMStructSetBody(item->llvm_type, body, n, false);
    }
  }
  item->layout_ready = TRUE;
  compiler_arena_rewind(cg->scratch, mark);
}

void declare_structs(struct Codegen* cg, struct StructDef* first) {
  // Register all named LLVM structs before resolving nested, forward fields.
  size_t count = 0;
  for (struct StructDef* def = first; def; def = def->next) {
    if (count == INT_MAX) { fprintf(stderr, "structure record count exceeds addressable index range\n"); exit(1); }
    count++;
  }
  if (!count) return;
  cg->structs = compiler_storage_alloc(cg->scratch, count, sizeof(*cg->structs), TRUE);
  cg->struct_slots_capacity = backend_index_capacity(count);
  if (cg->struct_slots_capacity) {
    cg->struct_tags = compiler_storage_alloc(cg->scratch, cg->struct_slots_capacity, sizeof(*cg->struct_tags), TRUE);
    cg->struct_aliases = compiler_storage_alloc(cg->scratch, cg->struct_slots_capacity, sizeof(*cg->struct_aliases), TRUE);
  }
  for (struct StructDef* def = first; def; def = def->next) {
    struct CodegenStruct* item = &cg->structs[cg->struct_count++];
    item->name = def->name;
    item->alias = def->alias;
    item->definition = def;
    item->llvm_type = LLVMStructCreateNamed(cg->context, def->name);
    backend_index_append(cg->struct_tags, cg->struct_slots_capacity, cg->structs, sizeof(cg->structs[0]),
      offsetof(struct CodegenStruct, name), cg->struct_count);
    backend_index_append(cg->struct_aliases, cg->struct_slots_capacity, cg->structs, sizeof(cg->structs[0]),
      offsetof(struct CodegenStruct, alias), cg->struct_count);
  }
  for (int j = 0; j < cg->struct_count; j++)
    define_struct_layout(cg, &cg->structs[j]);
}

u64 native_layout_amount(struct Codegen* cg, struct Ast* expr) {
  LLVMTypeRef queried = (shape_is_pointer(expr->type_expr.shape) || shape_is_pointer_array(expr->type_expr.shape))
    ? LLVMPointerTypeInContext(cg->context, 0)
    : codegen_declared_type(cg, expr->type_expr.type, expr->type_expr.struct_name,
                            expr->type_expr.tagged);
  if (expr->kind == AST_OFFSET) {
    struct StructDef* def = structs_resolve(cg, expr->type_expr.struct_name, expr->type_expr.tagged)->definition;
    if (def->is_union) return 0;
    return LLVMOffsetOfElement(cg->target_data, queried, codegen_field_index(def, expr->type_expr.offset_index));
  }
  if (expr->type_expr.shape > 0)
    queried = codegen_shaped_array(queried, expr->type_expr.shape);
  return expr->kind == AST_SIZE
    ? LLVMABISizeOfType(cg->target_data, queried)
    : LLVMABIAlignmentOfType(cg->target_data, queried);
}
