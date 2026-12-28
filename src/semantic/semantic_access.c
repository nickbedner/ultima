#include "semantic_internal.h"
#include "integer.h"
#include "numeric.h"
#include "target_options.h"
#include <limits.h>
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>

// Prefer lexical locals, then instance fields, then file-scope variables.
void sem_lower_implicit_field(struct Semantic* sem, struct Ast* expr) {
  if (expr->kind != AST_IDENT || !sem->method_owner ||
      sem_has_lexical_local(sem, expr->name) || !sem_find_field(sem->method_owner, expr->name))
    return;
  char* field = expr->name;
  struct Ast* receiver = sem_alloc(sem, sizeof(struct Ast));
  if (!receiver) { fprintf(stderr, "out of memory lowering implicit field\n"); exit(1); }
  receiver->kind = AST_IDENT;
  receiver->span = expr->span;
  receiver->name = "$self";
  struct Ast* zero = sem_alloc(sem, sizeof(struct Ast));
  if (!zero) { fprintf(stderr, "out of memory lowering implicit field\n"); exit(1); }
  zero->kind = AST_INT;
  zero->span = expr->span;
  struct Ast* deref = sem_alloc(sem, sizeof(struct Ast));
  if (!deref) { fprintf(stderr, "out of memory lowering implicit field\n"); exit(1); }
  deref->kind = AST_INDEX;
  deref->span = expr->span;
  deref->index.base = receiver;
  deref->index.offset = zero;
  deref->index.arrow_deref = TRUE;
  expr->kind = AST_FIELD;
  struct SemanticLocal* self = sem_find_local(sem, "$self");
  expr->field.base = self && !self->array_length ? receiver : deref;
  expr->field.field = field;
  expr->field.ordinal = 0;
}

void sem_lower_target(struct Semantic* sem, struct Ast* expr) {
  u64 os = 0;
  if (expr->kind == AST_FIELD && expr->field.base->kind == AST_IDENT &&
      strcmp(expr->field.base->name, "target") == 0 &&
      (!strcmp(expr->field.field, "os") || !strcmp(expr->field.field, "arch")) &&
      !sem_find_local(sem, "target") && !sem_find_struct_alias(sem, "target") &&
      (!sem->method_owner || !sem_find_field(sem->method_owner, "target"))) {
#ifdef _WIN32
    os = 1;
#elif defined(__linux__)
    os = 2;
#elif defined(__APPLE__)
    os = 3;
#else
    os = 4;
#endif
    if (!strcmp(expr->field.field, "arch")) os = target_native_arch();
  } else if (expr->kind == AST_IDENT) {
    // Most identifiers cannot be target constants. Recognize the spelling
    // before doing lexical/global/member lookups to preserve shadowing.
    const char* name = expr->name;
    if (name[0] == 'O') {
      if (strcmp(name, "OS_WINDOWS") == 0) os = 1;
      else if (strcmp(name, "OS_LINUX") == 0) os = 2;
      else if (strcmp(name, "OS_MACOS") == 0) os = 3;
      else if (strcmp(name, "OS_OTHER") == 0) os = 4;
    } else if (name[0] == 'A') {
      if (strcmp(name, "ARCH_X64") == 0) os = NATIVE_ARCH_X64;
      else if (strcmp(name, "ARCH_ARM64") == 0) os = NATIVE_ARCH_ARM64;
      else if (strcmp(name, "ARCH_OTHER") == 0) os = NATIVE_ARCH_OTHER;
    }
    if (os && (sem_find_local(sem, name) ||
        (sem->method_owner && sem_find_field(sem->method_owner, name)))) os = 0;
  }
  if (os) {
    expr->kind = AST_COMPTIME_VALUE;
    expr->comptime.type = TYPE_I32;
    expr->comptime.bits = os;
  }
}

// Named scalar constants become typed immediate values, not storage loads.
void sem_lower_scalar_constant(struct Semantic* sem, struct Ast* expr) {
  if (expr->kind != AST_IDENT) return;
  struct SemanticLocal* local = sem_find_local(sem, expr->name);
  if (!local || !local->immutable || local->array_length || local->type == TYPE_STRUCT || type_is_vector(local->type)) return;
  expr->kind = AST_COMPTIME_VALUE;
  expr->comptime.type = local->type;
  expr->comptime.bits = local->ct_bits;
}

