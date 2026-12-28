#include "semantic_internal.h"
#include "integer.h"
#include "numeric.h"
#include <limits.h>
#include <stddef.h>

internal b8 sem_check_designated_paths(struct Semantic* sem, enum TypeKind root_type,
    const char* root_name, i64 root_shape, struct Ast** values, int count, struct AstDesignator* paths);
internal b8 sem_array_designated_index(struct Semantic* sem, struct AstDesignator* d, i64 length);

b8 sem_pointer_expr(struct Semantic* sem, struct Ast* expr,
    enum TypeKind* type, const char** name, i64* length) {
  sem->active_span = expr->span;
  if (expr->kind == AST_CAST) {
    if (!sem_check_cast(sem, expr)) return FALSE;
    *length = expr->type_expr.shape;
    if (!shape_is_pointer(*length)) return sem_fail(sem, "expected an array or pointer");
    *type = expr->type_expr.type;
    *name = NULL;
    if (*type == TYPE_STRUCT) {
      struct StructDef* def = sem_resolve_struct(sem, expr->type_expr.struct_name,
                                                expr->type_expr.tagged);
      if (!def) return FALSE;
      *name = def->name;
    }
    return TRUE;
  }
  if (expr->kind == AST_UNARY && expr->unary.op == UN_ADDRESS_OF) {
    sem_lower_implicit_field(sem, expr->unary.operand);
    struct SemanticLocal* local = sem_const_root(sem, expr->unary.operand);
    if (local) return sem_fail(sem, "constant has no address: %s", local->name);
    if (!sem_resolve_place(sem, expr->unary.operand, type, name, length)) return FALSE;
    if (expr->unary.operand->kind == AST_INDEX && expr->unary.operand->index.soa_source)
      return sem_fail(sem, "split SoA/AoSoA record has no contiguous address");
    if (ast_is_split_vector(expr->unary.operand))
      return sem_fail(sem, "split AoSoA vector has no contiguous address");
    if (expr->unary.operand->kind == AST_FIELD && expr->unary.operand->field.ordinal == AST_FIELD_SWIZZLE_ORDINAL)
      return sem_fail(sem, "cannot take the address of a vector swizzle");
    if (expr->unary.operand->kind == AST_INDEX && *type == TYPE_BOOL && !*length &&
        !ast_is_aosoa_column(expr->unary.operand->index.base)) {
      struct Ast* base = expr->unary.operand->index.base;
      if (base->kind == AST_IDENT || base->kind == AST_FIELD || base->kind == AST_INDEX) {
        enum TypeKind base_type;
        const char* base_name;
        i64 base_shape;
        if (!sem_resolve_place(sem, base, &base_type, &base_name, &base_shape)) return FALSE;
        if (!base_shape && type_is_mask(base_type)) return sem_fail(sem, "cannot take the address of a mask lane");
      }
    }
    if (*length > 0) {
      if (*length > INT32_MAX || ast_is_aosoa_column(expr->unary.operand))
        return sem_fail(sem, "address-of array requires a contiguous one-dimensional array");
      if (expr->unary.operand->kind == AST_IDENT) {
        struct SemanticLocal* source = sem_find_local(sem, expr->unary.operand->name);
        if (source && source->borrowed)
          return sem_fail(sem, "address-of array requires owned or selected inline storage");
      }
      *length = shape_array_pointer(*length);
      return TRUE;
    }
    if (shape_is_array_pointer(*length))
      return sem_fail(sem, "additional array pointer indirection is not supported");
    if (*length && !shape_is_pointer(*length))
      return sem_fail(sem, "address-of requires a single element or scalar");
    *length = shape_is_pointer(*length) ? *length - 1 : ARRAY_RAW_POINTER;
    return TRUE;
  }
  if (expr->kind == AST_BINARY &&
      (expr->binary.op == BIN_ADD || expr->binary.op == BIN_SUB)) {
    if (!sem_pointer_expr(sem, expr->binary.left, type, name, length)) return FALSE;
    if (!shape_is_pointer(*length)) return sem_fail(sem, "pointer arithmetic requires a raw pointer");
    if (*type == TYPE_VOID && *length == ARRAY_RAW_POINTER)
      return sem_fail(sem, "pointer arithmetic requires a complete pointed-to type");
    enum TypeKind offset;
    if (!sem_infer_expr(sem, expr->binary.right, &offset)) return FALSE;
    if (!type_is_integer(offset)) return sem_fail(sem, "pointer offset must be an integer");
    return sem_check_expr(sem, expr->binary.right, offset);
  }
  if (expr->kind == AST_CALL) {
    if (!sem_check_call(sem, expr)) return FALSE;
    struct Ast* fn = expr->call.signature;
    *length = fn->function.return_shape;
    if (!shape_is_pointer(*length)) return sem_fail(sem, "expected an array or pointer");
    *type = fn->function.return_type;
    *name = NULL;
    if (*type == TYPE_STRUCT) {
      struct StructDef* def = sem_resolve_struct(sem, fn->function.return_struct_name,
        fn->function.return_struct_tagged);
      if (!def) return FALSE;
      *name = def->name;
    }
    return TRUE;
  }
  if (expr->kind != AST_IDENT && expr->kind != AST_FIELD && expr->kind != AST_INDEX)
    return sem_fail(sem, "expected an array or pointer");
  if (!sem_resolve_place(sem, expr, type, name, length)) return FALSE;
  if (!*length) return sem_fail(sem, "expected an array or pointer");
  if (shape_is_pointer_array(*length))
    return sem_fail(sem, "pointer array requires explicit address of an element");
  if (shape_is_multi_array(*length))
    return sem_fail(sem, "multidimensional array requires selection of a one-dimensional row or element");
  if (sem_const_root(sem, expr)) return sem_fail(sem, "constant cannot be borrowed as mutable storage");
  return TRUE;
}


b8 sem_check_pointer(struct Semantic* sem, struct Ast* expr,
    enum TypeKind type, const char* name, i64 bound) {
  if (expr->kind == AST_NULL) {
    if (shape_is_pointer(bound)) return TRUE;
    sem->active_span = expr->span;
    return sem_fail(sem, "null requires a raw pointer context");
  }
  if (sem_const_root(sem, expr)) return sem_fail(sem, "constant cannot be borrowed as mutable storage");
  enum TypeKind actual;
  const char* actual_name;
  i64 length;
  if (!sem_pointer_expr(sem, expr, &actual, &actual_name, &length)) return FALSE;
  if ((bound < ARRAY_RAW_POINTER && length != bound) ||
      (bound >= ARRAY_RAW_POINTER && length < ARRAY_RAW_POINTER) ||
      !sem_same_element(type, name, actual, actual_name))
    return sem_fail(sem, "incompatible pointer element types");
  if (bound > 0 && length < bound)
    return sem_fail(sem, "array argument does not provide the required bounds");
  return TRUE;
}

