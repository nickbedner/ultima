#include "compiler_native_internal.h"

// Emit an LLVM aggregate value; storing it copies the struct into its destination.
internal LLVMValueRef codegen_union_first(struct Codegen* cg, struct StructField* field, LLVMValueRef value) {
  if (!field->is_pointer && !field->array_length) {
    if (field->type == TYPE_BOOL)
      return LLVMBuildZExt(cg->builder, value, codegen_type(cg, TYPE_U8), "union.bool");
    if (field->type == TYPE_R32 || field->type == TYPE_R64)
      return LLVMBuildBitCast(cg->builder, value, codegen_type(cg,
        field->type == TYPE_R32 ? TYPE_U32 : TYPE_U64), "union.bits");
  }
  return value;
}

void codegen_struct_update(struct Codegen* cg, LLVMValueRef address,
    const char* name, enum AssignOp op, struct Ast* rhs, struct Ast* sig) {
  (void)op;
  if (!sig) { fprintf(stderr, "missing custom compound operator\n"); exit(1); }
  struct CodegenStruct* def = structs_find(cg, name);
  LLVMValueRef args[2];
  args[0] = LLVMBuildLoad2(cg->builder, def->llvm_type, address, "custom.update.old");
  struct Parameter* p = &sig->function.parameters[1];
  args[1] = p->type == TYPE_STRUCT
    ? codegen_struct_expr(cg, rhs, structs_resolve(cg, p->struct_name, p->struct_tagged)->name)
    : codegen_expr(cg, rhs, p->type);
  struct Function* fn = functions_find(cg, sig->function_link_name ? sig->function_link_name : sig->function.name);
  LLVMValueRef result = LLVMBuildCall2(cg->builder, fn->llvm_type, fn->llvm_fn, args, 2, "custom.update");
  LLVMBuildStore(cg->builder, result, address);
}


internal LLVMValueRef codegen_storage_constant(struct Codegen* cg, struct Ast* value,
    enum TypeKind type, struct CodegenStruct* def, i64 shape);

internal LLVMValueRef codegen_designated_path(struct Codegen* cg, LLVMValueRef root,
    enum TypeKind type, struct CodegenStruct* def, i64 shape,
    struct AstDesignator* d, struct Ast* item, b8 constant) {
  unsigned ordinal = d->ordinal - 1, physical = ordinal;
  if (shape > 0) shape = shape_deref(shape);
  else {
    struct StructField* f = &def->definition->fields[ordinal];
    physical = codegen_field_index(def->definition, ordinal);
    type = f->type;
    shape = f->array_length ? f->array_length : shape_pointer(f->is_pointer);
    def = type == TYPE_STRUCT ? structs_resolve(cg, f->struct_name, f->struct_tagged) : NULL;
  }
  LLVMValueRef member;
  if (d->next) {
    LLVMValueRef old = constant ? LLVMGetAggregateElement(root, physical)
      : LLVMBuildExtractValue(cg->builder, root, physical, "designated.parent");
    member = codegen_designated_path(cg, old, type, def, shape, d->next, item, constant);
  } else if (constant) member = codegen_storage_constant(cg, item, type, def, shape);
  else if (shape_is_pointer(shape)) member = codegen_pointer_expr(cg, item);
  else if (shape > 0) member = codegen_inline_array(cg, type, def ? def->name : NULL, shape, item);
  else if (type == TYPE_STRUCT) member = codegen_struct_expr(cg, item, def->name);
  else member = codegen_expr(cg, item, type);
  if (!constant) return LLVMBuildInsertValue(cg->builder, root, member, physical, "designated.init");
  LLVMTypeRef aggregate = LLVMTypeOf(root);
  b8 array = LLVMGetTypeKind(aggregate) == LLVMArrayTypeKind;
  u64 count = array ? LLVMGetArrayLength2(aggregate) : LLVMCountStructElementTypes(aggregate);
  if (count > UINT32_MAX || count > SIZE_MAX / sizeof(LLVMValueRef)) {
    fprintf(stderr, "constant designator parent exceeds compiler addressable range\n"); exit(1);
  }
  struct CompilerArenaMark mark = compiler_arena_mark(cg->scratch);
  LLVMValueRef* members = compiler_storage_alloc(cg->scratch, (size_t)count, sizeof(*members), FALSE);
  for (unsigned i = 0; i < count; i++)
    members[i] = i == physical ? member : LLVMGetAggregateElement(root, i);
  LLVMValueRef result = array ? LLVMConstArray2(LLVMGetElementType(aggregate), members, count)
    : LLVMConstNamedStruct(aggregate, members, (unsigned)count);
  compiler_arena_rewind(cg->scratch, mark);
  return result;
}