// Type-level constants are immutable aggregate values, not lvalues. They
// occupy no instance storage and need neither a load nor a function call.
void sem_lower_constant(struct Semantic* sem, struct Ast* expr) {
  if (expr->kind != AST_FIELD || expr->field.base->kind != AST_IDENT) return;
  struct Ast* base = expr->field.base;
  sem_lower_implicit_field(sem, base);
  if (base->kind != AST_IDENT || sem_find_local(sem, base->name)) return;
  struct StructDef* def = sem_find_struct_alias(sem, base->name);
  struct TypeAlias* alias = sem_type_alias(sem, base->name);
  if (!def && alias && alias->type == TYPE_STRUCT && !alias->shape)
    def = sem_find_struct(sem, alias->struct_name);
  if (!def) return;
  struct StructConstant* constant = sem_find_constant(def, expr->field.field);
  if (!constant) return;
  struct SourceSpan span = expr->span;
  *expr = *constant->value;
  expr->span = span;
  expr->struct_literal.nominal_name = def->name;
}

// An aggregate constant may be read or copied, but never exposed as a mutable place.
struct SemanticLocal* sem_const_root(struct Semantic* sem, struct Ast* expr) {
  sem_lower_implicit_field(sem, expr);
  if (expr->kind == AST_INDEX) return sem_const_root(sem, expr->index.base);
  if (expr->kind == AST_FIELD) return sem_const_root(sem, expr->field.base);
  if (expr->kind != AST_IDENT) return NULL;
  struct SemanticLocal* local = sem_find_local(sem, expr->name);
  return local && local->immutable ? local : NULL;
}

// Temporary aggregate paths may be copied or read, but never borrowed.
b8 sem_temporary_aggregate_path(struct Ast* expr) {
  if (expr->kind == AST_FIELD)
    return expr->field.aggregate_source || sem_temporary_aggregate_path(expr->field.base);
  if (expr->kind == AST_INDEX) return sem_temporary_aggregate_path(expr->index.base);
  return FALSE;
}