// An array assignment either copies a known, equal-sized array or broadcasts
// a scalar. An unsized borrowed parameter cannot be assigned as a whole.
b8 sem_check_array_value(struct Semantic* sem, struct Ast* expr,
    enum TypeKind type, const char* name, i64 length) {
  if (length <= 0) return sem_fail(sem, "cannot assign an array with unknown bounds");
  if ((expr->kind == AST_ARRAY_LITERAL || expr->kind == AST_STRUCT_LITERAL) && expr->struct_literal.designators) {
    struct AstDesignator* d = expr->struct_literal.designators;
    expr->kind = AST_ARRAY_LITERAL;
    if (designators_have_chain(d, expr->struct_literal.count))
      return sem_check_designated_paths(sem, type, name, length,
        expr->struct_literal.values, expr->struct_literal.count, d);
    i64 count = shape_array_count(length), child = shape_deref(length);
    u64 cursor = 1;
    for (int i = 0; i < expr->struct_literal.count; i++) {
      if (!d[i].name && !d[i].index) {
        if (cursor > (u64)count || cursor > UINT32_MAX)
          return sem_fail(sem, "positional initializer exceeds array bounds");
        d[i].ordinal = (unsigned)cursor;
      } else if (!sem_array_designated_index(sem, d+i, count)) return FALSE;
      cursor = (u64)d[i].ordinal + 1;
      for (int j = 0; j < i; j++)
        if (d[j].ordinal == d[i].ordinal) return sem_fail(sem, "duplicate designated array index");
      struct Ast* item = expr->struct_literal.values[i];
      if (child > 0) {
        if (item->kind == AST_STRUCT_LITERAL && !item->struct_literal.nominal_name &&
            !type_is_vector(item->struct_literal.vector_type)) item->kind = AST_ARRAY_LITERAL;
        if (!sem_check_array_value(sem, item, type, name, child)) return FALSE;
      } else if (shape_is_pointer_array(length)) {
        if (!sem_check_pointer(sem, item, type, name, ARRAY_RAW_POINTER)) return FALSE;
      } else if (!(type == TYPE_STRUCT ? sem_check_struct_expr(sem, item, name)
                                       : sem_check_expr(sem, item, type))) return FALSE;
    }
    return TRUE;
  }
  if (shape_is_pointer_array(length)) {
    if (expr->kind == AST_ARRAY_LITERAL) {
      if (expr->struct_literal.count != shape_array_count(length))
        return sem_fail(sem, "pointer array initializer requires matching length");
      for (int i = 0; i < expr->struct_literal.count; i++)
        if (!sem_check_pointer(sem, expr->struct_literal.values[i], type, name, ARRAY_RAW_POINTER)) return FALSE;
      return TRUE;
    }
    if (expr->kind == AST_IDENT || expr->kind == AST_FIELD || expr->kind == AST_INDEX) {
      enum TypeKind actual; const char* actual_name; i64 shape;
      if (!sem_resolve_access(sem, expr, &actual, &actual_name, &shape, TRUE)) return FALSE;
      if (shape > 0 && shape_is_pointer_array(shape)) {
        if (shape != length || !sem_same_element(type, name, actual, actual_name))
          return sem_fail(sem, "pointer array copy requires matching element types and lengths");
        return TRUE;
      }
    }
    return sem_check_pointer(sem, expr, type, name, ARRAY_RAW_POINTER);
  }
  sem_lower_scalar_constant(sem, expr);
  sem_lower_constant(sem, expr);
  sem_lower_target(sem, expr);
  if (expr->kind == AST_COMPTIME && expr->comptime.operand->kind == AST_CALL) {
    struct Ast* call = expr->comptime.operand;
    if (!sem_check_call(sem, call)) return FALSE;
    if (call->call.signature->function.return_shape > 0)
      return sem_fold_aggregate(sem, expr, type, name, length);
  }
  if (expr->kind == AST_IDENT) {
    struct SemanticLocal* local = sem_find_local(sem, expr->name);
    if (local && local->immutable && local->array_length > 0) {
      if (local->array_length != length) return sem_fail(sem, "array copy requires matching known lengths");
      if (!sem_same_element(type, name, local->type, local->struct_name)) return sem_fail(sem, "incompatible array element types");
      struct SourceSpan span = expr->span;
      *expr = *local->const_value; expr->span = span;
    }
  }
  if (expr->kind == AST_ARRAY_LITERAL || (shape_is_multi_array(length) && expr->kind == AST_STRUCT_LITERAL && !expr->struct_literal.nominal_name && !type_is_vector(expr->struct_literal.vector_type))) {
    expr->kind = AST_ARRAY_LITERAL;
    if (expr->struct_literal.count != shape_array_count(length)) return sem_fail(sem, "array copy requires matching known lengths");
    for (int i = 0; i < expr->struct_literal.count; i++) {
      struct Ast* item = expr->struct_literal.values[i];
      if (shape_is_multi_array(length)) {
        if (item->kind == AST_STRUCT_LITERAL && !item->struct_literal.nominal_name && !type_is_vector(item->struct_literal.vector_type)) item->kind = AST_ARRAY_LITERAL;
        if (!sem_check_array_value(sem, item, type, name, shape_deref(length))) return FALSE;
      } else if (!(type == TYPE_STRUCT ? sem_check_struct_expr(sem, item, name)
                                      : sem_check_expr(sem, item, type))) return FALSE;
    }
    return TRUE;
  }
  if (expr->kind == AST_CALL) {
    if (!sem_check_call(sem, expr)) return FALSE;
    struct Ast* fn = expr->call.signature;
    if (fn->function.return_shape > 0) {
      const char* actual = NULL;
      if (fn->function.return_type == TYPE_STRUCT) {
        struct StructDef* def = sem_resolve_struct(sem, fn->function.return_struct_name, fn->function.return_struct_tagged);
        if (!def) return FALSE;
        actual = def->name;
      }
      if (fn->function.return_shape != length) return sem_fail(sem, "array copy requires matching known lengths");
      if (!sem_same_element(type, name, fn->function.return_type, actual)) return sem_fail(sem, "incompatible array element types");
      return TRUE;
    }
  }
  if (expr->kind == AST_IDENT) {
    struct SemanticLocal* source = sem_find_local(sem, expr->name);
    if (source && source->array_length) {
      if (source->array_length != length)
        return sem_fail(sem, "array copy requires matching known lengths");
      if (!sem_same_element(type, name, source->type, source->struct_name))
        return sem_fail(sem, "incompatible array element types");
      return TRUE;
    }
  }
  if (expr->kind == AST_FIELD || expr->kind == AST_INDEX) {
    enum TypeKind actual; const char* actual_name; i64 shape;
    if (!sem_resolve_access(sem, expr, &actual, &actual_name, &shape, TRUE)) return FALSE;
    if (shape) {
      if (shape != length) return sem_fail(sem, "array copy requires matching known lengths");
      if (!sem_same_element(type, name, actual, actual_name))
        return sem_fail(sem, "incompatible array element types");
      return TRUE;
    }
  }
  return type == TYPE_STRUCT ? sem_check_struct_expr(sem, expr, name)
                             : sem_check_expr(sem, expr, type);
}