internal LLVMValueRef codegen_chained_initializer(struct Codegen* cg, LLVMTypeRef storage,
    enum TypeKind type, struct CodegenStruct* def, i64 shape, struct Ast* expr, b8 constant) {
  LLVMValueRef value = LLVMConstNull(storage);
  for (int i = 0; i < expr->struct_literal.count; i++)
    value = codegen_designated_path(cg, value, type, def, shape,
      expr->struct_literal.designators+i, expr->struct_literal.values[i], constant);
  return value;
}

LLVMValueRef codegen_inline_array(struct Codegen* cg, enum TypeKind type,
    const char* name, i64 length, struct Ast* expr) {
  b8 pointers = shape_is_pointer_array(length);
  LLVMTypeRef element = pointers ? LLVMPointerTypeInContext(cg->context, 0)
    : codegen_declared_type(cg, type, name, TRUE);
  LLVMTypeRef array = codegen_shaped_array(element, length);
  if (expr->kind == AST_ARRAY_LITERAL) {
    struct AstDesignator* d = expr->struct_literal.designators;
    if (designators_have_chain(d, expr->struct_literal.count))
      return codegen_chained_initializer(cg, array, type,
        type == TYPE_STRUCT ? structs_find(cg, name) : NULL, length, expr, FALSE);
    LLVMValueRef value = d ? LLVMConstNull(array) : LLVMGetUndef(array);
    for (int i = 0; i < expr->struct_literal.count; i++) {
      struct Ast* item = expr->struct_literal.values[i];
      LLVMValueRef member = shape_is_multi_array(length) ? codegen_inline_array(cg, type, name, shape_deref(length), item)
        : pointers ? codegen_pointer_expr(cg, item)
        : type == TYPE_STRUCT ? codegen_struct_expr(cg, item, name)
                                               : codegen_expr(cg, item, type);
      value = LLVMBuildInsertValue(cg->builder, value, member, d ? d[i].ordinal - 1 : (unsigned)i, "inline.array.init");
    }
    return value;
  }
  if (expr->kind == AST_IDENT || expr->kind == AST_FIELD || expr->kind == AST_INDEX) {
    struct PlaceType source = codegen_place_type(cg, expr);
    if (source.array_length > 0 && (!pointers || shape_is_pointer_array(source.array_length)))
      return LLVMBuildLoad2(cg->builder, array, codegen_pointer_expr(cg, expr), "inline.array.copy");
  }
  if (expr->kind == AST_CALL && expr->call.signature->function.return_shape > 0)
    return codegen_call(cg, expr);
  LLVMValueRef slot = codegen_alloca(cg, array, "inline.array.fill");
  codegen_array_value(cg, slot, type, name, length, expr);
  return LLVMBuildLoad2(cg->builder, array, slot, "inline.array.value");
}

