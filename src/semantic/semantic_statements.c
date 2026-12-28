#include "semantic_internal.h"
#include "integer.h"
#include "numeric.h"
#include "target_options.h"
#include <limits.h>
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>



struct Ast* sem_find_escape_label(struct Semantic* sem, const char* name) {
  for (struct SemanticEscapeScope* scope = sem->escape_scope; scope; scope = scope->previous)
    if (compiler_name_equal(scope->label->escape_stmt.name, name)) return scope->label;
  return NULL;
}

// Order canonical bit patterns without host signed conversions or overflow.
u64 sem_switch_key(enum TypeKind type, u64 bits) {
  u64 bias = type_is_signed(type_representation(type)) ? 1ULL << (ct_width(type) - 1) : 0;
  return (bits & ct_mask(type)) ^ bias;
}

internal b8 sem_switch_endpoint(struct Semantic* sem, struct Ast* label, enum TypeKind type, u64* bits) {
  // @comptime is allowed; ordinary runtime calls and expressions are not.
  if (!sem_check_expr(sem, label, type)) return FALSE;
  if (label->kind == AST_INT)
    *bits = (label->integer_negative ? 0ULL - label->integer_magnitude : label->integer_magnitude) & ct_mask(type);
  else if (label->kind == AST_COMPTIME_VALUE)
    *bits = ct_convert(label->comptime.bits, label->comptime.type, type);
  else return sem_fail(sem, "switch case requires a constant label");
  return TRUE;
}

// Enums permit unnamed representations, so this is coverage of declared
// numeric values only. An unmatched representation needs a checked exit.
internal b8 sem_switch_enum_exhaustive(struct Semantic* sem, enum TypeKind type, struct Ast* list) {
  if (!type_is_enum(type)) return FALSE;
  for (int i = 0; i < list->block.count; i++)
    if (!list->block.statements[i]->switch_case.label_count) return FALSE;
  struct EnumDef* def = sem->enums;
  while (def && def->type != type) def = def->next;
  if (!def || !def->member_count) return FALSE;
  for (int m = 0; m < def->member_count; m++) {
    u64 key = sem_switch_key(type, def->members[m].bits);
    b8 covered = FALSE;
    for (int i = 0; i < list->block.count && !covered; i++) {
      struct Ast* arm = list->block.statements[i];
      for (int k = 0; k < arm->switch_case.label_count; k++) {
        struct AstSwitchLabel* entry = &arm->switch_case.labels[k];
        if (sem_switch_key(type, entry->bits) <= key &&
            key <= sem_switch_key(type, entry->upper_bits)) {
          covered = TRUE;
          break;
        }
      }
    }
    if (!covered) return FALSE;
  }
  return TRUE;
}

b8 sem_switch_labels(struct Semantic* sem, struct Ast* stmt) {
  enum TypeKind type;
  struct Ast* selector = stmt->switch_stmt.selector;
  if (!sem_infer_expr(sem, selector, &type)) return FALSE;
  if (!type_is_integer(type) && !type_is_enum(type))
    return sem_fail(sem, "switch selector must be an integer or enum");
  if (!sem_check_expr(sem, selector, type)) return FALSE;
  stmt->switch_stmt.type = type;
  stmt->switch_stmt.enum_exhaustive = FALSE;
  struct Ast* list = stmt->switch_stmt.cases;
  for (int i = 0; i < list->block.count; i++) {
    struct Ast* arm = list->block.statements[i];
    for (int k = 0; k < arm->switch_case.label_count; k++) {
      struct AstSwitchLabel* entry = &arm->switch_case.labels[k];
      struct Ast* label = entry->expression;
      if (!sem_switch_endpoint(sem, label, type, &entry->bits)) return FALSE;
      entry->upper_bits = entry->bits;
      if (entry->upper && !sem_switch_endpoint(sem, entry->upper, type, &entry->upper_bits)) return FALSE;
      u64 lower = sem_switch_key(type, entry->bits);
      u64 upper = sem_switch_key(type, entry->upper_bits);
      if (lower > upper) {
        sem->active_span = label->span;
        return sem_fail(sem, "switch case range lower endpoint exceeds upper endpoint");
      }
      // Compare canonical inclusive intervals, including earlier labels in this arm.
      for (int j = 0; j <= i; j++) {
        struct Ast* other = list->block.statements[j];
        int limit = j == i ? k : other->switch_case.label_count;
        for (int l = 0; l < limit; l++) {
          struct AstSwitchLabel* previous = &other->switch_case.labels[l];
          if (lower <= sem_switch_key(type, previous->upper_bits) &&
              sem_switch_key(type, previous->bits) <= upper) {
            sem->active_span = label->span;
            return sem_fail(sem, entry->upper || previous->upper
              ? "overlapping switch case ranges or values" : "duplicate switch case value");
          }
        }
      }
    }
  }
  stmt->switch_stmt.enum_exhaustive = sem_switch_enum_exhaustive(sem, type, list);
  return TRUE;
}

b8 sem_check_switch_expr(struct Semantic* sem, struct Ast* expr,
    enum TypeKind type, const char* name) {
  if (type == TYPE_VOID || type == TYPE_INVALID || type_is_callback(type) || (type == TYPE_STRUCT && !name))
    return sem_fail(sem, "invalid switch expression result type");
  if (!sem_switch_labels(sem, expr)) return FALSE;
  struct Ast* list = expr->switch_stmt.cases;
  b8 has_default = FALSE;
  for (int i = 0; i < list->block.count; i++) {
    struct Ast* arm = list->block.statements[i];
    if (!arm->switch_case.label_count) has_default = TRUE;
    if (!(type == TYPE_STRUCT ? sem_check_struct_expr(sem, arm->switch_case.body, name)
                              : sem_check_expr(sem, arm->switch_case.body, type))) return FALSE;
  }
  if (!has_default && !expr->switch_stmt.enum_exhaustive)
    return sem_fail(sem, "switch expression requires default or exhaustive enum coverage");
  expr->switch_stmt.result_type = type;
  return TRUE;
}