// Resolve a written path without constructing or regrouping initializer expressions.
// A path may traverse only inline arrays and ordinary non-union structures.
internal b8 sem_check_designated_paths(struct Semantic* sem, enum TypeKind root_type,
    const char* root_name, i64 root_shape, struct Ast** values, int count, struct AstDesignator* paths) {
  // The continuation cursor is a stack of one-based selectors. Increment
  // the deepest selector that has a successor, then discard exhausted levels.
  unsigned ordinals[64] = {0};
  u64 limits[64] = {0};
  unsigned depth = 0;
  for (int i = 0; i < count; i++) {
    struct AstDesignator* root = paths+i;
    if (!root->name && !root->index) {
      if (i == 0) { depth = 1; ordinals[0] = 1; }
      else {
        while (depth && ((u64)ordinals[depth-1] >= limits[depth-1] || ordinals[depth-1] == UINT32_MAX)) depth--;
        if (!depth) return sem_fail(sem, "positional initializer exceeds aggregate bounds");
        ordinals[depth-1]++;
      }
      // Keep the empty root marker so semantic re-analysis can recompute it.
      struct AstDesignator* d = root;
      for (unsigned j = 0; j < depth; j++) {
        d->ordinal = ordinals[j];
        if (j + 1 == depth) d->next = NULL;
        else {
          if (!d->next) d->next = sem_alloc(sem, sizeof(*d));
          d = d->next;
        }
      }
    }
    enum TypeKind type = root_type;
    const char* name = root_name;
    i64 shape = root_shape;
    depth = 0;
    for (struct AstDesignator* d = root; d; d = d->next) {
      if (depth == 64) return sem_fail(sem, "designator path exceeds 64 selectors");
      if (shape > 0) {
        limits[depth] = (u64)shape_array_count(shape);
        if (!d->name && !d->index) {
          if (!d->ordinal || d->ordinal > limits[depth])
            return sem_fail(sem, "positional initializer exceeds array bounds");
        } else if (!sem_array_designated_index(sem, d, shape_array_count(shape))) return FALSE;
        shape = shape_deref(shape);
      } else if (!shape && type == TYPE_STRUCT) {
        struct StructDef* def = sem_find_struct(sem, name);
        if (!def || def->is_union || def->name[0] == '$' || struct_is_any_view(def))
          return sem_fail(sem, "chained designators require ordinary inline structures and arrays");
        limits[depth] = (u64)def->field_count;
        struct StructField* field;
        if (!d->name && !d->index) {
          if (!d->ordinal || d->ordinal > limits[depth])
            return sem_fail(sem, "positional initializer exceeds struct bounds");
          field = &def->fields[d->ordinal - 1];
        } else {
          if (!d->name) return sem_fail(sem, "struct initializer cannot use array designators");
          field = sem_find_field(def, d->name);
          if (!field) return sem_fail(sem, "unknown designated field: %s", d->name);
          d->ordinal = (unsigned)(field - def->fields) + 1;
        }
        type = field->type;
        shape = field->array_length ? field->array_length : shape_pointer(field->is_pointer);
        struct StructDef* nested = type == TYPE_STRUCT
          ? sem_resolve_struct(sem, field->struct_name, field->struct_tagged) : NULL;
        if (type == TYPE_STRUCT && !nested) return FALSE;
        name = nested ? nested->name : NULL;
      } else return sem_fail(sem, "designator cannot traverse scalar, pointer or SIMD storage");
      ordinals[depth++] = d->ordinal;
    }
    // Equal paths and either direction of prefix overlap are errors. Siblings
    // may share a parent, including when other initializer entries intervene.
    for (int j = 0; j < i; j++) {
      struct AstDesignator* a = paths+i, *b = paths+j;
      while (a && b && a->ordinal == b->ordinal) { a = a->next; b = b->next; }
      if (!a || !b) return sem_fail(sem, "overlapping designated initializer paths");
    }
    struct Ast* item = values[i];
    if (shape > 0) {
      if (item->kind == AST_STRUCT_LITERAL && !item->struct_literal.nominal_name &&
          !type_is_vector(item->struct_literal.vector_type)) item->kind = AST_ARRAY_LITERAL;
      if (!sem_check_array_value(sem, item, type, name, shape)) return FALSE;
    } else if (shape_is_pointer(shape)) {
      if (!sem_check_pointer(sem, item, type, name, shape)) return FALSE;
    } else if (!(type == TYPE_STRUCT ? sem_check_struct_expr(sem, item, name)
                                     : sem_check_expr(sem, item, type))) return FALSE;
  }
  return TRUE;
}

b8 sem_check_struct_fields(struct Semantic* sem,
    struct StructDef* def, struct Ast** values, int count, struct AstDesignator* designators) {
  if (designators && (def->name[0] == '$' || struct_is_any_view(def)))
    return sem_fail(sem, "designated initializers require ordinary structures");
  if (struct_is_native_soa(def))
    return sem_fail(sem, "SoA has no record literal; initialize its columns instead");
  if (struct_is_component_aosoa(def) || strncmp(def->name, "$aocblock_", 10) == 0 ||
      strncmp(def->name, "$aocfield_", 10) == 0 ||
      strncmp(def->name, "$aocnested_", 11) == 0)
    return sem_fail(sem, "component AoSoA has no record literal; initialize its physical columns instead");
  if (def->is_union && count != 1)
    return sem_fail(sem, "union initializer must initialize exactly the first member positionally or one designated member: %s", def->name);
  if (designators_have_chain(designators, count))
    return sem_check_designated_paths(sem, TYPE_STRUCT, def->name, 0, values, count, designators);
  if (!def->is_union && !designators && count != def->field_count)
    return sem_fail(sem, "struct initializer field count mismatch: %s", def->name);
  u64 cursor = 1;
  for (int i = 0; i < count; i++) {
    struct StructField* field;
    if (designators) {
      if (!designators[i].name && !designators[i].index) {
        if (cursor > (u64)def->field_count)
          return sem_fail(sem, "positional initializer exceeds struct bounds");
        field = &def->fields[cursor - 1];
      } else {
        if (!designators[i].name) return sem_fail(sem, "struct initializer cannot use array designators");
        field = sem_find_field(def, designators[i].name);
        if (!field) return sem_fail(sem, "unknown designated field: %s", designators[i].name);
      }
      unsigned ordinal = (unsigned)(field - def->fields) + 1;
      for (int j = 0; j < i; j++)
        if (designators[j].ordinal == ordinal)
          return sem_fail(sem, "duplicate designated field: %s", field->name);
      designators[i].ordinal = ordinal;
      cursor = (u64)ordinal + 1;
    } else field = &def->fields[i];
    if (field->is_pointer) {
      struct StructDef* nested = field->type == TYPE_STRUCT
        ? sem_resolve_struct(sem, field->struct_name, field->struct_tagged) : NULL;
      if (field->type == TYPE_STRUCT && !nested) return FALSE;
      if (!sem_check_pointer(sem, values[i], field->type,
            nested ? nested->name : NULL, shape_pointer(field->is_pointer))) return FALSE;
    } else if (field->array_length > 0) {
      struct StructDef* nested = field->type == TYPE_STRUCT
        ? sem_resolve_struct(sem, field->struct_name, field->struct_tagged) : NULL;
      if (field->type == TYPE_STRUCT && !nested) return FALSE;
      // Braces in an array-field context denote an explicit element list.
      if (values[i]->kind == AST_STRUCT_LITERAL && !values[i]->struct_literal.nominal_name &&
          !type_is_vector(values[i]->struct_literal.vector_type)) values[i]->kind = AST_ARRAY_LITERAL;
      if (!sem_check_array_value(sem, values[i], field->type,
            nested ? nested->name : NULL, field->array_length)) return FALSE;
    } else if (field->type == TYPE_STRUCT) {
      struct StructDef* nested = sem_resolve_struct(sem,
        field->struct_name, field->struct_tagged);
      if (!nested || !sem_check_struct_expr(sem, values[i], nested->name)) return FALSE;
    } else if (!sem_check_expr(sem, values[i], field->type)) {
      return FALSE;
    }
  }
  return TRUE;
}