// Resolve the type of a place or read-only selection, retaining nominal identity.
b8 sem_resolve_access_impl(struct Semantic* sem, struct Ast* expr,
    enum TypeKind* type, const char** struct_name, i64* array_length, b8 read,
    struct Ast* setter_stmt, b8* setter_handled) {
  sem->active_span = expr->span;
  *struct_name = NULL;
  *array_length = 0;
  sem_lower_implicit_field(sem, expr);
  if (expr->kind == AST_IDENT) {
    struct SemanticLocal* local = sem_find_local(sem, expr->name);
    if (!local) return sem_fail(sem, "unknown identifier: %s", expr->name);
    *type = local->type;
    *struct_name = local->struct_name;
    *array_length = local->array_length;
    return TRUE;
  }
  if (expr->kind == AST_INDEX) {
    expr->index.value_source = TYPE_INVALID;
    expr->index.soa_source = NULL;
    enum TypeKind base_type;
    const char* base_struct;
    i64 length;
    struct Ast* base = expr->index.base;
    b8 value = FALSE;
    // The wrapper is an automatic named local. Resolve an indexed logical
    // field directly, without exposing a fictitious contiguous array value.
    struct StructDef* wrapper = NULL;
    if (base->kind == AST_FIELD && base->field.base->kind == AST_IDENT &&
        (base->field.aosoa_column || strcmp(base->field.field, "blocks") != 0)) {
      struct SemanticLocal* local = sem_find_local(sem, base->field.base->name);
      if (local && local->type == TYPE_STRUCT && !local->array_length)
        wrapper = sem_find_struct(sem, local->struct_name);
    }
    // Component-split logical selection is owner.field.component[index].
    // Physical blocks are still resolved by ordinary aggregate indexing.
    struct Ast* member = base;
    if (!wrapper && base->kind == AST_FIELD && base->field.base->kind == AST_FIELD &&
        base->field.base->field.base->kind == AST_IDENT &&
        (strcmp(base->field.base->field.field, "blocks") != 0 ||
         base->field.aosoa_column)) {
      struct Ast* candidate = base->field.base;
      struct SemanticLocal* local = sem_find_local(sem, candidate->field.base->name);
      struct StructDef* def = local && local->type == TYPE_STRUCT && !local->array_length
        ? sem_find_struct(sem, local->struct_name) : NULL;
      if (struct_is_component_aosoa(def)) {
        wrapper = def;
        member = candidate;
      }
    }
    // Nested logical paths are resolved against private physical groups, not
    // ordinary record values. Do not intercept explicit physical blocks.
    struct Ast* path[AOSOA_COLUMN_PATH_MAX];
    unsigned path_count = ast_aosoa_column_path(base, path);
    struct Ast* root = ast_aosoa_column_owner(base);
    if (path_count && root->kind == AST_IDENT &&
        (strcmp(path[path_count - 1]->field.field, "blocks") != 0 ||
         path[path_count - 1]->field.aosoa_column || base->field.aosoa_column)) {
      struct SemanticLocal* local = sem_find_local(sem, root->name);
      struct StructDef* def = local && local->type == TYPE_STRUCT && !local->array_length
        ? sem_find_struct(sem, local->struct_name) : NULL;
      if (struct_is_recursive_aosoa(def)) wrapper = def;
    }
    // Locate an embedded view boundary in an otherwise ordinary member chain.
    // Inspect nominal fields before resolving the prefix, so virtual columns
    // are never mistaken for actual members of the descriptor.
    if (path_count && (root->kind == AST_IDENT || root->kind == AST_FIELD || root->kind == AST_INDEX)) {
      struct StructDef* def = NULL;
      if (root->kind == AST_IDENT) {
        struct SemanticLocal* local = sem_find_local(sem, root->name);
        if (local && local->type == TYPE_STRUCT && !local->array_length)
          def = sem_find_struct(sem, local->struct_name);
      } else {
        enum TypeKind rt; const char* rn; i64 rs;
        if (!sem_resolve_access(sem, root, &rt, &rn, &rs, read)) return FALSE;
        if (rt == TYPE_STRUCT && !rs) def = sem_find_struct(sem, rn);
      }
      for (unsigned n = path_count; n > 0 && def && !struct_is_any_view(def) &&
           !struct_is_split_layout(def); n--) {
        struct Ast* step = path[n - 1];
        struct StructField* field = sem_find_field(def, step->field.field);
        if (!field || field->type != TYPE_STRUCT || field->is_pointer || field->array_length) break;
        def = field->struct_tagged ? sem_find_struct(sem, field->struct_name)
                                   : sem_find_struct_alias(sem, field->struct_name);
        if (struct_is_any_view(def)) {
          enum TypeKind rt; const char* rn; i64 rs;
          if (!sem_resolve_access(sem, step, &rt, &rn, &rs, FALSE)) return FALSE;
          root = step;
          path_count = n - 1;
          wrapper = NULL;
          break;
        }
      }
      if ((path_count == 1 && struct_is_split_view(def)) ||
          (path_count && struct_is_component_view(def) &&
           (strcmp(path[path_count - 1]->field.field, "blocks") != 0 ||
            path[path_count - 1]->field.aosoa_column || base->field.aosoa_column))) wrapper = def;
    }
    if (struct_is_aosoa_view(wrapper) && path_count == 1 &&
        !base->field.aosoa_column && strcmp(base->field.field, "blocks") == 0) {
      if (expr->index.explicit_deref || expr->index.arrow_deref)
        return sem_fail(sem, "AoSoA view physical blocks require an index");
      base->field.ordinal = 0;
      base->field.value_source = TYPE_INVALID;
      base->field.split_vector = TYPE_INVALID;
      base_type = TYPE_STRUCT;
      base_struct = wrapper->view_block_tag;
      length = ARRAY_UNSIZED;
    } else if (struct_is_split_view(wrapper)) {
      if (struct_is_component_view(wrapper)) {
        b8 recursive = struct_is_recursive_component_view(wrapper);
        // The physical path resolver and runtime address calculation already
        // walk arbitrary nested groups. Recognize vector component groups
        // by their nominal generated tag, not by the number of struct fields.
        if (!path_count || (!recursive && path_count > 2) ||
            expr->index.explicit_deref || expr->index.arrow_deref)
          return sem_fail(sem, "component view requires an indexed scalar, vector or component");
        struct StructDef* group = sem_find_struct(sem, wrapper->view_block_tag);
        struct StructField* leaf = NULL;
        for (unsigned n = path_count; n > 0; n--) {
          struct Ast* step = path[n - 1];
          leaf = group ? sem_find_field(group, step->field.field) : NULL;
          if (!leaf) return sem_fail(sem, "unknown component view field: %s", step->field.field);
          step->field.ordinal = (unsigned)(leaf - group->fields) + 1;
          step->field.value_source = TYPE_INVALID;
          step->field.split_vector = TYPE_INVALID;
          step->field.aosoa_column = FALSE;
          group = leaf->type == TYPE_STRUCT && !leaf->array_length
            ? sem_find_struct(sem, leaf->struct_name) : NULL;
        }
        if (leaf && leaf->type == TYPE_STRUCT && !leaf->array_length && group &&
            strncmp(group->name, "$aocfield_", 10) == 0 &&
            group->field_count >= 2 && group->field_count <= 4) {
          base->field.split_vector = type_vector(group->fields[0].type,
            (unsigned)group->field_count);
        } else if (leaf && leaf->type == TYPE_STRUCT && recursive_group_record_tag(group)) {
          expr->index.soa_source = wrapper->name;
        } else if (!leaf || leaf->type == TYPE_STRUCT || leaf->array_length <= 0) {
          return sem_fail(sem, "component view logical indexing requires a scalar, vector or record");
        }
        base->field.aosoa_column = TRUE;
        // Preserve record-field disambiguation through repeated resolution.
        if (strcmp(path[path_count - 1]->field.field, "blocks") == 0)
          path[path_count - 1]->field.aosoa_column = TRUE;
        base_type = base->field.split_vector ? base->field.split_vector : leaf->type;
        base_struct = expr->index.soa_source ? recursive_group_record_tag(group) : NULL;
        length = ARRAY_UNSIZED;
      } else {
        if (path_count != 1 || expr->index.explicit_deref || expr->index.arrow_deref)
          return sem_fail(sem, "split view field requires a logical index");
        struct StructDef* record = sem_find_struct(sem, split_view_record_tag(wrapper));
        struct StructField* field = record ? sem_find_field(record, base->field.field) : NULL;
        if (!field) return sem_fail(sem, "unknown split view field: %s", base->field.field);
        base->field.ordinal = (unsigned)(field - record->fields) + 1;
        base->field.aosoa_column = TRUE;
        base->field.value_source = TYPE_INVALID;
        base->field.split_vector = TYPE_INVALID;
        base_type = field->type;
        base_struct = NULL;
        length = ARRAY_UNSIZED;
      }
    } else if (struct_is_recursive_aosoa(wrapper)) {
      if (!path_count || expr->index.explicit_deref || expr->index.arrow_deref)
        return sem_fail(sem, "recursive AoSoA logical column requires an index");
      struct StructDef* group = sem_find_struct(sem, wrapper->fields[0].struct_name);
      struct StructField* field = NULL;
      for (unsigned i = path_count; i > 0; i--) {
        struct Ast* step = path[i - 1];
        field = group ? sem_find_field(group, step->field.field) : NULL;
        if (!field) return sem_fail(sem, "unknown recursive AoSoA field: %s", step->field.field);
        step->field.ordinal = (unsigned)(field - group->fields) + 1;
        step->field.value_source = TYPE_INVALID;
        step->field.split_vector = TYPE_INVALID;
        step->field.aosoa_column = FALSE;
        group = field->type == TYPE_STRUCT && !field->array_length
          ? sem_find_struct(sem, field->struct_name) : NULL;
      }
      if (field && field->type == TYPE_STRUCT && !field->array_length && group &&
          strncmp(group->name, "$aocfield_", 10) == 0 &&
          group->field_count >= 2 && group->field_count <= 4) {
        base->field.split_vector = type_vector(group->fields[0].type,
          (unsigned)group->field_count);
      } else if (field && field->type == TYPE_STRUCT && recursive_group_record_tag(group)) {
        expr->index.soa_source = wrapper->name;
      } else if (!field || field->type == TYPE_STRUCT || field->array_length <= 0) {
        return sem_fail(sem, "recursive AoSoA logical indexing requires a scalar, vector or record");
      }
      base->field.aosoa_column = TRUE;
      // Keep the root disambiguation through subsequent semantic passes.
      if (strcmp(path[path_count - 1]->field.field, "blocks") == 0)
        path[path_count - 1]->field.aosoa_column = TRUE;
      base_type = base->field.split_vector ? base->field.split_vector : field->type;
      base_struct = expr->index.soa_source ? recursive_group_record_tag(group) : NULL;
      length = wrapper->aosoa_count;
    } else if (struct_is_native_aosoa(wrapper) || struct_is_component_aosoa(wrapper)) {
      if (expr->index.explicit_deref || expr->index.arrow_deref)
        return sem_fail(sem, "AoSoA logical column requires an index, not dereference");
      struct StructDef* block = sem_find_struct(sem, wrapper->fields[0].struct_name);
      struct StructField* field = block ? sem_find_field(block, member->field.field) : NULL;
      if (!field) return sem_fail(sem, "unknown AoSoA field: %s", member->field.field);
      member->field.ordinal = (unsigned)(field - block->fields) + 1;
      member->field.value_source = TYPE_INVALID;
      member->field.split_vector = TYPE_INVALID;
      base->field.split_vector = TYPE_INVALID;
      if (member != base) {
        struct StructDef* components = field->type == TYPE_STRUCT
          ? sem_find_struct(sem, field->struct_name) : NULL;
        struct StructField* component = components ? sem_find_field(components, base->field.field) : NULL;
        if (!component) return sem_fail(sem, "unknown AoSoA vector component: %s", base->field.field);
        base->field.ordinal = (unsigned)(component - components->fields) + 1;
        member->field.aosoa_column = FALSE;
        field = component;
      } else if (field->type == TYPE_STRUCT) {
        struct StructDef* components = sem_find_struct(sem, field->struct_name);
        if (!struct_is_component_aosoa(wrapper) || !components ||
            components->field_count < 2 || components->field_count > 4)
          return sem_fail(sem, "invalid component AoSoA vector column");
        base->field.split_vector = type_vector(components->fields[0].type,
          (unsigned)components->field_count);
      }
      base->field.aosoa_column = TRUE;
      base->field.value_source = TYPE_INVALID;
      base_type = base->field.split_vector ? base->field.split_vector : field->type;
      base_struct = NULL;
      length = wrapper->aosoa_count;
    } else if (base->kind == AST_IDENT || base->kind == AST_FIELD || base->kind == AST_INDEX) {
      if (!sem_resolve_access(sem, base, &base_type, &base_struct, &length, read)) return FALSE;
      value = base->kind == AST_CALL ||
        (base->kind == AST_FIELD && (base->field.value_source || base->field.ordinal == AST_FIELD_SWIZZLE_ORDINAL)) ||
        (base->kind == AST_INDEX && base->index.value_source);
      // Dynamic indexing of a split vector is a value read, not an address.
      if (ast_is_split_vector(base)) value = TRUE;
      if (value && !read) return sem_fail(sem, "cannot index a vector value as a place");
    } else {
      b8 pointer = TRUE;
      if (read && !sem_pointer_candidate(sem, base, &pointer)) return FALSE;
      if (pointer || !read) {
        if (!sem_pointer_expr(sem, base, &base_type, &base_struct, &length)) return FALSE;
      } else {
        if (!sem_value_argument(sem, base, &base_type, &base_struct)) return FALSE;
        if (base_type == TYPE_STRUCT) {
          if (!base_struct || !sem->has_custom_index)
            return sem_fail(sem, "indexing a value requires a vector or an indexable struct");
          if (!sem_check_struct_expr(sem, base, base_struct)) return FALSE;
        } else if (!sem_check_expr(sem, base, base_type)) return FALSE;
        length = 0; value = TRUE;
      }
    }
    // Only a genuine bracket selection of an ordinary by-value record can
    // dispatch to a user operator. Native layouts and raw dereference stay built-in.
    if ((sem->has_custom_index || setter_stmt) && !length && base_type == TYPE_STRUCT && base_struct &&
        !expr->index.explicit_deref && !expr->index.arrow_deref) {
      if (setter_stmt) {
        if (!sem_lower_index_setter(sem, setter_stmt, base, base_struct, setter_handled)) return FALSE;
        if (*setter_handled) return TRUE;
      }
      struct StructDef* def = sem_find_struct(sem, base_struct);
      if (def && def->index_field) {
        // Forward to the actual inline array place. Existing array machinery
        // handles layout, addressability, constant evaluation and bounds.
        struct Ast* field = sem_alloc(sem, sizeof(*field));
        if (!field) return sem_fail(sem, "out of memory lowering @index field");
        memset(field, 0, sizeof(*field));
        field->kind = AST_FIELD;
        field->span = base->span;
        field->field.base = base;
        field->field.field = def->fields[def->index_field - 1].name;
        expr->index.base = field;
        return sem_resolve_access(sem, expr, type, struct_name, array_length, read);
      }
      b8 handled;
      if (!sem_lower_custom_index(sem, expr, base_struct, read, &handled, type, struct_name)) return FALSE;
      if (handled) return TRUE;
    }
    if (value && (expr->index.explicit_deref || expr->index.arrow_deref))
      return sem_fail(sem, "cannot dereference a temporary value");
    if (value) {
      if (length) return sem_fail(sem, "indexing a value requires a vector or an indexable struct");
      if (type_is_vector(base_type)) expr->index.value_source = base_type;
      else return sem_fail(sem, "indexing a value requires a vector or an indexable struct");
    }
    if (expr->index.arrow_deref && length != ARRAY_RAW_POINTER)
      return sem_fail(sem, "arrow requires a raw struct pointer");
    if (!length && base_type == TYPE_STRUCT && base_struct && !expr->index.explicit_deref) {
      struct StructDef* def = sem_find_struct(sem, base_struct);
      if (struct_is_split_view(def)) {
        // A runtime split record is a value, not a contiguous address.
        if (base->kind != AST_IDENT && !(base->kind == AST_FIELD && base->field.view_owner))
          return sem_fail(sem, "split view record indexing requires an addressable view");
        expr->index.soa_source = def->name;
        length = ARRAY_UNSIZED;
        base_struct = split_view_record_tag(def);
      } else if (struct_is_native_view(def)) {
        if (expr->index.arrow_deref) return sem_fail(sem, "view requires explicit indexing");
        base_type = def->fields[0].type;
        base_struct = def->fields[0].struct_name;
        // Runtime length lives in the descriptor; this shape is only used to
        // resolve the resulting element. Backend detects the nominal view.
        length = ARRAY_UNSIZED;
      } else if (struct_is_native_soa(def)) {
        if (!def->field_count) return sem_fail(sem, "cannot index an empty SoA record");
        expr->index.soa_source = def->name;
        length = def->fields[0].array_length;
        base_struct = soa_record_tag(def);
      } else if (struct_is_native_aosoa(def)) {
        expr->index.soa_source = def->name;
        length = def->aosoa_count;
        base_struct = aosoa_record_tag(def);
      } else if (struct_is_component_aosoa(def)) {
        expr->index.soa_source = def->name;
        length = def->aosoa_count;
        base_struct = component_aosoa_record_tag(def);
      }
    }
    if (!length && type_is_vector(base_type)) {
      length = (i64)type_vector_lanes(base_type);
      base_type = type_vector_element(base_type);
    }
    if (!length) return sem_fail(sem, "indexing requires an array, vector or indexable struct");
    if (shape_is_multi_array(length) && expr->index.explicit_deref)
      return sem_fail(sem, "multidimensional arrays require explicit indices");
    if (base_type == TYPE_VOID && length == ARRAY_RAW_POINTER)
      return sem_fail(sem, "cannot dereference void pointer; cast it first");
    enum TypeKind index_type;
    if (!sem_infer_expr(sem, expr->index.offset, &index_type)) return FALSE;
    if (!type_is_integer(index_type))
      return sem_fail(sem, "array index must be an integer");
    if (!sem_check_expr(sem, expr->index.offset, index_type)) return FALSE;
    if (length > 0 && expr->index.offset->kind == AST_INT &&
        ((expr->index.offset->integer_negative && expr->index.offset->integer_magnitude != 0) ||
         expr->index.offset->integer_magnitude >= (u64)shape_array_count(length))) {
      sem->active_span = expr->index.offset->span;
      return sem_fail(sem, "array index out of bounds");
    }
    *type = base_type;
    *struct_name = base_struct;
    *array_length = shape_deref(length);
    return TRUE;
  }
  if (expr->kind == AST_FIELD) {
    expr->field.aosoa_column = FALSE;
    expr->field.split_vector = TYPE_INVALID;
    expr->field.value_source = TYPE_INVALID;
    expr->field.aggregate_source = NULL;
    if (expr->field.base->kind == AST_IDENT && sem_enum_name(sem, expr->field.base->name))
      return sem_fail(sem, "unknown enum member: %s.%s", expr->field.base->name, expr->field.field);
    enum TypeKind base_type;
    const char* base_struct;
    i64 length;
    struct Ast* base = expr->field.base;
    b8 value = FALSE;
    if (base->kind == AST_IDENT || base->kind == AST_FIELD || base->kind == AST_INDEX) {
      if (!sem_resolve_access(sem, base, &base_type, &base_struct, &length, read)) return FALSE;
      value = (base->kind == AST_FIELD && (base->field.value_source || base->field.ordinal == AST_FIELD_SWIZZLE_ORDINAL)) ||
        (base->kind == AST_INDEX && base->index.value_source);
      if (base->kind == AST_CALL) {
        // A custom index is a value call, not an addressable array element.
        if (!read) return sem_fail(sem, "custom indexing result is not addressable");
        if (base_type == TYPE_STRUCT) {
          struct StructDef* def = sem_find_struct(sem, base_struct);
          if (!def || struct_is_any_view(def) || struct_is_split_layout(def))
            return sem_fail(sem, "temporary field access requires an ordinary aggregate value");
          expr->field.aggregate_source = base_struct;
        } else value = TRUE;
      }
      // A named lane of a split vector is an ordinary scalar place. Rewrite
      // owner.field[index].y (including rgba aliases) to owner.field.y[index].
      if (ast_is_split_vector(base)) {
        int lane = type_vector_component(base_type, expr->field.field);
        if (lane >= 0) {
          static const char* names[] = {"x", "y", "z", "w"};
          struct Ast* column = sem_alloc(sem, sizeof(*column));
          if (!column) return sem_fail(sem, "out of memory lowering split vector component");
          memset(column, 0, sizeof(*column));
          column->kind = AST_FIELD;
          column->span = expr->span;
          column->field.base = base->index.base;
          column->field.field = (char*)names[lane];
          column->field.aosoa_column = TRUE;
          struct Ast* offset = base->index.offset;
          struct SourceSpan span = expr->span;
          memset(expr, 0, sizeof(*expr));
          expr->kind = AST_INDEX;
          expr->span = span;
          expr->index.base = column;
          expr->index.offset = offset;
          return sem_resolve_access(sem, expr, type, struct_name, array_length, read);
        }
      }
      if (base->kind == AST_INDEX && base->index.soa_source) {
        struct Ast* column = sem_alloc(sem, sizeof(*column));
        if (!column) return sem_fail(sem, "out of memory lowering SoA field access");
        memset(column, 0, sizeof(*column));
        column->kind = AST_FIELD;
        column->span = expr->span;
        column->field.base = base->index.base;
        column->field.field = expr->field.field;
        // A record may itself have a field named blocks. Disambiguate it
        // from the wrapper's physical blocks member before resolving again.
        struct StructDef* layout = sem_find_struct(sem, base->index.soa_source);
        column->field.aosoa_column = struct_is_native_aosoa(layout) ||
          struct_is_component_aosoa(layout) || struct_is_aosoa_view(layout);
        struct Ast* offset = base->index.offset;
        struct SourceSpan span = expr->span;
        memset(expr, 0, sizeof(*expr));
        expr->kind = AST_INDEX;
        expr->span = span;
        expr->index.base = column;
        expr->index.offset = offset;
        return sem_resolve_access(sem, expr, type, struct_name, array_length, read);
      }
      if (value && !read) return sem_fail(sem, "cannot select a component of a vector value as a place");
    } else {
      if (!read) return sem_fail(sem, "expected assignable variable, array element, or struct field");
      if (!sem_value_argument(sem, base, &base_type, &base_struct)) return FALSE;
      length = 0;
      if (base_type == TYPE_STRUCT && base_struct) {
        struct StructDef* def = sem_find_struct(sem, base_struct);
        if (!def || struct_is_any_view(def) || struct_is_native_soa(def) ||
            struct_is_native_aosoa(def) || struct_is_component_aosoa(def))
          return sem_fail(sem, "temporary field access requires an ordinary aggregate value");
        if (!sem_check_struct_expr(sem, base, base_struct)) return FALSE;
        expr->field.aggregate_source = base_struct;
      } else {
        if (!sem_check_expr(sem, base, base_type)) return FALSE;
        value = TRUE;
      }
    }
    if (value && (length || !type_is_vector(base_type))) return sem_fail(sem, "component selection requires a vector value");
    if (!length && type_is_vector(base_type)) {
      int lane = type_vector_component(base_type, expr->field.field);
      if (lane >= 0) {
        expr->field.ordinal = 0;
        if (value) expr->field.value_source = base_type;
        *type = type_vector_element(base_type);
        return TRUE;
      }
      unsigned lanes[4];
      unsigned count = type_vector_swizzle(base_type, expr->field.field, lanes);
      if (!count) return sem_fail(sem, "invalid named vector component or swizzle: %s", expr->field.field);
      expr->field.ordinal = AST_FIELD_SWIZZLE_ORDINAL;
      if (read) expr->field.value_source = base_type;
      *type = type_vector(type_vector_element(base_type), count);
      return TRUE;
    }
    if (length || base_type != TYPE_STRUCT)
      return sem_fail(sem, "field access requires a struct");
    struct StructDef* def = sem_find_struct(sem, base_struct);
    struct StructField* field = NULL;
    if (def) {
      unsigned ordinal = expr->field.ordinal;
      if (ordinal && ordinal <= (unsigned)def->field_count &&
          compiler_name_equal(def->fields[ordinal - 1].name, expr->field.field))
        field = &def->fields[ordinal - 1];
      else field = sem_find_field(def, expr->field.field);
    }
    if (!field && (struct_is_native_aosoa(def) || struct_is_component_aosoa(def))) {
      struct StructDef* block = sem_find_struct(sem, def->fields[0].struct_name);
      if (block && sem_find_field(block, expr->field.field))
        return sem_fail(sem, "AoSoA logical column requires an index; borrow a physical block field instead");
    }
    if (!field && struct_is_aosoa_view(def) && strcmp(expr->field.field, "blocks") == 0)
      return sem_fail(sem, "AoSoA view physical blocks require an index");
    if (!field) return sem_fail(sem, "unknown struct field: %s", expr->field.field);
    expr->field.ordinal = (unsigned)(field - def->fields) + 1;
    *type = field->type;
    *array_length = field->array_length ? field->array_length : shape_pointer(field->is_pointer);
    if (field->type == TYPE_STRUCT) {
      struct StructDef* nested = sem_resolve_struct(sem, field->struct_name, field->struct_tagged);
      if (!nested) return FALSE;
      *struct_name = nested->name;
      expr->field.view_owner = struct_is_any_view(nested) && !*array_length;
      if (expr->field.view_owner && sem_temporary_aggregate_path(expr))
        return sem_fail(sem, "embedded view access requires an addressable descriptor");
    }
    return TRUE;
  }
  return sem_fail(sem, "expected assignable variable, array element, or struct field");
}

b8 sem_resolve_access(struct Semantic* sem, struct Ast* expr,
    enum TypeKind* type, const char** struct_name, i64* array_length, b8 read) {
  return sem_resolve_access_impl(sem, expr, type, struct_name, array_length, read, NULL, NULL);
}

b8 sem_resolve_place(struct Semantic* sem, struct Ast* expr,
    enum TypeKind* type, const char** struct_name, i64* array_length) {
  return sem_resolve_access(sem, expr, type, struct_name, array_length, FALSE);
}
