#include "compiler_native_internal.h"
#include "integer.h"
#include "numeric.h"

internal void codegen_stmt_impl(struct Codegen* cg, struct Ast* stmt);
void codegen_stmt(struct Codegen* cg, struct Ast* stmt) {
  if (!cg->debug.builder) { codegen_stmt_impl(cg, stmt); return; }
  LLVMMetadataRef previous = LLVMGetCurrentDebugLocation2(cg->builder);
  compiler_debug_location(&cg->debug, cg->builder, stmt->span);
  codegen_stmt_impl(cg, stmt);
  LLVMSetCurrentDebugLocation2(cg->builder, previous);
}

// Emit a cleanup edge without mutating the lexical registration stack. Other
// CFG paths still need the same registrations. No runtime stack is required.
void codegen_emit_defers(struct Codegen* cg, struct CodegenDefer* stop) {
  size_t old_visible = cg->cleanup_visible_plus_one;
  LLVMMetadataRef old_scope = cg->debug.scope;
  for (struct CodegenDefer* d = cg->defers; d != stop; d = d->previous) {
    cg->cleanup_visible_plus_one = (size_t)d->visible_count + 1;
    cg->debug.scope = d->debug_scope;
    codegen_stmt(cg, d->action);
  }
  cg->debug.scope = old_scope;
  cg->cleanup_visible_plus_one = old_visible;
}

// Each block has a local symbol scope. The storage instructions remain in
// their LLVM basic blocks, but local names are invisible outside the block.
internal void codegen_block(struct Codegen* cg, struct Ast* block) {
  struct CodegenDefer* cleanup_stop = cg->defers;
  int previous_count = cg->locals_count;
  int previous_scope_start = cg->scope_start;
  cg->scope_start = previous_count;
  LLVMMetadataRef old_location = NULL, old_scope = NULL;
  if (cg->debug.builder) {
    old_location = LLVMGetCurrentDebugLocation2(cg->builder);
    old_scope = compiler_debug_enter_scope(&cg->debug, cg->builder, block->span);
  }

  for (int i = 0; i < block->block.count; i++) {
    if (LLVMGetBasicBlockTerminator(LLVMGetInsertBlock(cg->builder)))
      break;

    codegen_stmt(cg, block->block.statements[i]);
  }

  if (!LLVMGetBasicBlockTerminator(LLVMGetInsertBlock(cg->builder)))
    codegen_emit_defers(cg, cleanup_stop);
  cg->defers = cleanup_stop;
  locals_restore(cg, previous_count);
  cg->scope_start = previous_scope_start;
  if (cg->debug.builder) {
    cg->debug.scope = old_scope;
    LLVMSetCurrentDebugLocation2(cg->builder, old_location);
  }
}

// A bare if/while body also has its own lexical scope. Braced bodies already
// handle their own scope; an extra boundary here is harmless and consistent.
internal void codegen_scoped_stmt(struct Codegen* cg, struct Ast* stmt) {
  struct CodegenDefer* cleanup_stop = cg->defers;
  int previous_count = cg->locals_count;
  int previous_scope_start = cg->scope_start;
  cg->scope_start = previous_count;
  LLVMMetadataRef old_location = NULL, old_scope = NULL;
  if (cg->debug.builder) {
    old_location = LLVMGetCurrentDebugLocation2(cg->builder);
    old_scope = compiler_debug_enter_scope(&cg->debug, cg->builder, stmt->span);
  }

  codegen_stmt(cg, stmt);

  if (!LLVMGetBasicBlockTerminator(LLVMGetInsertBlock(cg->builder)))
    codegen_emit_defers(cg, cleanup_stop);
  cg->defers = cleanup_stop;
  locals_restore(cg, previous_count);
  cg->scope_start = previous_scope_start;
  if (cg->debug.builder) {
    cg->debug.scope = old_scope;
    LLVMSetCurrentDebugLocation2(cg->builder, old_location);
  }
}