// Value containment cannot form a cycle without pointers.
b8 sem_check_struct_layout(struct Semantic* sem, struct StructDef* def) {
  if (def->layout_state == 2) return TRUE;
  if (def->layout_state == 1)
    return sem_fail(sem, "recursive struct value layout: %s", def->name);
  def->layout_state = 1;
  for (int i = 0; i < def->field_count; i++) {
    struct StructField* field = &def->fields[i];
    if (field->type != TYPE_STRUCT) continue;
    sem->active_span = field->span;
    struct StructDef* nested = sem_resolve_struct(sem,
      field->struct_name, field->struct_tagged);
    if (!nested) return FALSE;
    if (!field->is_pointer && !shape_is_pointer_array(field->array_length) && !sem_check_struct_layout(sem, nested)) return FALSE;
  }
  def->layout_state = 2;
  return TRUE;
}

// Native storage sizing; account for padding and pointer-sized text fields.
u64 sem_element_size(struct Semantic* sem, enum TypeKind type,
                              const char* name, u64* align) {
  if (type == TYPE_STRUCT) {
    struct StructDef* def = sem_find_struct(sem, name);
    u64 size = 0, max_align = def->explicit_alignment ? def->explicit_alignment : 1;
    for (int i = 0; i < def->field_count; i++) {
      struct StructField* field = &def->fields[i];
      struct StructDef* nested = field->type == TYPE_STRUCT
        ? sem_resolve_struct(sem, field->struct_name, field->struct_tagged) : NULL;
      u64 a;
      u64 n;
      if (field->is_pointer || shape_is_pointer_array(field->array_length)) n = a = sizeof(void*);
      else n = sem_element_size(sem, field->type, nested ? nested->name : NULL, &a);
      if (field->array_length > 0) {
        if (n > (u64)INT64_MAX / (u64)shape_array_total(field->array_length)) { *align = a; return INT64_MAX; }
        n *= (u64)shape_array_total(field->array_length);
      }
      if (field->explicit_alignment > a) a = field->explicit_alignment;
      if (size > (u64)INT64_MAX - a || n > (u64)INT64_MAX - size - a) { *align = max_align; return INT64_MAX; }
      if (def->is_union) { if (n > size) size = n; }
      else size = (size + a - 1) / a * a + n;
      if (a > max_align) max_align = a;
    }
    *align = max_align;
    if (size > (u64)INT64_MAX - (max_align - 1)) return INT64_MAX;
    return (size + max_align - 1) / max_align * max_align;
  }
  if (type_is_vector(type)) {
    u64 element_align;
    u64 bytes = sem_element_size(sem, type_vector_element(type), NULL, &element_align) * type_vector_lanes(type);
    // Native fixed-vector allocation size rounds up to ABI alignment.
    // For three lanes, conservatively account for four lanes in array/struct
    // overflow checks. Exact layout queries still use LLVM target data.
    if (type_vector_lanes(type) == 3) bytes += bytes / 3;
    *align = bytes;
    return bytes;
  }
  type = type_representation(type);
  u64 size = (type == TYPE_STR || type_is_callback(type)) ? sizeof(void*) : type == TYPE_R64 ? 8 :
    type == TYPE_R32 ? 4 : type_is_integer(type) ? (u64)type_width(type) / 8 : 1;
  *align = size;
  return size;
}

b8 sem_check_array_size(struct Semantic* sem, enum TypeKind type,
                                  const char* name, i64 length) {
  if (shape_is_array_pointer(length)) {
    if (type == TYPE_VOID) return sem_fail(sem, "void cannot be an array element");
    length = shape_deref(length);
  }
  if (length <= 0) return TRUE;
  u64 align = 1;
  u64 size = shape_is_pointer_array(length) ? sizeof(void*) : sem_element_size(sem, type, name, &align);
  if (!size) size = 1;
  if ((u64)shape_array_total(length) > (u64)PTRDIFF_MAX / size)
    return sem_fail(sem, "array object size exceeds native addressable range");
  return TRUE;
}

// Struct values are nominal: only the exact named type may be copied.
b8 sem_check_struct_expr(struct Semantic* sem, struct Ast* expr,
                                  const char* expected_name) {
  sem->active_span = expr->span;
  sem_lower_constant(sem, expr);
  if (expr->kind == AST_IDENT) {
    struct SemanticLocal* local = sem_find_local(sem, expr->name);
    if (local && local->immutable && local->type == TYPE_STRUCT && !local->array_length) {
      struct SourceSpan span = expr->span;
      *expr = *local->const_value; expr->span = span;
    }
  }
  if (!sem_lower_custom_operator(sem, expr)) return FALSE;
  if (expr->kind == AST_SWITCH_EXPR) return sem_check_switch_expr(sem, expr, TYPE_STRUCT, expected_name);
  if (expr->kind == AST_COMPTIME) return sem_fold_aggregate(sem, expr, TYPE_STRUCT, expected_name, 0);
  if (expr->kind == AST_STRUCT_LITERAL) {
    if (type_is_vector(expr->struct_literal.vector_type)) return sem_fail(sem, "incompatible struct types: vector is not a struct");
    if (expr->struct_literal.nominal_name &&
        strcmp(expr->struct_literal.nominal_name, expected_name) != 0)
      return sem_fail(sem, "incompatible struct types: expected %s, got %s",
        expected_name, expr->struct_literal.nominal_name);
    struct StructDef* def = sem_find_struct(sem, expected_name);
    if (struct_is_split_view(def)) return sem_fail(sem, "split view requires layout_bind or an identical descriptor copy");
    if (!def || !sem_check_struct_fields(sem, def,
          expr->struct_literal.values, expr->struct_literal.count, expr->struct_literal.designators)) return FALSE;
    // Preserve the resolved union identity for recursive static-initializer checks.
    if (def->is_union && expr->struct_literal.designators)
      expr->struct_literal.nominal_name = def->name;
    return TRUE;
  }
  const char* actual_name = NULL;
  if (expr->kind == AST_IDENT || expr->kind == AST_FIELD ||
      expr->kind == AST_INDEX) {
    enum TypeKind type;
    i64 array_length;
    if (!sem_resolve_access(sem, expr, &type, &actual_name, &array_length, TRUE)) return FALSE;
    if (array_length || type != TYPE_STRUCT)
      return sem_fail(sem, "expected struct value: %s", expected_name);
  } else if (expr->kind == AST_CALL) {
    if (!sem_check_call(sem, expr)) return FALSE;
    struct Ast* declaration = expr->call.signature;
    if (declaration->function.return_shape || declaration->function.return_type != TYPE_STRUCT)
      return sem_fail(sem, "expected struct value: %s", expected_name);
    struct StructDef* def = sem_resolve_struct(sem,
      declaration->function.return_struct_name,
      declaration->function.return_struct_tagged);
    if (!def) return FALSE;
    actual_name = def->name;
  } else {
    return sem_fail(sem, "expected struct value: %s", expected_name);
  }
  sem->active_span = expr->span;
  if (strcmp(expected_name, actual_name) != 0)
    return sem_fail(sem, "incompatible struct types: expected %s, got %s",
                    expected_name, actual_name);
  return TRUE;
}