// Whole-vector updates use the same operand rules as their binary counterparts.
internal b8 sem_vector_update(struct Semantic* sem, enum TypeKind type,
    enum AssignOp op, struct Ast* value) {
  enum BinaryOp binary;
  if (!assign_binary_op(op, &binary) || !vector_binary_allowed(type, binary))
    return sem_fail(sem, "unsupported vector compound operator");
  enum TypeKind rhs;
  if (!sem_infer_expr(sem, value, &rhs)) return FALSE;
  enum TypeKind element = type_vector_element(type);
  if (binary_is_shift(binary)) {
    if (type_is_vector(rhs)) {
      if (!type_is_integer(type_vector_element(rhs)))
        return sem_fail(sem, "vector shift counts require integers");
      if (type_vector_lanes(type) != type_vector_lanes(rhs))
        return sem_fail(sem, "vector shift counts require matching lane counts");
      return TRUE;
    }
    if (value->kind == AST_COMPTIME_VALUE && type_is_integer(rhs) &&
        (value->comptime.bits & ct_mask(rhs)) >= (u64)type_width(element))
      return sem_fail(sem, "shift count out of range");
    return sem_check_shift_amount(sem, value, rhs, element);
  }
  if (type_is_vector(rhs)) {
    if (type != rhs)
      return sem_fail(sem, "vector operands require identical element types and lane counts");
    return TRUE;
  }
  if (type_is_mask(type) || !type_is_numeric(rhs))
    return sem_fail(sem, "implicit vector broadcast requires a numeric scalar and numeric vector");
  return sem_check_expr(sem, value, element);
}

// All addressable pointer slots use the same element-scaled update rules.
internal b8 sem_pointer_update(struct Semantic* sem, enum TypeKind type,
    i64 shape, enum AssignOp op, struct Ast* value) {
  if (type == TYPE_VOID && shape == ARRAY_RAW_POINTER)
    return sem_fail(sem, "pointer arithmetic requires a complete pointed-to type");
  if (op == ASSIGN_INC || op == ASSIGN_DEC) return TRUE;
  if (op != ASSIGN_ADD && op != ASSIGN_SUB)
    return sem_fail(sem, "invalid pointer update");
  enum TypeKind offset;
  if (!sem_infer_expr(sem, value, &offset)) return FALSE;
  if (!type_is_integer(offset)) return sem_fail(sem, "pointer offset must be an integer");
  return sem_check_expr(sem, value, offset);
}

// Numeric scalar places share the ordinary scalar assignment rules.
internal b8 sem_component_update(struct Semantic* sem, enum TypeKind type,
    enum AssignOp op, struct Ast* value) {
  enum BinaryOp binary;
  if (!type_is_numeric(type)) return sem_fail(sem, "scalar update requires numeric type");
  if (op == ASSIGN_INC || op == ASSIGN_DEC) return TRUE;
  if (!assign_binary_op(op, &binary))
    return sem_fail(sem, "unsupported component compound operator");
  if (binary_is_bitwise(binary) && !type_is_integer(type))
    return sem_fail(sem, "bitwise operators require integers");
  if (binary == BIN_MOD && type_is_float(type))
    return sem_fail(sem, "remainder requires integer operands");
  if (binary_is_shift(binary)) {
    enum TypeKind amount;
    if (!sem_infer_expr(sem, value, &amount)) return FALSE;
    return sem_check_shift_amount(sem, value, amount, type);
  }
  if (type_is_integer(type) && (binary == BIN_DIV || binary == BIN_MOD) &&
      value->kind == AST_INT && !value->integer_magnitude)
    return sem_fail(sem, "division by zero");
  return sem_check_expr(sem, value, type);
}

// Build ordinary loop nodes in the compilation arena. The hidden counter is
// unspellable in source, and the optional public index is a per-iteration copy.
internal struct Ast* iteration_node(struct Semantic* sem, struct Ast* loop, enum ASTKind kind) {
  struct Ast* node = sem_alloc(sem, sizeof(*node));
  node->kind = kind;
  node->span = loop->span;
  return node;
}

internal struct Ast* iteration_ident(struct Semantic* sem, struct Ast* loop, const char* name) {
  struct Ast* node = iteration_node(sem, loop, AST_IDENT);
  node->name = (char*)name;
  return node;
}

internal struct Ast* iteration_integer(struct Semantic* sem, struct Ast* loop, i64 value) {
  struct Ast* node = iteration_node(sem, loop, AST_INT);
  node->int_value = value;
  node->integer_magnitude = (u64)value;
  return node;
}