// LLVM loop IDs are self-referential metadata nodes, attached to the backedge.
internal LLVMMetadataRef codegen_loop_property(struct Codegen* cg, const char* name,
    LLVMTypeRef type, u32 value) {
  LLVMMetadataRef operands[2] = {LLVMMDStringInContext2(cg->context, name, strlen(name)), NULL};
  if (type) operands[1] = LLVMValueAsMetadata(LLVMConstInt(type, value, false));
  return LLVMMDNodeInContext2(cg->context, operands, type ? 2 : 1);
}

internal void codegen_loop_metadata(struct Codegen* cg, struct Ast* loop, LLVMValueRef branch) {
  if (!loop->loop_unroll && !loop->loop_vectorize) return;
  LLVMMetadataRef operands[4];
  unsigned count = 1;
  operands[0] = LLVMTemporaryMDNode(cg->context, NULL, 0);
  if (loop->loop_unroll == 1)
    operands[count++] = codegen_loop_property(cg, "llvm.loop.unroll.disable", NULL, 0);
  else if (loop->loop_unroll)
    operands[count++] = codegen_loop_property(cg, "llvm.loop.unroll.count", cg->i32, loop->loop_unroll);
  if (loop->loop_vectorize) {
    operands[count++] = codegen_loop_property(cg, "llvm.loop.vectorize.enable", cg->i1, loop->loop_vectorize != 1);
    if (loop->loop_vectorize != 1)
      operands[count++] = codegen_loop_property(cg, "llvm.loop.vectorize.width", cg->i32, loop->loop_vectorize);
  }
  LLVMMetadataRef id = LLVMMDNodeInContext2(cg->context, operands, count);
  LLVMMetadataReplaceAllUsesWith(operands[0], id);
  unsigned kind = LLVMGetMDKindIDInContext(cg->context, "llvm.loop", 9);
  LLVMSetMetadata(branch, kind, LLVMMetadataAsValue(cg->context, id));
}

internal void codegen_loop_backedge(struct Codegen* cg, struct Ast* loop, LLVMBasicBlockRef target) {
  codegen_loop_metadata(cg, loop, LLVMBuildBr(cg->builder, target));
}