// Identify raw pointer operands before ordinary scalar inference. This does
// not evaluate expressions. Invalid places are diagnosed by resolution.
b8 sem_pointer_candidate(struct Semantic* sem, struct Ast* expr, b8* result) {
  sem_lower_target(sem, expr);
  *result = FALSE;
  if (expr->kind == AST_CAST) {
    *result = shape_is_pointer(expr->type_expr.shape);
    return TRUE;
  }
  if (expr->kind == AST_NULL ||
      (expr->kind == AST_UNARY && expr->unary.op == UN_ADDRESS_OF)) {
    *result = TRUE;
    return TRUE;
  }
  if (expr->kind == AST_BINARY &&
      (expr->binary.op == BIN_ADD || expr->binary.op == BIN_SUB)) {
    if (!sem_pointer_candidate(sem, expr->binary.left, result)) return FALSE;
    if (*result && expr->binary.op == BIN_SUB) {
      b8 right;
      if (!sem_pointer_candidate(sem, expr->binary.right, &right)) return FALSE;
      if (right) *result = FALSE; // Pointer difference is a signed integer.
    }
    return TRUE;
  }
  if (expr->kind == AST_IDENT || expr->kind == AST_FIELD || expr->kind == AST_INDEX) {
    enum TypeKind type;
    const char* name;
    i64 length;
    if (!sem_resolve_access(sem, expr, &type, &name, &length, TRUE)) return FALSE;
    *result = shape_is_pointer(length);
  }
  if (expr->kind == AST_CALL) {
    if (!expr->call.receiver && !expr->call.indirect && strcmp(expr->call.callee, "print") == 0) return TRUE;
    if (!sem_check_call(sem, expr)) return FALSE;
    *result = shape_is_pointer(expr->call.signature->function.return_shape);
  }
  return TRUE;
}

// Resolve the complete object type without generating or evaluating a value.
internal b8 sem_query_expression(struct Semantic* sem, struct Ast* query,
    enum TypeKind* type, const char** name, i64* shape) {
  struct Ast* operand = query->type_expr.operand;
  *name = NULL;
  *shape = ARRAY_SCALAR;
  sem->active_span = operand->span;
  sem_lower_implicit_field(sem, operand);
  sem_lower_constant(sem, operand);
  sem_lower_target(sem, operand);
  if (operand->kind == AST_STRUCT_LITERAL && operand->struct_literal.nominal_name) {
    *type = TYPE_STRUCT;
    *name = operand->struct_literal.nominal_name;
    return TRUE;
  }
  if (query->type_expr.ambiguous_name) {
    struct Ast* ident = operand->kind == AST_INDEX ? operand->index.base : operand;
    sem_lower_implicit_field(sem, ident);
    if (ident->kind == AST_IDENT && !sem_find_local(sem, ident->name)) {
      struct CallbackType* cb = sem_callback_name(sem, ident->name);
      struct EnumDef* en = sem_enum_name(sem, ident->name);
      struct TypeAlias* declared = sem_type_alias(sem, ident->name);
      if (declared) {
        *type = declared->type;
        *shape = declared->shape;
        *name = declared->struct_name;
      } else if (cb) *type = cb->type;
      else if (en) *type = en->type;
      else {
        struct StructDef* def = sem_find_struct_alias(sem, ident->name);
        if (!def) def = sem_resolve_struct(sem, ident->name, FALSE);
        if (!def) return FALSE;
        *type = TYPE_STRUCT;
        *name = def->name;
      }
      if (operand->kind == AST_INDEX) {
        if (*shape) return sem_fail(sem, "Additional suffixes on shaped aliases are not supported yet");
        struct Ast* length = operand->index.offset;
        u64 value;
        if (!sem_layout_integer(sem, length, ARRAY_POINTER_TAG - 1,
              "Array length must be a positive representable integer", &value)) return FALSE;
        *shape = (i64)value;
      }
      return TRUE;
    }
  }
  if (operand->kind == AST_IDENT || operand->kind == AST_INDEX ||
      operand->kind == AST_FIELD) {
    if (!sem_resolve_access(sem, operand, type, name, shape, TRUE)) return FALSE;
    // Borrowed array parameters are pointer-backed, not owned array objects.
    if (operand->kind == AST_IDENT && *shape &&
        sem_find_local(sem, operand->name)->borrowed && !shape_is_pointer(*shape))
      *shape = ARRAY_RAW_POINTER;
    return TRUE;
  }
  if (operand->kind == AST_CALL) {
    if (!operand->call.receiver && !operand->call.indirect && strcmp(operand->call.callee, "print") == 0)
      return sem_fail(sem, "print cannot be used as an expression");
    if (!sem_check_call(sem, operand)) return FALSE;
    struct Ast* fn = operand->call.signature;
    *type = fn->function.return_type;
    *shape = fn->function.return_shape;
    if (*type == TYPE_STRUCT) {
      struct StructDef* def = sem_resolve_struct(sem, fn->function.return_struct_name,
                                                fn->function.return_struct_tagged);
      if (!def) return FALSE;
      *name = def->name;
    }
    return TRUE;
  }
  if (operand->kind == AST_NULL)
    return sem_fail(sem, "null requires a raw pointer context");
  b8 pointer;
  if (!sem_pointer_candidate(sem, operand, &pointer)) return FALSE;
  if (pointer) return sem_pointer_expr(sem, operand, type, name, shape);
  return sem_infer_expr(sem, operand, type) && sem_check_expr(sem, operand, *type);
}