LLVMValueRef codegen_struct_expr(struct Codegen* cg, struct Ast* expr,
                                          const char* struct_name) {
  struct CodegenStruct* expected = structs_find(cg, struct_name);
  if (!expected) { fprintf(stderr, "unknown struct type\n"); exit(1); }
  if (expr->kind == AST_SWITCH_EXPR) return codegen_switch(cg, expr, expected->llvm_type, struct_name);
  if (expr->kind == AST_STRUCT_LITERAL) {
    struct StructDef* def = expected->definition;
    struct AstDesignator* designators = expr->struct_literal.designators;
    int count = def->is_union ? 1 : def->field_count;
    if (designators_have_chain(designators, expr->struct_literal.count))
      return codegen_chained_initializer(cg, expected->llvm_type, TYPE_STRUCT, expected, 0, expr, FALSE);
    if (!designators && expr->struct_literal.count != count) {
      fprintf(stderr, "struct initializer field count mismatch\n"); exit(1);
    }
    LLVMValueRef value = (def->is_union || designators) ? LLVMConstNull(expected->llvm_type) : LLVMGetUndef(expected->llvm_type);
    for (int i = 0; i < expr->struct_literal.count; i++) {
      unsigned ordinal = designators ? designators[i].ordinal - 1 : (unsigned)i;
      struct StructField* field = &def->fields[ordinal];
      LLVMValueRef member;
      if (field->is_pointer) {
        member = codegen_pointer_expr(cg, expr->struct_literal.values[i]);
      } else if (field->array_length > 0) {
        struct CodegenStruct* nested = field->type == TYPE_STRUCT
          ? structs_resolve(cg, field->struct_name, field->struct_tagged) : NULL;
        member = codegen_inline_array(cg, field->type, nested ? nested->name : NULL,
          field->array_length, expr->struct_literal.values[i]);
      } else if (field->type == TYPE_STRUCT) {
        struct CodegenStruct* nested = structs_resolve(cg,
          field->struct_name, field->struct_tagged);
        member = codegen_struct_expr(cg, expr->struct_literal.values[i], nested->name);
      } else {
        member = codegen_expr(cg, expr->struct_literal.values[i], field->type);
      }
      if (def->is_union) {
        member = codegen_union_first(cg, field, member);
        if (ordinal != 0) {
          // All members start at byte zero. Materialize the complete union
          // before writing the selected member, then load its ABI carrier.
          LLVMValueRef slot = codegen_alloca(cg, expected->llvm_type, "union.init");
          LLVMBuildStore(cg->builder, value, slot);
          LLVMBuildStore(cg->builder, member, slot);
          return LLVMBuildLoad2(cg->builder, expected->llvm_type, slot, "union.init.value");
        }
      }
      value = LLVMBuildInsertValue(cg->builder, value, member,
        def->is_union ? 1U : codegen_field_index(def, ordinal), "struct.init.value");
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
    struct CodegenStruct* storage = codegen_soa_selection(cg, expr);
    if (storage && struct_is_split_view(storage->definition)) {
      value = codegen_soa_view_record(cg, storage, expr, NULL);
    } else if (storage) {
      LLVMValueRef base;
      LLVMValueRef index = codegen_soa_index(cg, expr, &storage, &base);
      value = codegen_record_gather(cg, storage, def, base, index);
    } else value = LLVMBuildLoad2(cg->builder, def->llvm_type,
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

internal LLVMValueRef codegen_storage_constant(struct Codegen* cg, struct Ast* value,
    enum TypeKind type, struct CodegenStruct* def, i64 shape) {
  if ((value->kind == AST_STRUCT_LITERAL || value->kind == AST_ARRAY_LITERAL) &&
      designators_have_chain(value->struct_literal.designators, value->struct_literal.count)) {
    LLVMTypeRef element = shape_is_pointer_array(shape) ? LLVMPointerTypeInContext(cg->context, 0)
      : def ? def->llvm_type : codegen_type(cg, type);
    LLVMTypeRef storage = shape > 0 ? codegen_shaped_array(element, shape) : element;
    return codegen_chained_initializer(cg, storage, type, def, shape, value, TRUE);
  }
  if (shape_is_pointer(shape)) {
    if (value->kind == AST_UNARY)
      return locals_find(cg, value->unary.operand->name)->alloca;
    return LLVMConstNull(LLVMPointerTypeInContext(cg->context, 0));
  }
  if (shape > 0) {
    b8 pointers = shape_is_pointer_array(shape);
    i64 child = shape_deref(shape);
    LLVMTypeRef element = pointers ? LLVMPointerTypeInContext(cg->context, 0) : def ? def->llvm_type : codegen_type(cg, type);
    if (child > 0) element = codegen_shaped_array(element, child);
    shape = shape_array_count(shape);
    LLVMTypeRef array = LLVMArrayType2(element, (u64)shape);
    LLVMValueRef fill = value->kind == AST_ARRAY_LITERAL ? NULL :
      codegen_storage_constant(cg, value, type, def, child);
    if (fill && LLVMIsNull(fill)) return LLVMConstNull(array);
    if ((u64)shape > SIZE_MAX / sizeof(LLVMValueRef)) {
      fprintf(stderr, "constant inline array initializer exceeds compiler addressable range\n"); exit(1);
    }
    struct CompilerArenaMark mark = compiler_arena_mark(cg->scratch);
    LLVMValueRef* elements = compiler_storage_alloc(cg->scratch, (size_t)shape, sizeof(*elements), FALSE);
    struct AstDesignator* d = value->kind == AST_ARRAY_LITERAL ? value->struct_literal.designators : NULL;
    if (d) {
      for (i64 i = 0; i < shape; i++) elements[i] = LLVMConstNull(element);
      for (int i = 0; i < value->struct_literal.count; i++)
        elements[d[i].ordinal - 1] = codegen_storage_constant(cg, value->struct_literal.values[i], type, def, child);
    } else for (i64 i = 0; i < shape; i++) elements[i] = fill ? fill :
      codegen_storage_constant(cg, value->struct_literal.values[i], type, def, child);
    LLVMValueRef result = LLVMConstArray2(element, elements, (u64)shape);
    compiler_arena_rewind(cg->scratch, mark);
    return result;
  }
  if (def) {
    if (def->definition->is_union) {
      unsigned ordinal = value->struct_literal.designators ? value->struct_literal.designators[0].ordinal - 1 : 0;
      struct StructField* field = &def->definition->fields[ordinal];
      LLVMValueRef member = codegen_storage_constant(cg, value->struct_literal.values[0],
        field->type, NULL, shape_pointer(field->is_pointer));
      member = codegen_union_first(cg, field, member);
      LLVMValueRef tail = LLVMConstNull(def->union_tail);
      if (ordinal && !field->is_pointer) {
        // Numeric members are serialized according to the target byte order,
        // not the compiler host's. Only the carrier and at most seven tail
        // bytes can contain nonzero bits for a scalar of at most 64 bits.
        LLVMTypeRef carrier = LLVMStructGetTypeAtIndex(def->llvm_type, 1);
        unsigned first_bytes = LLVMGetIntTypeWidth(carrier) / 8;
        unsigned member_bytes = LLVMGetIntTypeWidth(LLVMTypeOf(member)) / 8;
        u64 bits = LLVMConstIntGetZExtValue(member), first_bits = 0;
        unsigned char extra[8] = {0};
        b8 little = LLVMByteOrder(cg->target_data) == LLVMLittleEndian;
        b8 nonzero_tail = FALSE;
        for (unsigned i = 0; i < member_bytes; i++) {
          unsigned char byte = (unsigned char)(bits >> (8 * (little ? i : member_bytes - 1 - i)));
          if (i < first_bytes)
            first_bits |= (u64)byte << (8 * (little ? i : first_bytes - 1 - i));
          else { extra[i - first_bytes] = byte; nonzero_tail |= byte != 0; }
        }
        member = LLVMConstInt(carrier, first_bits, false);
        if (nonzero_tail) {
          u64 n = LLVMGetArrayLength2(def->union_tail);
          if (n > SIZE_MAX) { fprintf(stderr, "union constant exceeds compiler addressable range\n"); exit(1); }
          struct CompilerArenaMark mark = compiler_arena_mark(cg->scratch);
          char* bytes = compiler_storage_alloc(cg->scratch, (size_t)n, 1, TRUE);
          memcpy(bytes, extra, member_bytes - first_bytes);
          tail = LLVMConstStringInContext2(cg->context, bytes, (size_t)n, true);
          compiler_arena_rewind(cg->scratch, mark);
        }
      }
      LLVMValueRef storage[3] = {LLVMConstNull(def->union_anchor), member, tail};
      return LLVMConstNamedStruct(def->llvm_type, storage, 3);
    }
    int count = def->definition->field_count;
    struct CompilerArenaMark mark = compiler_arena_mark(cg->scratch);
    unsigned physical_count = LLVMCountStructElementTypes(def->llvm_type);
    LLVMValueRef* members = compiler_storage_alloc(cg->scratch, physical_count, sizeof(*members), FALSE);
    struct AstDesignator* designators = value->struct_literal.designators;
    if (designators || physical_count != (unsigned)count)
      for (unsigned i = 0; i < physical_count; i++)
        members[i] = LLVMConstNull(LLVMStructGetTypeAtIndex(def->llvm_type, i));
    for (int i = 0; i < value->struct_literal.count; i++) {
      unsigned ordinal = designators ? designators[i].ordinal - 1 : (unsigned)i;
      struct StructField* field = &def->definition->fields[ordinal];
      struct CodegenStruct* nested = field->type == TYPE_STRUCT
        ? structs_resolve(cg, field->struct_name, field->struct_tagged) : NULL;
      members[codegen_field_index(def->definition, ordinal)] = codegen_storage_constant(cg, value->struct_literal.values[i],
        field->type, nested, field->array_length ? field->array_length : shape_pointer(field->is_pointer));
    }
    LLVMValueRef constant = LLVMConstNamedStruct(def->llvm_type, members, physical_count);
    compiler_arena_rewind(cg->scratch, mark);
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

void codegen_persistent(struct Codegen* cg, struct Ast* stmt) {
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
  b8 pointers = shape_is_pointer_array(shape);
  i64 count = shape_array_count(shape);
  LLVMTypeRef element = (shape_is_pointer(shape) || pointers) ? LLVMPointerTypeInContext(cg->context, 0)
    : def ? def->llvm_type : codegen_type(cg, type);
  LLVMTypeRef storage_type = shape > 0 ? codegen_shaped_array(element, shape) : element;
  LLVMValueRef initializer;
  if (shape_is_multi_array(shape) || (shape > 0 && value && value->kind == AST_ARRAY_LITERAL && value->struct_literal.designators)) {
    initializer = codegen_storage_constant(cg, value, type, def, shape);
  } else if (shape > 0) {
    b8 literal = value && value->kind == AST_ARRAY_LITERAL;
    LLVMValueRef fill = value && !literal ? codegen_storage_constant(cg, value, type, def, pointers ? ARRAY_RAW_POINTER : 0) : NULL;
    if (fill && LLVMIsNull(fill)) {
      initializer = LLVMConstNull(storage_type);
    } else {
      if ((u64)count > SIZE_MAX / sizeof(LLVMValueRef)) {
        fprintf(stderr, "constant array initializer exceeds compiler addressable range\n"); exit(1);
      }
      struct CompilerArenaMark mark = compiler_arena_mark(cg->scratch);
      LLVMValueRef* values = compiler_storage_alloc(cg->scratch, (size_t)count, sizeof(*values), FALSE);
      for (i64 i = 0; i < count; i++)
        values[i] = fill ? fill : codegen_storage_constant(cg, (literal ? value->struct_literal.values[i] : stmt->array_decl.values[i]), type, def, pointers ? ARRAY_RAW_POINTER : 0);
      initializer = LLVMConstArray2(element, values, (u64)count);
      compiler_arena_rewind(cg->scratch, mark);
    }
  } else {
    initializer = codegen_storage_constant(cg, value, type, def, shape);
  }
  // LLVM uniquifies this private symbol for each declaration, including shadowed locals.
  // Use an assembler-safe name for direct Intel memory operands.
  LLVMValueRef slot = LLVMAddGlobal(cg->mod, storage_type, ".ultima.storage");
  LLVMSetLinkage(slot, LLVMInternalLinkage);
  LLVMSetInitializer(slot, initializer);
  if (stmt->thread_local_storage) LLVMSetThreadLocal(slot, 1);
  unsigned align = LLVMABIAlignmentOfType(cg->target_data, storage_type);
  if (stmt->explicit_alignment > align) {
    align = stmt->explicit_alignment;
    LLVMSetAlignment(slot, align);
  }
  if (cg->debug.builder && align <= UINT32_MAX / 8)
    compiler_debug_storage(&cg->debug, slot, name,
      codegen_debug_type(cg, type, def ? def->name : NULL, TRUE, shape, FALSE),
      stmt->span, cg->debug.function_scope, align * 8);
  locals_put(cg, name, slot, type);
  struct Local* local = locals_at(cg, cg->locals_count - 1);
  local->array_length = shape;
  local->borrowed = shape_is_pointer(shape);
  local->struct_name = def ? def->name : NULL;
}

LLVMValueRef codegen_const_storage(struct Codegen* cg, struct Local* local) {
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
    struct CompilerArenaMark mark = compiler_arena_mark(cg->scratch);
    LLVMValueRef* values = compiler_storage_alloc(cg->scratch, (size_t)length, sizeof(*values), FALSE);
    for (i64 i = 0; i < length; i++)
      values[i] = codegen_storage_constant(cg, expr->struct_literal.values[i], type, def, 0);
    initializer = LLVMConstArray2(element, values, (u64)length);
    compiler_arena_rewind(cg->scratch, mark);
  } else initializer = codegen_storage_constant(cg, expr, type, def, 0);
  LLVMValueRef slot = LLVMAddGlobal(cg->mod, storage, "$const.aggregate");
  LLVMSetLinkage(slot, LLVMPrivateLinkage);
  LLVMSetGlobalConstant(slot, true);
  LLVMSetInitializer(slot, initializer);
  local->alloca = slot;
  return slot;
}

void codegen_const_decl(struct Codegen* cg, struct Ast* stmt) {
  if (!stmt->var_decl.constant_data) {
    struct Ast* value = stmt->var_decl.value;
    if (cg->debug.builder && value && value->kind == AST_COMPTIME_VALUE) {
      enum TypeKind type = stmt->var_decl.type;
      compiler_debug_constant(&cg->debug, cg->builder, stmt->var_decl.name, type,
        codegen_debug_type(cg, type, NULL, FALSE, ARRAY_SCALAR, FALSE),
        value->comptime.bits, stmt->span);
    }
    return;
  }
  locals_put(cg, stmt->var_decl.name, NULL, stmt->var_decl.type);
  struct Local* local = locals_at(cg, cg->locals_count - 1);
  local->array_length = stmt->var_decl.length;
  local->struct_name = stmt->var_decl.struct_name;
  local->const_decl = stmt;
}

// Copy complete array storage, or evaluate the fill expression once and
// broadcast it in a loop. Do not unroll large arrays into thousands of stores.
void codegen_array_value(struct Codegen* cg, LLVMValueRef dest,
    enum TypeKind type, const char* struct_name, i64 length, struct Ast* expr) {
  b8 pointers = shape_is_pointer_array(length);
  i64 count = shape_array_count(length);
  LLVMTypeRef element = pointers ? LLVMPointerTypeInContext(cg->context, 0)
    : codegen_declared_type(cg, type, struct_name, TRUE);
  if (!pointers && expr->kind == AST_CALL && expr->call.signature->function.return_shape > 0) {
    LLVMBuildStore(cg->builder, codegen_call(cg, expr), dest);
    return;
  }
  if (expr->kind == AST_ARRAY_LITERAL &&
      (pointers || type == TYPE_STRUCT || shape_is_multi_array(length) || expr->struct_literal.designators)) {
    LLVMBuildStore(cg->builder, codegen_inline_array(cg, type, struct_name, length, expr), dest);
    return;
  }
  if (expr->kind == AST_ARRAY_LITERAL) {
    struct CompilerArenaMark mark = compiler_arena_mark(cg->scratch);
    LLVMValueRef* values = compiler_storage_alloc(cg->scratch, (size_t)length, sizeof(*values), FALSE);
    struct CodegenStruct* def = type == TYPE_STRUCT ? structs_find(cg, struct_name) : NULL;
    for (i64 i = 0; i < length; i++) values[i] = codegen_storage_constant(cg, expr->struct_literal.values[i], type, def, 0);
    LLVMBuildStore(cg->builder, LLVMConstArray2(element, values, (u64)count), dest);
    compiler_arena_rewind(cg->scratch, mark);
    return;
  }
  if (expr->kind == AST_IDENT) {
    struct Local* source = locals_find(cg, expr->name);
    if (source && source->array_length && (!pointers || shape_is_pointer_array(source->array_length))) {
      LLVMValueRef bytes = LLVMSizeOf(codegen_shaped_array(element, length));
      LLVMBuildMemMove(cg->builder, dest, 1, codegen_array_base(cg, source), 1, bytes);
      return;
    }
  }
  if (expr->kind == AST_FIELD || expr->kind == AST_INDEX) {
    struct PlaceType source = codegen_place_type(cg, expr);
    if (source.array_length > 0 && (!pointers || shape_is_pointer_array(source.array_length))) {
      LLVMValueRef bytes = LLVMSizeOf(codegen_shaped_array(element, length));
      LLVMBuildMemMove(cg->builder, dest, 1, codegen_pointer_expr(cg, expr), 1, bytes);
      return;
    }
  }
  count = shape_array_total(length);
  LLVMValueRef value = pointers ? codegen_pointer_expr(cg, expr) : type == TYPE_STRUCT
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
    LLVMConstInt(cg->i64, (u64)count, false), "fill.done");
  LLVMBuildCondBr(cg->builder, done, end, loop);
  LLVMAddIncoming(index, &next, &loop, 1);
  LLVMPositionBuilderAtEnd(cg->builder, end);
}

// Gather a logical record from either split representation, using the
// caller's bounded loop index (no redundant dynamic bounds checks).
internal LLVMValueRef codegen_split_read(struct Codegen* cg, struct CodegenStruct* storage,
    struct CodegenStruct* record, LLVMValueRef base, LLVMValueRef index) {
  struct CodegenStruct* columns = storage;
  LLVMValueRef lane = index;
  if (struct_is_native_aosoa(storage->definition) || struct_is_component_aosoa(storage->definition)) {
    columns = structs_find(cg, storage->definition->fields[0].struct_name);
    base = codegen_aosoa_block(cg, storage, columns, base, index, &lane);
  }
  return codegen_record_gather(cg, columns, record, base, lane);
}

// Initialize a split layout from an AoS array, another split layout, or a
// single evaluated record. Emit a bounded loop rather than unrolled IR.
void codegen_soa_initialize(struct Codegen* cg, struct CodegenStruct* storage,
    LLVMValueRef dest, struct Ast* init, u8 mode) {
  b8 components = struct_is_component_aosoa(storage->definition);
  b8 blocked = struct_is_native_aosoa(storage->definition) || components;
  const char* name = components ? component_aosoa_record_tag(storage->definition)
    : blocked ? aosoa_record_tag(storage->definition) : soa_record_tag(storage->definition);
  struct CodegenStruct* record = structs_find(cg, name);
  i64 length = blocked ? storage->definition->aosoa_count : storage->definition->fields[0].array_length;
  struct CodegenStruct* columns = blocked ? structs_find(cg, storage->definition->fields[0].struct_name) : storage;
  LLVMValueRef source = NULL, value = NULL;
  struct CodegenStruct* source_layout = NULL;
  if (mode == SPLIT_INIT_LAYOUT) {
    struct Local* local = locals_find(cg, init->name);
    source_layout = structs_find(cg, local->struct_name);
    source = codegen_array_base(cg, local);
  } else if (mode == SPLIT_INIT_ARRAY) {
    if (init->kind == AST_IDENT) source = codegen_array_base(cg, locals_find(cg, init->name));
    else {
      // Folded constant arrays need backing storage for indexed loads.
      source = codegen_local_alloca(cg, LLVMArrayType2(record->llvm_type, (u64)length), "soa.source", 0);
      codegen_array_value(cg, source, TYPE_STRUCT, name, length, init);
    }
  } else value = codegen_struct_expr(cg, init, name);
  // The final physical block may contain unused lanes. They start at zero;
  // the bounded scatter below writes only logical records.
  if (blocked) LLVMBuildStore(cg->builder, LLVMConstNull(storage->llvm_type), dest);
  LLVMBasicBlockRef entry = LLVMGetInsertBlock(cg->builder);
  LLVMValueRef fn = LLVMGetBasicBlockParent(entry);
  LLVMBasicBlockRef loop = LLVMAppendBasicBlockInContext(cg->context, fn, "soa.init");
  LLVMBasicBlockRef end = LLVMAppendBasicBlockInContext(cg->context, fn, "soa.init.end");
  LLVMBuildBr(cg->builder, loop);
  LLVMPositionBuilderAtEnd(cg->builder, loop);
  LLVMValueRef index = LLVMBuildPhi(cg->builder, cg->i64, "soa.init.index");
  LLVMValueRef zero = LLVMConstInt(cg->i64, 0, false);
  LLVMAddIncoming(index, &zero, &entry, 1);
  if (mode == SPLIT_INIT_LAYOUT) {
    value = codegen_split_read(cg, source_layout, record, source, index);
  } else if (mode == SPLIT_INIT_ARRAY) {
    LLVMValueRef item = LLVMBuildGEP2(cg->builder, record->llvm_type, source, &index, 1, "soa.source.item");
    value = LLVMBuildLoad2(cg->builder, record->llvm_type, item, "soa.source.record");
  }
  LLVMValueRef block_base = dest, lane = index;
  if (blocked) block_base = codegen_aosoa_block(cg, storage, columns, dest, index, &lane);
  codegen_record_scatter(cg, columns, record, block_base, lane, value);
  LLVMValueRef next = LLVMBuildAdd(cg->builder, index, LLVMConstInt(cg->i64, 1, false), "soa.init.next");
  LLVMValueRef done = LLVMBuildICmp(cg->builder, LLVMIntEQ, next,
    LLVMConstInt(cg->i64, (u64)length, false), "soa.init.done");
  LLVMBuildCondBr(cg->builder, done, end, loop);
  LLVMAddIncoming(index, &next, &loop, 1);
  LLVMPositionBuilderAtEnd(cg->builder, end);
}

// Gather a fixed SoA collection into independent, contiguous AoS records.
void codegen_soa_to_aos(struct Codegen* cg, LLVMValueRef dest,
    struct CodegenStruct* record, i64 length, struct Ast* init) {
  struct Local* source = locals_find(cg, init->name);
  struct CodegenStruct* storage = structs_find(cg, source->struct_name);
  LLVMValueRef base = codegen_array_base(cg, source);
  LLVMBasicBlockRef entry = LLVMGetInsertBlock(cg->builder);
  LLVMValueRef fn = LLVMGetBasicBlockParent(entry);
  LLVMBasicBlockRef loop = LLVMAppendBasicBlockInContext(cg->context, fn, "soa.gather");
  LLVMBasicBlockRef end = LLVMAppendBasicBlockInContext(cg->context, fn, "soa.gather.end");
  LLVMBuildBr(cg->builder, loop);
  LLVMPositionBuilderAtEnd(cg->builder, loop);
  LLVMValueRef index = LLVMBuildPhi(cg->builder, cg->i64, "soa.gather.index");
  LLVMValueRef zero = LLVMConstInt(cg->i64, 0, false);
  LLVMAddIncoming(index, &zero, &entry, 1);
  LLVMValueRef value = codegen_split_read(cg, storage, record, base, index);
  LLVMValueRef item = LLVMBuildGEP2(cg->builder, record->llvm_type, dest, &index, 1, "soa.gather.item");
  LLVMBuildStore(cg->builder, value, item);
  LLVMValueRef next = LLVMBuildAdd(cg->builder, index, LLVMConstInt(cg->i64, 1, false), "soa.gather.next");
  LLVMValueRef done = LLVMBuildICmp(cg->builder, LLVMIntEQ, next,
    LLVMConstInt(cg->i64, (u64)length, false), "soa.gather.done");
  LLVMBuildCondBr(cg->builder, done, end, loop);
  LLVMAddIncoming(index, &next, &loop, 1);
  LLVMPositionBuilderAtEnd(cg->builder, end);
}