LLVMValueRef codegen_switch(struct Codegen* cg, struct Ast* stmt, LLVMTypeRef result_type, const char* result_name) {
  b8 expression = stmt->kind == AST_SWITCH_EXPR;
  LLVMValueRef phi = NULL;
  LLVMValueRef selector = codegen_expr(cg, stmt->switch_stmt.selector, stmt->switch_stmt.type);
  LLVMValueRef fn = LLVMGetBasicBlockParent(LLVMGetInsertBlock(cg->builder));
  LLVMBasicBlockRef selector_end = LLVMGetInsertBlock(cg->builder);
  LLVMBasicBlockRef end = LLVMAppendBasicBlockInContext(cg->context, fn, "switch.end");
  if (expression) {
    LLVMPositionBuilderAtEnd(cg->builder, end);
    phi = LLVMBuildPhi(cg->builder, result_type, "switch.value");
    // Restore the selector's final block (it may itself contain control flow).
    LLVMPositionBuilderAtEnd(cg->builder, selector_end);
  }
  LLVMBasicBlockRef default_block = end;
  struct Ast* list = stmt->switch_stmt.cases;
  unsigned count = 0;
  b8 has_ranges = FALSE;
  for (int i = 0; i < list->block.count; i++) {
    struct Ast* arm = list->block.statements[i];
    if (!arm->switch_case.label_count)
      default_block = LLVMAppendBasicBlockInContext(cg->context, fn, "switch.default");
    for (int k = 0; k < arm->switch_case.label_count; k++) {
      if (arm->switch_case.labels[k].upper) has_ranges = TRUE;
      else count++;
    }
  }
  // Unnamed enum representations are legal. Exhaustive declared-member
  // coverage must not turn an unmatched value into undefined behavior.
  LLVMBasicBlockRef invalid_enum = NULL;
  if (stmt->switch_stmt.enum_exhaustive && default_block == end) {
    invalid_enum = LLVMAppendBasicBlockInContext(cg->context, fn, "switch.enum.invalid");
    default_block = invalid_enum;
  }
  // Check intervals with two comparisons each, then use a native switch
  // for singleton values. No expansion proportional to interval length.
  LLVMBasicBlockRef range_test = LLVMGetInsertBlock(cg->builder);
  LLVMBasicBlockRef singleton_dispatch = range_test;
  if (has_ranges) {
    singleton_dispatch = LLVMAppendBasicBlockInContext(cg->context, fn, "switch.singletons");
    LLVMPositionBuilderAtEnd(cg->builder, singleton_dispatch);
  }
  LLVMValueRef dispatch = LLVMBuildSwitch(cg->builder, selector, default_block, count);
  b8 signed_selector = type_is_signed(type_representation(stmt->switch_stmt.type));
  LLVMBasicBlockRef previous_break = cg->loop_break;
  struct CodegenDefer* previous_break_cleanup = cg->break_cleanup_stop;
  if (!expression) { cg->break_cleanup_stop = cg->defers; cg->loop_break = end; }
  // Keep at most one successor block ready; each body is emitted once.
  LLVMBasicBlockRef block = list->block.count && list->block.statements[0]->switch_case.label_count
    ? LLVMAppendBasicBlockInContext(cg->context, fn, "switch.case") : default_block;
  for (int i = 0; i < list->block.count; i++) {
    struct Ast* arm = list->block.statements[i];
    LLVMBasicBlockRef next_block = end;
    if (i + 1 < list->block.count)
      next_block = list->block.statements[i + 1]->switch_case.label_count
        ? LLVMAppendBasicBlockInContext(cg->context, fn, "switch.case") : default_block;
    if (arm->switch_case.label_count) {
      for (int k = 0; k < arm->switch_case.label_count; k++) {
        struct AstSwitchLabel* entry = &arm->switch_case.labels[k];
        LLVMValueRef lower = LLVMConstInt(LLVMTypeOf(selector), entry->bits, false);
        if (!entry->upper) {
          LLVMAddCase(dispatch, lower, block);
          continue;
        }
        LLVMValueRef upper = LLVMConstInt(LLVMTypeOf(selector), entry->upper_bits, false);
        LLVMBasicBlockRef next = LLVMAppendBasicBlockInContext(cg->context, fn, "switch.range.next");
        LLVMPositionBuilderAtEnd(cg->builder, range_test);
        LLVMValueRef ge = LLVMBuildICmp(cg->builder, signed_selector ? LLVMIntSGE : LLVMIntUGE, selector, lower, "switch.range.ge");
        LLVMValueRef le = LLVMBuildICmp(cg->builder, signed_selector ? LLVMIntSLE : LLVMIntULE, selector, upper, "switch.range.le");
        LLVMValueRef inside = LLVMBuildAnd(cg->builder, ge, le, "switch.range.inside");
        LLVMBuildCondBr(cg->builder, inside, block, next);
        range_test = next;
      }
    }
    LLVMPositionBuilderAtEnd(cg->builder, block);
    if (expression) {
      LLVMValueRef value = result_name
        ? codegen_struct_expr(cg, arm->switch_case.body, result_name)
        : codegen_expr(cg, arm->switch_case.body, stmt->switch_stmt.result_type);
      LLVMBasicBlockRef predecessor = LLVMGetInsertBlock(cg->builder);
      LLVMBuildBr(cg->builder, end);
      LLVMAddIncoming(phi, &value, &predecessor, 1);
    } else {
      codegen_scoped_stmt(cg, arm->switch_case.body);
      if (!LLVMGetBasicBlockTerminator(LLVMGetInsertBlock(cg->builder)))
        LLVMBuildBr(cg->builder, arm->switch_case.fallthrough ? next_block : end);
    }
    block = next_block;
  }
  if (has_ranges) {
    LLVMPositionBuilderAtEnd(cg->builder, range_test);
    LLVMBuildBr(cg->builder, singleton_dispatch);
  }
  if (invalid_enum) {
    LLVMPositionBuilderAtEnd(cg->builder, invalid_enum);
    LLVMValueRef reason = LLVMConstInt(cg->i32, 5, false);
    LLVMBuildCall2(cg->builder, cg->arithmetic_error_type, cg->arithmetic_error_fn, &reason, 1, "");
    LLVMBuildUnreachable(cg->builder);
  }
  cg->loop_break = previous_break;
  cg->break_cleanup_stop = previous_break_cleanup;
  LLVMPositionBuilderAtEnd(cg->builder, end);
  if (!expression && !LLVMGetFirstUse(LLVMBasicBlockAsValue(end))) LLVMBuildUnreachable(cg->builder);
  return phi;
}