b8 sem_lower_array_iteration(struct Semantic* sem, struct Ast* loop) {
  struct Ast* source = loop->for_stmt.iteration_source;
  if (!source) return TRUE;
  const char* value = loop->for_stmt.iteration_value;
  const char* index = loop->for_stmt.iteration_index;
  struct Ast* root = source;
  while (root->kind == AST_FIELD) root = root->field.base;
  if (root->kind != AST_IDENT)
    return sem_fail(sem, "Array iteration requires a named array or inline field");
  if (!strcmp(root->name, value) || (index && (!strcmp(root->name, index) || !strcmp(value, index))))
    return sem_fail(sem, "Array iteration source and bindings must have distinct names");
  struct SemanticLocal* local = sem_find_local(sem, root->name);
  if (!local) return sem_fail(sem, "Array iteration requires a named array or inline field");
  // Iterate layout wrappers as logical records, never their physical fields.
  struct StructDef* owner = local->type == TYPE_STRUCT && !local->array_length
    ? sem_find_struct(sem, local->struct_name) : NULL;
  if (source != root && (struct_is_split_layout(owner) || struct_is_any_view(owner)))
    return sem_fail(sem, "Iterate the logical collection, not its physical fields");
  b8 pointer = loop->for_stmt.iteration_pointer;
  if (pointer && local->immutable) return sem_fail(sem, "Pointer iteration requires mutable array storage");
  if (pointer && sem->ct_frame) return sem_fail(sem, "Pointer iteration is runtime-only");
  enum TypeKind type;
  const char* tag;
  i64 length;
  if (!sem_resolve_access(sem, source, &type, &tag, &length, !pointer)) return FALSE;
  if (!length && type == TYPE_STRUCT) {
    struct StructDef* wrapper = sem_find_struct(sem, tag);
    if (wrapper && wrapper->index_field) {
      struct Ast* field = iteration_node(sem, loop, AST_FIELD);
      field->field.base = source;
      field->field.field = wrapper->fields[wrapper->index_field - 1].name;
      source = field;
      if (!sem_resolve_access(sem, source, &type, &tag, &length, !pointer)) return FALSE;
    }
  }
  struct StructDef* collection = !length && type == TYPE_STRUCT ? sem_find_struct(sem, tag) : NULL;
  b8 runtime_view = struct_is_any_view(collection);
  b8 split = struct_is_split_view(collection) || struct_is_split_layout(collection);
  i64 count = 0, element_shape = 0;
  if (runtime_view || split) {
    if (pointer && split)
      return sem_fail(sem, "Pointer iteration requires contiguous records");
    if (runtime_view && sem->ct_frame)
      return sem_fail(sem, "View iteration is runtime-only");
    if (split) {
      type = TYPE_STRUCT;
      tag = runtime_view ? split_view_record_tag(collection) : split_record_tag(collection);
      if (!runtime_view) count = split_record_count(collection);
    } else {
      type = collection->fields[0].type;
      tag = collection->fields[0].struct_name;
    }
  } else if (!length && type_is_vector(type)) {
    // SIMD lanes are values, not independent iteration addresses. Masks in
    // particular have an internal byte representation distinct from bool.
    if (pointer) return sem_fail(sem, "SIMD iteration requires value bindings");
    count = (i64)type_vector_lanes(type);
    type = type_vector_element(type);
    tag = NULL;
  } else {
    if (length <= 0 || shape_is_pointer_array(length))
      return sem_fail(sem, "Array iteration requires a fixed-size array, SIMD value or memory view");
    count = shape_array_count(length);
    element_shape = shape_deref(length);
  }
  if (pointer && shape_is_multi_array(element_shape))
    return sem_fail(sem, "Pointer iteration of multidimensional planes is not supported");
  struct StructDef* def = type == TYPE_STRUCT ? sem_find_struct(sem, tag) : NULL;
  b8 tagged = def ? (def->is_union ? AGGREGATE_UNION : AGGREGATE_STRUCT) : FALSE;
  const char* counter = "$iteration_counter";
  struct Ast* init = iteration_node(sem, loop, AST_VAR_DECL);
  init->var_decl.type = TYPE_USIZE;
  init->var_decl.name = (char*)counter;
  init->var_decl.value = iteration_integer(sem, loop, 0);
  struct Ast* condition = iteration_node(sem, loop, AST_BINARY);
  condition->binary.op = BIN_LESS;
  condition->binary.left = iteration_ident(sem, loop, counter);
  if (runtime_view) {
    // Like an explicit counted loop, read the current accessible length at
    // each condition. Ordinary checked indexing validates each selection.
    struct Ast* extent = iteration_node(sem, loop, AST_FIELD);
    extent->field.base = source;
    extent->field.field = "length";
    condition->binary.right = extent;
  } else condition->binary.right = iteration_integer(sem, loop, count);
  struct Ast* increment = iteration_node(sem, loop, AST_ASSIGN);
  increment->assign.name = (char*)counter;
  increment->assign.op = ASSIGN_INC;
  struct Ast* element = iteration_node(sem, loop, AST_INDEX);
  element->index.base = source;
  element->index.offset = iteration_ident(sem, loop, counter);
  struct Ast* binding;
  if (pointer || element_shape) {
    binding = iteration_node(sem, loop, AST_ARRAY_DECL);
    binding->array_decl.type = type;
    binding->array_decl.struct_name = (char*)tag;
    binding->array_decl.tagged = tagged;
    binding->array_decl.name = (char*)value;
    binding->array_decl.length = pointer
      ? (element_shape ? shape_array_pointer(element_shape) : ARRAY_RAW_POINTER)
      : element_shape;
    if (pointer) {
      struct Ast* address = iteration_node(sem, loop, AST_UNARY);
      address->unary.op = UN_ADDRESS_OF;
      address->unary.operand = element;
      binding->array_decl.initializer = address;
    } else binding->array_decl.initializer = element;
  } else if (def) {
    binding = iteration_node(sem, loop, AST_STRUCT_VAR_DECL);
    binding->struct_var.struct_name = (char*)tag;
    binding->struct_var.tagged = tagged;
    binding->struct_var.name = (char*)value;
    binding->struct_var.value = element;
  } else {
    binding = iteration_node(sem, loop, AST_VAR_DECL);
    binding->var_decl.type = type;
    binding->var_decl.name = (char*)value;
    binding->var_decl.value = element;
  }
  struct Ast* body = iteration_node(sem, loop, AST_BLOCK);
  body->block.count = index ? 3 : 2;
  body->block.statements = sem_alloc(sem, (size_t)body->block.count * sizeof(struct Ast*));
  body->block.statements[0] = binding;
  if (index) {
    struct Ast* public_index = iteration_node(sem, loop, AST_VAR_DECL);
    public_index->var_decl.type = TYPE_USIZE;
    public_index->var_decl.name = (char*)index;
    public_index->var_decl.value = iteration_ident(sem, loop, counter);
    body->block.statements[1] = public_index;
  }
  body->block.statements[body->block.count - 1] = loop->for_stmt.body;
  loop->for_stmt.initializer = init;
  loop->for_stmt.condition = condition;
  loop->for_stmt.increment = increment;
  loop->for_stmt.body = body;
  loop->for_stmt.iteration_source = NULL;
  return TRUE;
}

b8 sem_select_condition(struct Semantic* sem, struct Ast* condition, b8* result) {
  struct Ast folded = {0};
  folded.kind = AST_COMPTIME;
  folded.span = condition->span;
  folded.comptime.operand = condition;
  enum TypeKind type;
  if (!sem_comptime(sem, &folded, &type)) return FALSE;
  sem->active_span = condition->span;
  if (type != TYPE_BOOL) return sem_fail(sem, "@comptime if condition must be bool");
  *result = folded.comptime.bits != 0;
  return TRUE;
}

b8 sem_select_statement(struct Semantic* sem, struct Ast* stmt) {
  b8 selected;
  if (!sem_select_condition(sem, stmt->if_stmt.condition, &selected)) return FALSE;
  struct Ast* branch = selected ? stmt->if_stmt.then_branch : stmt->if_stmt.else_branch;
  if (branch) *stmt = *branch;
  else {
    stmt->kind = AST_BLOCK;
    stmt->block.statements = NULL;
    stmt->block.count = 0;
  }
  return TRUE;
}

