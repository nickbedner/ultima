#include "compiler_native_internal.h"
#include "compiler_member_index.h"

internal LLVMValueRef codegen_index_address(struct Codegen* cg,
    struct Ast* base_expr, struct Ast* offset);
struct PlaceType codegen_pointer_type(struct Codegen* cg, struct Ast* expr) {
  if (expr->kind == AST_CAST) {
    const char* name = expr->type_expr.type == TYPE_STRUCT
      ? structs_resolve(cg, expr->type_expr.struct_name, expr->type_expr.tagged)->name : NULL;
    return (struct PlaceType){expr->type_expr.type, name, expr->type_expr.shape};
  }
  if (expr->kind == AST_BINARY) return codegen_pointer_type(cg, expr->binary.left);
  if (expr->kind == AST_UNARY && expr->unary.op == UN_ADDRESS_OF) {
    struct PlaceType result = codegen_place_type(cg, expr->unary.operand);
    result.array_length = result.array_length > 0 ? shape_array_pointer(result.array_length)
      : shape_is_pointer(result.array_length) ? result.array_length - 1 : ARRAY_RAW_POINTER;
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

internal struct CodegenStruct* codegen_view_blocks_owner(struct Codegen* cg, struct Ast* base) {
  if (base->kind != AST_FIELD || base->field.aosoa_column ||
      strcmp(base->field.field, "blocks") != 0 ||
      (base->field.base->kind != AST_IDENT &&
       !(base->field.base->kind == AST_FIELD && base->field.base->field.view_owner)))
    return NULL;
  struct PlaceType root = codegen_place_type(cg, base->field.base);
  struct CodegenStruct* view = root.type == TYPE_STRUCT && !root.array_length
    ? structs_find(cg, root.struct_name) : NULL;
  return view && struct_is_aosoa_view(view->definition) ? view : NULL;
}

// Resolve a field/index chain without emitting code, so type inference is pure.
struct PlaceType codegen_place_type(struct Codegen* cg, struct Ast* expr) {
  if (expr->kind == AST_IDENT) {
    struct Local* local = locals_find(cg, expr->name);
    if (!local) { fprintf(stderr, "unknown identifier: %s\n", expr->name); exit(1); }
    return (struct PlaceType){local->type, local->struct_name, local->array_length};
  }
  if (expr->kind == AST_INDEX) {
    if (expr->index.value_source)
      return (struct PlaceType){type_vector_element(expr->index.value_source), NULL, 0};
    if (ast_is_aosoa_column(expr->index.base)) {
      struct Ast* column = expr->index.base;
      if (ast_is_split_vector(expr)) return (struct PlaceType){column->field.split_vector, NULL, 0};
      struct PlaceType owner = codegen_place_type(cg, ast_aosoa_column_owner(column));
      struct CodegenStruct* wrapper = structs_find(cg, owner.struct_name);
      if (struct_is_split_view(wrapper->definition) && !struct_is_component_view(wrapper->definition)) {
        struct CodegenStruct* record = structs_find(cg, split_view_record_tag(wrapper->definition));
        return (struct PlaceType){record->definition->fields[column->field.ordinal - 1].type, NULL, 0};
      }
      struct CodegenStruct* block = structs_find(cg, struct_is_component_view(wrapper->definition)
        ? wrapper->definition->view_block_tag : wrapper->definition->fields[0].struct_name);
      struct Ast* path[AOSOA_COLUMN_PATH_MAX];
      unsigned count = ast_aosoa_column_path(column, path);
      struct CodegenStruct* group = block;
      struct StructField* field = NULL;
      for (unsigned n = count; n > 0; n--) {
        field = &group->definition->fields[path[n - 1]->field.ordinal - 1];
        if (n > 1) group = structs_find(cg, field->struct_name);
      }
      const char* nested = field->type == TYPE_STRUCT
        ? recursive_group_record_tag(structs_find(cg, field->struct_name)->definition) : NULL;
      return (struct PlaceType){field->type, nested, 0};
    }
    struct CodegenStruct* blocks = codegen_view_blocks_owner(cg, expr->index.base);
    if (blocks) return (struct PlaceType){TYPE_STRUCT, blocks->definition->view_block_tag, 0};
    struct PlaceType base = codegen_pointer_type(cg, expr->index.base);
    if (!base.array_length && base.type == TYPE_STRUCT) {
      struct CodegenStruct* storage = structs_find(cg, base.struct_name);
      if (storage && struct_is_native_view(storage->definition)) {
        struct StructField* element = &storage->definition->fields[0];
        return (struct PlaceType){element->type, element->struct_name, 0};
      }
      if (storage && struct_is_split_view(storage->definition))
        return (struct PlaceType){TYPE_STRUCT, split_view_record_tag(storage->definition), 0};
      if (storage && struct_is_native_soa(storage->definition))
        return (struct PlaceType){TYPE_STRUCT, soa_record_tag(storage->definition), 0};
      if (storage && struct_is_native_aosoa(storage->definition))
        return (struct PlaceType){TYPE_STRUCT, aosoa_record_tag(storage->definition), 0};
      if (storage && struct_is_component_aosoa(storage->definition))
        return (struct PlaceType){TYPE_STRUCT, component_aosoa_record_tag(storage->definition), 0};
    }
    if (!base.array_length && type_is_vector(base.type)) {
      base.type = type_vector_element(base.type);
      return base;
    }
    if (!base.array_length) { fprintf(stderr, "indexing requires an array\n"); exit(1); }
    base.array_length = shape_deref(base.array_length);
    return base;
  }
  if (expr->kind == AST_FIELD) {
    struct PlaceType base = expr->field.value_source
      ? (struct PlaceType){expr->field.value_source, NULL, 0}
      : expr->field.aggregate_source ? (struct PlaceType){TYPE_STRUCT, expr->field.aggregate_source, 0}
      : codegen_place_type(cg, expr->field.base);
    if (!base.array_length && type_is_vector(base.type)) {
      enum TypeKind element = type_vector_element(base.type);
      if (type_vector_component(base.type, expr->field.field) >= 0)
        return (struct PlaceType){element, NULL, 0};
      unsigned indices[4];
      unsigned count = type_vector_swizzle(base.type, expr->field.field, indices);
      if (!count) { fprintf(stderr, "invalid named vector component or swizzle\n"); exit(1); }
      return (struct PlaceType){type_vector(element, count), NULL, 0};
    }
    if (base.array_length || base.type != TYPE_STRUCT) {
      fprintf(stderr, "field access requires a struct\n"); exit(1);
    }
    struct CodegenStruct* def = structs_find(cg, base.struct_name);
    if (!def) { fprintf(stderr, "unknown struct type\n"); exit(1); }
    int i = expr->field.ordinal ? (int)expr->field.ordinal - 1 :
      compiler_member_find(def->definition->field_index, def->definition->fields,
        sizeof(*def->definition->fields), (unsigned)def->definition->field_count, expr->field.field);
    if (i >= 0 && i < def->definition->field_count) {
      struct StructField* field = &def->definition->fields[i];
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
    fprintf(stderr, "unknown struct field: %s\n", expr->field.field); exit(1);
  }
  fprintf(stderr, "not an assignable expression\n"); exit(1);
}


// Borrowed parameters and raw pointers store an address in a local slot.
LLVMValueRef codegen_array_base(struct Codegen* cg, struct Local* local) {
  if (local->const_decl) return codegen_const_storage(cg, local);
  if (local->borrowed)
    return LLVMBuildLoad2(cg->builder, LLVMPointerTypeInContext(cg->context, 0),
                          local->alloca, "array.base");
  return local->alloca;
}

LLVMValueRef codegen_place_address(struct Codegen* cg, struct Ast* expr) {
  if (expr->kind == AST_IDENT) {
    struct Local* local = locals_find(cg, expr->name);
    if (!local) { fprintf(stderr, "unknown identifier: %s\n", expr->name); exit(1); }
    return local->const_decl ? codegen_const_storage(cg, local) : local->alloca;
  }
  if (expr->kind == AST_INDEX)
    return codegen_index_address(cg, expr->index.base, expr->index.offset);
  if (expr->kind == AST_FIELD) {
    struct PlaceType base = expr->field.aggregate_source
      ? (struct PlaceType){TYPE_STRUCT, expr->field.aggregate_source, 0}
      : codegen_place_type(cg, expr->field.base);
    if (!base.array_length && type_is_vector(base.type)) {
      int lane = type_vector_component(base.type, expr->field.field);
      if (lane < 0) { fprintf(stderr, "invalid named vector component\n"); exit(1); }
      LLVMValueRef address = codegen_place_address(cg, expr->field.base);
      LLVMValueRef index = LLVMConstInt(cg->i64, (unsigned)lane, false);
      return LLVMBuildGEP2(cg->builder, codegen_type(cg, type_vector_element(base.type)),
        address, &index, 1, "vector.component");
    }
    if (base.type != TYPE_STRUCT || base.array_length) {
      fprintf(stderr, "field access requires a struct\n"); exit(1);
    }
    struct CodegenStruct* def = structs_find(cg, base.struct_name);
    int i = expr->field.ordinal ? (int)expr->field.ordinal - 1 :
      compiler_member_find(def->definition->field_index, def->definition->fields,
        sizeof(*def->definition->fields), (unsigned)def->definition->field_count, expr->field.field);
    if (i >= 0 && i < def->definition->field_count) {
      LLVMValueRef address;
      if (expr->field.aggregate_source) {
        LLVMValueRef whole = codegen_struct_expr(cg, expr->field.base, base.struct_name);
        address = codegen_alloca(cg, def->llvm_type, "aggregate.temporary");
        LLVMBuildStore(cg->builder, whole, address);
      } else address = codegen_place_address(cg, expr->field.base);
      if (def->definition->is_union) return address;
      return LLVMBuildStructGEP2(cg->builder, def->llvm_type, address,
        codegen_field_index(def->definition, (unsigned)i), "struct.field");
    }
    fprintf(stderr, "unknown struct field\n"); exit(1);
  }
  fprintf(stderr, "not an addressable expression\n"); exit(1);
}

internal void codegen_index_guard_value(struct Codegen* cg, LLVMValueRef index, LLVMValueRef bound) {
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

void codegen_index_guard(struct Codegen* cg, LLVMValueRef index, u64 length) {
  codegen_index_guard_value(cg, index, LLVMConstInt(cg->i64, length, false));
}

// Select the physical block and lane after the caller checks logical bounds.
LLVMValueRef codegen_aosoa_block(struct Codegen* cg,
    struct CodegenStruct* wrapper, struct CodegenStruct* block,
    LLVMValueRef base, LLVMValueRef index, LLVMValueRef* lane) {
  struct StructField* first = &block->definition->fields[0];
  while (first->type == TYPE_STRUCT) {
    struct CodegenStruct* group = structs_find(cg, first->struct_name);
    first = &group->definition->fields[0];
  }
  u64 width = (u64)first->array_length;
  unsigned shift = 0;
  for (u64 n = width; n > 1; n >>= 1) shift++;
  LLVMValueRef block_index = LLVMBuildLShr(cg->builder, index,
    LLVMConstInt(cg->i64, shift, false), "aosoa.block.index");
  *lane = LLVMBuildAnd(cg->builder, index,
    LLVMConstInt(cg->i64, width - 1, false), "aosoa.lane");
  LLVMValueRef blocks = LLVMBuildStructGEP2(cg->builder, wrapper->llvm_type, base, 0, "aosoa.blocks");
  return LLVMBuildGEP2(cg->builder, block->llvm_type, blocks, &block_index, 1, "aosoa.block");
}

// Runtime SoA layout is the ABI-aligned sequence of equally long columns.
// Unsigned arithmetic may wrap on invalid inputs; the sticky validity bit
// prevents using any invalid result for binding or addressing.
internal u64 codegen_soa_view_alignment(struct Codegen* cg, struct CodegenStruct* record) {
  u64 alignment = 1;
  for (int i = 0; i < record->definition->field_count; i++) {
    u64 a = LLVMABIAlignmentOfType(cg->target_data, codegen_type(cg, record->definition->fields[i].type));
    if (a > alignment) alignment = a;
  }
  return alignment;
}
u64 codegen_split_view_alignment(struct Codegen* cg, struct CodegenStruct* view,
    struct CodegenStruct* record) {
  if (struct_is_component_view(view->definition)) {
    struct CodegenStruct* block = structs_find(cg, view->definition->view_block_tag);
    return LLVMABIAlignmentOfType(cg->target_data, block->llvm_type);
  }
  return codegen_soa_view_alignment(cg, record);
}
internal LLVMValueRef codegen_soa_view_size(struct Codegen* cg, struct CodegenStruct* record,
    LLVMValueRef extent, int selected, LLVMValueRef* column, LLVMValueRef* valid) {
  LLVMTypeRef t = LLVMTypeOf(extent);
  LLVMValueRef cap = LLVMConstInt(t, PTRDIFF_MAX, false);
  LLVMValueRef bytes = LLVMConstNull(t);
  *valid = LLVMConstInt(cg->i1, 1, false);
  u64 max_align = codegen_soa_view_alignment(cg, record);
  for (int i = 0; i < record->definition->field_count; i++) {
    LLVMTypeRef element = codegen_type(cg, record->definition->fields[i].type);
    u64 a = LLVMABIAlignmentOfType(cg->target_data, element);
    u64 stride = LLVMABISizeOfType(cg->target_data, element);
    bytes = LLVMBuildAnd(cg->builder, LLVMBuildAdd(cg->builder, bytes, LLVMConstInt(t, a-1, false), "soa.align.add"),
      LLVMConstInt(t, ~(a-1), false), "soa.column.start");
    // A negative selection with a nonnull output requests every offset.
    if (column) {
      if (selected < 0) column[i] = bytes;
      else if (i == selected) *column = bytes;
    }
    LLVMValueRef fits = LLVMBuildICmp(cg->builder, LLVMIntULE, extent,
      LLVMConstInt(t, stride ? (u64)PTRDIFF_MAX / stride : 0, false), "soa.extent.fits");
    *valid = LLVMBuildAnd(cg->builder, *valid, fits, "soa.extent.valid");
    *valid = LLVMBuildAnd(cg->builder, *valid, LLVMBuildICmp(cg->builder, LLVMIntULE, bytes, cap, "soa.start.fits"), "soa.start.valid");
    LLVMValueRef size = LLVMBuildMul(cg->builder, extent, LLVMConstInt(t, stride, false), "soa.column.bytes");
    LLVMValueRef remaining = LLVMBuildSub(cg->builder, cap, bytes, "soa.remaining");
    *valid = LLVMBuildAnd(cg->builder, *valid, LLVMBuildICmp(cg->builder, LLVMIntULE, size, remaining, "soa.column.fits"), "soa.column.valid");
    bytes = LLVMBuildAdd(cg->builder, bytes, size, "soa.column.end");
  }
  bytes = LLVMBuildAnd(cg->builder, LLVMBuildAdd(cg->builder, bytes, LLVMConstInt(t, max_align-1, false), "soa.tail.add"),
    LLVMConstInt(t, ~(max_align-1), false), "soa.layout.bytes");
  *valid = LLVMBuildAnd(cg->builder, *valid, LLVMBuildICmp(cg->builder, LLVMIntULE, bytes, cap, "soa.layout.fits"), "soa.layout.valid");
  return bytes;
}

// AoSoA consists of full-width, ABI-aligned SoA blocks. Compute rounded
// block count without an overflowing add and check total byte size.
LLVMValueRef codegen_split_view_size(struct Codegen* cg, struct CodegenStruct* view,
    struct CodegenStruct* record, LLVMValueRef extent, int selected, LLVMValueRef* columns,
    LLVMValueRef* valid, LLVMValueRef* block_stride) {
  unsigned width = view->definition->view_block_width;
  if (!width) return codegen_soa_view_size(cg, record, extent, selected, columns, valid);
  LLVMTypeRef t = LLVMTypeOf(extent);
  LLVMValueRef w = LLVMConstInt(t, width, false);
  LLVMValueRef stride;
  if (struct_is_component_view(view->definition)) {
    // Component views use exactly the same block ABI as
    // fixed-size component storage; original vector stride is irrelevant.
    struct CodegenStruct* block = structs_find(cg, view->definition->view_block_tag);
    u64 bytes = LLVMABISizeOfType(cg->target_data, block->llvm_type);
    stride = LLVMConstInt(t, bytes, false);
    *valid = LLVMConstInt(cg->i1, bytes && bytes <= (u64)PTRDIFF_MAX, false);
  } else stride = codegen_soa_view_size(cg, record, w, selected, columns, valid);
  if (block_stride) *block_stride = stride;
  LLVMValueRef blocks = LLVMBuildUDiv(cg->builder, extent, w, "aosoa.view.blocks");
  LLVMValueRef remainder = LLVMBuildAnd(cg->builder, extent, LLVMConstInt(t, width - 1, false), "aosoa.view.remainder");
  LLVMValueRef partial = LLVMBuildICmp(cg->builder, LLVMIntNE, remainder, LLVMConstNull(t), "aosoa.view.partial");
  blocks = LLVMBuildAdd(cg->builder, blocks, LLVMBuildZExt(cg->builder, partial, t, "aosoa.view.partial.count"), "aosoa.view.rounded.blocks");
  // The stride is a constant for a given target and view type. Avoid a
  // division by zero even for an invalid target layout.
  LLVMValueRef nonzero = LLVMBuildICmp(cg->builder, LLVMIntNE, stride, LLVMConstNull(t), "aosoa.view.stride.nonzero");
  LLVMValueRef divisor = LLVMBuildSelect(cg->builder, nonzero, stride, LLVMConstInt(t, 1, false), "aosoa.view.divisor");
  LLVMValueRef max_blocks = LLVMBuildUDiv(cg->builder, LLVMConstInt(t, PTRDIFF_MAX, false), divisor, "aosoa.view.max.blocks");
  *valid = LLVMBuildAnd(cg->builder, *valid, nonzero, "aosoa.view.stride.valid");
  *valid = LLVMBuildAnd(cg->builder, *valid, LLVMBuildICmp(cg->builder, LLVMIntULE, blocks, max_blocks, "aosoa.view.blocks.fit"), "aosoa.view.size.valid");
  return LLVMBuildMul(cg->builder, blocks, stride, "aosoa.view.bytes");
}

// Snapshot the descriptor after evaluating the index, and validate it once.
// Offsets and addresses remain based on this snapshot even if a later RHS
// call changes an alias of the descriptor. No backing memory is touched here.
internal LLVMValueRef codegen_soa_view_select(struct Codegen* cg, struct CodegenStruct* view,
    struct Ast* root, struct Ast* offset, int selected, LLVMValueRef* columns,
    LLVMValueRef* checked_index, b8 physical) {
  struct CodegenStruct* record = structs_find(cg, split_view_record_tag(view->definition));
  LLVMValueRef descriptor = codegen_place_address(cg, root);
  LLVMTypeRef t = codegen_type(cg, TYPE_USIZE);
  LLVMValueRef index = codegen_integer_offset(cg, offset);
  LLVMValueRef data = LLVMBuildLoad2(cg->builder, LLVMPointerTypeInContext(cg->context, 0),
    LLVMBuildStructGEP2(cg->builder, view->llvm_type, descriptor, 0, "soa.view.data.slot"), "soa.view.data");
  LLVMValueRef length = LLVMBuildLoad2(cg->builder, t,
    LLVMBuildStructGEP2(cg->builder, view->llvm_type, descriptor, 1, "soa.view.length.slot"), "soa.view.length");
  LLVMValueRef extent = LLVMBuildLoad2(cg->builder, t,
    LLVMBuildStructGEP2(cg->builder, view->llvm_type, descriptor, 2, "soa.view.extent.slot"), "soa.view.extent");
  LLVMValueRef valid, block_stride = NULL;
  LLVMValueRef bytes = codegen_split_view_size(cg, view, record, extent, selected, columns, &valid, &block_stride);
  LLVMValueRef zero = LLVMConstNull(t);
  LLVMValueRef address = LLVMBuildPtrToInt(cg->builder, data, t, "soa.view.address");
  u64 alignment = codegen_split_view_alignment(cg, view, record);
  valid = LLVMBuildAnd(cg->builder, valid, LLVMBuildICmp(cg->builder, LLVMIntNE, address, zero, "soa.view.nonnull"), "soa.view.pointer.valid");
  valid = LLVMBuildAnd(cg->builder, valid, LLVMBuildICmp(cg->builder, LLVMIntEQ,
    LLVMBuildAnd(cg->builder, address, LLVMConstInt(t, alignment-1, false), "soa.view.alignment.bits"), zero, "soa.view.aligned"), "soa.view.alignment.valid");
  valid = LLVMBuildAnd(cg->builder, valid, LLVMBuildICmp(cg->builder, LLVMIntULE, length, extent, "soa.view.length.fits"), "soa.view.length.valid");
  LLVMValueRef remaining = LLVMBuildSub(cg->builder, LLVMConstInt(t, UINTPTR_MAX, false), address, "soa.view.remaining");
  valid = LLVMBuildAnd(cg->builder, valid, LLVMBuildICmp(cg->builder, LLVMIntULE, bytes, remaining, "soa.view.range.fits"), "soa.view.range.valid");
  // Physical access exposes full blocks intersecting the accessible length,
  // including unused lanes of the last block, but never later blocks.
  LLVMValueRef accessible = length;
  if (physical) {
    unsigned width = view->definition->view_block_width;
    LLVMValueRef w = LLVMConstInt(t, width, false);
    LLVMValueRef full = LLVMBuildUDiv(cg->builder, length, w, "aosoa.view.accessible.full");
    LLVMValueRef rem = LLVMBuildAnd(cg->builder, length, LLVMConstInt(t, width-1, false), "aosoa.view.accessible.rem");
    LLVMValueRef partial = LLVMBuildICmp(cg->builder, LLVMIntNE, rem, zero, "aosoa.view.accessible.partial");
    accessible = LLVMBuildAdd(cg->builder, full, LLVMBuildZExt(cg->builder, partial, t, "aosoa.view.accessible.extra"), "aosoa.view.accessible.blocks");
  }
  LLVMValueRef bound = LLVMBuildSelect(cg->builder, valid, accessible, zero, "soa.view.bound");
  if (type_width(TYPE_USIZE) < 64) bound = LLVMBuildZExt(cg->builder, bound, cg->i64, "soa.view.bound.wide");
  codegen_index_guard_value(cg, index, bound);
  if (block_stride) {
    unsigned width = view->definition->view_block_width;
    LLVMTypeRef it = LLVMTypeOf(index);
    LLVMValueRef block = physical ? index : LLVMBuildUDiv(cg->builder, index, LLVMConstInt(it, width, false), "aosoa.view.block");
    if (LLVMTypeOf(block) != t) block = LLVMBuildTrunc(cg->builder, block, t, "aosoa.view.block.native");
    LLVMValueRef offset_bytes = LLVMBuildMul(cg->builder, block, block_stride, "aosoa.view.block.offset");
    data = LLVMBuildGEP2(cg->builder, codegen_type(cg, TYPE_U8), data, &offset_bytes, 1, "aosoa.view.block.address");
    if (!physical) index = LLVMBuildAnd(cg->builder, index, LLVMConstInt(it, width - 1, false), "aosoa.view.lane");
  }
  *checked_index = index;
  return data;
}

internal LLVMValueRef codegen_soa_view_element(struct Codegen* cg, enum TypeKind type,
    LLVMValueRef data, LLVMValueRef column, LLVMValueRef index) {
  LLVMValueRef base = LLVMBuildGEP2(cg->builder, codegen_type(cg, TYPE_U8), data, &column, 1, "soa.view.column");
  return LLVMBuildGEP2(cg->builder, codegen_type(cg, type), base, &index, 1, "soa.view.element");
}

internal LLVMValueRef codegen_soa_view_index(struct Codegen* cg, struct CodegenStruct* view,
    struct Ast* root, struct Ast* member, struct Ast* offset) {
  if (struct_is_component_view(view->definition)) {
    // Validate the descriptor and select a single block/lane once, then
    // follow the physical field path. No contiguous logical column exists.
    LLVMValueRef lane;
    LLVMValueRef column = codegen_soa_view_select(cg, view, root, offset, -1, NULL, &lane, FALSE);
    struct CodegenStruct* group = structs_find(cg, view->definition->view_block_tag);
    struct Ast* path[AOSOA_COLUMN_PATH_MAX];
    unsigned count = ast_aosoa_column_path(member, path);
    struct StructField* field = NULL;
    for (unsigned n = count; n > 0; n--) {
      unsigned ordinal = path[n - 1]->field.ordinal - 1;
      column = LLVMBuildStructGEP2(cg->builder, group->llvm_type, column, ordinal, "component.view.column");
      field = &group->definition->fields[ordinal];
      if (n > 1) group = structs_find(cg, field->struct_name);
    }
    return LLVMBuildGEP2(cg->builder, codegen_type(cg, field->type), column, &lane, 1, "component.view.element");
  }
  struct CodegenStruct* record = structs_find(cg, split_view_record_tag(view->definition));
  int selected = (int)member->field.ordinal - 1;
  LLVMValueRef column, index;
  LLVMValueRef data = codegen_soa_view_select(cg, view, root, offset, selected, &column, &index, FALSE);
  return codegen_soa_view_element(cg, record->definition->fields[selected].type, data, column, index);
}

internal LLVMValueRef codegen_index_address(struct Codegen* cg,
    struct Ast* base_expr, struct Ast* offset) {
  if (ast_is_aosoa_column(base_expr)) {
    if (base_expr->field.split_vector) { fprintf(stderr, "split vector has no contiguous address\n"); exit(1); }
    struct Ast* root = ast_aosoa_column_owner(base_expr);
    struct PlaceType owner = codegen_place_type(cg, root);
    struct CodegenStruct* wrapper = structs_find(cg, owner.struct_name);
    if (struct_is_split_view(wrapper->definition))
      return codegen_soa_view_index(cg, wrapper, root, base_expr, offset);
    struct CodegenStruct* block = structs_find(cg, wrapper->definition->fields[0].struct_name);
    LLVMValueRef base = codegen_place_address(cg, root);
    LLVMValueRef index = codegen_integer_offset(cg, offset);
    codegen_index_guard(cg, index, (u64)wrapper->definition->aosoa_count);
    LLVMValueRef lane;
    LLVMValueRef selected = codegen_aosoa_block(cg, wrapper, block, base, index, &lane);
    struct Ast* path[AOSOA_COLUMN_PATH_MAX];
    unsigned count = ast_aosoa_column_path(base_expr, path);
    struct CodegenStruct* group = block;
    struct StructField* field = NULL;
    LLVMValueRef column = selected;
    for (unsigned n = count; n > 0; n--) {
      unsigned ordinal = path[n - 1]->field.ordinal - 1;
      column = LLVMBuildStructGEP2(cg->builder, group->llvm_type, column, ordinal, "aosoa.column");
      field = &group->definition->fields[ordinal];
      if (n > 1) group = structs_find(cg, field->struct_name);
    }
    return LLVMBuildGEP2(cg->builder, codegen_type(cg, field->type), column, &lane, 1, "aosoa.element");
  }
  struct CodegenStruct* blocks = codegen_view_blocks_owner(cg, base_expr);
  if (blocks) {
    LLVMValueRef index;
    return codegen_soa_view_select(cg, blocks, base_expr->field.base, offset,
      -1, NULL, &index, TRUE);
  }
  struct PlaceType place = codegen_pointer_type(cg, base_expr);
  struct CodegenStruct* view = !place.array_length && place.type == TYPE_STRUCT
    ? structs_find(cg, place.struct_name) : NULL;
  if (view && struct_is_native_view(view->definition)) {
    LLVMValueRef descriptor = codegen_place_address(cg, base_expr);
    LLVMValueRef data_slot = LLVMBuildStructGEP2(cg->builder, view->llvm_type, descriptor, 0, "view.data.slot");
    LLVMValueRef length_slot = LLVMBuildStructGEP2(cg->builder, view->llvm_type, descriptor, 1, "view.length.slot");
    LLVMTypeRef pointer_type = LLVMPointerTypeInContext(cg->context, 0);
    LLVMValueRef data = LLVMBuildLoad2(cg->builder, pointer_type, data_slot, "view.data");
    LLVMValueRef length = LLVMBuildLoad2(cg->builder, codegen_type(cg, TYPE_USIZE), length_slot, "view.length");
    if (type_width(TYPE_USIZE) < 64) length = LLVMBuildZExt(cg->builder, length, cg->i64, "view.length.wide");
    LLVMValueRef index = codegen_integer_offset(cg, offset);
    struct StructField* field = &view->definition->fields[0];
    LLVMTypeRef element = codegen_declared_type(cg, field->type, field->struct_name, TRUE);
    u64 stride = LLVMABISizeOfType(cg->target_data, element);
    u64 alignment = LLVMABIAlignmentOfType(cg->target_data, element);
    // Reject malformed descriptor extents, null and misaligned data before
    // generating an element address. Mapping lifetime is the user's duty.
    LLVMValueRef address = LLVMBuildPtrToInt(cg->builder, data, cg->i64, "view.address");
    LLVMValueRef zero = LLVMConstInt(cg->i64, 0, false);
    LLVMValueRef valid = LLVMBuildICmp(cg->builder, LLVMIntNE, address, zero, "view.nonnull");
    LLVMValueRef aligned = LLVMBuildICmp(cg->builder, LLVMIntEQ,
      LLVMBuildAnd(cg->builder, address, LLVMConstInt(cg->i64, alignment - 1, false), "view.alignment.bits"), zero, "view.aligned");
    valid = LLVMBuildAnd(cg->builder, valid, aligned, "view.pointer.valid");
    LLVMValueRef fits = LLVMBuildICmp(cg->builder, LLVMIntULE, length,
      LLVMConstInt(cg->i64, (u64)PTRDIFF_MAX / (stride ? stride : 1), false), "view.extent.fits");
    valid = LLVMBuildAnd(cg->builder, valid, fits, "view.extent.valid");
    LLVMValueRef bytes = LLVMBuildMul(cg->builder, length, LLVMConstInt(cg->i64, stride, false), "view.bytes");
    LLVMValueRef remaining = LLVMBuildSub(cg->builder, LLVMConstInt(cg->i64, UINTPTR_MAX, false), address, "view.address.remaining");
    LLVMValueRef range = LLVMBuildICmp(cg->builder, LLVMIntULE, bytes, remaining, "view.range.fits");
    valid = LLVMBuildAnd(cg->builder, valid, range, "view.valid");
    LLVMValueRef bound = LLVMBuildSelect(cg->builder, valid, length, zero, "view.checked.length");
    codegen_index_guard_value(cg, index, bound);
    return LLVMBuildGEP2(cg->builder, element, data, &index, 1, "view.element");
  }
  b8 vector_lane = !place.array_length && type_is_vector(place.type);
  LLVMValueRef base = vector_lane ? codegen_place_address(cg, base_expr) : codegen_pointer_expr(cg, base_expr);
  LLVMValueRef index = codegen_integer_offset(cg, offset);
  if (vector_lane) place.array_length = (i64)type_vector_lanes(place.type);
  if (place.array_length > 0) codegen_index_guard(cg, index, (u64)shape_array_count(place.array_length));
  if (vector_lane)
    return LLVMBuildGEP2(cg->builder, codegen_type(cg, type_is_mask(place.type) ? TYPE_U8 : type_vector_element(place.type)),
      base, &index, 1, "vector.lane");
  LLVMTypeRef element_type = (place.array_length < ARRAY_RAW_POINTER || shape_is_pointer_array(place.array_length))
    ? LLVMPointerTypeInContext(cg->context, 0)
    : codegen_declared_type(cg, place.type, place.struct_name, TRUE);
  if (shape_is_array_pointer(place.array_length))
    element_type = codegen_pointer_element(cg, place.type, place.struct_name, place.array_length);
  else if (shape_is_multi_array(place.array_length))
    element_type = codegen_shaped_array(element_type, shape_deref(place.array_length));
  return LLVMBuildGEP2(cg->builder, element_type, base, &index, 1, "array.element");
}

// Gather/scatter use scalar addresses from one logical block/lane selection.
void codegen_split_vector_addresses(struct Codegen* cg, struct Ast* expr, LLVMValueRef addresses[4]) {
  struct Ast* member = expr->index.base;
  struct Ast* root = ast_aosoa_column_owner(member);
  struct PlaceType owner = codegen_place_type(cg, root);
  struct CodegenStruct* wrapper = structs_find(cg, owner.struct_name);
  b8 view = struct_is_component_view(wrapper->definition);
  struct CodegenStruct* block = structs_find(cg, view
    ? wrapper->definition->view_block_tag : wrapper->definition->fields[0].struct_name);
  struct Ast* path[AOSOA_COLUMN_PATH_MAX];
  unsigned count = ast_aosoa_column_path(member, path);
  LLVMValueRef lane, selected;
  if (view) {
    // Snapshot and validate the runtime descriptor once per selection.
    selected = codegen_soa_view_select(cg, wrapper, root, expr->index.offset,
      -1, NULL, &lane, FALSE);
  } else {
    LLVMValueRef base = codegen_place_address(cg, root);
    LLVMValueRef index = codegen_integer_offset(cg, expr->index.offset);
    codegen_index_guard(cg, index, (u64)wrapper->definition->aosoa_count);
    selected = codegen_aosoa_block(cg, wrapper, block, base, index, &lane);
  }
  struct CodegenStruct* components = block;
  LLVMValueRef columns = selected;
  for (unsigned n = count; n > 0; n--) {
    unsigned ordinal = path[n - 1]->field.ordinal - 1;
    columns = LLVMBuildStructGEP2(cg->builder, components->llvm_type, columns, ordinal, "split.columns");
    components = structs_find(cg, components->definition->fields[ordinal].struct_name);
  }
  LLVMTypeRef element = codegen_type(cg, components->definition->fields[0].type);
  for (unsigned i = 0; i < (unsigned)components->definition->field_count; i++) {
    LLVMValueRef column = LLVMBuildStructGEP2(cg->builder, components->llvm_type, columns, i, "split.column");
    addresses[i] = LLVMBuildGEP2(cg->builder, element, column, &lane, 1, "split.element");
  }
}

LLVMValueRef codegen_split_vector_gather(struct Codegen* cg, enum TypeKind type, LLVMValueRef addresses[4]) {
  LLVMValueRef value = LLVMGetUndef(codegen_type(cg, type));
  LLVMTypeRef element = codegen_type(cg, type_vector_element(type));
  for (unsigned i = 0; i < type_vector_lanes(type); i++) {
    LLVMValueRef lane = LLVMBuildLoad2(cg->builder, element, addresses[i], "split.load");
    value = LLVMBuildInsertElement(cg->builder, value, lane, LLVMConstInt(cg->i32, i, false), "split.gather");
  }
  return value;
}

struct CodegenStruct* codegen_soa_selection(struct Codegen* cg, struct Ast* expr) {
  if (expr->kind != AST_INDEX) return NULL;
  struct Ast* column = expr->index.base;
  if (codegen_view_blocks_owner(cg, column)) return NULL;
  b8 nested = ast_is_aosoa_column(column);
  if (nested && codegen_place_type(cg, expr).type != TYPE_STRUCT) return NULL;
  struct PlaceType base = codegen_pointer_type(cg, nested ? ast_aosoa_column_owner(column) : column);
  if (base.array_length || base.type != TYPE_STRUCT) return NULL;
  struct CodegenStruct* def = structs_find(cg, base.struct_name);
  return def && (struct_is_native_soa(def->definition) || struct_is_native_aosoa(def->definition) ||
    struct_is_component_aosoa(def->definition) || struct_is_split_view(def->definition)) ? def : NULL;
}

// For AoSoA, return the selected block and its lane so the existing SoA
// field gather/scatter loop can operate on it without recomputing the index.
LLVMValueRef codegen_soa_index(struct Codegen* cg, struct Ast* expr,
    struct CodegenStruct** storage, LLVMValueRef* base) {
  struct CodegenStruct* def = *storage;
  struct Ast* column = expr->index.base;
  b8 nested = ast_is_aosoa_column(column);
  *base = codegen_place_address(cg, nested ? ast_aosoa_column_owner(column) : column);
  LLVMValueRef index = codegen_integer_offset(cg, expr->index.offset);
  if (struct_is_native_aosoa(def->definition) || struct_is_component_aosoa(def->definition)) {
    codegen_index_guard(cg, index, (u64)def->definition->aosoa_count);
    struct CodegenStruct* block = structs_find(cg, def->definition->fields[0].struct_name);
    LLVMValueRef lane;
    *base = codegen_aosoa_block(cg, def, block, *base, index, &lane);
    *storage = block;
    if (nested) {
      struct Ast* path[AOSOA_COLUMN_PATH_MAX];
      unsigned count = ast_aosoa_column_path(column, path);
      for (unsigned n = count; n > 0; n--) {
        unsigned ordinal = path[n - 1]->field.ordinal - 1;
        *base = LLVMBuildStructGEP2(cg->builder, (*storage)->llvm_type, *base, ordinal, "record.nested");
        *storage = structs_find(cg, (*storage)->definition->fields[ordinal].struct_name);
      }
    }
    return lane;
  }
  codegen_index_guard(cg, index, (u64)def->definition->fields[0].array_length);
  return index;
}

internal LLVMValueRef codegen_soa_element(struct Codegen* cg, struct CodegenStruct* def,
    LLVMValueRef base, LLVMValueRef index, unsigned field) {
  LLVMValueRef column = LLVMBuildStructGEP2(cg->builder, def->llvm_type, base, field, "soa.column");
  return LLVMBuildGEP2(cg->builder, codegen_type(cg, def->definition->fields[field].type),
    column, &index, 1, "soa.element");
}

// Address the scalar arrays of one split vector in an already selected block.
internal void codegen_record_component_addresses(struct Codegen* cg,
    struct CodegenStruct* block, LLVMValueRef base, LLVMValueRef lane,
    unsigned field, LLVMValueRef addresses[4]) {
  struct CodegenStruct* components = structs_find(cg, block->definition->fields[field].struct_name);
  LLVMValueRef columns = LLVMBuildStructGEP2(cg->builder, block->llvm_type, base, field, "record.components");
  LLVMTypeRef element = codegen_type(cg, components->definition->fields[0].type);
  for (unsigned i = 0; i < (unsigned)components->definition->field_count; i++) {
    LLVMValueRef column = LLVMBuildStructGEP2(cg->builder, components->llvm_type, columns, i, "record.component");
    addresses[i] = LLVMBuildGEP2(cg->builder, element, column, &lane, 1, "record.component.element");
  }
}

LLVMValueRef codegen_record_gather(struct Codegen* cg,
    struct CodegenStruct* storage, struct CodegenStruct* record,
    LLVMValueRef base, LLVMValueRef index) {
  LLVMValueRef value = LLVMGetUndef(record->llvm_type);
  for (unsigned i = 0; i < (unsigned)storage->definition->field_count; i++) {
    enum TypeKind type = record->definition->fields[i].type;
    LLVMValueRef member;
    if (type == TYPE_STRUCT) {
      struct StructField* field = &record->definition->fields[i];
      struct CodegenStruct* nested = structs_resolve(cg, field->struct_name, field->struct_tagged);
      struct CodegenStruct* group = structs_find(cg, storage->definition->fields[i].struct_name);
      LLVMValueRef column = LLVMBuildStructGEP2(cg->builder, storage->llvm_type, base, i, "record.nested");
      member = codegen_record_gather(cg, group, nested, column, index);
    } else if (storage->definition->fields[i].type == TYPE_STRUCT) {
      LLVMValueRef addresses[4];
      codegen_record_component_addresses(cg, storage, base, index, i, addresses);
      member = codegen_split_vector_gather(cg, type, addresses);
    } else {
      LLVMValueRef address = codegen_soa_element(cg, storage, base, index, i);
      member = LLVMBuildLoad2(cg->builder, codegen_type(cg, type), address, "soa.gather");
    }
    value = LLVMBuildInsertValue(cg->builder, value, member, i, "soa.record");
  }
  return value;
}

void codegen_record_scatter(struct Codegen* cg,
    struct CodegenStruct* storage, struct CodegenStruct* record,
    LLVMValueRef base, LLVMValueRef index, LLVMValueRef value) {
  for (unsigned i = 0; i < (unsigned)storage->definition->field_count; i++) {
    LLVMValueRef member = LLVMBuildExtractValue(cg->builder, value, i, "soa.scatter");
    if (record->definition->fields[i].type == TYPE_STRUCT) {
      struct StructField* field = &record->definition->fields[i];
      struct CodegenStruct* nested = structs_resolve(cg, field->struct_name, field->struct_tagged);
      struct CodegenStruct* group = structs_find(cg, storage->definition->fields[i].struct_name);
      LLVMValueRef column = LLVMBuildStructGEP2(cg->builder, storage->llvm_type, base, i, "record.nested");
      codegen_record_scatter(cg, group, nested, column, index, member);
    } else if (storage->definition->fields[i].type == TYPE_STRUCT) {
      LLVMValueRef addresses[4];
      codegen_record_component_addresses(cg, storage, base, index, i, addresses);
      enum TypeKind type = record->definition->fields[i].type;
      for (unsigned c = 0; c < type_vector_lanes(type); c++) {
        LLVMValueRef component = LLVMBuildExtractElement(cg->builder, member,
          LLVMConstInt(cg->i32, c, false), "record.scatter.component");
        LLVMBuildStore(cg->builder, component, addresses[c]);
      }
    } else LLVMBuildStore(cg->builder, member, codegen_soa_element(cg, storage, base, index, i));
  }
}

// Gather or scatter a runtime-sized SoA record. The offsets are compiler
// scratch values, not runtime allocations. Validate the destination and
// capture its selection before evaluating the full RHS; store only after
// the RHS has been evaluated (including self-assignment and aliased views).
LLVMValueRef codegen_soa_view_record(struct Codegen* cg, struct CodegenStruct* view,
    struct Ast* selection, struct Ast* rhs) {
  struct CodegenStruct* record = structs_find(cg, split_view_record_tag(view->definition));
  if (struct_is_component_view(view->definition)) {
    // The component view uses the fixed-size physical block ABI. Select
    // once and reuse the record transfer helpers for that block and lane.
    struct CodegenStruct* block = structs_find(cg, view->definition->view_block_tag);
    LLVMValueRef lane;
    struct Ast* column = selection->index.base;
    b8 nested = ast_is_aosoa_column(column);
    LLVMValueRef base = codegen_soa_view_select(cg, view,
      nested ? ast_aosoa_column_owner(column) : column,
      selection->index.offset, -1, NULL, &lane, FALSE);
    if (nested) {
      struct Ast* path[AOSOA_COLUMN_PATH_MAX];
      unsigned count = ast_aosoa_column_path(column, path);
      for (unsigned n = count; n > 0; n--) {
        unsigned ordinal = path[n - 1]->field.ordinal - 1;
        base = LLVMBuildStructGEP2(cg->builder, block->llvm_type, base, ordinal, "view.record.nested");
        block = structs_find(cg, block->definition->fields[ordinal].struct_name);
      }
      record = structs_find(cg, recursive_group_record_tag(block->definition));
    }
    if (!rhs) return codegen_record_gather(cg, block, record, base, lane);
    LLVMValueRef value = codegen_struct_expr(cg, rhs, record->name);
    codegen_record_scatter(cg, block, record, base, lane, value);
    return value;
  }
  unsigned count = (unsigned)record->definition->field_count;
  LLVMValueRef local_buffer[64];
  struct CompilerArenaMark mark = compiler_arena_mark(cg->scratch);
  LLVMValueRef* columns = count <= 64 ? local_buffer :
    compiler_storage_alloc(cg->scratch, count, sizeof(*columns), FALSE);
  LLVMValueRef index;
  LLVMValueRef data = codegen_soa_view_select(cg, view, selection->index.base,
    selection->index.offset, -1, columns, &index, FALSE);
  LLVMValueRef value = rhs ? codegen_struct_expr(cg, rhs, record->name) : LLVMGetUndef(record->llvm_type);
  for (unsigned i = 0; i < count; i++) {
    enum TypeKind type = record->definition->fields[i].type;
    LLVMValueRef address = codegen_soa_view_element(cg, type, data, columns[i], index);
    if (rhs) {
      LLVMValueRef member = LLVMBuildExtractValue(cg->builder, value, i, "soa.view.scatter");
      LLVMBuildStore(cg->builder, member, address);
    } else {
      LLVMValueRef member = LLVMBuildLoad2(cg->builder, codegen_type(cg, type), address, "soa.view.gather");
      value = LLVMBuildInsertValue(cg->builder, value, member, i, "soa.view.record");
    }
  }
  compiler_arena_rewind(cg->scratch, mark);
  return value;
}

b8 codegen_mask_lane(struct Codegen* cg, struct Ast* expr) {
  if (expr->kind != AST_INDEX || ast_is_aosoa_column(expr->index.base) ||
      codegen_view_blocks_owner(cg, expr->index.base)) return FALSE;
  struct PlaceType base = codegen_pointer_type(cg, expr->index.base);
  return !base.array_length && type_is_mask(base.type);
}

// All operands are evaluated before any descriptor store. Failed binding
// has no side effects on the descriptor and never accesses backing memory.
LLVMValueRef codegen_view_bind(struct Codegen* cg, struct Ast* call) {
  struct Ast* target = call->call.args[0];
  struct PlaceType place = codegen_pointer_type(cg, target);
  struct CodegenStruct* view = structs_find(cg, place.struct_name);
  LLVMValueRef dest = codegen_pointer_expr(cg, target);
  struct Ast* source = call->call.args[1];
  LLVMValueRef data = codegen_pointer_expr(cg, source);
  LLVMValueRef available = codegen_expr(cg, call->call.args[2], TYPE_USIZE);
  LLVMValueRef length = codegen_expr(cg, call->call.args[3], TYPE_USIZE);
  LLVMTypeRef usize_type = codegen_type(cg, TYPE_USIZE);
  b8 split = struct_is_split_view(view->definition);
  struct CodegenStruct* record = split ? structs_find(cg, split_view_record_tag(view->definition)) : NULL;
  struct StructField* field = &view->definition->fields[0];
  LLVMTypeRef element = split ? codegen_type(cg, TYPE_U8) : codegen_declared_type(cg, field->type, field->struct_name, TRUE);
  u64 stride = LLVMABISizeOfType(cg->target_data, element);
  u64 alignment = split ? codegen_split_view_alignment(cg, view, record) : LLVMABIAlignmentOfType(cg->target_data, element);
  LLVMValueRef zero = LLVMConstNull(usize_type);
  LLVMValueRef address = LLVMBuildPtrToInt(cg->builder, data, usize_type, "bind.address");
  LLVMValueRef aligned = LLVMBuildICmp(cg->builder, LLVMIntEQ,
    LLVMBuildAnd(cg->builder, address, LLVMConstInt(usize_type, alignment - 1, false), "bind.alignment.bits"), zero, "bind.aligned");
  LLVMValueRef nonnull = LLVMBuildICmp(cg->builder, LLVMIntNE, address, zero, "bind.nonnull");
  LLVMValueRef empty = LLVMBuildAnd(cg->builder,
    LLVMBuildICmp(cg->builder, LLVMIntEQ, length, zero, "bind.empty.extent"),
    LLVMBuildICmp(cg->builder, LLVMIntEQ, available, zero, "bind.empty.span"), "bind.empty");
  LLVMValueRef valid = LLVMBuildAnd(cg->builder, aligned,
    LLVMBuildOr(cg->builder, nonnull, empty, "bind.pointer.present"), "bind.pointer.valid");
  // A caller-supplied descriptor pointer may be null or malformed. Do not
  // form descriptor field addresses or write until its numeric range is valid.
  u64 dest_align = LLVMABIAlignmentOfType(cg->target_data, view->llvm_type);
  u64 dest_size = LLVMABISizeOfType(cg->target_data, view->llvm_type);
  LLVMValueRef dest_address = LLVMBuildPtrToInt(cg->builder, dest, usize_type, "bind.dest.address");
  LLVMValueRef dest_nonnull = LLVMBuildICmp(cg->builder, LLVMIntNE, dest_address, zero, "bind.dest.nonnull");
  LLVMValueRef dest_aligned = LLVMBuildICmp(cg->builder, LLVMIntEQ,
    LLVMBuildAnd(cg->builder, dest_address, LLVMConstInt(usize_type, dest_align - 1, false), "bind.dest.bits"),
    zero, "bind.dest.aligned");
  LLVMValueRef dest_fits = LLVMBuildICmp(cg->builder, LLVMIntULE, dest_address,
    LLVMConstInt(usize_type, UINTPTR_MAX - dest_size, false), "bind.dest.fits");
  valid = LLVMBuildAnd(cg->builder, valid,
    LLVMBuildAnd(cg->builder, dest_nonnull,
      LLVMBuildAnd(cg->builder, dest_aligned, dest_fits, "bind.dest.range.valid"), "bind.dest.valid"),
    "bind.all.pointers.valid");
  LLVMValueRef fits, bytes;
  if (split) bytes = codegen_split_view_size(cg, view, record, length, -1, NULL, &fits, NULL);
  else {
    fits = LLVMBuildICmp(cg->builder, LLVMIntULE, length,
      LLVMConstInt(usize_type, stride ? (u64)PTRDIFF_MAX / stride : 0, false), "bind.extent.fits");
    bytes = LLVMBuildMul(cg->builder, length, LLVMConstInt(usize_type, stride, false), "bind.bytes");
  }
  valid = LLVMBuildAnd(cg->builder, valid, fits, "bind.extent.valid");
  valid = LLVMBuildAnd(cg->builder, valid,
    LLVMBuildICmp(cg->builder, LLVMIntULE, bytes, available, "bind.bytes.fit"), "bind.size.valid");
  LLVMValueRef remaining = LLVMBuildSub(cg->builder,
    LLVMConstInt(usize_type, UINTPTR_MAX, false), address, "bind.address.remaining");
  valid = LLVMBuildAnd(cg->builder, valid,
    LLVMBuildICmp(cg->builder, LLVMIntULE, available, remaining, "bind.range.fits"), "bind.range.valid");
  // For a direct bounded array argument, do not accept an advertised span
  // larger than the array. A raw pointer carries no such provenance.
  if (source->kind != AST_NULL) {
    struct PlaceType src = codegen_pointer_type(cg, source);
    if (src.array_length > 0) {
      u64 bound = (u64)src.array_length;
      u64 max_bytes = stride && bound <= (u64)UINTPTR_MAX / stride ? bound * stride : UINTPTR_MAX;
      valid = LLVMBuildAnd(cg->builder, valid,
        LLVMBuildICmp(cg->builder, LLVMIntULE, available,
          LLVMConstInt(usize_type, max_bytes, false), "bind.array.fits"), "bind.array.valid");
    }
  }
  LLVMValueRef fn = LLVMGetBasicBlockParent(LLVMGetInsertBlock(cg->builder));
  LLVMBasicBlockRef store = LLVMAppendBasicBlockInContext(cg->context, fn, "bind.success");
  LLVMBasicBlockRef end = LLVMAppendBasicBlockInContext(cg->context, fn, "bind.end");
  LLVMBuildCondBr(cg->builder, valid, store, end);
  LLVMPositionBuilderAtEnd(cg->builder, store);
  LLVMBuildStore(cg->builder, data,
    LLVMBuildStructGEP2(cg->builder, view->llvm_type, dest, 0, "bind.data.slot"));
  LLVMBuildStore(cg->builder, length,
    LLVMBuildStructGEP2(cg->builder, view->llvm_type, dest, 1, "bind.length.slot"));
  if (split) LLVMBuildStore(cg->builder, length,
    LLVMBuildStructGEP2(cg->builder, view->llvm_type, dest, 2, "bind.extent.slot"));
  LLVMBuildBr(cg->builder, end);
  LLVMPositionBuilderAtEnd(cg->builder, end);
  return valid;
}

// Compiler-side snapshot of a view. LLVM values describe runtime data;
// columns is compiler scratch storage, never a backing allocation.
struct ViewCopyLayout {
  struct CodegenStruct* view;
  struct CodegenStruct* record;
  struct CodegenStruct* block;
  LLVMTypeRef element;
  LLVMValueRef data, length, extent, address, bytes, end, valid, stride;
  LLVMValueRef* columns;
};

internal struct ViewCopyLayout codegen_view_copy_snapshot(struct Codegen* cg, struct Ast* arg) {
  struct ViewCopyLayout l = {0};
  struct PlaceType place = codegen_place_type(cg, arg);
  l.view = structs_find(cg, place.struct_name);
  struct StructDef* def = l.view->definition;
  LLVMTypeRef t = codegen_type(cg, TYPE_USIZE);
  LLVMValueRef zero = LLVMConstNull(t);
  LLVMValueRef descriptor = codegen_struct_expr(cg, arg, place.struct_name);
  l.data = LLVMBuildExtractValue(cg->builder, descriptor, 0, "copy.data");
  l.length = LLVMBuildExtractValue(cg->builder, descriptor, 1, "copy.length");
  l.extent = l.length;
  u64 alignment;
  if (struct_is_split_view(def)) {
    l.extent = LLVMBuildExtractValue(cg->builder, descriptor, 2, "copy.extent");
    l.record = structs_find(cg, split_view_record_tag(def));
    if (struct_is_component_view(def)) l.block = structs_find(cg, def->view_block_tag);
    else l.columns = compiler_storage_alloc(cg->scratch, l.record->definition->field_count,
      sizeof(*l.columns), FALSE);
    l.bytes = codegen_split_view_size(cg, l.view, l.record, l.extent,
      -1, l.columns, &l.valid, &l.stride);
    alignment = codegen_split_view_alignment(cg, l.view, l.record);
    l.valid = LLVMBuildAnd(cg->builder, l.valid, LLVMBuildICmp(cg->builder,
      LLVMIntULE, l.length, l.extent, "copy.length.fits"), "copy.extent.valid");
  } else {
    struct StructField* f = &def->fields[0];
    l.element = codegen_declared_type(cg, f->type, f->struct_name, TRUE);
    u64 stride = LLVMABISizeOfType(cg->target_data, l.element);
    alignment = LLVMABIAlignmentOfType(cg->target_data, l.element);
    l.valid = LLVMBuildICmp(cg->builder, LLVMIntULE, l.length,
      LLVMConstInt(t, stride ? (u64)PTRDIFF_MAX / stride : 0, false), "copy.extent.fits");
    l.bytes = LLVMBuildMul(cg->builder, l.length, LLVMConstInt(t, stride, false), "copy.bytes");
  }
  l.address = LLVMBuildPtrToInt(cg->builder, l.data, t, "copy.address");
  LLVMValueRef present = LLVMBuildOr(cg->builder,
    LLVMBuildICmp(cg->builder, LLVMIntNE, l.address, zero, "copy.nonnull"),
    LLVMBuildICmp(cg->builder, LLVMIntEQ, l.extent, zero, "copy.empty.extent"), "copy.present");
  LLVMValueRef aligned = LLVMBuildICmp(cg->builder, LLVMIntEQ,
    LLVMBuildAnd(cg->builder, l.address, LLVMConstInt(t, alignment - 1, false), "copy.align.bits"),
    zero, "copy.aligned");
  LLVMValueRef remaining = LLVMBuildSub(cg->builder, LLVMConstInt(t, UINTPTR_MAX, false),
    l.address, "copy.remaining");
  LLVMValueRef fits = LLVMBuildICmp(cg->builder, LLVMIntULE, l.bytes, remaining, "copy.range.fits");
  l.valid = LLVMBuildAnd(cg->builder, l.valid, present, "copy.pointer.valid");
  l.valid = LLVMBuildAnd(cg->builder, l.valid, aligned, "copy.alignment.valid");
  l.valid = LLVMBuildAnd(cg->builder, l.valid, fits, "copy.range.valid");
  l.end = LLVMBuildAdd(cg->builder, l.address, l.bytes, "copy.end.address");
  return l;
}

// Transfer one logical record. A nonnull value selects scatter; otherwise
// gather. The caller has already validated both complete physical ranges.
internal LLVMValueRef codegen_view_copy_record(struct Codegen* cg, struct ViewCopyLayout* l,
    LLVMValueRef index, LLVMValueRef value) {
  if (!struct_is_split_view(l->view->definition)) {
    LLVMValueRef addr = LLVMBuildGEP2(cg->builder, l->element, l->data, &index, 1, "copy.aos.element");
    if (value) LLVMBuildStore(cg->builder, value, addr);
    else value = LLVMBuildLoad2(cg->builder, l->element, addr, "copy.aos.value");
    return value;
  }
  LLVMValueRef base = l->data;
  LLVMTypeRef t = LLVMTypeOf(index);
  unsigned width = l->view->definition->view_block_width;
  if (width) {
    LLVMValueRef block = LLVMBuildUDiv(cg->builder, index, LLVMConstInt(t, width, false), "copy.block");
    LLVMValueRef offset = LLVMBuildMul(cg->builder, block, l->stride, "copy.block.offset");
    base = LLVMBuildGEP2(cg->builder, codegen_type(cg, TYPE_U8), base, &offset, 1, "copy.block.base");
    index = LLVMBuildAnd(cg->builder, index, LLVMConstInt(t, width - 1, false), "copy.lane");
  }
  if (l->block) {
    if (value) codegen_record_scatter(cg, l->block, l->record, base, index, value);
    else value = codegen_record_gather(cg, l->block, l->record, base, index);
    return value;
  }
  b8 writing = value != NULL;
  if (!writing) value = LLVMGetUndef(l->record->llvm_type);
  for (unsigned i = 0; i < (unsigned)l->record->definition->field_count; i++) {
    enum TypeKind type = l->record->definition->fields[i].type;
    LLVMValueRef addr = codegen_soa_view_element(cg, type, base, l->columns[i], index);
    if (writing) LLVMBuildStore(cg->builder,
      LLVMBuildExtractValue(cg->builder, value, i, "copy.field"), addr);
    else value = LLVMBuildInsertValue(cg->builder, value,
      LLVMBuildLoad2(cg->builder, codegen_type(cg, type), addr, "copy.field"), i, "copy.record");
  }
  return value;
}

LLVMValueRef codegen_view_copy(struct Codegen* cg, struct Ast* call) {
  struct CompilerArenaMark mark = compiler_arena_mark(cg->scratch);
  struct ViewCopyLayout dst = codegen_view_copy_snapshot(cg, call->call.args[0]);
  struct ViewCopyLayout src = codegen_view_copy_snapshot(cg, call->call.args[1]);
  LLVMTypeRef t = LLVMTypeOf(dst.length);
  LLVMValueRef zero = LLVMConstNull(t);
  LLVMValueRef empty = LLVMBuildICmp(cg->builder, LLVMIntEQ, dst.length, zero, "copy.empty");
  LLVMValueRef equal = LLVMBuildICmp(cg->builder, LLVMIntEQ, dst.length, src.length, "copy.length.equal");
  LLVMValueRef disjoint = LLVMBuildOr(cg->builder,
    LLVMBuildICmp(cg->builder, LLVMIntULE, dst.end, src.address, "copy.before"),
    LLVMBuildICmp(cg->builder, LLVMIntULE, src.end, dst.address, "copy.after"), "copy.disjoint");
  LLVMValueRef same = LLVMConstNull(cg->i1);
  if (dst.view == src.view) same = LLVMBuildAnd(cg->builder,
    LLVMBuildICmp(cg->builder, LLVMIntEQ, dst.address, src.address, "copy.same.address"),
    LLVMBuildICmp(cg->builder, LLVMIntEQ, dst.extent, src.extent, "copy.same.extent"), "copy.same.layout");
  LLVMValueRef noop = LLVMBuildOr(cg->builder, empty, same, "copy.noop");
  LLVMValueRef valid = LLVMBuildAnd(cg->builder, dst.valid, src.valid, "copy.descriptors.valid");
  valid = LLVMBuildAnd(cg->builder, valid, equal, "copy.length.valid");
  valid = LLVMBuildAnd(cg->builder, valid,
    LLVMBuildOr(cg->builder, disjoint, noop, "copy.alias.valid"), "copy.valid");
  LLVMValueRef transfer = LLVMBuildAnd(cg->builder, valid, LLVMBuildNot(cg->builder, noop, "copy.not.noop"), "copy.transfer");
  LLVMBasicBlockRef entry = LLVMGetInsertBlock(cg->builder);
  LLVMValueRef fn = LLVMGetBasicBlockParent(entry);
  LLVMBasicBlockRef loop = LLVMAppendBasicBlockInContext(cg->context, fn, "copy.loop");
  LLVMBasicBlockRef end = LLVMAppendBasicBlockInContext(cg->context, fn, "copy.end");
  LLVMBuildCondBr(cg->builder, transfer, loop, end);
  LLVMPositionBuilderAtEnd(cg->builder, loop);
  LLVMValueRef index = LLVMBuildPhi(cg->builder, t, "copy.index");
  LLVMAddIncoming(index, &zero, &entry, 1);
  LLVMValueRef value = codegen_view_copy_record(cg, &src, index, NULL);
  codegen_view_copy_record(cg, &dst, index, value);
  LLVMValueRef next = LLVMBuildAdd(cg->builder, index, LLVMConstInt(t, 1, false), "copy.next");
  LLVMValueRef done = LLVMBuildICmp(cg->builder, LLVMIntEQ, next, dst.length, "copy.done");
  LLVMBuildCondBr(cg->builder, done, end, loop);
  LLVMAddIncoming(index, &next, &loop, 1);
  LLVMPositionBuilderAtEnd(cg->builder, end);
  compiler_arena_rewind(cg->scratch, mark);
  return valid;
}