internal void codegen_stmt_impl(struct Codegen* cg, struct Ast* stmt) {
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
      LLVMValueRef value = stmt->uninitialized_storage ? NULL : codegen_expr(cg, stmt->var_decl.value, type);
      LLVMValueRef slot = codegen_local_alloca(cg, llvm_type, stmt->var_decl.name, stmt->explicit_alignment);
      if (value) LLVMBuildStore(cg->builder, value, slot);
      locals_put(cg, stmt->var_decl.name, slot, type);
      if (cg->debug.builder)
        compiler_debug_typed_variable(&cg->debug, cg->builder, slot, stmt->var_decl.name,
          codegen_debug_type(cg, type, NULL, FALSE, ARRAY_SCALAR, FALSE), stmt->span, 0);
    } break;

    case AST_STRUCT_VAR_DECL: {
      struct CodegenStruct* def = structs_resolve(cg,
        stmt->struct_var.struct_name, stmt->struct_var.tagged);
      if (!def) { fprintf(stderr, "unknown struct type\n"); exit(1); }
      LLVMValueRef slot = codegen_local_alloca(cg, def->llvm_type, stmt->struct_var.name, stmt->explicit_alignment);
      LLVMValueRef value;
      if (stmt->uninitialized_storage) {
        value = NULL; // Do not touch the automatic storage, including padding.
      } else if (struct_is_component_aosoa(def->definition) && stmt->struct_var.value &&
          stmt->struct_var.split_initializer == SPLIT_INIT_PHYSICAL) {
        value = codegen_struct_expr(cg, stmt->struct_var.value, def->name);
      } else if (struct_is_component_aosoa(def->definition) ||
          struct_is_native_aosoa(def->definition) || struct_is_native_soa(def->definition)) {
        if (stmt->struct_var.value) {
          codegen_soa_initialize(cg, def, slot, stmt->struct_var.value, stmt->struct_var.split_initializer);
          value = NULL;
        } else value = LLVMConstNull(def->llvm_type);
      } else if (stmt->struct_var.value) {
        value = codegen_struct_expr(cg, stmt->struct_var.value, def->name);
      } else {
        struct Ast aggregate = {0};
        aggregate.kind = AST_STRUCT_LITERAL;
        aggregate.struct_literal.values = stmt->struct_var.values;
        aggregate.struct_literal.count = stmt->struct_var.value_count;
        value = codegen_struct_expr(cg, &aggregate, def->name);
      }
      if (value) LLVMBuildStore(cg->builder, value, slot);
      locals_put(cg, stmt->struct_var.name, slot, TYPE_STRUCT);
      locals_at(cg, cg->locals_count - 1)->struct_name = def->name;
      if (cg->debug.builder)
        compiler_debug_typed_variable(&cg->debug, cg->builder, slot, stmt->struct_var.name,
          def->debug_type, stmt->span, 0);
    } break;

    case AST_FIELD_ASSIGN: {
      struct Ast target = {0};
      target.kind = AST_FIELD;
      target.span = stmt->span;
      target.field.base = stmt->field_assign.base;
      target.field.field = stmt->field_assign.field;
      target.field.ordinal = stmt->field_assign.ordinal;
      struct PlaceType field = codegen_place_type(cg, &target);
      if (target.field.ordinal == AST_FIELD_SWIZZLE_ORDINAL) {
        codegen_swizzle_update(cg, &target, field.type, stmt->field_assign.op, stmt->field_assign.value);
        break;
      }
      LLVMValueRef address = codegen_place_address(cg, &target);
      if (stmt->field_assign.op != ASSIGN_SET) {
        if (shape_is_pointer(field.array_length))
          codegen_pointer_update(cg, address, field.type, field.struct_name, field.array_length, stmt->field_assign.op, stmt->field_assign.value);
        else if (field.type == TYPE_STRUCT)
          codegen_struct_update(cg, address, field.struct_name, stmt->field_assign.op, stmt->field_assign.value, stmt->field_assign.custom_update);
        else if (type_is_vector(field.type))
          codegen_vector_update(cg, address, field.type, stmt->field_assign.op, stmt->field_assign.value);
        else
          codegen_component_update(cg, address, field.type, stmt->field_assign.op, stmt->field_assign.value);
        break;
      }
      LLVMValueRef value = field.array_length > 0
        ? codegen_inline_array(cg, field.type, field.struct_name, field.array_length, stmt->field_assign.value)
        : shape_is_pointer(field.array_length)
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
      LLVMTypeRef element_type = shape_is_pointer_array(length) ? LLVMPointerTypeInContext(cg->context, 0)
        : def ? def->llvm_type : codegen_type(cg, element);
      LLVMValueRef slot;
      if (shape_is_pointer(length)) {
        LLVMValueRef value = stmt->uninitialized_storage ? NULL : codegen_pointer_expr(cg, stmt->array_decl.initializer);
        slot = codegen_local_alloca(cg, LLVMPointerTypeInContext(cg->context, 0), stmt->array_decl.name, stmt->explicit_alignment);
        if (value) LLVMBuildStore(cg->builder, value, slot);
      } else {
        LLVMTypeRef array_type = codegen_shaped_array(element_type, length);
        slot = codegen_local_alloca(cg, array_type, stmt->array_decl.name, stmt->explicit_alignment);
        if (stmt->uninitialized_storage) {
          // No initializer stores or memset.
        } else if (stmt->array_decl.soa_initializer) {
          codegen_soa_to_aos(cg, slot, def, length, stmt->array_decl.initializer);
        } else if (stmt->array_decl.initializer) {
          codegen_array_value(cg, slot, element, def ? def->name : NULL,
                              length, stmt->array_decl.initializer);
        } else {
          for (int i = 0; i < stmt->array_decl.value_count; i++) {
            LLVMValueRef value = shape_is_pointer_array(length) ? codegen_pointer_expr(cg, stmt->array_decl.values[i])
              : def ? codegen_struct_expr(cg, stmt->array_decl.values[i], def->name)
              : codegen_expr(cg, stmt->array_decl.values[i], element);
            LLVMValueRef offset = LLVMConstInt(cg->i64, (u64)i, false);
            LLVMValueRef address = LLVMBuildGEP2(cg->builder, element_type,
              slot, &offset, 1, "array.initializer.element");
            LLVMBuildStore(cg->builder, value, address);
          }
        }
      }
      locals_put(cg, stmt->array_decl.name, slot, element);
      locals_at(cg, cg->locals_count - 1)->array_length = length;
      locals_at(cg, cg->locals_count - 1)->borrowed = shape_is_pointer(length);
      if (def) locals_at(cg, cg->locals_count - 1)->struct_name = def->name;
      if (cg->debug.builder)
        compiler_debug_typed_variable(&cg->debug, cg->builder, slot, stmt->array_decl.name,
          codegen_debug_type(cg, element, stmt->array_decl.struct_name,
            stmt->array_decl.tagged, length, FALSE), stmt->span, 0);
    } break;

    case AST_INDEX_ASSIGN: {
      struct Ast target = {0};
      target.kind = AST_INDEX;
      target.span = stmt->span;
      target.index.base = stmt->index_assign.base;
      target.index.offset = stmt->index_assign.offset;
      target.index.explicit_deref = stmt->index_assign.explicit_deref;
      struct PlaceType element = codegen_place_type(cg, &target);
      if (ast_is_split_vector(&target)) {
        LLVMValueRef addresses[4], result;
        enum TypeKind type = element.type;
        codegen_split_vector_addresses(cg, &target, addresses);
        if (stmt->index_assign.op == ASSIGN_SET)
          result = codegen_expr(cg, stmt->index_assign.value, type);
        else {
          enum BinaryOp binary;
          if (!assign_binary_op(stmt->index_assign.op, &binary)) abort();
          LLVMValueRef old = codegen_split_vector_gather(cg, type, addresses);
          if (binary_is_shift(binary))
            result = codegen_vector_shift(cg, old, stmt->index_assign.value, type, binary == BIN_SHIFT_RIGHT);
          else {
            LLVMValueRef rhs = codegen_vector_operand(cg, stmt->index_assign.value, type);
            result = codegen_vector_binary(cg, type, binary, old, rhs);
          }
        }
        for (unsigned i = 0; i < type_vector_lanes(type); i++) {
          LLVMValueRef lane = LLVMBuildExtractElement(cg->builder, result, LLVMConstInt(cg->i32, i, false), "split.scatter");
          LLVMBuildStore(cg->builder, lane, addresses[i]);
        }
        break;
      }
      struct CodegenStruct* storage = codegen_soa_selection(cg, &target);
      if (storage && struct_is_split_view(storage->definition)) {
        codegen_soa_view_record(cg, storage, &target, stmt->index_assign.value);
        break;
      }
      if (storage) {
        LLVMValueRef base;
        LLVMValueRef index = codegen_soa_index(cg, &target, &storage, &base);
        LLVMValueRef record = codegen_struct_expr(cg, stmt->index_assign.value, element.struct_name);
        codegen_record_scatter(cg, storage, structs_find(cg, element.struct_name), base, index, record);
        break;
      }
      LLVMValueRef address = codegen_place_address(cg, &target);
      if (stmt->index_assign.op != ASSIGN_SET) {
        if (shape_is_pointer(element.array_length))
          codegen_pointer_update(cg, address, element.type, element.struct_name, element.array_length, stmt->index_assign.op, stmt->index_assign.value);
        else if (element.type == TYPE_STRUCT)
          codegen_struct_update(cg, address, element.struct_name, stmt->index_assign.op, stmt->index_assign.value, stmt->index_assign.custom_update);
        else if (type_is_vector(element.type))
          codegen_vector_update(cg, address, element.type, stmt->index_assign.op, stmt->index_assign.value);
        else
          codegen_component_update(cg, address, element.type, stmt->index_assign.op, stmt->index_assign.value);
        break;
      }
      LLVMValueRef value = element.array_length > 0
        ? codegen_inline_array(cg, element.type, element.struct_name, element.array_length, stmt->index_assign.value)
        : shape_is_pointer(element.array_length)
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
          result = LLVMBuildGEP2(cg->builder, codegen_pointer_element(cg, local->type, local->struct_name, local->array_length), base, &offset, 1, "pointer.update");
        }
        LLVMBuildStore(cg->builder, result, local->alloca);
        break;
      }
      if (stmt->assign.layout == LAYOUT_ASSIGN_SCATTER || stmt->assign.layout == LAYOUT_ASSIGN_SPLIT) {
        codegen_soa_initialize(cg, structs_find(cg, local->struct_name),
          local->alloca, stmt->assign.value,
          stmt->assign.layout == LAYOUT_ASSIGN_SPLIT ? SPLIT_INIT_LAYOUT : SPLIT_INIT_ARRAY);
        break;
      }
      if (stmt->assign.layout == LAYOUT_ASSIGN_GATHER) {
        codegen_soa_to_aos(cg, codegen_array_base(cg, local),
          structs_find(cg, local->struct_name), local->array_length, stmt->assign.value);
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
          codegen_struct_update(cg, local->alloca, local->struct_name, stmt->assign.op, stmt->assign.value, stmt->assign.custom_update);
          break;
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

      if (type_is_vector(local->type)) {
        codegen_vector_update(cg, local->alloca, local->type, stmt->assign.op, stmt->assign.value);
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

    case AST_DEFER: {
      struct CodegenDefer* d = compiler_storage_alloc(cg->scratch, 1, sizeof(*d), FALSE);
      *d = (struct CodegenDefer){stmt->escape_stmt.body, cg->locals_count, cg->debug.scope, cg->defers};
      cg->defers = d;
    } break;

    case AST_RETURN: {
      if (cg->current_return_type == TYPE_VOID && !cg->current_return_shape) {
        codegen_emit_defers(cg, NULL);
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
        codegen_emit_defers(cg, NULL);
        LLVMBuildRet(cg->builder, value);
      }
    } break;

    case AST_BLOCK:
      codegen_block(cg, stmt);
      break;

    case AST_SWITCH:
      codegen_switch(cg, stmt, NULL, NULL);
      break;

    case AST_WHILE: {
      LLVMValueRef fn = LLVMGetBasicBlockParent(LLVMGetInsertBlock(cg->builder));
      LLVMBasicBlockRef condition_block = LLVMAppendBasicBlockInContext(cg->context, fn, "while.condition");
      LLVMBasicBlockRef body_block = LLVMAppendBasicBlockInContext(cg->context, fn, "while.body");
      LLVMBasicBlockRef end_block = LLVMAppendBasicBlockInContext(cg->context, fn, "while.end");

      // Nested loops override the targets only while generating their body.
      LLVMBasicBlockRef previous_continue = cg->loop_continue;
      struct CodegenDefer* previous_continue_cleanup = cg->continue_cleanup_stop;
      cg->continue_cleanup_stop = cg->defers;
      LLVMBasicBlockRef previous_break = cg->loop_break;
      struct CodegenDefer* previous_break_cleanup = cg->break_cleanup_stop;
      cg->break_cleanup_stop = cg->defers;
      b8 post_test = stmt->while_stmt.post_test;
      // Pre-test annotated loops need a latch; post-test loops already have
      // a single conditional backedge, and continue goes to the condition.
      LLVMBasicBlockRef latch = !post_test && (stmt->loop_unroll || stmt->loop_vectorize)
        ? LLVMAppendBasicBlockInContext(cg->context, fn, "while.latch") : condition_block;
      cg->loop_continue = latch;
      cg->loop_break = end_block;

      // Do-while enters its body unconditionally; ordinary while tests first.
      LLVMBuildBr(cg->builder, post_test ? body_block : condition_block);

      LLVMPositionBuilderAtEnd(cg->builder, condition_block);
      LLVMValueRef condition = codegen_expr(cg, stmt->while_stmt.condition, TYPE_BOOL);
      LLVMValueRef branch = LLVMBuildCondBr(cg->builder, condition, body_block, end_block);
      if (post_test) codegen_loop_metadata(cg, stmt, branch);

      LLVMPositionBuilderAtEnd(cg->builder, body_block);
      codegen_scoped_stmt(cg, stmt->while_stmt.body);

      // A break, continue, or return already terminated the current block.
      if (!LLVMGetBasicBlockTerminator(LLVMGetInsertBlock(cg->builder)))
        LLVMBuildBr(cg->builder, latch);
      if (latch != condition_block) {
        LLVMPositionBuilderAtEnd(cg->builder, latch);
        codegen_loop_backedge(cg, stmt, condition_block);
      }

      cg->loop_continue = previous_continue;
      cg->continue_cleanup_stop = previous_continue_cleanup;
      cg->loop_break = previous_break;
      cg->break_cleanup_stop = previous_break_cleanup;
      LLVMPositionBuilderAtEnd(cg->builder, end_block);
    } break;

    case AST_FOR: {
      int previous_count = cg->locals_count;
      int previous_scope_start = cg->scope_start;
      cg->scope_start = previous_count;
      LLVMMetadataRef old_location = NULL, old_scope = NULL;
      if (cg->debug.builder) {
        old_location = LLVMGetCurrentDebugLocation2(cg->builder);
        old_scope = compiler_debug_enter_scope(&cg->debug, cg->builder, stmt->span);
      }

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
      struct CodegenDefer* previous_continue_cleanup = cg->continue_cleanup_stop;
      cg->continue_cleanup_stop = cg->defers;
      LLVMBasicBlockRef previous_break = cg->loop_break;
      struct CodegenDefer* previous_break_cleanup = cg->break_cleanup_stop;
      cg->break_cleanup_stop = cg->defers;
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
      codegen_loop_backedge(cg, stmt, condition_block);

      cg->loop_continue = previous_continue;
      cg->continue_cleanup_stop = previous_continue_cleanup;
      cg->loop_break = previous_break;
      cg->break_cleanup_stop = previous_break_cleanup;
      locals_restore(cg, previous_count);
      cg->scope_start = previous_scope_start;
      if (cg->debug.builder) {
        cg->debug.scope = old_scope;
        LLVMSetCurrentDebugLocation2(cg->builder, old_location);
      }
      LLVMPositionBuilderAtEnd(cg->builder, end_block);
    } break;

    case AST_LOOP_LABEL: {
      LLVMValueRef fn = LLVMGetBasicBlockParent(LLVMGetInsertBlock(cg->builder));
      LLVMBasicBlockRef end = LLVMAppendBasicBlockInContext(cg->context, fn, "escape.end");
      struct CodegenEscapeScope scope = {stmt->escape_stmt.name, end, cg->escape_scope, cg->defers};
      cg->escape_scope = &scope;
      codegen_stmt(cg, stmt->escape_stmt.body);
      cg->escape_scope = scope.previous;
      if (!LLVMGetBasicBlockTerminator(LLVMGetInsertBlock(cg->builder))) LLVMBuildBr(cg->builder, end);
      LLVMPositionBuilderAtEnd(cg->builder, end);
      if (!LLVMGetFirstUse(LLVMBasicBlockAsValue(end))) LLVMBuildUnreachable(cg->builder);
    } break;

    case AST_ESCAPE: {
      struct CodegenEscapeScope* scope = cg->escape_scope;
      while (scope && strcmp(scope->name, stmt->escape_stmt.name) != 0) scope = scope->previous;
      if (!scope) { fprintf(stderr, "invalid escape target\n"); exit(1); }
      codegen_emit_defers(cg, scope->cleanup_stop);
      LLVMBuildBr(cg->builder, scope->end);
    } break;

    case AST_BREAK:
      if (!cg->loop_break) {
        fprintf(stderr, "break outside loop\n");
        exit(1);
      }
      codegen_emit_defers(cg, cg->break_cleanup_stop);
      LLVMBuildBr(cg->builder, cg->loop_break);
      break;

    case AST_CONTINUE:
      if (!cg->loop_continue) {
        fprintf(stderr, "continue outside loop\n");
        exit(1);
      }
      codegen_emit_defers(cg, cg->continue_cleanup_stop);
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