// A braced block and an unbraced if/loop body both introduce a scope.
internal b8 sem_check_scoped(struct Semantic* sem, struct Ast* stmt) {
  int previous_count = sem->locals_count;
  int previous_start = sem->scope_start;
  sem->scope_start = previous_count;
  b8 valid = sem_check_stmt(sem, stmt);
  sem_restore_locals(sem, previous_count);
  sem->scope_start = previous_start;
  return valid;
}

b8 sem_check_stmt(struct Semantic* sem, struct Ast* stmt) {
  sem->active_span = stmt->span;
  if (stmt->uninitialized_storage && (stmt->persistent_storage || sem->collecting_globals))
    return sem_fail(sem, "uninitialized storage requires automatic local storage");
  if ((stmt->kind == AST_VAR_DECL || stmt->kind == AST_ARRAY_DECL || stmt->kind == AST_STRUCT_VAR_DECL) &&
      !sem_resolve_alignment(sem, stmt)) return FALSE;
  switch (stmt->kind) {
    case AST_CONST_DECL: return sem_const_decl(sem, stmt);
    case AST_VAR_DECL:
      if (!stmt->uninitialized_storage && (!sem_check_expr(sem, stmt->var_decl.value, stmt->var_decl.type) ||
          !sem_storage_initializer(sem, stmt, stmt->var_decl.value)))
        return FALSE;
      sem->active_span = stmt->span;
      if (!sem_add_local(sem, stmt->var_decl.name, stmt->var_decl.type)) return FALSE;
      sem_local_at(sem, sem->locals_count - 1)->persistent = stmt->persistent_storage;
      sem_local_at(sem, sem->locals_count - 1)->thread_local_storage = stmt->thread_local_storage;
      return TRUE;

    case AST_STRUCT_VAR_DECL: {
      const char* name = stmt->struct_var.struct_name;
      struct StructDef* def = sem_resolve_struct(sem, name, stmt->struct_var.tagged);
      if (!def) return FALSE;
      if ((stmt->persistent_storage || sem->collecting_globals) && sem_contains_view(sem, def))
        return sem_fail(sem, "view currently requires automatic local storage");
      if (stmt->uninitialized_storage && sem_contains_view(sem, def))
        return sem_fail(sem, "uninitialized view descriptors are not supported");
      if (struct_is_split_layout(def)) {
        b8 components = struct_is_component_aosoa(def);
        b8 blocked = struct_is_native_aosoa(def) || components;
        if (stmt->persistent_storage || sem->collecting_globals)
          return sem_fail(sem, blocked ? "AoSoA currently requires automatic local storage" : "SoA currently requires automatic local storage");
        u64 alignment;
        if (sem_element_size(sem, TYPE_STRUCT, def->name, &alignment) >= (u64)PTRDIFF_MAX)
          return sem_fail(sem, blocked ? "AoSoA object size exceeds native addressable range" : "SoA object size exceeds native addressable range");
        struct Ast* init = stmt->struct_var.value;
        stmt->struct_var.split_initializer = SPLIT_INIT_RECORD;
        if (init) {
          const char* record = split_record_tag(def);
          if (!def->field_count) return sem_fail(sem, "cannot initialize an empty split record");
          i64 length = split_record_count(def);
          if (init->kind == AST_IDENT) {
            struct SemanticLocal* source = sem_find_local(sem, init->name);
            struct StructDef* layout = source && source->type == TYPE_STRUCT && !source->array_length
              ? sem_find_struct(sem, source->struct_name) : NULL;
            stmt->struct_var.split_initializer = source && source->array_length ? SPLIT_INIT_ARRAY :
              struct_is_split_layout(layout) ? SPLIT_INIT_LAYOUT : SPLIT_INIT_RECORD;
            // Preserve the existing physical-copy contract for identical
            // component layouts. All other conversions copy logical records.
            if (components && layout == def)
              stmt->struct_var.split_initializer = SPLIT_INIT_PHYSICAL;
            if (stmt->struct_var.split_initializer == SPLIT_INIT_LAYOUT) {
              if (strcmp(record, split_record_tag(layout)) != 0)
                return sem_fail(sem, "split conversion requires matching nominal record types");
              if (length != split_record_count(layout))
                return sem_fail(sem, "split conversion requires matching known lengths");
            }
          }
          // Rechecking a function after constant evaluation may encounter a
          // previously folded AoS identifier rather than the original name.
          if (init->kind == AST_ARRAY_LITERAL)
            stmt->struct_var.split_initializer = SPLIT_INIT_ARRAY;
          if (stmt->struct_var.split_initializer == SPLIT_INIT_ARRAY) {
            if (!sem_check_array_value(sem, init, TYPE_STRUCT, record, length)) return FALSE;
          } else if (stmt->struct_var.split_initializer == SPLIT_INIT_PHYSICAL) {
            if (!sem_check_struct_expr(sem, init, def->name)) return FALSE;
          } else if (stmt->struct_var.split_initializer == SPLIT_INIT_RECORD &&
                     !sem_check_struct_expr(sem, init, record)) return FALSE;
        }
      } else if (stmt->uninitialized_storage) {
        if (struct_is_any_view(def)) return sem_fail(sem, "uninitialized view descriptors are not supported");
      } else if (stmt->struct_var.value) {
        if (!sem_check_struct_expr(sem, stmt->struct_var.value, def->name) ||
            !sem_storage_initializer(sem, stmt, stmt->struct_var.value))
          return FALSE;
      } else {
        if (struct_is_split_view(def)) {
          // Parser synthesizes this empty descriptor; source literals are forbidden.
          if (stmt->struct_var.value_count != 3 || stmt->struct_var.values[0]->kind != AST_NULL)
            return sem_fail(sem, "split view must be bound explicitly");
        }
        if (!sem_check_struct_fields(sem, def,
              stmt->struct_var.values, stmt->struct_var.value_count, NULL))
          return FALSE;
        for (int i = 0; i < stmt->struct_var.value_count; i++)
          if (!sem_storage_initializer(sem, stmt, stmt->struct_var.values[i])) return FALSE;
      }
      sem->active_span = stmt->span;
      if (!sem_add_local(sem, stmt->struct_var.name, TYPE_STRUCT)) return FALSE;
      sem_local_at(sem, sem->locals_count - 1)->struct_name = def->name;
      sem_local_at(sem, sem->locals_count - 1)->persistent = stmt->persistent_storage;
      sem_local_at(sem, sem->locals_count - 1)->thread_local_storage = stmt->thread_local_storage;
      return TRUE;
    }

    case AST_FIELD_ASSIGN: {
      struct Ast target = {0};
      target.kind = AST_FIELD;
      target.span = stmt->span;
      target.field.base = stmt->field_assign.base;
      target.field.field = stmt->field_assign.field;
      enum TypeKind field_type;
      const char* struct_name;
      i64 length;
      if (sem_const_root(sem, &target)) return sem_fail(sem, "cannot modify constant");
      if (!sem_resolve_place(sem, &target, &field_type, &struct_name, &length)) return FALSE;
      if (target.kind == AST_INDEX) {
        struct Ast* rhs = stmt->field_assign.value;
        enum AssignOp op = stmt->field_assign.op;
        memset(&stmt->index_assign, 0, sizeof(stmt->index_assign));
        stmt->kind = AST_INDEX_ASSIGN;
        stmt->index_assign.base = target.index.base;
        stmt->index_assign.offset = target.index.offset;
        stmt->index_assign.value = rhs;
        stmt->index_assign.op = op;
        return sem_check_stmt(sem, stmt);
      }
      stmt->field_assign.ordinal = target.field.ordinal;
      if (target.field.ordinal == AST_FIELD_SWIZZLE_ORDINAL) {
        enum TypeKind base_type; const char* base_name; i64 base_length;
        if (!sem_resolve_place(sem, target.field.base, &base_type, &base_name, &base_length)) return FALSE;
        unsigned indices[4], used = 0;
        unsigned count = type_vector_swizzle(base_type, target.field.field, indices);
        if (base_length || !count) return sem_fail(sem, "invalid swizzle destination");
        for (unsigned i = 0; i < count; i++) {
          unsigned bit = 1u << indices[i];
          if (used & bit) return sem_fail(sem, "swizzle assignment cannot repeat a destination lane");
          used |= bit;
        }
      }
      if (length > 0) {
        enum TypeKind owner_type; const char* owner_name; i64 owner_shape;
        if (!sem_resolve_place(sem, target.field.base, &owner_type, &owner_name, &owner_shape)) return FALSE;
        // Preserve the existing whole-column restrictions for synthesized layouts.
        if (owner_name && owner_name[0] == '$')
          return sem_fail(sem, "whole-array field assignment is not supported for native layout columns");
        if (stmt->field_assign.op != ASSIGN_SET)
          return sem_fail(sem, "whole-array field compound assignment is not supported");
        return sem_check_array_value(sem, stmt->field_assign.value, field_type, struct_name, length);
      }
      if (stmt->field_assign.op != ASSIGN_SET) {
        if (shape_is_pointer(length))
          return sem_pointer_update(sem, field_type, length, stmt->field_assign.op, stmt->field_assign.value);
        if (!length && type_is_numeric(field_type))
          return sem_component_update(sem, field_type, stmt->field_assign.op, stmt->field_assign.value);
        if (stmt->field_assign.op == ASSIGN_INC || stmt->field_assign.op == ASSIGN_DEC)
          return sem_fail(sem, "postfix update requires a numeric scalar or raw pointer");
        if (!length && field_type == TYPE_STRUCT)
          return sem_struct_update(sem, struct_name, stmt->field_assign.op, stmt->field_assign.value,
            &target, &stmt->field_assign.custom_update);
        if (!length && type_is_vector(field_type))
          return sem_vector_update(sem, field_type, stmt->field_assign.op, stmt->field_assign.value);
        return sem_fail(sem, "compound field assignment requires a numeric scalar, vector, custom operator or raw pointer");
      }
      if (shape_is_pointer(length))
        return sem_check_pointer(sem, stmt->field_assign.value, field_type, struct_name, length);
      return field_type == TYPE_STRUCT
        ? sem_check_struct_expr(sem, stmt->field_assign.value, struct_name)
        : sem_check_expr(sem, stmt->field_assign.value, field_type);
    }

    case AST_ARRAY_DECL: {
      if (stmt->array_decl.length_expr) {
        u64 value;
        if (!sem_layout_integer(sem, stmt->array_decl.length_expr, ARRAY_POINTER_TAG - 1,
              "Array length must be a positive representable integer", &value)) return FALSE;
        stmt->array_decl.length = (i64)value;
        stmt->array_decl.length_expr = NULL;
        if (!stmt->uninitialized_storage && !stmt->array_decl.initializer && stmt->array_decl.value_count != stmt->array_decl.length)
          return sem_fail(sem, "Array initializer must have exactly the declared number of values");
      }
      struct StructDef* def = NULL;
      if (stmt->array_decl.type == TYPE_STRUCT) {
        def = sem_resolve_struct(sem,
          stmt->array_decl.struct_name, stmt->array_decl.tagged);
        if (!def) return FALSE;
      }
      if (def && stmt->array_decl.length > 0 && !shape_is_pointer_array(stmt->array_decl.length) &&
          (stmt->persistent_storage || sem->collecting_globals || stmt->uninitialized_storage) &&
          sem_contains_view(sem, def))
        return sem_fail(sem, "embedded views require initialized automatic storage");
      if (shape_is_array_pointer(stmt->array_decl.length) && (stmt->persistent_storage || sem->collecting_globals))
        return sem_fail(sem, "array pointer declarations currently require automatic storage");
      if (!sem_check_array_size(sem, stmt->array_decl.type,
          def ? def->name : NULL, stmt->array_decl.length)) return FALSE;
      stmt->array_decl.soa_initializer = FALSE;
      struct Ast* init = stmt->array_decl.initializer;
      if (init && init->kind == AST_IDENT && stmt->array_decl.length > 0 && !shape_is_pointer_array(stmt->array_decl.length) && !shape_is_multi_array(stmt->array_decl.length)) {
        struct SemanticLocal* source = sem_find_local(sem, init->name);
        struct StructDef* layout = source && source->type == TYPE_STRUCT && !source->array_length
          ? sem_find_struct(sem, source->struct_name) : NULL;
        if (struct_is_split_layout(layout)) {
          if (!def || strcmp(def->name, split_record_tag(layout)) != 0)
            return sem_fail(sem, "SoA conversion requires matching nominal record types");
          if (!layout->field_count || split_record_count(layout) != stmt->array_decl.length)
            return sem_fail(sem, "SoA conversion requires matching known lengths");
          if (stmt->persistent_storage || sem->collecting_globals)
            return sem_fail(sem, "SoA conversion requires automatic array storage");
          stmt->array_decl.soa_initializer = TRUE;
        }
      }
      if (stmt->array_decl.initializer && !stmt->array_decl.soa_initializer) {
        b8 valid = shape_is_pointer(stmt->array_decl.length)
          ? sem_check_pointer(sem, stmt->array_decl.initializer,
              stmt->array_decl.type, def ? def->name : NULL, stmt->array_decl.length)
          : sem_check_array_value(sem, stmt->array_decl.initializer,
              stmt->array_decl.type, def ? def->name : NULL, stmt->array_decl.length);
        if (!valid || !sem_storage_initializer(sem, stmt, stmt->array_decl.initializer)) return FALSE;
      }
      for (int i = 0; i < stmt->array_decl.value_count; i++) {
        b8 valid = shape_is_pointer_array(stmt->array_decl.length)
          ? sem_check_pointer(sem, stmt->array_decl.values[i], stmt->array_decl.type, def ? def->name : NULL, ARRAY_RAW_POINTER)
          : def ? sem_check_struct_expr(sem, stmt->array_decl.values[i], def->name)
          : sem_check_expr(sem, stmt->array_decl.values[i], stmt->array_decl.type);
        if (!valid || !sem_storage_initializer(sem, stmt, stmt->array_decl.values[i])) return FALSE;
      }
      sem->active_span = stmt->span;
      if (!sem_add_array(sem, stmt->array_decl.name,
          stmt->array_decl.type, stmt->array_decl.length)) return FALSE;
      if (def) sem_local_at(sem, sem->locals_count - 1)->struct_name = def->name;
      sem_local_at(sem, sem->locals_count - 1)->persistent = stmt->persistent_storage;
      sem_local_at(sem, sem->locals_count - 1)->thread_local_storage = stmt->thread_local_storage;
      return TRUE;
    }

    case AST_INDEX_ASSIGN: {
      struct Ast target = {0};
      target.kind = AST_INDEX;
      target.span = stmt->span;
      target.index.base = stmt->index_assign.base;
      target.index.offset = stmt->index_assign.offset;
      target.index.explicit_deref = stmt->index_assign.explicit_deref;
      enum TypeKind element;
      const char* struct_name;
      i64 length;
      if (sem_const_root(sem, &target)) return sem_fail(sem, "cannot modify constant");
      b8 setter_handled = FALSE;
      if (!sem_resolve_access_impl(sem, &target, &element, &struct_name, &length, FALSE,
          sem->has_index_setter ? stmt : NULL, &setter_handled)) return FALSE;
      if (setter_handled) return TRUE;
      // Persist a lowered custom subscript on the assignment AST, not just
      // the temporary place used for checking it.
      stmt->index_assign.base = target.index.base;
      stmt->index_assign.offset = target.index.offset;
      stmt->index_assign.explicit_deref = target.index.explicit_deref;
      if (stmt->index_assign.op != ASSIGN_SET) {
        if (shape_is_pointer(length))
          return sem_pointer_update(sem, element, length, stmt->index_assign.op, stmt->index_assign.value);
        if (!length && type_is_numeric(element))
          return sem_component_update(sem, element, stmt->index_assign.op, stmt->index_assign.value);
        if (stmt->index_assign.op == ASSIGN_INC || stmt->index_assign.op == ASSIGN_DEC)
          return sem_fail(sem, "postfix update requires a numeric scalar or raw pointer");
        if (!length && element == TYPE_STRUCT)
          return sem_struct_update(sem, struct_name, stmt->index_assign.op, stmt->index_assign.value,
            &target, &stmt->index_assign.custom_update);
        if (!length && type_is_vector(element))
          return sem_vector_update(sem, element, stmt->index_assign.op, stmt->index_assign.value);
        return sem_fail(sem, "compound index assignment requires a numeric scalar, vector, custom operator or raw pointer");
      }
      if (length > 0) return sem_check_array_value(sem, stmt->index_assign.value, element, struct_name, length);
      if (shape_is_pointer(length))
        return sem_check_pointer(sem, stmt->index_assign.value, element, struct_name, length);
      return element == TYPE_STRUCT
        ? sem_check_struct_expr(sem, stmt->index_assign.value, struct_name)
        : sem_check_expr(sem, stmt->index_assign.value, element);
    }

    case AST_ASSIGN: {
      if (sem->method_owner && !sem_has_lexical_local(sem, stmt->assign.name) &&
          sem_find_field(sem->method_owner, stmt->assign.name)) {
        struct Ast target = {0};
        target.kind = AST_IDENT;
        target.span = stmt->span;
        target.name = stmt->assign.name;
        sem_lower_implicit_field(sem, &target);
        struct Ast* value = stmt->assign.value;
        enum AssignOp op = stmt->assign.op;
        stmt->kind = AST_FIELD_ASSIGN;
        stmt->field_assign.base = target.field.base;
        stmt->field_assign.field = target.field.field;
        stmt->field_assign.value = value;
        stmt->field_assign.ordinal = 0;
        stmt->field_assign.op = op;
        return sem_check_stmt(sem, stmt);
      }
      struct SemanticLocal* local = sem_find_local(sem, stmt->assign.name);
      if (!local)
        return sem_fail(sem, "unknown identifier: %s", stmt->assign.name);
      if (local->immutable) return sem_fail(sem, "cannot modify constant: %s", local->name);
      stmt->assign.layout = LAYOUT_ASSIGN_NONE;
      if (stmt->assign.op == ASSIGN_SET && stmt->assign.value) {
        struct Ast* rhs = stmt->assign.value;
        struct SemanticLocal* source = rhs->kind == AST_IDENT ? sem_find_local(sem, rhs->name) : NULL;
        struct StructDef* dest_layout = local->type == TYPE_STRUCT && !local->array_length
          ? sem_find_struct(sem, local->struct_name) : NULL;
        struct StructDef* source_layout = source && source->type == TYPE_STRUCT && !source->array_length
          ? sem_find_struct(sem, source->struct_name) : NULL;
        // All split layouts share record transfer; identical nominal layouts
        // continue down the physical-copy path below.
        if (struct_is_split_layout(dest_layout)) {
          if ((source && source->array_length) || rhs->kind == AST_ARRAY_LITERAL) {
            if (!sem_check_array_value(sem, rhs, TYPE_STRUCT, split_record_tag(dest_layout),
                split_record_count(dest_layout))) return FALSE;
            stmt->assign.layout = LAYOUT_ASSIGN_SCATTER;
            return TRUE;
          }
          // Same nominal layout retains ordinary physical-copy semantics,
          // including self-assignment and any explicitly written padding lanes.
          if (struct_is_split_layout(source_layout) && dest_layout != source_layout) {
            if (strcmp(split_record_tag(dest_layout), split_record_tag(source_layout)) != 0)
              return sem_fail(sem, "split conversion requires matching nominal record types");
            if (split_record_count(dest_layout) != split_record_count(source_layout))
              return sem_fail(sem, "split conversion requires matching known lengths");
            stmt->assign.layout = LAYOUT_ASSIGN_SPLIT;
            return TRUE;
          }
        }
        if (struct_is_split_layout(source_layout) && local->array_length > 0 && !shape_is_pointer_array(local->array_length) && !shape_is_multi_array(local->array_length)) {
          if (local->type != TYPE_STRUCT || strcmp(local->struct_name, split_record_tag(source_layout)) != 0)
            return sem_fail(sem, "split conversion requires matching nominal record types");
          if (split_record_count(source_layout) != local->array_length)
            return sem_fail(sem, "split conversion requires matching known lengths");
          stmt->assign.layout = LAYOUT_ASSIGN_GATHER;
          return TRUE;
        }
      }
      if (shape_is_pointer(local->array_length)) {
        if (stmt->assign.op == ASSIGN_SET)
          return sem_check_pointer(sem, stmt->assign.value, local->type, local->struct_name, local->array_length);
        return sem_pointer_update(sem, local->type, local->array_length, stmt->assign.op, stmt->assign.value);
      }
      if (local->array_length) {
        if (stmt->assign.op != ASSIGN_SET)
          return sem_fail(sem, "whole-array assignment requires '='");
        return sem_check_array_value(sem, stmt->assign.value, local->type,
                                     local->struct_name, local->array_length);
      }
      if (local->type == TYPE_STRUCT) {
        if (stmt->assign.op != ASSIGN_SET) {
          struct Ast target = {0};
          target.kind = AST_IDENT; target.span = stmt->span; target.name = stmt->assign.name;
          return sem_struct_update(sem, local->struct_name, stmt->assign.op, stmt->assign.value,
            &target, &stmt->assign.custom_update);
        }
        return sem_check_struct_expr(sem, stmt->assign.value, local->struct_name);
      }
      if (type_is_vector(local->type) && stmt->assign.op != ASSIGN_SET)
        return sem_vector_update(sem, local->type, stmt->assign.op, stmt->assign.value);
      if (assign_is_bitwise(stmt->assign.op)) {
        if (!type_is_integer(local->type)) return sem_fail(sem, "bitwise operators require integers");
        if (assign_is_shift(stmt->assign.op)) {
          enum TypeKind amount;
          if (!sem_infer_expr(sem, stmt->assign.value, &amount)) return FALSE;
          return sem_check_shift_amount(sem, stmt->assign.value, amount, local->type);
        }
      }
      if (stmt->assign.op != ASSIGN_SET && !type_is_numeric(local->type))
        return sem_fail(sem, "update requires integer variable: %s", stmt->assign.name);
      if (stmt->assign.op == ASSIGN_MOD && type_is_float(local->type))
        return sem_fail(sem, "remainder requires integer operands");
      if (type_is_integer(local->type) &&
          (stmt->assign.op == ASSIGN_DIV || stmt->assign.op == ASSIGN_MOD) &&
          stmt->assign.value->kind == AST_INT &&
          stmt->assign.value->integer_magnitude == 0) {
        sem->active_span = stmt->assign.value->span;
        return sem_fail(sem, "division by zero");
      }
      if (stmt->assign.value)
        return sem_check_expr(sem, stmt->assign.value, local->type);
      return TRUE;
    }

    case AST_CALL:
      if (!stmt->call.receiver && !stmt->call.indirect && strcmp(stmt->call.callee, "print") == 0) {
        if (stmt->call.arg_count != 1)
          return sem_fail(sem, "print expects one argument");
        enum TypeKind arg_type;
        if (!sem_infer_expr(sem, stmt->call.args[0], &arg_type))
          return FALSE;
        if (type_is_callback(arg_type)) return sem_fail(sem, "cannot print a callback value");
        if (type_is_vector(arg_type)) return sem_fail(sem, "cannot print a vector value; select a lane");
        return sem_check_expr(sem, stmt->call.args[0], arg_type);
      }
      if (!sem_check_call(sem, stmt)) return FALSE;
      if (stmt->call.signature->function.nodiscard) {
        sem->active_span = stmt->span;
        return sem_fail(sem, "cannot discard result of @nodiscard function: %s",
                        stmt->call.callee);
      }
      return TRUE;

    case AST_DEFER:
      if (sem->collecting_globals) return sem_fail(sem, "defer requires a local scope");
      return sem_check_stmt(sem, stmt->escape_stmt.body);

    case AST_RETURN:
      if (sem->return_type == TYPE_VOID && !sem->return_shape) {
        if (stmt->return_value)
          return sem_fail(sem, "void function cannot return a value");
        return TRUE;
      }
      if (!stmt->return_value)
        return sem_fail(sem, "non-void function must return a value");
      if (stmt->return_value->kind == AST_STRUCT_LITERAL &&
          !stmt->return_value->struct_literal.nominal_name &&
          !type_is_vector(stmt->return_value->struct_literal.vector_type) &&
          (sem->return_shape || (sem->return_type != TYPE_STRUCT && !type_is_vector(sem->return_type))))
        return sem_fail(sem, "braced return requires a struct or SIMD value result");
      if (sem->return_shape > 0)
        return sem_check_array_value(sem, stmt->return_value, sem->return_type, sem->return_struct_name, sem->return_shape);
      if (sem->return_shape)
        return sem_check_pointer(sem, stmt->return_value, sem->return_type,
                                 sem->return_struct_name, sem->return_shape);
      if (sem->return_type == TYPE_STRUCT)
        return sem_check_struct_expr(sem, stmt->return_value,
                                     sem->return_struct_name);
      return sem_check_expr(sem, stmt->return_value, sem->return_type);

    case AST_BLOCK: {
      int previous_count = sem->locals_count;
      int previous_start = sem->scope_start;
      sem->scope_start = previous_count;
      for (int i = 0; i < stmt->block.count; i++) {
        if (!sem_check_stmt(sem, stmt->block.statements[i])) {
          sem_restore_locals(sem, previous_count);
          sem->scope_start = previous_start;
          return FALSE;
        }
      }
      sem_restore_locals(sem, previous_count);
      sem->scope_start = previous_start;
      return TRUE;
    }

    case AST_COMPTIME_IF:
      if (!sem_select_statement(sem, stmt)) return FALSE;
      return sem_check_stmt(sem, stmt);
    case AST_IF:
      if (!sem_check_expr(sem, stmt->if_stmt.condition, TYPE_BOOL) ||
          !sem_check_scoped(sem, stmt->if_stmt.then_branch))
        return FALSE;
      return !stmt->if_stmt.else_branch ||
             sem_check_scoped(sem, stmt->if_stmt.else_branch);

    case AST_SWITCH: {
      if (!sem_switch_labels(sem, stmt)) return FALSE;
      struct Ast* list = stmt->switch_stmt.cases;
      sem->switch_depth++;
      b8 valid = TRUE;
      for (int i = 0; i < list->block.count && valid; i++)
        valid = sem_check_scoped(sem, list->block.statements[i]->switch_case.body);
      sem->switch_depth--;
      return valid;
    }
    case AST_WHILE:
      if (!sem_check_expr(sem, stmt->while_stmt.condition, TYPE_BOOL))
        return FALSE;
      sem->loop_depth++;
      b8 valid = sem_check_scoped(sem, stmt->while_stmt.body);
      sem->loop_depth--;
      return valid;

    case AST_FOR: {
      if (!sem_lower_array_iteration(sem, stmt)) return FALSE;
      int previous_count = sem->locals_count;
      int previous_start = sem->scope_start;
      sem->scope_start = previous_count;
      b8 valid = TRUE;
      if (stmt->for_stmt.initializer)
        valid = sem_check_stmt(sem, stmt->for_stmt.initializer);
      if (valid && stmt->for_stmt.condition)
        valid = sem_check_expr(sem, stmt->for_stmt.condition, TYPE_BOOL);
      if (valid) {
        sem->loop_depth++;
        valid = sem_check_scoped(sem, stmt->for_stmt.body);
        sem->loop_depth--;
      }
      if (valid && stmt->for_stmt.increment)
        valid = sem_check_stmt(sem, stmt->for_stmt.increment);
      sem_restore_locals(sem, previous_count);
      sem->scope_start = previous_start;
      return valid;
    }

    case AST_LOOP_LABEL: {
      if (sem_find_escape_label(sem, stmt->escape_stmt.name))
        return sem_fail(sem, "Duplicate enclosing loop label: %s", stmt->escape_stmt.name);
      struct SemanticEscapeScope scope = {stmt, sem->escape_scope};
      sem->escape_scope = &scope;
      b8 valid = sem_check_stmt(sem, stmt->escape_stmt.body);
      sem->escape_scope = scope.previous;
      return valid;
    }
    case AST_ESCAPE:
      return sem_find_escape_label(sem, stmt->escape_stmt.name) != NULL ||
        sem_fail(sem, "escape requires an enclosing loop label: %s", stmt->escape_stmt.name);

    case AST_BREAK:
      return sem->loop_depth > 0 || sem->switch_depth > 0 || sem_fail(sem, "break outside loop");

    case AST_CONTINUE:
      return sem->loop_depth > 0 || sem_fail(sem, "continue outside loop");

    default:
      return sem_fail(sem, "stmt kind not supported: %d", stmt->kind);
  }
}