// View layout queries are type-only with respect to the descriptor. The
// requested length is a runtime usize, independent of the current binding.
b8 sem_check_view_layout_query(struct Semantic* sem, struct Ast* expr) {
  if (!expr->type_expr.resolved) {
    struct Ast* operand = expr->type_expr.operand;
    if (operand->kind != AST_IDENT && operand->kind != AST_FIELD && operand->kind != AST_INDEX)
      return sem_fail(sem, "layout query requires an addressable view");
    enum TypeKind type; const char* name; i64 shape;
    if (!sem_resolve_access(sem, operand, &type, &name, &shape, TRUE)) return FALSE;
    struct StructDef* def = type == TYPE_STRUCT && !shape ? sem_find_struct(sem, name) : NULL;
    if (!struct_is_any_view(def))
      return sem_fail(sem, "layout query requires an addressable view");
    struct StructField* element = &def->fields[0];
    expr->type_expr.type = struct_is_split_view(def) ? TYPE_STRUCT : element->type;
    expr->type_expr.struct_name = struct_is_split_view(def) ? def->name : element->struct_name;
    expr->type_expr.tagged = TRUE;
    expr->type_expr.shape = ARRAY_SCALAR;
    expr->type_expr.resolved = TRUE;
  }
  return expr->kind != AST_LAYOUT_SIZE ||
    sem_check_expr(sem, expr->type_expr.length_expr, TYPE_USIZE);
}

b8 sem_check_type_query(struct Semantic* sem, struct Ast* expr) {
  if (expr->type_expr.resolved) return TRUE;
  if (expr->kind == AST_OFFSET) {
    if (expr->type_expr.type != TYPE_STRUCT)
      return sem_fail(sem, "offset requires a struct type");
    struct StructDef* def = sem_resolve_struct(sem, expr->type_expr.struct_name,
                                              expr->type_expr.tagged);
    if (!def) return FALSE;
    struct StructField* field = sem_find_field(def, expr->type_expr.offset_field);
    if (!field) return sem_fail(sem, "unknown struct field: %s", expr->type_expr.offset_field);
    expr->type_expr.offset_index = (u32)(field - def->fields);
    expr->type_expr.struct_name = def->name;
    expr->type_expr.tagged = TRUE;
    expr->type_expr.resolved = TRUE;
    return TRUE;
  }
  enum TypeKind type = expr->type_expr.type;
  i64 shape = expr->type_expr.shape;
  const char* name = NULL;
  if (expr->type_expr.operand) {
    if (!sem_query_expression(sem, expr, &type, &name, &shape)) return FALSE;
  } else if (type == TYPE_STRUCT) {
    struct StructDef* def = sem_resolve_struct(sem, expr->type_expr.struct_name,
                                              expr->type_expr.tagged);
    if (!def) return FALSE;
    name = def->name;
  }
  if (expr->type_expr.length_expr) {
    u64 value;
    if (!sem_layout_integer(sem, expr->type_expr.length_expr, ARRAY_POINTER_TAG - 1,
          "Array length must be a positive representable integer", &value)) return FALSE;
    shape = (i64)value;
  }
  if (type == TYPE_VOID && !shape_is_pointer(shape) && !shape_is_pointer_array(shape))
    return sem_fail(sem, "type query requires a complete object type");
  if (!sem_check_array_size(sem, type, name, shape)) return FALSE;
  // Code generation only needs this canonical type, never the operand AST.
  expr->type_expr.type = type;
  expr->type_expr.shape = shape;
  expr->type_expr.struct_name = (char*)name;
  expr->type_expr.tagged = TRUE;
  expr->type_expr.resolved = TRUE;
  return TRUE;
}

// Resolve only a type spelling, never evaluate an object or a function call.
internal b8 sem_type_info_operand(struct Semantic* sem, struct Ast* expr,
                                    struct StructDef** def) {
  *def = NULL;
  if (expr->type_expr.type == TYPE_STRUCT) {
    *def = sem_resolve_struct(sem, expr->type_expr.struct_name, expr->type_expr.tagged);
    if (!*def) return FALSE;
  }
  return sem_check_array_size(sem, expr->type_expr.type,
      *def ? (*def)->name : NULL, expr->type_expr.shape);
}

b8 sem_fold_type_info(struct Semantic* sem, struct Ast* expr) {
  struct StructDef* def;
  if (!sem_type_info_operand(sem, expr, &def)) return FALSE;
  enum TypeKind type = expr->type_expr.type;
  i64 shape = expr->type_expr.shape;
  enum TypeKind result = TYPE_BOOL;
  u64 bits = 0;
  switch (expr->type_expr.offset_index) {
    case TYPE_INFO_INTEGER: bits = !shape && type_is_integer(type); break;
    case TYPE_INFO_FLOAT: bits = !shape && type_is_float(type); break;
    case TYPE_INFO_BOOL: bits = !shape && type == TYPE_BOOL; break;
    case TYPE_INFO_SIMD: bits = !shape && type_is_vector(type) && !type_is_mask(type); break;
    case TYPE_INFO_MASK: bits = !shape && type_is_mask(type); break;
    case TYPE_INFO_POINTER: bits = shape_is_pointer(shape); break;
    case TYPE_INFO_ARRAY: bits = shape > 0; break;
    case TYPE_INFO_STRUCT: bits = !shape && def && !def->is_union; break;
    case TYPE_INFO_UNION: bits = !shape && def && def->is_union; break;
    case TYPE_INFO_ENUM: bits = !shape && type_is_enum(type); break;
    case TYPE_INFO_DISTINCT: bits = !shape && type_is_distinct(type); break;
    case TYPE_INFO_LANES:
      if (shape || !type_is_vector(type))
        return sem_fail(sem, "lane_count requires a SIMD or mask type");
      result = TYPE_USIZE; bits = type_vector_lanes(type); break;
    case TYPE_INFO_FIELDS:
      if (shape || !def || struct_is_any_view(def) || struct_is_split_layout(def))
        return sem_fail(sem, "field_count requires an ordinary struct or union type");
      result = TYPE_USIZE; bits = (u64)def->field_count; break;
    case TYPE_INFO_SAME: {
      struct Ast* rhs = expr->type_expr.operand;
      struct StructDef* other;
      if (!sem_type_info_operand(sem, rhs, &other)) return FALSE;
      bits = type == rhs->type_expr.type && shape == rhs->type_expr.shape && def == other;
      break;
    }
    default: return sem_fail(sem, "unknown type information query");
  }
  // Existing constant representation handles both runtime contexts and comptime.
  expr->kind = AST_COMPTIME_VALUE;
  expr->comptime.operand = NULL;
  expr->comptime.type = result;
  expr->comptime.bits = bits;
  return TRUE;
}

// Bitcasts deliberately exclude masks, enums, pointers and aggregate storage.
// Numeric scalar and vector types have no padding bits in LLVM's value type.
unsigned bitcast_width(enum TypeKind type) {
  unsigned lanes = 1;
  if (type_is_vector(type)) {
    lanes = type_vector_lanes(type);
    type = type_vector_element(type);
  }
  if (!type_is_numeric(type)) return 0;
  return lanes * (type_is_float(type) ? (type == TYPE_R32 ? 32 : 64) : (unsigned)type_width(type));
}

b8 sem_check_bitcast(struct Semantic* sem, struct Ast* expr) {
  unsigned target_width = bitcast_width(expr->type_expr.type);
  if (expr->type_expr.shape || !target_width)
    return sem_fail(sem, "bitcast target must be a numeric scalar or vector");
  enum TypeKind source;
  struct Ast* operand = expr->type_expr.operand;
  if (!sem_infer_expr(sem, operand, &source)) return FALSE;
  unsigned source_width = bitcast_width(source);
  if (!source_width)
    return sem_fail(sem, "bitcast source must be a numeric scalar or vector");
  if (source_width != target_width)
    return sem_fail(sem, "bitcast requires equal total bit widths (%u and %u)", source_width, target_width);
  return sem_check_expr(sem, operand, source);
}