// A break/continue directly within a case can bypass a later return.
// Nested loops and switches own their break targets; be conservative about
// continue in a nested switch as it may escape to an enclosing loop.
internal b8 sem_case_escape(struct Ast* stmt) {
  switch (stmt->kind) {
    case AST_BREAK: case AST_CONTINUE: case AST_ESCAPE: return TRUE;
    case AST_BLOCK:
      for (int i = 0; i < stmt->block.count; i++)
        if (sem_case_escape(stmt->block.statements[i])) return TRUE;
      return FALSE;
    case AST_IF:
      return sem_case_escape(stmt->if_stmt.then_branch) ||
        (stmt->if_stmt.else_branch && sem_case_escape(stmt->if_stmt.else_branch));
    default: return FALSE;
  }
}

// A non-main function must return on all reachable exits. A loop does not
// guarantee a return because its condition might be false immediately.
b8 sem_guarantees_return(struct Ast* stmt) {
  switch (stmt->kind) {
    case AST_RETURN:
      return TRUE;

    case AST_BLOCK:
      for (int i = 0; i < stmt->block.count; i++) {
        if (sem_guarantees_return(stmt->block.statements[i]))
          return TRUE;
      }
      return FALSE;

    case AST_SWITCH: {
      struct Ast* list = stmt->switch_stmt.cases;
      b8 has_default = FALSE, next_returns = FALSE;
      // Every arm is a possible entry point; a normal exit can reach a
      // returning successor only through an explicit fallthrough.
      for (int i = list->block.count - 1; i >= 0; i--) {
        struct Ast* arm = list->block.statements[i];
        if (!arm->switch_case.label_count) has_default = TRUE;
        if (sem_case_escape(arm->switch_case.body)) return FALSE;
        next_returns = sem_guarantees_return(arm->switch_case.body) ||
          (arm->switch_case.fallthrough && next_returns);
        if (!next_returns) return FALSE;
      }
      return has_default || stmt->switch_stmt.enum_exhaustive;
    }
    case AST_IF:
      return stmt->if_stmt.else_branch &&
             sem_guarantees_return(stmt->if_stmt.then_branch) &&
             sem_guarantees_return(stmt->if_stmt.else_branch);

    default:
      return FALSE;
  }
}