b8 sem_check_cast(struct Semantic* sem, struct Ast* expr) {
  if (expr->type_expr.reinterpret_bits) return sem_check_bitcast(sem, expr);
  struct Ast* operand = expr->type_expr.operand;
  enum TypeKind target = expr->type_expr.type;
  i64 shape = expr->type_expr.shape;
  if (shape > 0 || (!shape && !type_is_numeric(target) && !type_is_enum(target) && !type_is_distinct(target) && !type_is_vector(target)))
    return sem_fail(sem, "cast target must be a numeric type or raw pointer");
  if (target == TYPE_STRUCT && !sem_resolve_struct(sem,
      expr->type_expr.struct_name, expr->type_expr.tagged)) return FALSE;
  b8 pointer;
  if (!sem_pointer_candidate(sem, operand, &pointer)) return FALSE;
  if (operand->kind == AST_IDENT || operand->kind == AST_FIELD || operand->kind == AST_INDEX) {
    enum TypeKind type;
    const char* name;
    i64 length;
    if (!sem_resolve_access(sem, operand, &type, &name, &length, TRUE)) return FALSE;
    pointer = length != 0;
  }
  if (pointer) {
    if (operand->kind == AST_NULL)
      return shape_is_pointer(shape) ? TRUE : sem_fail(sem, "null cast requires a pointer target");
    enum TypeKind type;
    const char* name;
    i64 length;
    if (!sem_pointer_expr(sem, operand, &type, &name, &length)) return FALSE;
    if (shape_is_pointer(shape) || target == TYPE_U64 || target == TYPE_USIZE) return TRUE;
    return sem_fail(sem, "pointer cast requires a pointer or u64 target");
  }
  enum TypeKind source;
  if (!sem_infer_expr(sem, operand, &source) || !sem_check_expr(sem, operand, source)) return FALSE;
  if (shape_is_pointer(shape)) {
    if (source == TYPE_U64 || source == TYPE_USIZE) return TRUE;
    return sem_fail(sem, "integer-to-pointer cast requires u64");
  }
  if (type_is_mask(target) || type_is_mask(source)) {
    if (source == target) return TRUE;
    return sem_fail(sem, "mask casts require identical mask types; use select for numeric conversion");
  }
  if (type_is_vector(target)) {
    if (type_is_vector(source)) {
      if (type_vector_lanes(source) != type_vector_lanes(target))
        return sem_fail(sem, "vector cast requires identical lane counts");
      return TRUE;
    }
    if (!type_is_numeric(source))
      return sem_fail(sem, "vector broadcast requires a numeric scalar source");
    return TRUE;
  }
  if (type_is_vector(source))
    return sem_fail(sem, "vector-to-scalar cast requires explicit lane selection");
  if (type_is_distinct(source) || type_is_distinct(target)) {
    if (source == target || (type_is_distinct(source) && type_is_integer(target)) ||
        (type_is_integer(source) && type_is_distinct(target))) return TRUE;
    return sem_fail(sem, "distinct type cast requires an integer or the same distinct type");
  }
  if (type_is_enum(source) || type_is_enum(target)) {
    if (source == target || (type_is_enum(source) && type_is_integer(target)) ||
        (type_is_integer(source) && type_is_enum(target))) return TRUE;
    return sem_fail(sem, "enum cast requires an integer or the same enum type");
  }
  if (!type_is_numeric(source)) return sem_fail(sem, "numeric cast requires a numeric source");
  return TRUE;
}

b8 sem_layout_integer(struct Semantic* sem, struct Ast* expr, u64 limit,
                               const char* message, u64* out) {
  struct Ast folded = {0};
  folded.kind = AST_COMPTIME;
  folded.span = expr->span;
  folded.comptime.operand = expr;
  enum TypeKind type;
  if (!sem_comptime(sem, &folded, &type)) return FALSE;
  u64 bits = folded.comptime.bits;
  sem->active_span = expr->span;
  if (!type_is_integer(type) || ct_negative(bits, type) || !bits || bits > limit ||
      (limit == ARRAY_POINTER_TAG - 1 && shape_is_multi_array((i64)bits)))
    return sem_fail(sem, "%s", message);
  *out = bits;
  return TRUE;
}

// Like array extents, designator indices are compile-time integer expressions.
internal b8 sem_array_designated_index(struct Semantic* sem, struct AstDesignator* d, i64 length) {
  if (!d->index) return sem_fail(sem, "array initializer requires an index designator");
  if (d->ordinal) return d->ordinal <= (u64)length || sem_fail(sem, "designated array index out of bounds");
  struct Ast folded = {0};
  folded.kind = AST_COMPTIME;
  folded.span = d->index->span;
  folded.comptime.operand = d->index;
  enum TypeKind type;
  if (!sem_comptime(sem, &folded, &type)) return FALSE;
  sem->active_span = d->index->span;
  if (!(type_is_integer(type) || (type_is_enum(type) && !type_is_distinct(type))))
    return sem_fail(sem, "array designator requires a constant integer or enum index");
  u64 bits = folded.comptime.bits;
  if (ct_negative(bits, type) || bits >= (u64)length || bits >= UINT32_MAX)
    return sem_fail(sem, "designated array index out of bounds or unrepresentable");
  d->ordinal = (unsigned)bits + 1;
  return TRUE;
}

internal b8 sem_resolve_signature_bound(struct Semantic* sem, enum TypeKind type,
    const char* name, b8 tagged, struct Ast* expr, i64* length) {
  if (!expr) return TRUE;
  u64 value;
  if (!sem_layout_integer(sem, expr, ARRAY_POINTER_TAG - 1,
      "Array length must be a positive representable integer", &value)) return FALSE;
  struct StructDef* def = type == TYPE_STRUCT ? sem_resolve_struct(sem, name, tagged) : NULL;
  if (type == TYPE_STRUCT && !def) return FALSE;
  if (!sem_check_array_size(sem, type, def ? def->name : NULL, (i64)value)) return FALSE;
  *length = (i64)value;
  return TRUE;
}

b8 sem_resolve_signature(struct Semantic* sem, struct Ast* fn) {
  if (fn->function.signature_state == 2) return TRUE;
  if (fn->function.signature_state == 1) {
    sem->active_span = fn->span;
    return sem_fail(sem, "circular compile-time function signature: %s", fn->function.name);
  }
  b8 pending = fn->function.return_length_expr != NULL;
  for (int i = 0; i < fn->function.parameter_count; i++)
    if (fn->function.parameters[i].length_expr) pending = TRUE;
  if (!pending) { fn->function.signature_state = 2; return TRUE; }

  fn->function.signature_state = 1;
  struct CompilerArenaMark mark = compiler_arena_mark(sem->frame_scratch);
  struct Semantic* scope = compiler_arena_alloc(sem->frame_scratch, sizeof(*scope), FALSE);
  if (!scope) return sem_fail(sem, "out of memory resolving function signature");
  sem_init_child(scope, sem);
  scope->ct_frame = FALSE;
  b8 ok = sem_resolve_signature_bound(scope, fn->function.return_type,
    fn->function.return_struct_name, fn->function.return_struct_tagged,
    fn->function.return_length_expr, &fn->function.return_shape);
  for (int i = 0; ok && i < fn->function.parameter_count; i++) {
    struct Parameter* param = &fn->function.parameters[i];
    ok = sem_resolve_signature_bound(scope, param->type, param->struct_name,
      param->struct_tagged, param->length_expr, &param->array_length);
  }
  compiler_arena_rewind(sem->frame_scratch, mark);
  if (!ok) return FALSE;
  fn->function.signature_state = 2;
  return TRUE;
}

b8 sem_resolve_alignment(struct Semantic* sem, struct Ast* stmt) {
  if (!stmt->alignment_expr) return TRUE;
  const char* message = "align requires a positive power-of-two integer at most 536870912";
  u64 value;
  if (!sem_layout_integer(sem, stmt->alignment_expr, 1ULL << 29, message, &value)) return FALSE;
  if (value & (value - 1)) return sem_fail(sem, "%s", message);
  stmt->explicit_alignment = (u32)value;
  stmt->alignment_expr = NULL;
  return TRUE;
}

// Check an expression against its destination, including implicit i32 -> i64
// widening. Never silently narrow i64 or convert integers to/from bool.
b8 sem_signature_type(struct Semantic* sem, enum TypeKind a, const char* an, b8 at,
    i64 ashape, enum TypeKind b, const char* bn, b8 bt, i64 bshape) {
  if (a != b || ashape != bshape) return FALSE;
  if (a != TYPE_STRUCT) return TRUE;
  struct StructDef* ad = sem_resolve_struct(sem, an, at);
  struct StructDef* bd = sem_resolve_struct(sem, bn, bt);
  return ad && ad == bd;
}

b8 sem_callback_matches(struct Semantic* sem, struct Ast* fn, struct Ast* sig) {
  if (fn->function.method_owner || strcmp(fn->function.name, "main") == 0 ||
      (fn->function.nodiscard && !sig->function.nodiscard) ||
      fn->function.parameter_count != sig->function.parameter_count ||
      !sem_signature_type(sem, fn->function.return_type, fn->function.return_struct_name,
        fn->function.return_struct_tagged, fn->function.return_shape, sig->function.return_type,
        sig->function.return_struct_name, sig->function.return_struct_tagged, sig->function.return_shape)) return FALSE;
  for (int i = 0; i < fn->function.parameter_count; i++) {
    struct Parameter* a = &fn->function.parameters[i];
    struct Parameter* b = &sig->function.parameters[i];
    if (!sem_signature_type(sem, a->type, a->struct_name, a->struct_tagged, a->array_length,
      b->type, b->struct_name, b->struct_tagged, b->array_length)) return FALSE;
  }
  return TRUE;
}

// The static union carrier can represent numeric scalar bits or a native
// pointer relocation, but cannot encode arbitrary aggregate relocations.
internal b8 sem_union_numeric_storage(struct StructField* f) {
  enum TypeKind t = type_representation(f->type);
  return !f->is_pointer && !f->array_length &&
    (type_is_integer(t) || type_is_float(t) || t == TYPE_BOOL || t == TYPE_CHAR);
}

internal b8 sem_storage_constant(struct Semantic* sem, struct Ast* value) {
  if (value->kind == AST_IDENT) {
    struct SemanticLocal* local = sem_find_local(sem, value->name);
    if (local && local->immutable && !local->array_length && type_is_vector(local->type)) {
      struct SourceSpan span = value->span;
      *value = *local->const_value; value->span = span;
    }
  }
  if ((value->kind == AST_INDEX || value->kind == AST_FIELD) && sem_const_root(sem, value)) {
    enum TypeKind type; const char* name; i64 shape;
    if (!sem_resolve_access(sem, value, &type, &name, &shape, TRUE)) return FALSE;
    struct Ast operand = *value;
    struct Ast folded = {0};
    folded.kind = AST_COMPTIME; folded.span = value->span; folded.comptime.operand = &operand;
    b8 valid = shape || type == TYPE_STRUCT
      ? sem_fold_aggregate(sem, &folded, type, name, shape)
      : sem_comptime(sem, &folded, &type);
    if (!valid) return FALSE;
    *value = folded;
    return TRUE;
  }
  switch (value->kind) {
    case AST_INT: case AST_FLOAT: case AST_BOOL: case AST_CHAR:
    case AST_STRING: case AST_NULL: case AST_FUNCTION_REF:
    case AST_SIZE: case AST_ALIGNMENT: case AST_OFFSET:
    case AST_COMPTIME_VALUE: return TRUE;
    case AST_UNARY: {
      if (value->unary.op != UN_ADDRESS_OF || value->unary.operand->kind != AST_IDENT)
        return FALSE;
      struct SemanticLocal* target = sem_find_local(sem, value->unary.operand->name);
      return target && target->persistent && !target->thread_local_storage;
    }
    case AST_ARRAY_LITERAL: case AST_STRUCT_LITERAL:
      if (value->kind == AST_STRUCT_LITERAL && value->struct_literal.designators &&
          value->struct_literal.nominal_name) {
        struct StructDef* def = sem_find_struct(sem, value->struct_literal.nominal_name);
        if (def && def->is_union && value->struct_literal.designators[0].ordinal != 1) {
          struct StructField* first = &def->fields[0];
          struct StructField* selected = &def->fields[value->struct_literal.designators[0].ordinal - 1];
          if (!(sem_union_numeric_storage(first) && sem_union_numeric_storage(selected)) &&
              !(first->is_pointer && selected->is_pointer))
            return sem_fail(sem, "static designated union member requires compatible scalar or pointer storage");
        }
      }
      for (int i = 0; i < value->struct_literal.count; i++)
        if (!sem_storage_constant(sem, value->struct_literal.values[i])) return FALSE;
      return TRUE;
    default: return FALSE;
  }
}

b8 sem_storage_initializer(struct Semantic* sem, struct Ast* decl,
                                    struct Ast* value) {
  if (!decl->persistent_storage || sem_storage_constant(sem, value)) return TRUE;
  sem->active_span = value->span;
  return sem_fail(sem, "global and persist initializers must be compile-time constants (including thread_local; TLS addresses are not constants)");
}

// Value containment is acyclic after struct layout validation. Raw pointers
// do not own the referenced record and therefore do not embed its views.
b8 sem_contains_view(struct Semantic* sem, struct StructDef* def) {
  if (!def) return FALSE;
  if (struct_is_any_view(def)) return TRUE;
  for (int i = 0; i < def->field_count; i++) {
    struct StructField* f = &def->fields[i];
    if (f->type == TYPE_STRUCT && !f->is_pointer && !shape_is_pointer_array(f->array_length) &&
        sem_contains_view(sem, f->struct_tagged ? sem_find_struct(sem, f->struct_name)
          : sem_find_struct_alias(sem, f->struct_name))) return TRUE;
  }
  return FALSE;
}
