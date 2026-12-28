#include <limits.h>
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "semantic_internal.h"
#include "integer.h"
#include "numeric.h"
#include "target_options.h"

internal SemanticProfileObserver profile_observer;
void semantic_set_profile_observer(SemanticProfileObserver observer) {
  profile_observer = observer;
}

internal struct Ast* ct_switch_value(struct Semantic* sem, struct Ast* expr);

// Evaluate typed expressions in isolated compile-time function frames.
// Use unsigned bit patterns so host C signed overflow never affects results.
int ct_width(enum TypeKind type) {
  return type == TYPE_BOOL ? 1 : type == TYPE_CHAR ? 8 : type_width(type);
}

internal b8 ct_type(enum TypeKind type) {
  return ct_width(type) != 0 || type_is_float(type);
}

u64 ct_mask(enum TypeKind type) {
  int width = ct_width(type);
  return width == 64 ? UINT64_MAX : (1ULL << width) - 1;
}

b8 ct_negative(u64 bits, enum TypeKind type) {
  return type_is_signed(type_representation(type)) && (bits & (1ULL << (ct_width(type) - 1))) != 0;
}

u64 ct_convert(u64 bits, enum TypeKind from, enum TypeKind to) {
  if (ct_negative(bits, from)) bits |= ~ct_mask(from);
  return bits & ct_mask(to);
}

// Scalar slots carry the exact native-width representation, including f32
// NaN payloads. Conversion to a host floating value is for arithmetic only.
internal u64 ct_float_bits(float value) {
  u32 bits;
  memcpy(&bits, &value, sizeof(bits));
  return bits;
}

internal float ct_float(u64 bits) {
  u32 raw = (u32)bits;
  float value;
  memcpy(&value, &raw, sizeof(value));
  return value;
}

internal u64 ct_real_bits(double value, enum TypeKind type) {
  if (type == TYPE_R32) return ct_float_bits((float)value);
  u64 bits;
  memcpy(&bits, &value, sizeof(bits));
  return bits;
}

internal double ct_real(u64 bits, enum TypeKind type) {
  if (type == TYPE_R32) return (double)ct_float(bits);
  double value;
  memcpy(&value, &bits, sizeof(value));
  return value;
}

internal b8 ct_convert_value(struct Semantic* sem, u64 bits, enum TypeKind from,
                              enum TypeKind to, u64* out) {
  if (from == to) { *out = bits; return TRUE; }
  if (type_is_float(to)) {
    if (type_is_float(from)) {
      double value = ct_real(bits, from);
      *out = ct_real_bits(value, to);
    } else {
      b8 negative = ct_negative(bits, from);
      u64 magnitude = negative ? (0ULL - bits) & ct_mask(from) : bits;
      double value = to == TYPE_R32 ? (double)(float)magnitude : (double)magnitude;
      *out = ct_real_bits(negative ? -value : value, to);
    }
    return TRUE;
  }
  if (type_is_float(from)) {
    double value = ct_real(bits, from);
    double power = (double)(1ULL << (type_width(to) - 1));
    double minimum = type_is_signed(to) ? -power : 0.0;
    double maximum = type_is_signed(to) ? power : power * 2.0;
    double lower = minimum - 1.0;
    if (!(value < maximum && (lower == minimum ? value >= lower : value > lower)))
      return sem_fail(sem, "floating-point cast out of range in comptime expression");
    *out = (type_is_signed(to) ? (u64)(i64)value : (u64)value) & ct_mask(to);
    return TRUE;
  }
  *out = ct_convert(bits, from, to);
  return TRUE;
}

internal b8 ct_step(struct Semantic* sem, struct SourceSpan span) {
  sem->active_span = span;
  if (!sem->ct_steps || !*sem->ct_steps)
    return sem_fail(sem, "comptime evaluation step limit exceeded");
  --*sem->ct_steps;
  return TRUE;
}

internal b8 ct_call(struct Semantic* sem, struct Ast* expr, enum TypeKind expected, u64* out);
internal b8 ct_call_impl(struct Semantic* sem, struct Ast* expr, enum TypeKind expected, u64* out, u64* aggregate, const u64* receiver);
internal b8 ct_vector(struct Semantic* sem, struct Ast* expr, enum TypeKind type, u64* out);
internal b8 ct_aggregate_type(enum TypeKind type) { return type == TYPE_STRUCT || type_is_vector(type); }
internal b8 ct_eval(struct Semantic* sem, struct Ast* expr, enum TypeKind expected, u64* out);
internal b8 ct_checked_expr(struct Semantic* sem, struct Ast* expr, enum TypeKind type, u64* out);

internal b8 ct_charge(struct Semantic* sem, u64 count) {
  if (!sem->ct_steps || count > *sem->ct_steps)
    return sem_fail(sem, "comptime evaluation step limit exceeded");
  *sem->ct_steps -= count;
  return TRUE;
}

internal u64* ct_alloc(struct Semantic* sem, u64 count) {
  if (!count || !ct_charge(sem, count)) return NULL;
  if (count > SIZE_MAX / sizeof(u64)) { sem_fail(sem, "out of memory creating comptime aggregate"); return NULL; }
  u64* data = compiler_arena_alloc(sem->ct_allocations, (size_t)count * sizeof(u64), FALSE);
  if (!data) sem_fail(sem, "out of memory creating comptime aggregate");
  return data;
}

// Slots are evaluator scalar values, not target byte layout.
internal b8 ct_slots(struct Semantic* sem, enum TypeKind type, const char* name, i64 length, u64* out) {
  if (length < 0 || shape_is_pointer_array(length)) return sem_fail(sem, "comptime aggregates cannot contain pointers");
  u64 count = 1;
  if (type == TYPE_STRUCT) {
    struct StructDef* def = sem_find_struct(sem, name);
    if (!def) return sem_fail(sem, "unknown comptime struct type");
    if (def->is_union) return sem_fail(sem, "comptime union values are not supported yet");
    count = 0;
    for (int i = 0; i < def->field_count; i++) {
      struct StructField* field = &def->fields[i];
      struct StructDef* nested = field->type == TYPE_STRUCT ? sem_resolve_struct(sem, field->struct_name, field->struct_tagged) : NULL;
      u64 slots;
      if (field->type == TYPE_STRUCT && !nested) return FALSE;
      if (!ct_slots(sem, field->type, nested ? nested->name : NULL,
            field->array_length ? field->array_length : shape_pointer(field->is_pointer), &slots)) return FALSE;
      if (slots > 100000 - count) return sem_fail(sem, "comptime aggregate exceeds slot limit");
      count += slots;
    }
  } else if (type_is_vector(type)) count = type_vector_lanes(type);
  else if (!ct_type(type)) return sem_fail(sem, "comptime aggregate requires scalar fields or elements");
  if (!count || (length > 0 && (u64)shape_array_total(length) > 100000 / count)) return sem_fail(sem, "comptime aggregate exceeds slot limit");
  *out = count * (length > 0 ? (u64)shape_array_total(length) : 1);
  return TRUE;
}

internal b8 ct_aggregate(struct Semantic* sem, struct Ast* expr, enum TypeKind type, const char* name, i64 shape, u64* out);

internal b8 ct_place(struct Semantic* sem, struct Ast* expr, enum TypeKind* type, const char** name, i64* shape, u64** data) {
  if (!ct_step(sem, expr->span)) return FALSE;
  if (expr->kind == AST_IDENT) {
    struct SemanticLocal* local = sem_find_local(sem, expr->name);
    if (!local || (!local->immutable && (!sem->ct_frame || local->file_scope)) || local->persistent ||
        (local->borrowed && (local->array_length <= 0 || !local->ct_data)))
      return sem_fail(sem, "comptime aggregate requires an automatic frame local");
    *type = local->type; *name = local->struct_name; *shape = local->array_length;
    *data = local->ct_data ? local->ct_data : &local->ct_bits;
    return TRUE;
  }
  if (expr->kind == AST_INDEX) {
    if (ast_is_aosoa_column(expr->index.base)) {
      struct Ast* column = expr->index.base;
      if (ast_is_split_vector(expr)) return sem_fail(sem, "split vector is not a contiguous comptime place");
      if (!ct_place(sem, ast_aosoa_column_owner(column), type, name, shape, data)) return FALSE;
      struct StructDef* wrapper = sem_find_struct(sem, *name);
      if (struct_is_split_view(wrapper)) return sem_fail(sem, "split view backing storage is runtime-only");
      if (*shape || *type != TYPE_STRUCT ||
          !(struct_is_native_aosoa(wrapper) || struct_is_component_aosoa(wrapper)))
        return sem_fail(sem, "invalid comptime AoSoA selection");
      struct StructDef* block = sem_find_struct(sem, wrapper->fields[0].struct_name);
      struct Ast* path[AOSOA_COLUMN_PATH_MAX];
      unsigned count = ast_aosoa_column_path(column, path);
      u64 index, block_slots, stride;
      enum TypeKind index_type;
      if (!sem_infer_expr(sem, expr->index.offset, &index_type) || !type_is_integer(index_type) ||
          !ct_checked_expr(sem, expr->index.offset, index_type, &index)) return FALSE;
      if (ct_negative(index, index_type) || index >= (u64)wrapper->aosoa_count)
        return sem_fail(sem, "array index out of bounds in comptime expression");
      if (!count || !block || !ct_slots(sem, TYPE_STRUCT, block->name, 0, &block_slots)) return FALSE;
      struct StructDef* group = block;
      struct StructField* selected = NULL;
      for (unsigned n = count; n > 0; n--) {
        unsigned ordinal = path[n - 1]->field.ordinal;
        if (!group || !ordinal || ordinal > (unsigned)group->field_count)
          return sem_fail(sem, "invalid comptime AoSoA field path");
        for (unsigned i = 0; i + 1 < ordinal; i++) {
          struct StructField* field = &group->fields[i];
          if (!ct_slots(sem, field->type, field->struct_name, field->array_length, &stride)) return FALSE;
          *data += stride;
        }
        selected = &group->fields[ordinal - 1];
        group = selected->type == TYPE_STRUCT ? sem_find_struct(sem, selected->struct_name) : NULL;
      }
      if (!selected || selected->array_length <= 0 || selected->type == TYPE_STRUCT)
        return sem_fail(sem, "invalid comptime AoSoA leaf");
      u64 width = (u64)selected->array_length;
      *data += (index / width) * block_slots;
      if (!ct_slots(sem, selected->type, NULL, 0, &stride)) return FALSE;
      *data += (index % width) * stride;
      *type = selected->type; *name = NULL; *shape = 0;
      return TRUE;
    }
    if (!ct_place(sem, expr->index.base, type, name, shape, data)) return FALSE;
    if (!*shape && type_is_vector(*type)) {
      *shape = (i64)type_vector_lanes(*type);
      *type = type_vector_element(*type);
    }
    if (*shape <= 0) return sem_fail(sem, "comptime indexing requires a bounded array");
    enum TypeKind index_type;
    u64 index, stride;
    if (!sem_infer_expr(sem, expr->index.offset, &index_type) || !type_is_integer(index_type)) return sem_fail(sem, "array index must be an integer");
    if (!ct_checked_expr(sem, expr->index.offset, index_type, &index)) return FALSE;
    if (ct_negative(index, index_type) || index >= (u64)shape_array_count(*shape)) return sem_fail(sem, "array index out of bounds in comptime expression");
    i64 child = shape_deref(*shape);
    if (!ct_slots(sem, *type, *name, child, &stride)) return FALSE;
    *data += index * stride; *shape = child;
    return TRUE;
  }
  if (expr->kind == AST_FIELD) {
    if (expr->field.aggregate_source) {
      u64 slots;
      *type = TYPE_STRUCT; *name = expr->field.aggregate_source; *shape = 0;
      if (!ct_slots(sem, *type, *name, 0, &slots)) return FALSE;
      *data = ct_alloc(sem, slots);
      if (!*data || !ct_aggregate(sem, expr->field.base, *type, *name, 0, *data)) return FALSE;
    } else if (!ct_place(sem, expr->field.base, type, name, shape, data)) return FALSE;
    if (!*shape && type_is_vector(*type)) {
      int lane = type_vector_component(*type, expr->field.field);
      if (lane < 0) return sem_fail(sem, "invalid named vector component: %s", expr->field.field);
      *data += lane;
      *type = type_vector_element(*type);
      return TRUE;
    }
    if (*type != TYPE_STRUCT || *shape) return sem_fail(sem, "comptime field requires a struct value");
    struct StructDef* def = sem_find_struct(sem, *name);
    struct StructField* member = sem_find_field(def, expr->field.field);
    if (!member) return sem_fail(sem, "unknown comptime struct field");
    for (int i = 0; i <= member - def->fields; i++) {
      struct StructField* field = &def->fields[i];
      struct StructDef* nested = field->type == TYPE_STRUCT ? sem_resolve_struct(sem, field->struct_name, field->struct_tagged) : NULL;
      if (field->type == TYPE_STRUCT && !nested) return FALSE;
      const char* field_name = nested ? nested->name : NULL;
      u64 slots;
      if (!ct_slots(sem, field->type, field_name,
            field->array_length ? field->array_length : shape_pointer(field->is_pointer), &slots)) return FALSE;
      if (field == member) {
        *type = field->type; *name = field_name;
        *shape = field->array_length ? field->array_length : shape_pointer(field->is_pointer); return TRUE;
      }
      *data += slots;
    }
    return sem_fail(sem, "unknown comptime struct field");
  }
  return sem_fail(sem, "comptime requires an owned aggregate place");
}

// Resolve one logical record without treating its separated fields as an address.
internal b8 ct_soa_selection(struct Semantic* sem, struct Ast* expr,
    struct StructDef** def, u64** data, u64* index) {
  enum TypeKind type, index_type; const char* name; i64 shape;
  if (expr->index.soa_source && struct_is_split_view(sem_find_struct(sem, expr->index.soa_source)))
    return sem_fail(sem, "split view backing storage is runtime-only");
  struct Ast* column = expr->index.base;
  b8 nested = ast_is_aosoa_column(column);
  if (!ct_place(sem, nested ? ast_aosoa_column_owner(column) : column,
      &type, &name, &shape, data)) return FALSE;
  *def = sem_find_struct(sem, name);
  b8 blocked = struct_is_native_aosoa(*def) || struct_is_component_aosoa(*def);
  if (shape || type != TYPE_STRUCT || (!blocked && !struct_is_native_soa(*def)) || !(*def)->field_count)
    return sem_fail(sem, "invalid comptime split record selection");
  u64 bound = (u64)(blocked ? (*def)->aosoa_count : (*def)->fields[0].array_length);
  if (!sem_infer_expr(sem, expr->index.offset, &index_type) ||
      !ct_checked_expr(sem, expr->index.offset, index_type, index)) return FALSE;
  if (ct_negative(*index, index_type) || *index >= bound)
    return sem_fail(sem, "array index out of bounds in comptime expression");
  if (blocked) {
    struct StructDef* block = sem_find_struct(sem, (*def)->fields[0].struct_name);
    u64 slots;
    if (!block || !block->field_count || !ct_slots(sem, TYPE_STRUCT, block->name, 0, &slots)) return FALSE;
    struct StructField* first = &block->fields[0];
    while (first->type == TYPE_STRUCT) {
      struct StructDef* components = sem_find_struct(sem, first->struct_name);
      if (!components || !components->field_count) return sem_fail(sem, "invalid component block");
      first = &components->fields[0];
    }
    u64 width = (u64)first->array_length;
    if (!width) return sem_fail(sem, "invalid block width");
    *data += (*index / width) * slots;
    *index %= width;
    *def = block;
  }
  if (nested) {
    struct Ast* path[AOSOA_COLUMN_PATH_MAX];
    unsigned count = ast_aosoa_column_path(column, path);
    if (!count) return sem_fail(sem, "invalid nested record path");
    for (unsigned n = count; n > 0; n--) {
      unsigned ordinal = path[n - 1]->field.ordinal;
      if (!ordinal || ordinal > (unsigned)(*def)->field_count)
        return sem_fail(sem, "invalid nested record path");
      for (unsigned i = 0; i + 1 < ordinal; i++) {
        struct StructField* field = &(*def)->fields[i]; u64 slots;
        if (!ct_slots(sem, field->type, field->struct_name, field->array_length, &slots)) return FALSE;
        *data += slots;
      }
      *def = sem_find_struct(sem, (*def)->fields[ordinal - 1].struct_name);
      if (!*def) return sem_fail(sem, "invalid nested record group");
    }
  }
  return TRUE;
}

internal b8 ct_soa_transfer(struct Semantic* sem, struct StructDef* def,
    u64* data, u64 index, u64* record, b8 scatter) {
  for (int i = 0; i < def->field_count; i++) {
    struct StructField* field = &def->fields[i];
    if (field->type == TYPE_STRUCT) {
      // Both vector groups and nested records have leaf columns in nominal
      // field order. Physical slots contain no target padding.
      struct StructDef* group = sem_find_struct(sem, field->struct_name);
      u64 physical;
      if (!group || !ct_slots(sem, TYPE_STRUCT, group->name, 0, &physical)) return FALSE;
      struct StructField* first = &group->fields[0];
      while (first->type == TYPE_STRUCT) {
        struct StructDef* child = sem_find_struct(sem, first->struct_name);
        if (!child || !child->field_count) return sem_fail(sem, "invalid split group");
        first = &child->fields[0];
      }
      if (first->array_length <= 0 || !ct_soa_transfer(sem, group, data, index, record, scatter)) return FALSE;
      data += physical;
      record += physical / (u64)first->array_length;
      continue;
    }
    u64 stride;
    if (!ct_slots(sem, field->type, NULL, 0, &stride)) return FALSE;
    u64* item = data + index * stride;
    if (scatter) memcpy(item, record, (size_t)stride * sizeof(u64));
    else memcpy(record, item, (size_t)stride * sizeof(u64));
    data += stride * (u64)field->array_length;
    record += stride;
  }
  return TRUE;
}

// Transfer one logical record to/from either split representation. Physical
// padding is never considered a logical source record.
internal b8 ct_split_transfer(struct Semantic* sem, struct StructDef* layout,
    u64* data, u64 index, u64* record, b8 scatter) {
  if (struct_is_native_aosoa(layout) || struct_is_component_aosoa(layout)) {
    struct StructDef* block = sem_find_struct(sem, layout->fields[0].struct_name);
    u64 slots;
    if (!block || !block->field_count || !ct_slots(sem, TYPE_STRUCT, block->name, 0, &slots)) return FALSE;
    struct StructField* first = &block->fields[0];
    while (first->type == TYPE_STRUCT) {
      struct StructDef* components = sem_find_struct(sem, first->struct_name);
      if (!components || !components->field_count) return sem_fail(sem, "invalid component block");
      first = &components->fields[0];
    }
    u64 width = (u64)first->array_length;
    if (!width) return sem_fail(sem, "invalid block width");
    data += (index / width) * slots;
    index %= width;
    layout = block;
  }
  return ct_soa_transfer(sem, layout, data, index, record, scatter);
}

internal b8 ct_binary(struct Semantic* sem, enum BinaryOp op, enum TypeKind actual,
                       enum TypeKind right_type, enum TypeKind expected,
                       u64 a, u64 b, u64* out);
internal b8 ct_aggregate(struct Semantic* sem, struct Ast* expr, enum TypeKind type, const char* name, i64 shape, u64* out);

internal b8 ct_designated_path(struct Semantic* sem, struct AstDesignator* d,
    struct Ast* item, enum TypeKind type, const char* name, i64 shape, u64* out) {
  for (; d; d = d->next) {
    unsigned ordinal = d->ordinal - 1;
    if (shape > 0) {
      shape = shape_deref(shape);
      u64 stride;
      if (!ct_slots(sem, type, name, shape, &stride)) return FALSE;
      out += ordinal * stride;
    } else {
      struct StructDef* def = sem_find_struct(sem, name);
      for (unsigned j = 0; j <= ordinal; j++) {
        struct StructField* f = &def->fields[j];
        struct StructDef* nested = f->type == TYPE_STRUCT
          ? sem_resolve_struct(sem, f->struct_name, f->struct_tagged) : NULL;
        if (f->type == TYPE_STRUCT && !nested) return FALSE;
        type = f->type; name = nested ? nested->name : NULL;
        shape = f->array_length ? f->array_length : shape_pointer(f->is_pointer);
        if (j != ordinal) {
          u64 slots;
          if (!ct_slots(sem, type, name, shape, &slots)) return FALSE;
          out += slots;
        }
      }
    }
  }
  return shape || ct_aggregate_type(type) ? ct_aggregate(sem, item, type, name, shape, out)
                                         : ct_checked_expr(sem, item, type, out);
}

internal b8 ct_aggregate(struct Semantic* sem, struct Ast* expr, enum TypeKind type, const char* name, i64 shape, u64* out) {
  u64 count;
  if (!ct_slots(sem, type, name, shape, &count) || !ct_charge(sem, count)) return FALSE;
  if (!shape && type_is_vector(type)) return ct_vector(sem, expr, type, out);
  if (shape ? !sem_check_array_value(sem, expr, type, name, shape) : !sem_check_struct_expr(sem, expr, name)) return FALSE;
  if ((expr->kind == AST_STRUCT_LITERAL || expr->kind == AST_ARRAY_LITERAL) &&
      designators_have_chain(expr->struct_literal.designators, expr->struct_literal.count)) {
    memset(out, 0, (size_t)count * sizeof(u64));
    for (int i = 0; i < expr->struct_literal.count; i++)
      if (!ct_designated_path(sem, expr->struct_literal.designators+i,
          expr->struct_literal.values[i], type, name, shape, out)) return FALSE;
    return TRUE;
  }
  if (!shape && expr->kind == AST_SWITCH_EXPR) {
    struct Ast* selected = ct_switch_value(sem, expr);
    return selected && ct_aggregate(sem, selected, type, name, 0, out);
  }
  if (!shape && type == TYPE_STRUCT && expr->kind == AST_INDEX && expr->index.soa_source) {
    struct StructDef* def; u64* data; u64 index;
    return ct_soa_selection(sem, expr, &def, &data, &index) &&
      ct_soa_transfer(sem, def, data, index, out, FALSE);
  }
  if (expr->kind == AST_CALL && expr->call.signature && expr->call.signature->function.return_shape == shape &&
      expr->call.signature->function.return_type == type) {
    u64 ignored;
    return ct_call_impl(sem, expr, type, &ignored, out, NULL);
  }
  if (expr->kind == AST_IDENT || expr->kind == AST_FIELD || expr->kind == AST_INDEX) {
    enum TypeKind actual; const char* actual_name; i64 actual_shape; u64* data;
    if (!ct_place(sem, expr, &actual, &actual_name, &actual_shape, &data)) return FALSE;
    if (actual_shape == shape && sem_same_element(type, name, actual, actual_name)) {
      memmove(out, data, (size_t)count * sizeof(u64)); return TRUE;
    }
  }
  if (shape > 0) {
    i64 n = shape_array_count(shape), child = shape_deref(shape);
    u64 stride = count / (u64)n;
    if (expr->kind == AST_ARRAY_LITERAL) {
      struct AstDesignator* d = expr->struct_literal.designators;
      if (d) memset(out, 0, (size_t)count * sizeof(u64));
      for (int i = 0; i < expr->struct_literal.count; i++) {
        u64 ordinal = d ? d[i].ordinal - 1 : (u64)i;
        struct Ast* item = expr->struct_literal.values[i];
        if (!(child || ct_aggregate_type(type) ? ct_aggregate(sem, item, type, name, child, out + ordinal * stride)
                                  : ct_checked_expr(sem, item, type, out + ordinal * stride))) return FALSE;
      }
    } else {
      if (!(child || ct_aggregate_type(type) ? ct_aggregate(sem, expr, type, name, child, out)
                                : ct_checked_expr(sem, expr, type, out))) return FALSE;
      // Replicate the initialized prefix, doubling the number of elements
      // per copy. The source and destination never overlap. The initializer
      // is evaluated once and the full slot count was charged above.
      for (u64 filled = 1; filled < (u64)n;) {
        u64 remaining = (u64)n - filled;
        u64 copies = filled < remaining ? filled : remaining;
        memcpy(out + filled * stride, out, (size_t)(copies * stride) * sizeof(u64));
        filled += copies;
      }
    }
    return TRUE;
  }
  if (expr->kind != AST_STRUCT_LITERAL) return sem_fail(sem, "unsupported comptime struct value");
  struct StructDef* def = sem_find_struct(sem, name);
  struct AstDesignator* designators = expr->struct_literal.designators;
  u64* start = out;
  if (designators) memset(start, 0, (size_t)count * sizeof(u64));
  for (int i = 0; i < expr->struct_literal.count; i++) {
    unsigned ordinal = designators ? designators[i].ordinal - 1 : (unsigned)i;
    if (designators) {
      out = start;
      for (unsigned j = 0; j < ordinal; j++) {
        struct StructField* previous = &def->fields[j];
        struct StructDef* nested = previous->type == TYPE_STRUCT
          ? sem_resolve_struct(sem, previous->struct_name, previous->struct_tagged) : NULL;
        u64 slots;
        if (previous->type == TYPE_STRUCT && !nested) return FALSE;
        if (!ct_slots(sem, previous->type, nested ? nested->name : NULL,
              previous->array_length ? previous->array_length : shape_pointer(previous->is_pointer), &slots)) return FALSE;
        out += slots;
      }
    }
    struct StructField* field = &def->fields[ordinal];
    struct Ast* item = expr->struct_literal.values[i];
    if (field->array_length > 0) {
      struct StructDef* nested = field->type == TYPE_STRUCT
        ? sem_resolve_struct(sem, field->struct_name, field->struct_tagged) : NULL;
      u64 slots;
      if (field->type == TYPE_STRUCT && !nested) return FALSE;
      const char* member_name = nested ? nested->name : NULL;
      if (!ct_slots(sem, field->type, member_name, field->array_length, &slots) ||
          !ct_aggregate(sem, item, field->type, member_name, field->array_length, out)) return FALSE;
      out += slots;
    } else if (field->type == TYPE_STRUCT) {
      struct StructDef* nested = sem_resolve_struct(sem, field->struct_name, field->struct_tagged);
      u64 slots;
      if (!nested || !ct_slots(sem, TYPE_STRUCT, nested->name, 0, &slots) || !ct_aggregate(sem, item, TYPE_STRUCT, nested->name, 0, out)) return FALSE;
      out += slots;
    } else if (type_is_vector(field->type)) {
      if (!ct_aggregate(sem, item, field->type, NULL, 0, out)) return FALSE;
      out += type_vector_lanes(field->type);
    } else if (!ct_checked_expr(sem, item, field->type, out++)) return FALSE;
  }
  return TRUE;
}


// Intrinsics are fallbacks, just as in ordinary call resolution.
internal b8 ct_simd_call(struct Semantic* sem, struct Ast* expr) {
  if (sem_vector_constructor_type(sem, expr) != TYPE_INVALID) return TRUE;
  const char* name = expr->call.callee;
  if (expr->call.receiver || expr->call.indirect || !name ||
      sem_find_function(sem, name) || sem_find_local(sem, name) ||
      (sem->method_owner && sem_find_field(sem->method_owner, name))) return FALSE;
  enum MathIntrinsic math = math_intrinsic_op(name);
  return strcmp(name, "vector_compress") == 0 || strcmp(name, "vector_expand") == 0 ||
         strcmp(name, "tail_mask") == 0 || strcmp(name, "select") == 0 ||
         strcmp(name, "shuffle") == 0 || vector_reduction_op(name) ||
         (math >= MATH_SATURATING_ADD && math <= MATH_BSWAP) ||
         (math >= MATH_SQRT && math <= MATH_ROUND) ||
         (math >= MATH_MIN && math <= MATH_SATURATE) ||
         (math >= MATH_SIN && math <= MATH_POW) || strcmp(name, "fma") == 0;
}

// A bounded borrow is an evaluator alias, not a target pointer. Only scalar
// and numeric SIMD slots are supported; no addresses can escape a frame.
internal b8 ct_borrow_type(enum TypeKind type) {
  return type_is_numeric(type) || type == TYPE_BOOL || type == TYPE_CHAR ||
    (type_is_vector(type) && !type_is_mask(type));
}

internal b8 ct_call_target(struct Semantic* sem, struct Ast* expr) {
  if (sem_is_view_copy(sem, expr) || expr->call.view_copy)
    return sem_fail(sem, "layout_copy cannot execute at compile time");
  if (sem_is_view_bind(sem, expr) || expr->call.view_bind)
    return sem_fail(sem, "layout_bind cannot execute at compile time");
  if (expr->call.asm_type) return sem_fail(sem, "inline assembly cannot execute at compile time");
  if (expr->call.receiver || expr->call.indirect || !expr->call.callee)
    return sem_fail(sem, "comptime requires direct scalar function calls");
  if (atomic_op(expr->call.callee)) return sem_fail(sem, "atomic operations cannot execute at compile time");
  struct SemanticFunction* target = sem_find_function(sem, expr->call.callee);
  if (!target && strcmp(expr->call.callee, "cpu_supports") == 0)
    return sem_fail(sem, "CPU feature queries cannot execute at compile time");
  if (!target && math_intrinsic_op(expr->call.callee))
    return sem_fail(sem, "math intrinsic cannot execute at compile time");
  if (!target && vector_memory_op(expr->call.callee))
    return sem_fail(sem, "vector memory operation cannot execute at compile time");
  if (!target || (sem_find_local(sem, expr->call.callee) &&
      type_is_callback(sem_find_local(sem, expr->call.callee)->type)))
    return sem_fail(sem, "comptime requires a defined Ultima function");
  struct Ast* fn = sem_select_overload(sem, target, expr);
  if (!fn) return FALSE;
  expr->call.signature = fn;
  if (fn->function.naked) return sem_fail(sem, "@naked functions cannot execute at compile time");
  if (fn->function.cpu_features) return sem_fail(sem, "@cpu functions cannot execute at compile time");
  if (!sem_resolve_signature(sem, fn)) return FALSE;
  if (!fn->function.body || fn->function.is_external ||
      (fn->function.method_owner && !sem_custom_operator(fn)))
    return sem_fail(sem, "comptime requires a defined Ultima function");
  if (fn->function.return_type == TYPE_STRUCT && struct_is_any_view(
      sem_resolve_struct(sem, fn->function.return_struct_name, fn->function.return_struct_tagged)))
    return sem_fail(sem, "view return values are runtime-only");
  if (fn->function.return_shape < 0 || (!ct_type(fn->function.return_type) && !ct_aggregate_type(fn->function.return_type)))
    return sem_fail(sem, "comptime requires a scalar function result");
  for (int i = 0; i < fn->function.parameter_count; i++) {
    struct Parameter* param = &fn->function.parameters[i];
    if (param->type == TYPE_STRUCT && struct_is_any_view(
        sem_resolve_struct(sem, param->struct_name, param->struct_tagged)))
      return sem_fail(sem, "view parameters are runtime-only");
    if (param->array_length > 0 && ct_borrow_type(param->type)) continue;
    if (param->array_length || (!ct_type(param->type) && !ct_aggregate_type(param->type)))
      return sem_fail(sem, "comptime requires scalar function parameters, by-value structs or bounded numeric array borrows");
  }
  return TRUE;
}

internal b8 ct_validate(struct Semantic* sem, struct Ast* expr) {
  sem->active_span = expr->span;
  sem_lower_implicit_field(sem, expr);
  sem_lower_target(sem, expr);
  if (!sem_lower_custom_operator(sem, expr)) return FALSE;
  switch (expr->kind) {
    case AST_SWITCH_EXPR:
      // Check all arms in semantic analysis; validate the selected value when
      // evaluating it, so unused branches have no compile-time side effects.
      return ct_validate(sem, expr->switch_stmt.selector);
    case AST_TYPE_INFO: return sem_fold_type_info(sem, expr);
    case AST_INT: case AST_FLOAT: case AST_BOOL: case AST_CHAR: case AST_COMPTIME_VALUE:
      return TRUE;
    case AST_STRUCT_LITERAL:
      if (!type_is_vector(expr->struct_literal.vector_type))
        return sem_fail(sem, "comptime aggregate literal requires a type");
      for (int i = 0; i < expr->struct_literal.count; i++)
        if (!ct_validate(sem, expr->struct_literal.values[i])) return FALSE;
      return TRUE;
    case AST_IDENT: {
      struct SemanticLocal* local = sem_find_local(sem, expr->name);
      if (!local || (!local->immutable && (!sem->ct_frame || local->file_scope)) || local->persistent || local->array_length || (!ct_type(local->type) && !type_is_vector(local->type)))
        return sem_fail(sem, "comptime currently requires constant expressions or scalar frame locals");
      return TRUE;
    }
    case AST_INDEX: case AST_FIELD:
      if (expr->kind == AST_FIELD && expr->field.base->kind == AST_IDENT && sem_enum_name(sem, expr->field.base->name))
        return sem_fail(sem, "unknown enum member: %s.%s", expr->field.base->name, expr->field.field);
      {
        enum TypeKind actual; const char* name; i64 shape;
        if (!sem_resolve_access(sem, expr, &actual, &name, &shape, TRUE)) return FALSE;
        if (expr->kind == AST_FIELD && expr->field.value_source)
          return ct_validate(sem, expr->field.base);
        if (expr->kind == AST_INDEX && expr->index.value_source)
          return ct_validate(sem, expr->index.base) && ct_validate(sem, expr->index.offset);
      }
      if (!sem->ct_frame && !sem_const_root(sem, expr) && !sem_temporary_aggregate_path(expr)) return sem_fail(sem, "comptime aggregate requires an automatic frame local or constant");
      if (expr->kind == AST_INDEX) return ct_validate(sem, expr->index.offset) &&
        (expr->index.base->kind == AST_IDENT || ast_is_aosoa_column(expr->index.base) ||
          ct_validate(sem, expr->index.base));
      return expr->field.base->kind == AST_IDENT || ct_validate(sem, expr->field.base);
    case AST_CALL:
      if (ct_simd_call(sem, expr)) {
        if (!sem_check_call(sem, expr)) return FALSE;
        if (expr->call.tail_mask) return ct_validate(sem, expr->call.args[1]);
        int count = expr->call.vector_shuffle_sources ? expr->call.vector_shuffle_sources : expr->call.arg_count;
        for (int i = 0; i < count; i++)
          if (!ct_validate(sem, expr->call.args[i])) return FALSE;
        return TRUE;
      }
      if (!ct_call_target(sem, expr)) return FALSE;
      {
        struct Ast* fn = expr->call.signature;
        if (expr->call.arg_count != fn->function.parameter_count)
          return sem_fail(sem, "incorrect comptime function argument count");
        for (int i = 0; i < expr->call.arg_count; i++) {
          struct Parameter* param = &fn->function.parameters[i];
          if (param->array_length > 0) {
            if (!sem->ct_frame)
              return sem_fail(sem, "comptime bounded borrow requires mutable automatic array storage");
            if (!sem_check_pointer(sem, expr->call.args[i], param->type, NULL, param->array_length)) return FALSE;
          } else if (param->type != TYPE_STRUCT && !ct_validate(sem, expr->call.args[i])) return FALSE;
        }
        return TRUE;
      }
    case AST_LAYOUT_SIZE: case AST_LAYOUT_ALIGNMENT:
      return sem_check_view_layout_query(sem, expr) &&
        (expr->kind == AST_LAYOUT_ALIGNMENT || ct_validate(sem, expr->type_expr.length_expr));
    case AST_SIZE: case AST_ALIGNMENT: case AST_OFFSET:
      return sem_check_type_query(sem, expr);
    case AST_COMPTIME:
      return ct_validate(sem, expr->comptime.operand);
    case AST_CAST:
      if (expr->type_expr.reinterpret_bits)
        return sem_check_bitcast(sem, expr) && ct_validate(sem, expr->type_expr.operand);
      if (expr->type_expr.shape || (!type_is_numeric(expr->type_expr.type) && !type_is_enum(expr->type_expr.type) && !type_is_distinct(expr->type_expr.type) && !type_is_vector(expr->type_expr.type)))
        return sem_fail(sem, "comptime currently supports only numeric casts");
      return ct_validate(sem, expr->type_expr.operand);
    case AST_UNARY:
      if (expr->unary.op == UN_ADDRESS_OF)
        return sem_fail(sem, "comptime cannot access runtime memory");
      return ct_validate(sem, expr->unary.operand);
    case AST_BINARY:
      return ct_validate(sem, expr->binary.left) && ct_validate(sem, expr->binary.right);
    default:
      return sem_fail(sem, "comptime currently requires scalar constant expressions");
  }
}

internal b8 ct_binary(struct Semantic* sem, enum BinaryOp op, enum TypeKind actual,
                       enum TypeKind right_type, enum TypeKind expected,
                       u64 a, u64 b, u64* out) {
  u64 bits;
  if (type_is_float(actual)) {
    double x = ct_real(a, actual), y = ct_real(b, actual);
    if (sem_comparison(op)) {
      switch (op) {
        case BIN_EQUAL: *out = x == y; break;
        case BIN_NOT_EQUAL: *out = x != y; break;
        case BIN_LESS: *out = x < y; break;
        case BIN_LESS_EQUAL: *out = x <= y; break;
        case BIN_GREATER: *out = x > y; break;
        case BIN_GREATER_EQUAL: *out = x >= y; break;
        default: return FALSE;
      }
      return TRUE;
    }
    double value;
    if (actual == TYPE_R32) {
      volatile float fx = (float)x, fy = (float)y, rounded;
      switch (op) {
        case BIN_ADD: rounded = fx + fy; break;
        case BIN_SUB: rounded = fx - fy; break;
        case BIN_MUL: rounded = fx * fy; break;
        case BIN_DIV: rounded = fx / fy; break;
        default: return sem_fail(sem, "unsupported comptime floating-point operator");
      }
      value = rounded;
    } else {
      volatile double rounded;
      switch (op) {
        case BIN_ADD: rounded = x + y; break;
        case BIN_SUB: rounded = x - y; break;
        case BIN_MUL: rounded = x * y; break;
        case BIN_DIV: rounded = x / y; break;
        default: return sem_fail(sem, "unsupported comptime floating-point operator");
      }
      value = rounded;
    }
    return ct_convert_value(sem, ct_real_bits(value, actual), actual, expected, out);
  }
  u64 mask = ct_mask(actual);
  int width = ct_width(actual);
  switch (op) {
    case BIN_ADD: bits = a + b; break;
    case BIN_SUB: bits = a - b; break;
    case BIN_MUL: bits = a * b; break;
    case BIN_DIV: case BIN_MOD: {
      if (!b) return sem_fail(sem, "division by zero in comptime expression");
      b8 neg_a = ct_negative(a, actual), neg_b = ct_negative(b, actual);
      if (neg_a && a == (1ULL << (width - 1)) && b == mask)
        return sem_fail(sem, "signed division overflow in comptime expression");
      u64 magnitude_a = neg_a ? (0ULL - a) & mask : a;
      u64 magnitude_b = neg_b ? (0ULL - b) & mask : b;
      bits = op == BIN_DIV ? magnitude_a / magnitude_b : magnitude_a % magnitude_b;
      if (op == BIN_DIV ? neg_a != neg_b : neg_a) bits = 0ULL - bits;
      break;
    }
    case BIN_BIT_AND: bits = a & b; break;
    case BIN_BIT_OR: bits = a | b; break;
    case BIN_BIT_XOR: bits = a ^ b; break;
    case BIN_SHIFT_LEFT: case BIN_SHIFT_RIGHT:
      if (ct_negative(b, right_type) || b >= (u64)width)
        return sem_fail(sem, "shift count out of range in comptime expression");
      if (op == BIN_SHIFT_LEFT) bits = a << b;
      else {
        bits = a >> b;
        if (b && ct_negative(a, actual)) bits |= mask ^ (mask >> b);
      }
      break;
    case BIN_EQUAL: bits = a == b; break;
    case BIN_NOT_EQUAL: bits = a != b; break;
    case BIN_LESS: case BIN_LESS_EQUAL: case BIN_GREATER: case BIN_GREATER_EQUAL: {
      // Flip the sign bit to order signed two's-complement values.
      u64 bias = type_is_signed(actual) ? 1ULL << (width - 1) : 0;
      a ^= bias; b ^= bias;
      if (op == BIN_LESS) bits = a < b;
      else if (op == BIN_LESS_EQUAL) bits = a <= b;
      else if (op == BIN_GREATER) bits = a > b;
      else bits = a >= b;
      break;
    }
    default: return sem_fail(sem, "unsupported comptime operator");
  }
  if (!sem_comparison(op)) return ct_convert_value(sem, bits & mask, actual, expected, out);
  *out = bits;
  return TRUE;
}

// Native compilation only: host and target byte order agree. Serialize lane
// bits explicitly so changing lane widths never performs a floating conversion.
internal b8 ct_bitcast(struct Semantic* sem, struct Ast* expr, u64* out) {
  if (!sem_check_bitcast(sem, expr)) return FALSE;
  struct Ast* operand = expr->type_expr.operand;
  enum TypeKind source, target = expr->type_expr.type;
  if (!sem_infer_expr(sem, operand, &source)) return FALSE;
  u64 values[64];
  unsigned in_lanes = type_is_vector(source) ? type_vector_lanes(source) : 1;
  unsigned out_lanes = type_is_vector(target) ? type_vector_lanes(target) : 1;
  unsigned in_bytes = bitcast_width(source) / in_lanes / 8;
  unsigned out_bytes = bitcast_width(target) / out_lanes / 8;
  if (type_is_vector(source)) {
    if (!ct_aggregate(sem, operand, source, NULL, 0, values)) return FALSE;
  } else if (!ct_checked_expr(sem, operand, source, values)) return FALSE;
  sem->active_span = expr->span;
  if (!ct_charge(sem, in_lanes + out_lanes)) return FALSE;
  u8 bytes[64];
  u16 one = 1;
  u8 first;
  memcpy(&first, &one, 1);
  b8 little = first != 0;
  for (unsigned i = 0; i < in_lanes; i++)
    for (unsigned j = 0; j < in_bytes; j++) {
      unsigned shift = 8 * (little ? j : in_bytes - 1 - j);
      bytes[i * in_bytes + j] = (u8)(values[i] >> shift);
    }
  for (unsigned i = 0; i < out_lanes; i++) {
    u64 bits = 0;
    for (unsigned j = 0; j < out_bytes; j++) {
      unsigned shift = 8 * (little ? j : out_bytes - 1 - j);
      bits |= (u64)bytes[i * out_bytes + j] << shift;
    }
    out[i] = bits;
  }
  return TRUE;
}

// Vector values use the same scalar slots and rounding rules as ordinary values.
// Select once, then address each scalar column at its fixed evaluator stride.
internal b8 ct_split_vector_addresses(struct Semantic* sem, struct Ast* expr, u64* addresses[4]) {
  struct Ast* member = expr->index.base;
  struct Ast* owner = ast_aosoa_column_owner(member);
  if (owner->kind != AST_IDENT) return sem_fail(sem, "embedded view backing storage is runtime-only");
  struct SemanticLocal* local = sem_find_local(sem, owner->name);
  struct StructDef* wrapper = local ? sem_find_struct(sem, local->struct_name) : NULL;
  if (struct_is_component_view(wrapper)) return sem_fail(sem, "split view backing storage is runtime-only");
  if (!struct_is_component_aosoa(wrapper)) return sem_fail(sem, "invalid split vector owner");
  struct StructDef* block = sem_find_struct(sem, wrapper->fields[0].struct_name);
  struct Ast* path[AOSOA_COLUMN_PATH_MAX];
  unsigned count = ast_aosoa_column_path(member, path);
  struct StructDef* components = block;
  if (!count) return sem_fail(sem, "invalid split vector field path");
  for (unsigned n = count; n > 0; n--) {
    unsigned ordinal = path[n - 1]->field.ordinal;
    if (!components || !ordinal || ordinal > (unsigned)components->field_count)
      return sem_fail(sem, "invalid split vector field path");
    struct StructField* field = &components->fields[ordinal - 1];
    components = field->type == TYPE_STRUCT ? sem_find_struct(sem, field->struct_name) : NULL;
  }
  if (!components || components->field_count != (int)type_vector_lanes(member->field.split_vector))
    return sem_fail(sem, "invalid split vector component group");
  struct Ast column = {0}, selection = *expr;
  column.kind = AST_FIELD; column.span = member->span;
  column.field.base = member; column.field.ordinal = 1;
  column.field.aosoa_column = TRUE;
  selection.index.base = &column;
  enum TypeKind element; const char* name; i64 shape;
  if (!ct_place(sem, &selection, &element, &name, &shape, &addresses[0])) return FALSE;
  for (int i = 1; i < components->field_count; i++)
    addresses[i] = addresses[0] + i * components->fields[0].array_length;
  return TRUE;
}

internal b8 ct_vector(struct Semantic* sem, struct Ast* expr, enum TypeKind type, u64* out) {
  if (!ct_step(sem, expr->span) || !sem_check_expr(sem, expr, type)) return FALSE;
  if (expr->kind == AST_SWITCH_EXPR) {
    struct Ast* selected = ct_switch_value(sem, expr);
    return selected && ct_vector(sem, selected, type, out);
  }
  unsigned lanes = type_vector_lanes(type);
  enum TypeKind element = type_vector_element(type);
  if (ast_is_split_vector(expr)) {
    u64* addresses[4];
    if (!ct_split_vector_addresses(sem, expr, addresses)) return FALSE;
    for (unsigned i = 0; i < lanes; i++) out[i] = *addresses[i];
    return TRUE;
  }
  if (expr->kind == AST_STRUCT_LITERAL) {
    for (unsigned i = 0; i < lanes; i++)
      if (!ct_checked_expr(sem, expr->struct_literal.values[i], element, out + i)) return FALSE;
    return TRUE;
  }
  if (expr->kind == AST_FIELD && expr->field.ordinal == AST_FIELD_SWIZZLE_ORDINAL) {
    enum TypeKind source = expr->field.value_source;
    u64 data[64];
    if (!type_is_vector(source) || !ct_aggregate(sem, expr->field.base, source, NULL, 0, data)) return FALSE;
    unsigned indices[4];
    if (type_vector_swizzle(source, expr->field.field, indices) != lanes ||
        type_vector_element(source) != element)
      return sem_fail(sem, "invalid comptime swizzle");
    u64 selected[4];
    for (unsigned i = 0; i < lanes; i++) selected[i] = data[indices[i]];
    memcpy(out, selected, lanes * sizeof(u64));
    return TRUE;
  }
  if (expr->kind == AST_IDENT || expr->kind == AST_INDEX || expr->kind == AST_FIELD) {
    enum TypeKind actual; const char* name; i64 shape; u64* data;
    if (!ct_place(sem, expr, &actual, &name, &shape, &data)) return FALSE;
    if (actual != type || shape) return sem_fail(sem, "incompatible comptime vector value");
    memcpy(out, data, lanes * sizeof(u64)); return TRUE;
  }
  if (expr->kind == AST_CALL) {
    u64 ignored;
    return ct_call_impl(sem, expr, type, &ignored, out, NULL);
  }
  if (expr->kind == AST_CAST) {
    if (expr->type_expr.reinterpret_bits) return ct_bitcast(sem, expr, out);
    struct Ast* operand = expr->type_expr.operand;
    enum TypeKind source;
    if (!sem_infer_expr(sem, operand, &source)) return FALSE;
    u64 values[64];
    if (type_is_vector(source)) {
      if (!ct_aggregate(sem, operand, source, NULL, 0, values)) return FALSE;
      source = type_vector_element(source);
    } else {
      if (!ct_checked_expr(sem, operand, source, values)) return FALSE;
      for (unsigned i = 1; i < lanes; i++) values[i] = values[0];
    }
    for (unsigned i = 0; i < lanes; i++)
      if (!ct_convert_value(sem, values[i], source, element, out + i)) return FALSE;
    return TRUE;
  }
  if (expr->kind == AST_UNARY && type_is_mask(type) && expr->unary.op == UN_LOGICAL_NOT) {
    if (!ct_aggregate(sem, expr->unary.operand, type, NULL, 0, out)) return FALSE;
    for (unsigned i = 0; i < lanes; i++) out[i] = !out[i];
    return TRUE;
  }
  if (expr->kind == AST_BINARY) {
    enum TypeKind left, right;
    u64 a[64], b[64];
    if (!sem_infer_expr(sem, expr->binary.left, &left) || !sem_infer_expr(sem, expr->binary.right, &right)) return FALSE;
    enum TypeKind vector = type_is_vector(left) ? left : right;
    enum TypeKind operand_element = type_vector_element(vector);
    if (type_is_vector(left)) {
      if (!ct_aggregate(sem, expr->binary.left, left, NULL, 0, a)) return FALSE;
      left = type_vector_element(left);
    } else {
      left = operand_element;
      if (!ct_checked_expr(sem, expr->binary.left, left, a)) return FALSE;
      for (unsigned i = 1; i < lanes; i++) a[i] = a[0];
    }
    if (type_is_vector(right)) {
      if (!ct_aggregate(sem, expr->binary.right, right, NULL, 0, b)) return FALSE;
      right = type_vector_element(right);
    } else {
      // Shift counts keep their original type for range checking.
      if (!binary_is_shift(expr->binary.op)) right = operand_element;
      if (!ct_checked_expr(sem, expr->binary.right, right, b)) return FALSE;
      for (unsigned i = 1; i < lanes; i++) b[i] = b[0];
    }
    for (unsigned i = 0; i < lanes; i++)
      if (!ct_binary(sem, expr->binary.op, left, right, element, a[i], b[i], out + i)) return FALSE;
    return TRUE;
  }
  return sem_fail(sem, "unsupported comptime vector expression");
}

internal b8 ct_eval(struct Semantic* sem, struct Ast* expr, enum TypeKind expected, u64* out) {
  if (!ct_step(sem, expr->span)) return FALSE;
  if (!ct_type(expected)) {
    sem->active_span = expr->span;
    return sem_fail(sem, "unsupported comptime result type");
  }
  u64 a, b, bits;
  enum TypeKind actual, left_type, right_type;
  switch (expr->kind) {
    case AST_SWITCH_EXPR: {
      struct Ast* selected = ct_switch_value(sem, expr);
      return selected && ct_checked_expr(sem, selected, expected, out);
    }
    case AST_INT:
      if (type_is_float(expected)) {
        double value = expected == TYPE_R32 ? (double)(float)expr->integer_magnitude
                                           : (double)expr->integer_magnitude;
        *out = ct_real_bits(expr->integer_negative ? -value : value, expected);
        return TRUE;
      }
      bits = expr->integer_negative ? 0ULL - expr->integer_magnitude : expr->integer_magnitude;
      break;
    case AST_FLOAT:
      *out = ct_real_bits(expr->float_value, expected);
      return TRUE;
    case AST_IDENT: {
      struct SemanticLocal* local = sem_find_local(sem, expr->name);
      if (!local || (!local->immutable && (!sem->ct_frame || local->file_scope)) || local->persistent || local->array_length || !ct_type(local->type))
        return sem_fail(sem, "comptime cannot access runtime memory");
      return ct_convert_value(sem, local->ct_bits, local->type, expected, out);
    }
    case AST_INDEX: case AST_FIELD: {
      enum TypeKind source = expr->kind == AST_FIELD ? expr->field.value_source : expr->index.value_source;
      if (source) {
        struct Ast* base = expr->kind == AST_FIELD ? expr->field.base : expr->index.base;
        u64 values[64], lane;
        if (!ct_aggregate(sem, base, source, NULL, 0, values)) return FALSE;
        if (expr->kind == AST_FIELD) {
          int component = type_vector_component(source, expr->field.field);
          if (component < 0) return sem_fail(sem, "invalid comptime component");
          lane = (u64)component;
        } else {
          enum TypeKind index_type;
          if (!sem_infer_expr(sem, expr->index.offset, &index_type) ||
              !ct_checked_expr(sem, expr->index.offset, index_type, &lane)) return FALSE;
          if (ct_negative(lane, index_type) || lane >= type_vector_lanes(source))
            return sem_fail(sem, "array index out of bounds in comptime expression");
        }
        return ct_convert_value(sem, values[lane], type_vector_element(source), expected, out);
      }
      const char* name; i64 shape; u64* data;
      if (!ct_place(sem, expr, &actual, &name, &shape, &data)) return FALSE;
      if (shape || !ct_type(actual)) return sem_fail(sem, "comptime requires scalar element");
      return ct_convert_value(sem, *data, actual, expected, out);
    }
    case AST_LAYOUT_SIZE: case AST_LAYOUT_ALIGNMENT: {
      if (!sem_check_view_layout_query(sem, expr)) return FALSE;
      if (!sem->layout_query)
        return sem_fail(sem, "compile-time layout requires target ABI information");
      struct Ast query = *expr;
      query.kind = expr->kind == AST_LAYOUT_SIZE ? AST_SIZE : AST_ALIGNMENT;
      query.type_expr.operand = NULL;
      query.type_expr.length_expr = NULL;
      struct StructDef* view = query.type_expr.type == TYPE_STRUCT
        ? sem_find_struct(sem, query.type_expr.struct_name) : NULL;
      if (struct_is_component_view(view)) {
        query.type_expr.type = TYPE_STRUCT;
        query.type_expr.struct_name = (char*)view->view_block_tag;
        query.type_expr.tagged = AGGREGATE_STRUCT;
        query.type_expr.shape = 0;
        u64 amount = sem->layout_query(sem->layout_context, sem->struct_defs, &query);
        if (expr->kind == AST_LAYOUT_SIZE) {
          u64 length;
          if (!ct_checked_expr(sem, expr->type_expr.length_expr, TYPE_USIZE, &length)) return FALSE;
          u64 width = view->view_block_width;
          u64 blocks = length / width + (length % width != 0);
          amount = amount && blocks <= (u64)PTRDIFF_MAX / amount ? blocks * amount : 0;
        }
        return ct_convert_value(sem, amount, TYPE_USIZE, expected, out);
      }
      if (struct_is_split_view(view)) {
        struct StructDef* record = sem_find_struct(sem, split_view_record_tag(view));
        u64 length = 0, bytes = 0, max_align = 1;
        b8 valid = TRUE;
        if (expr->kind == AST_LAYOUT_SIZE &&
            !ct_checked_expr(sem, expr->type_expr.length_expr, TYPE_USIZE, &length)) return FALSE;
        u64 blocks = 1;
        if (view->view_block_width) {
          u64 width = view->view_block_width;
          blocks = length / width + (length % width != 0);
          length = width;
        }
        for (int i = 0; i < record->field_count; i++) {
          query.type_expr.type = record->fields[i].type;
          query.type_expr.struct_name = NULL;
          query.kind = AST_ALIGNMENT;
          u64 align = sem->layout_query(sem->layout_context, sem->struct_defs, &query);
          if (!align || (align & (align - 1))) return sem_fail(sem, "invalid SoA field ABI alignment");
          if (align > max_align) max_align = align;
          if (expr->kind == AST_LAYOUT_ALIGNMENT) continue;
          query.kind = AST_SIZE;
          u64 stride = sem->layout_query(sem->layout_context, sem->struct_defs, &query);
          if (!stride || length > (u64)PTRDIFF_MAX / stride) { valid = FALSE; break; }
          u64 start = (bytes + align - 1) & ~(align - 1);
          if (start > (u64)PTRDIFF_MAX || length * stride > (u64)PTRDIFF_MAX - start) { valid = FALSE; break; }
          bytes = start + length * stride;
        }
        if (expr->kind == AST_LAYOUT_ALIGNMENT) return ct_convert_value(sem, max_align, TYPE_USIZE, expected, out);
        bytes = (bytes + max_align - 1) & ~(max_align - 1);
        valid = valid && bytes && bytes <= (u64)PTRDIFF_MAX && blocks <= (u64)PTRDIFF_MAX / bytes;
        return ct_convert_value(sem, valid ? bytes * blocks : 0, TYPE_USIZE, expected, out);
      }
      u64 amount = sem->layout_query(sem->layout_context, sem->struct_defs, &query);
      if (expr->kind == AST_LAYOUT_SIZE) {
        u64 length;
        if (!ct_checked_expr(sem, expr->type_expr.length_expr, TYPE_USIZE, &length)) return FALSE;
        amount = amount && length <= (u64)PTRDIFF_MAX / amount ? length * amount : 0;
      }
      return ct_convert_value(sem, amount, TYPE_USIZE, expected, out);
    }
    case AST_SIZE: case AST_ALIGNMENT: case AST_OFFSET:
      if (!sem_check_type_query(sem, expr)) return FALSE;
      if (!sem->layout_query)
        return sem_fail(sem, "compile-time layout requires target ABI information");
      bits = sem->layout_query(sem->layout_context, sem->struct_defs, expr);
      return ct_convert_value(sem, bits, TYPE_U64, expected, out);
    case AST_CALL:
      return ct_call(sem, expr, expected, out);
    case AST_BOOL: bits = expr->bool_value; break;
    case AST_CHAR: bits = expr->char_value; break;
    case AST_TYPE_INFO:
      if (!sem_fold_type_info(sem, expr)) return FALSE;
      return ct_convert_value(sem, expr->comptime.bits, expr->comptime.type, expected, out);
    case AST_COMPTIME_VALUE:
      return ct_convert_value(sem, expr->comptime.bits, expr->comptime.type, expected, out);
    case AST_CAST:
      actual = expr->type_expr.type;
      if (expr->type_expr.reinterpret_bits)
        return ct_bitcast(sem, expr, &bits) && ct_convert_value(sem, bits, actual, expected, out);
      if (!sem_infer_expr(sem, expr->type_expr.operand, &left_type) ||
          !ct_eval(sem, expr->type_expr.operand, left_type, &a)) return FALSE;
      sem->active_span = expr->span;
      if (!ct_convert_value(sem, a, left_type, actual, &bits)) return FALSE;
      return ct_convert_value(sem, bits, actual, expected, out);
    case AST_UNARY:
      actual = expected;
      if (expr->unary.op == UN_BIT_NOT && !sem_infer_expr(sem, expr, &actual)) return FALSE;
      if (!ct_eval(sem, expr->unary.operand, actual, &a)) return FALSE;
      if (type_is_float(actual)) {
        *out = a ^ (1ULL << (actual == TYPE_R32 ? 31 : 63));
        return TRUE;
      }
      if (expr->unary.op == UN_NEGATE) bits = 0ULL - a;
      else if (expr->unary.op == UN_LOGICAL_NOT) bits = !a;
      else bits = ~a;
      return ct_convert_value(sem, bits & ct_mask(actual), actual, expected, out);
    case AST_BINARY: {
      enum BinaryOp op = expr->binary.op;
      struct Ast* left = expr->binary.left;
      struct Ast* right = expr->binary.right;
      actual = expected;
      if (op == BIN_LOGICAL_AND || op == BIN_LOGICAL_OR) {
        if (!ct_eval(sem, left, TYPE_BOOL, &a)) return FALSE;
        if ((op == BIN_LOGICAL_AND && !a) || (op == BIN_LOGICAL_OR && a)) {
          bits = a;
          break;
        }
        if (!ct_eval(sem, right, TYPE_BOOL, &bits)) return FALSE;
        break;
      }
      if (sem_comparison(op)) {
        if (!sem_infer_expr(sem, left, &left_type) || !sem_infer_expr(sem, right, &right_type)) return FALSE;
        actual = left_type == right_type && (left_type == TYPE_BOOL || left_type == TYPE_CHAR || type_is_enum(left_type) || type_is_distinct(left_type))
          ? left_type : numeric_common_operand_type(left, left_type, right, right_type);
      } else if (binary_is_bitwise(op) && !sem_infer_expr(sem, expr, &actual)) return FALSE;
      right_type = actual;
      if (binary_is_shift(op) && !sem_infer_expr(sem, right, &right_type)) return FALSE;
      if (!ct_eval(sem, left, actual, &a) || !ct_eval(sem, right, right_type, &b)) return FALSE;
      sem->active_span = expr->span;
      return ct_binary(sem, op, actual, right_type, expected, a, b, out);
    }
    default:
      sem->active_span = expr->span;
      return sem_fail(sem, "unsupported comptime expression");
  }
  *out = bits & ct_mask(expected);
  return TRUE;
}

internal b8 ct_checked_expr(struct Semantic* sem, struct Ast* expr,
                             enum TypeKind type, u64* out) {
  return ct_validate(sem, expr) && sem_check_expr(sem, expr, type) &&
         ct_eval(sem, expr, type, out);
}

// Const uses the same bounded evaluation engine as explicit comptime. A
// declaration cannot capture mutable locals, even in a comptime call frame.
internal struct Ast* ct_materialize(struct Semantic* sem, struct SourceSpan span, enum TypeKind type, const char* name, i64 shape, u64** data, struct Ast* root);

b8 sem_const_decl(struct Semantic* sem, struct Ast* stmt) {
  struct Ast* expr = stmt->var_decl.value;
  enum TypeKind type = stmt->var_decl.type;
  u64 budget = 100000, bits = 0;
  u64* previous_steps = sem->ct_steps;
  b8 previous_frame = sem->ct_frame;
  struct CompilerArenaMark mark = compiler_arena_mark(sem->ct_scratch);
  struct CompilerArena* previous_allocations = sem->ct_allocations;
  if (!previous_steps) {
    sem->ct_steps = &budget; sem->ct_allocations = sem->ct_scratch;
    if (profile_observer) profile_observer(TRUE, 0);
  }
  sem->ct_frame = FALSE;
  i64 length = stmt->var_decl.length;
  const char* name = NULL;
  b8 valid = TRUE;
  if (stmt->var_decl.constant_data) {
    name = stmt->var_decl.struct_name;
  } else {
    if (stmt->var_decl.length_expr) {
      u64 bound;
      valid = sem_layout_integer(sem, stmt->var_decl.length_expr, ARRAY_POINTER_TAG - 1,
        "Array length must be a positive representable integer", &bound);
      if (valid) length = (i64)bound;
    }
    if (valid && type == TYPE_STRUCT) {
      struct StructDef* def = sem_resolve_struct(sem, stmt->var_decl.struct_name, stmt->var_decl.tagged);
      valid = def != NULL;
      if (def) name = def->name;
    }
    if (valid && type == TYPE_INVALID) {
      struct Ast* operand = expr->kind == AST_COMPTIME ? expr->comptime.operand : expr;
      sem_lower_constant(sem, operand);
      if (operand->kind == AST_CALL) {
        valid = sem_check_call(sem, operand);
        if (valid) {
          struct Ast* fn = operand->call.signature;
          if (fn->function.return_shape > 0 || ct_aggregate_type(fn->function.return_type)) {
            type = fn->function.return_type; length = fn->function.return_shape;
            if (type == TYPE_STRUCT) {
              struct StructDef* def = sem_resolve_struct(sem, fn->function.return_struct_name, fn->function.return_struct_tagged);
              valid = def != NULL; if (def) name = def->name;
            }
          }
        }
      } else if (operand->kind == AST_STRUCT_LITERAL && operand->struct_literal.nominal_name) {
        type = TYPE_STRUCT; name = operand->struct_literal.nominal_name;
      } else if (sem_const_root(sem, operand)) {
        enum TypeKind actual; i64 shape; const char* actual_name;
        valid = sem_resolve_access(sem, operand, &actual, &actual_name, &shape, TRUE);
        if (valid && (shape > 0 || ct_aggregate_type(actual))) {
          type = actual; length = shape; name = actual_name;
        }
      }
    }
    if (valid && type == TYPE_INVALID) {
      valid = ct_validate(sem, expr) && sem_infer_expr(sem, expr, &type);
    }
    if (valid && (length > 0 || ct_aggregate_type(type))) {
      u64 count;
      valid = sem_check_array_size(sem, type, name, length) && ct_slots(sem, type, name, length, &count);
      u64* data = valid ? ct_alloc(sem, count) : NULL;
      struct Ast* operand = expr->kind == AST_COMPTIME ? expr->comptime.operand : expr;
      valid = data && ct_aggregate(sem, operand, type, name, length, data);
      if (valid) {
        u64* cursor = data;
        struct Ast temporary = {0};
        struct Ast* folded = ct_materialize(sem, stmt->span, type, name, length, &cursor, &temporary);
        u64* saved = folded ? sem_alloc(sem, (size_t)count * sizeof(u64)) : NULL;
        if (!saved) valid = sem_fail(sem, "out of memory materializing const aggregate");
        else {
          memcpy(saved, data, (size_t)count * sizeof(u64));
          stmt->var_decl.constant_data = saved;
          *expr = *folded;
        }
      }
    } else if (valid) {
      valid = ct_validate(sem, expr);
      if (valid && type == TYPE_INVALID) valid = sem_infer_expr(sem, expr, &type);
      if (valid && !ct_type(type)) valid = sem_fail(sem, "const requires a scalar type");
      if (valid) valid = sem_check_expr(sem, expr, type) && ct_eval(sem, expr, type, &bits);
    }
  }
  sem->ct_frame = previous_frame;
  sem->ct_steps = previous_steps;
  sem->ct_allocations = previous_allocations;
  if (!previous_steps) compiler_arena_rewind(sem->ct_scratch, mark);
  if (!previous_steps && profile_observer) profile_observer(FALSE, 100000 - budget);
  if (!valid) return FALSE;
  sem->active_span = stmt->span;
  if (!sem_add_local(sem, stmt->var_decl.name, type)) return FALSE;
  struct SemanticLocal* local = sem_local_at(sem, sem->locals_count - 1);
  local->immutable = TRUE;
  local->ct_bits = bits;
  stmt->var_decl.type = type;
  if (stmt->var_decl.constant_data) {
    local->ct_data = stmt->var_decl.constant_data;
    local->const_value = expr;
    local->array_length = length;
    local->struct_name = name;
    stmt->var_decl.length = length;
    stmt->var_decl.length_expr = NULL;
    stmt->var_decl.struct_name = (char*)name;
    stmt->var_decl.tagged = TRUE;
    return TRUE;
  }
  expr->kind = AST_COMPTIME_VALUE;
  expr->comptime.type = type;
  expr->comptime.bits = bits;
  return TRUE;
}

enum CtFlow { CT_NORMAL, CT_RETURN, CT_BREAK, CT_CONTINUE, CT_ESCAPE };

internal struct Ast* ct_switch_value(struct Semantic* sem, struct Ast* expr) {
  u64 value;
  enum TypeKind type = expr->switch_stmt.type;
  if (!ct_checked_expr(sem, expr->switch_stmt.selector, type, &value)) return NULL;
  u64 key = sem_switch_key(type, value);
  struct Ast* fallback = NULL;
  struct Ast* list = expr->switch_stmt.cases;
  for (int i = 0; i < list->block.count; i++) {
    struct Ast* arm = list->block.statements[i];
    if (!arm->switch_case.label_count) fallback = arm->switch_case.body;
    for (int k = 0; k < arm->switch_case.label_count; k++) {
      struct AstSwitchLabel* entry = &arm->switch_case.labels[k];
      if (sem_switch_key(type, entry->bits) <= key && key <= sem_switch_key(type, entry->upper_bits))
        return arm->switch_case.body;
    }
  }
  if (!fallback) sem_fail(sem, "unmatched value in exhaustive enum switch");
  return fallback;
}

internal b8 ct_stmt(struct Semantic* sem, struct Ast* stmt, enum CtFlow* flow, u64* out);

internal b8 ct_run_defer(struct Semantic* sem, struct Ast* stmt) {
  enum CtFlow cleanup_flow = CT_NORMAL;
  u64 ignored = 0;
  return ct_stmt(sem, stmt->escape_stmt.body, &cleanup_flow, &ignored);
}

internal b8 ct_block_statements(struct Semantic* sem, struct Ast* block, enum CtFlow* flow, u64* out) {
  int reached = 0;
  b8 valid = TRUE;
  while (reached < block->block.count && valid && *flow == CT_NORMAL)
    valid = ct_stmt(sem, block->block.statements[reached++], flow, out);
  while (valid && reached > 0) {
    struct Ast* stmt = block->block.statements[--reached];
    if (stmt->kind == AST_DEFER) valid = ct_run_defer(sem, stmt);
  }
  return valid;
}

internal b8 ct_scoped_stmt(struct Semantic* sem, struct Ast* stmt, enum CtFlow* flow, u64* out) {
  int count = sem->locals_count, start = sem->scope_start;
  sem->scope_start = count;
  b8 valid = ct_stmt(sem, stmt, flow, out);
  if (valid && stmt->kind == AST_DEFER) valid = ct_run_defer(sem, stmt);
  sem_restore_locals(sem, count);
  sem->scope_start = start;
  return valid;
}

internal b8 ct_component_update(struct Semantic* sem, enum TypeKind type,
    enum AssignOp op, struct Ast* value, u64* data) {
  enum BinaryOp binary;
  enum TypeKind amount_type = type;
  u64 old = *data, amount, result;
  if (op == ASSIGN_INC || op == ASSIGN_DEC) {
    binary = op == ASSIGN_INC ? BIN_ADD : BIN_SUB;
    amount = type_is_float(type) ? ct_real_bits(1.0, type) : 1;
  } else {
    if (!assign_binary_op(op, &binary)) return sem_fail(sem, "unsupported component compound operator");
    if (binary_is_shift(binary) && !sem_infer_expr(sem, value, &amount_type)) return FALSE;
    if (!ct_checked_expr(sem, value, amount_type, &amount)) return FALSE;
  }
  if (!ct_binary(sem, binary, type, amount_type, type, old, amount, &result)) return FALSE;
  *data = result;
  return TRUE;
}

internal b8 ct_vector_update(struct Semantic* sem, enum TypeKind type,
    enum AssignOp op, struct Ast* value, u64* data) {
  enum BinaryOp binary;
  if (!assign_binary_op(op, &binary)) return sem_fail(sem, "unsupported vector compound operator");
  enum TypeKind rhs, element = type_vector_element(type);
  unsigned lanes = type_vector_lanes(type);
  u64 old[64], amount[64], result[64];
  memcpy(old, data, lanes * sizeof(u64));
  if (!sem_infer_expr(sem, value, &rhs)) return FALSE;
  if (type_is_vector(rhs)) {
    if (!ct_aggregate(sem, value, rhs, NULL, 0, amount)) return FALSE;
    rhs = type_vector_element(rhs);
  } else {
    if (!binary_is_shift(binary)) rhs = element;
    if (!ct_checked_expr(sem, value, rhs, amount)) return FALSE;
    for (unsigned i = 1; i < lanes; i++) amount[i] = amount[0];
  }
  for (unsigned i = 0; i < lanes; i++)
    if (!ct_binary(sem, binary, element, rhs, element, old[i], amount[i], result + i)) return FALSE;
  memcpy(data, result, lanes * sizeof(u64));
  return TRUE;
}

internal b8 ct_struct_update(struct Semantic* sem, const char* name, enum AssignOp op,
    struct Ast* rhs, u64* data, struct Ast* sig) {
  (void)op;
  if (!sig) return sem_fail(sem, "missing custom compound operator");
  u64 count, ignored;
  if (!ct_slots(sem, TYPE_STRUCT, name, 0, &count)) return FALSE;
  u64* result = ct_alloc(sem, count);
  if (!result) return FALSE;
  // Only the type is needed to resolve the already checked receiver; the
  // actual value is copied from the selected place before evaluating RHS.
  struct Ast typed = {0};
  typed.kind = AST_STRUCT_LITERAL; typed.span = rhs->span; typed.struct_literal.nominal_name = name;
  struct Ast* args[2] = {&typed, rhs};
  struct Ast call = {0};
  call.kind = AST_CALL; call.span = rhs->span; call.call.callee = sig->function.name;
  call.call.args = args; call.call.arg_count = 2; call.call.signature = sig;
  if (!ct_call_impl(sem, &call, TYPE_STRUCT, &ignored, result, data)) return FALSE;
  memcpy(data, result, (size_t)count * sizeof(u64));
  return TRUE;
}

internal b8 ct_assign(struct Semantic* sem, struct Ast* stmt) {
  struct SemanticLocal* local = sem_find_local(sem, stmt->assign.name);
  if (local && local->immutable)
    return sem_fail(sem, "cannot modify constant: %s", local->name);
  if (local && local->ct_data && !local->file_scope && !local->persistent &&
      (!local->borrowed || local->array_length > 0)) {
    if (stmt->assign.op != ASSIGN_SET) {
      if (!sem_check_stmt(sem, stmt)) return FALSE;
      if (!local->array_length && local->type == TYPE_STRUCT)
        return ct_struct_update(sem, local->struct_name, stmt->assign.op, stmt->assign.value, local->ct_data, stmt->assign.custom_update);
      if (local->array_length || !type_is_vector(local->type))
        return sem_fail(sem, "comptime aggregate assignment requires '='");
      return ct_vector_update(sem, local->type, stmt->assign.op, stmt->assign.value, local->ct_data);
    }
    u64 count;
    if (!ct_slots(sem, local->type, local->struct_name, local->array_length, &count)) return FALSE;
    if (!sem_check_stmt(sem, stmt)) return FALSE;
    u64* tmp = ct_alloc(sem, count);
    if (!tmp) return FALSE;
    if (stmt->assign.layout == LAYOUT_ASSIGN_SCATTER || stmt->assign.layout == LAYOUT_ASSIGN_SPLIT) {
      struct StructDef* def = sem_find_struct(sem, local->struct_name);
      i64 length = split_record_count(def);
      const char* record = split_record_tag(def);
      u64 stride;
      if (!ct_slots(sem, TYPE_STRUCT, record, 0, &stride) || !ct_charge(sem, count)) return FALSE;
      // Evaluator storage is not target byte layout. Clear all physical slots
      // so the unused lanes of a blocked destination are zero after conversion.
      memset(tmp, 0, (size_t)count * sizeof(u64));
      if (stmt->assign.layout == LAYOUT_ASSIGN_SPLIT) {
        enum TypeKind type; const char* name; i64 shape; u64* source;
        if (!ct_place(sem, stmt->assign.value, &type, &name, &shape, &source)) return FALSE;
        struct StructDef* source_def = sem_find_struct(sem, name);
        if (type != TYPE_STRUCT || shape || !struct_is_split_layout(source_def))
          return sem_fail(sem, "invalid comptime split conversion source");
        u64* item = ct_alloc(sem, stride);
        if (!item || !ct_charge(sem, stride * (u64)length)) return FALSE;
        for (u64 i = 0; i < (u64)length; i++) {
          if (!ct_split_transfer(sem, source_def, source, i, item, FALSE) ||
              !ct_split_transfer(sem, def, tmp, i, item, TRUE)) return FALSE;
        }
      } else {
        u64* source = ct_alloc(sem, stride * (u64)length);
        if (!source || !ct_aggregate(sem, stmt->assign.value, TYPE_STRUCT, record, length, source)) return FALSE;
        for (u64 i = 0; i < (u64)length; i++)
          if (!ct_split_transfer(sem, def, tmp, i, source + i * stride, TRUE)) return FALSE;
      }
    } else if (stmt->assign.layout == LAYOUT_ASSIGN_GATHER) {
      enum TypeKind type; const char* name; i64 shape; u64* source;
      if (!ct_place(sem, stmt->assign.value, &type, &name, &shape, &source)) return FALSE;
      struct StructDef* def = sem_find_struct(sem, name);
      if (type != TYPE_STRUCT || shape || !struct_is_split_layout(def))
        return sem_fail(sem, "invalid comptime split conversion source");
      u64 stride = count / (u64)local->array_length;
      if (!ct_charge(sem, count)) return FALSE;
      for (u64 i = 0; i < (u64)local->array_length; i++)
        if (!ct_split_transfer(sem, def, source, i, tmp + i * stride, FALSE)) return FALSE;
    } else if (!ct_aggregate(sem, stmt->assign.value, local->type, local->struct_name, local->array_length, tmp)) return FALSE;
    memcpy(local->ct_data, tmp, (size_t)count * sizeof(u64));
    return TRUE;
  }
  if (!local || local->file_scope || local->persistent ||
      local->array_length || !ct_type(local->type))
    return sem_fail(sem, "comptime assignment requires a mutable scalar frame local");
  if (!sem_check_stmt(sem, stmt)) return FALSE;
  enum TypeKind type = local->type, amount_type = type;
  enum AssignOp op = stmt->assign.op;
  u64 amount, result;
  if (assign_is_shift(op) && !sem_infer_expr(sem, stmt->assign.value, &amount_type)) return FALSE;
  if (stmt->assign.value) {
    if (!ct_checked_expr(sem, stmt->assign.value, amount_type, &amount)) return FALSE;
  } else amount = type_is_float(type) ? ct_real_bits(1.0, type) : 1;
  sem->active_span = stmt->span;
  if (op == ASSIGN_SET) {
    local->ct_bits = amount;
    return TRUE;
  }
  enum BinaryOp binary;
  switch (op) {
    case ASSIGN_ADD: case ASSIGN_INC: binary = BIN_ADD; break;
    case ASSIGN_SUB: case ASSIGN_DEC: binary = BIN_SUB; break;
    case ASSIGN_MUL: binary = BIN_MUL; break;
    case ASSIGN_DIV: binary = BIN_DIV; break;
    case ASSIGN_MOD: binary = BIN_MOD; break;
    case ASSIGN_BIT_AND: binary = BIN_BIT_AND; break;
    case ASSIGN_BIT_OR: binary = BIN_BIT_OR; break;
    case ASSIGN_BIT_XOR: binary = BIN_BIT_XOR; break;
    case ASSIGN_SHIFT_LEFT: binary = BIN_SHIFT_LEFT; break;
    case ASSIGN_SHIFT_RIGHT: binary = BIN_SHIFT_RIGHT; break;
    default: return sem_fail(sem, "unsupported comptime assignment operator");
  }
  if (!ct_binary(sem, binary, type, amount_type, type, local->ct_bits, amount, &result)) return FALSE;
  local->ct_bits = result;
  return TRUE;
}


internal b8 ct_loop(struct Semantic* sem, struct Ast* stmt, enum CtFlow* flow, u64* out) {
  b8 is_for = stmt->kind == AST_FOR;
  if (is_for && !sem_lower_array_iteration(sem, stmt)) return FALSE;
  b8 post_test = !is_for && stmt->while_stmt.post_test;
  struct Ast* condition = is_for ? stmt->for_stmt.condition : stmt->while_stmt.condition;
  struct Ast* body = is_for ? stmt->for_stmt.body : stmt->while_stmt.body;
  int count = sem->locals_count, start = sem->scope_start;
  sem->scope_start = count;
  b8 valid = TRUE;
  if (is_for && stmt->for_stmt.initializer)
    valid = ct_stmt(sem, stmt->for_stmt.initializer, flow, out);
  sem->loop_depth++;
  while (valid && *flow == CT_NORMAL) {
    if (!ct_step(sem, stmt->span)) { valid = FALSE; break; }
    u64 test = 1;
    if (!post_test && condition && !ct_checked_expr(sem, condition, TYPE_BOOL, &test)) {
      valid = FALSE;
      break;
    }
    if (!test) break;
    valid = ct_scoped_stmt(sem, body, flow, out);
    if (!valid || *flow == CT_RETURN || *flow == CT_ESCAPE) break;
    if (*flow == CT_BREAK) { *flow = CT_NORMAL; break; }
    // Continue in a for loop still executes its increment.
    *flow = CT_NORMAL;
    if (is_for && stmt->for_stmt.increment)
      valid = ct_stmt(sem, stmt->for_stmt.increment, flow, out);
    if (post_test) {
      if (!ct_checked_expr(sem, condition, TYPE_BOOL, &test)) { valid = FALSE; break; }
      if (!test) break;
    }
  }
  sem->loop_depth--;
  sem_restore_locals(sem, count);
  sem->scope_start = start;
  return valid;
}

internal b8 ct_stmt(struct Semantic* sem, struct Ast* stmt, enum CtFlow* flow, u64* out) {
  if (!ct_step(sem, stmt->span)) return FALSE;
  switch (stmt->kind) {
    case AST_CONST_DECL: return sem_const_decl(sem, stmt);
    case AST_DEFER: return sem_check_stmt(sem, stmt);
    case AST_RETURN:
      if (!stmt->return_value) return sem_fail(sem, "comptime requires a scalar return value");
      if (sem->ct_result) {
        if (!ct_aggregate(sem, stmt->return_value, sem->return_type, sem->return_struct_name, sem->return_shape, sem->ct_result)) return FALSE;
      } else if (!ct_checked_expr(sem, stmt->return_value, sem->return_type, out)) return FALSE;
      *flow = CT_RETURN;
      return TRUE;
    case AST_VAR_DECL: {
      if (stmt->uninitialized_storage) return sem_fail(sem, "uninitialized storage is not supported during comptime execution");
      if (type_is_vector(stmt->var_decl.type) && !stmt->persistent_storage) {
        enum TypeKind type = stmt->var_decl.type;
        u64* data = ct_alloc(sem, type_vector_lanes(type));
        if (!data || !ct_aggregate(sem, stmt->var_decl.value, type, NULL, 0, data) ||
            !sem_add_local(sem, stmt->var_decl.name, type)) return FALSE;
        sem_local_at(sem, sem->locals_count - 1)->ct_data = data;
        return TRUE;
      }
      if (stmt->persistent_storage || !ct_type(stmt->var_decl.type))
        return sem_fail(sem, "comptime requires nonpersistent scalar locals");
      u64 bits;
      if (!ct_checked_expr(sem, stmt->var_decl.value, stmt->var_decl.type, &bits) ||
          !sem_add_local(sem, stmt->var_decl.name, stmt->var_decl.type)) return FALSE;
      sem_local_at(sem, sem->locals_count - 1)->ct_bits = bits;
      return TRUE;
    }
    case AST_ARRAY_DECL: case AST_STRUCT_VAR_DECL: {
      if (stmt->uninitialized_storage) return sem_fail(sem, "uninitialized storage is not supported during comptime execution");
      if (stmt->persistent_storage) return sem_fail(sem, "comptime requires nonpersistent aggregate locals");
      int before = sem->locals_count;
      if (!sem_check_stmt(sem, stmt)) return FALSE;
      struct SemanticLocal local = *sem_local_at(sem, before);
      sem_restore_locals(sem, before);
      u64 count;
      if (!ct_slots(sem, local.type, local.struct_name, local.array_length, &count)) return FALSE;
      local.ct_data = ct_alloc(sem, count);
      if (!local.ct_data) return FALSE;
      struct Ast literal = {0};
      literal.span = stmt->span;
      struct Ast* init;
      if (stmt->kind == AST_ARRAY_DECL) {
        init = stmt->array_decl.initializer;
        literal.kind = AST_ARRAY_LITERAL;
        literal.struct_literal.values = stmt->array_decl.values;
        literal.struct_literal.count = stmt->array_decl.value_count;
      } else {
        init = stmt->struct_var.value;
        literal.kind = AST_STRUCT_LITERAL;
        literal.struct_literal.values = stmt->struct_var.values;
        literal.struct_literal.count = stmt->struct_var.value_count;
      }
      if (local.type == TYPE_STRUCT && !local.array_length && init &&
          stmt->kind == AST_STRUCT_VAR_DECL && stmt->struct_var.split_initializer == SPLIT_INIT_PHYSICAL) {
        if (!ct_aggregate(sem, init, local.type, local.struct_name, 0, local.ct_data)) return FALSE;
      } else if (local.type == TYPE_STRUCT && !local.array_length &&
          struct_is_split_layout(sem_find_struct(sem, local.struct_name))) {
        struct StructDef* def = sem_find_struct(sem, local.struct_name);
        if (!ct_charge(sem, count)) return FALSE;
        memset(local.ct_data, 0, (size_t)count * sizeof(u64));
        if (init) {
          const char* record = split_record_tag(def);
          i64 length = split_record_count(def);
          u64 stride;
          if (!ct_slots(sem, TYPE_STRUCT, record, 0, &stride) || !ct_charge(sem, count)) return FALSE;
          u8 mode = stmt->struct_var.split_initializer;
          if (mode == SPLIT_INIT_LAYOUT) {
            enum TypeKind actual; const char* name; i64 shape; u64* source;
            if (!ct_place(sem, init, &actual, &name, &shape, &source)) return FALSE;
            struct StructDef* source_def = sem_find_struct(sem, name);
            if (actual != TYPE_STRUCT || shape || !struct_is_split_layout(source_def))
              return sem_fail(sem, "invalid comptime split conversion source");
            u64* item = ct_alloc(sem, stride);
            if (!item || !ct_charge(sem, stride * (u64)length)) return FALSE;
            for (u64 i = 0; i < (u64)length; i++) {
              if (!ct_split_transfer(sem, source_def, source, i, item, FALSE) ||
                  !ct_split_transfer(sem, def, local.ct_data, i, item, TRUE)) return FALSE;
            }
          } else {
            i64 source_length = mode == SPLIT_INIT_ARRAY ? length : 0;
            u64* source = ct_alloc(sem, source_length ? stride * (u64)length : stride);
            if (!source || !ct_aggregate(sem, init, TYPE_STRUCT, record, source_length, source)) return FALSE;
            for (u64 i = 0; i < (u64)length; i++)
              if (!ct_split_transfer(sem, def, local.ct_data, i,
                  source + (source_length ? i * stride : 0), TRUE)) return FALSE;
          }
        }
      } else if (stmt->kind == AST_ARRAY_DECL && stmt->array_decl.soa_initializer) {
        enum TypeKind actual; const char* name; i64 shape; u64* source;
        if (!ct_place(sem, init, &actual, &name, &shape, &source)) return FALSE;
        struct StructDef* def = sem_find_struct(sem, name);
        if (actual != TYPE_STRUCT || shape || !struct_is_split_layout(def))
          return sem_fail(sem, "invalid comptime split conversion source");
        u64 stride = count / (u64)local.array_length;
        if (!ct_charge(sem, count)) return FALSE;
        for (u64 i = 0; i < (u64)local.array_length; i++)
          if (!ct_split_transfer(sem, def, source, i, local.ct_data + i * stride, FALSE)) return FALSE;
      } else if (!ct_aggregate(sem, init ? init : &literal, local.type, local.struct_name, local.array_length, local.ct_data)) return FALSE;
      if (!sem_add_local(sem, local.name, local.type)) return FALSE;
      struct SemanticLocal* installed = sem_local_at(sem, sem->locals_count - 1);
      local.previous = installed->previous;
      *installed = local;
      return TRUE;
    }
    case AST_INDEX_ASSIGN: case AST_FIELD_ASSIGN: {
      if (!sem_check_stmt(sem, stmt)) return FALSE;
      struct Ast target = {0}; target.span = stmt->span;
      struct Ast* value;
      enum AssignOp op;
      if (stmt->kind == AST_INDEX_ASSIGN) {
        target.kind = AST_INDEX; target.index.base = stmt->index_assign.base; target.index.offset = stmt->index_assign.offset;
        target.index.explicit_deref = stmt->index_assign.explicit_deref;
        value = stmt->index_assign.value;
        op = stmt->index_assign.op;
      } else {
        target.kind = AST_FIELD; target.field.base = stmt->field_assign.base; target.field.field = stmt->field_assign.field;
        value = stmt->field_assign.value;
        op = stmt->field_assign.op;
      }
      enum TypeKind type; const char* name; i64 shape; u64* data;
      if (!sem_resolve_place(sem, &target, &type, &name, &shape)) return FALSE;
      if (target.kind == AST_INDEX && target.index.soa_source) {
        struct StructDef* def; u64 index, count;
        if (!ct_soa_selection(sem, &target, &def, &data, &index) ||
            !ct_slots(sem, type, name, 0, &count)) return FALSE;
        u64* record = ct_alloc(sem, count);
        return record && ct_aggregate(sem, value, type, name, 0, record) &&
          ct_soa_transfer(sem, def, data, index, record, TRUE);
      }
      if (ast_is_split_vector(&target)) {
        u64* addresses[4]; u64 values[4];
        if (!ct_split_vector_addresses(sem, &target, addresses)) return FALSE;
        unsigned lanes = type_vector_lanes(type);
        if (op == ASSIGN_SET) {
          if (!ct_vector(sem, value, type, values)) return FALSE;
        } else {
          for (unsigned i = 0; i < lanes; i++) values[i] = *addresses[i];
          if (!ct_vector_update(sem, type, op, value, values)) return FALSE;
        }
        for (unsigned i = 0; i < lanes; i++) *addresses[i] = values[i];
        return TRUE;
      }
      if (stmt->kind == AST_FIELD_ASSIGN && stmt->field_assign.ordinal == AST_FIELD_SWIZZLE_ORDINAL) {
        u64* split[4];
        b8 scattered = ast_is_split_vector(target.field.base);
        if (scattered) {
          type = target.field.base->index.base->field.split_vector; shape = 0;
          if (!ct_split_vector_addresses(sem, target.field.base, split)) return FALSE;
        } else if (!ct_place(sem, target.field.base, &type, &name, &shape, &data)) return FALSE;
        unsigned indices[4];
        unsigned count = type_vector_swizzle(type, target.field.field, indices);
        if (shape || !count) return sem_fail(sem, "invalid comptime swizzle destination");
        enum TypeKind selected_type = type_vector(type_vector_element(type), count);
        u64 selected[4];
        if (op == ASSIGN_SET) {
          if (!ct_vector(sem, value, selected_type, selected)) return FALSE;
        } else {
          for (unsigned i = 0; i < count; i++) selected[i] = scattered ? *split[indices[i]] : data[indices[i]];
          if (!ct_vector_update(sem, selected_type, op, value, selected)) return FALSE;
        }
        for (unsigned i = 0; i < count; i++) {
          if (scattered) *split[indices[i]] = selected[i];
          else data[indices[i]] = selected[i];
        }
        return TRUE;
      }
      if (!ct_place(sem, &target, &type, &name, &shape, &data)) return FALSE;
      if (op != ASSIGN_SET && type == TYPE_STRUCT) return ct_struct_update(sem, name, op, value, data,
        stmt->kind == AST_INDEX_ASSIGN ? stmt->index_assign.custom_update : stmt->field_assign.custom_update);
      if (op != ASSIGN_SET) return type_is_vector(type)
        ? ct_vector_update(sem, type, op, value, data)
        : ct_component_update(sem, type, op, value, data);
      if (shape > 0 || ct_aggregate_type(type)) {
        u64 count;
        if (!ct_slots(sem, type, name, shape, &count)) return FALSE;
        u64* tmp = ct_alloc(sem, count);
        if (!tmp || !ct_aggregate(sem, value, type, name, shape, tmp)) return FALSE;
        memcpy(data, tmp, (size_t)count * sizeof(u64)); return TRUE;
      }
      return ct_checked_expr(sem, value, type, data);
    }
    case AST_ASSIGN:
      if (sem->method_owner && !sem_has_lexical_local(sem, stmt->assign.name) &&
          sem_find_field(sem->method_owner, stmt->assign.name)) {
        if (!sem_check_stmt(sem, stmt)) return FALSE;
        return ct_stmt(sem, stmt, flow, out);
      }
      return ct_assign(sem, stmt);
    case AST_SWITCH: {
      if (!sem_switch_labels(sem, stmt)) return FALSE;
      u64 value;
      if (!ct_checked_expr(sem, stmt->switch_stmt.selector, stmt->switch_stmt.type, &value)) return FALSE;
      struct Ast* list = stmt->switch_stmt.cases;
      int selected = -1, fallback = -1;
      for (int i = 0; i < list->block.count && selected < 0; i++) {
        struct Ast* arm = list->block.statements[i];
        if (!arm->switch_case.label_count) fallback = i;
        for (int k = 0; k < arm->switch_case.label_count; k++) {
          struct AstSwitchLabel* entry = &arm->switch_case.labels[k];
          u64 key = sem_switch_key(stmt->switch_stmt.type, value);
          if (sem_switch_key(stmt->switch_stmt.type, entry->bits) <= key &&
              key <= sem_switch_key(stmt->switch_stmt.type, entry->upper_bits)) {
            selected = i; break;
          }
        }
      }
      if (selected < 0) selected = fallback;
      if (selected < 0) {
        if (stmt->switch_stmt.enum_exhaustive)
          return sem_fail(sem, "unmatched value in exhaustive enum switch");
        return TRUE;
      }
      sem->switch_depth++;
      b8 valid = TRUE;
      for (int i = selected; i < list->block.count; i++) {
        struct Ast* arm = list->block.statements[i];
        valid = ct_scoped_stmt(sem, arm->switch_case.body, flow, out);
        if (!valid || *flow != CT_NORMAL || !arm->switch_case.fallthrough) break;
      }
      sem->switch_depth--;
      if (*flow == CT_BREAK) *flow = CT_NORMAL;
      return valid;
    }
    case AST_LOOP_LABEL: {
      if (sem_find_escape_label(sem, stmt->escape_stmt.name))
        return sem_fail(sem, "Duplicate enclosing loop label: %s", stmt->escape_stmt.name);
      struct SemanticEscapeScope scope = {stmt, sem->escape_scope};
      sem->escape_scope = &scope;
      b8 valid = ct_stmt(sem, stmt->escape_stmt.body, flow, out);
      sem->escape_scope = scope.previous;
      if (*flow == CT_ESCAPE && sem->ct_escape_target == stmt) {
        *flow = CT_NORMAL;
        sem->ct_escape_target = NULL;
      }
      return valid;
    }
    case AST_ESCAPE:
      sem->ct_escape_target = sem_find_escape_label(sem, stmt->escape_stmt.name);
      if (!sem->ct_escape_target) return sem_fail(sem, "escape requires an enclosing loop label: %s", stmt->escape_stmt.name);
      *flow = CT_ESCAPE;
      return TRUE;
    case AST_FOR: case AST_WHILE: return ct_loop(sem, stmt, flow, out);
    case AST_BREAK:
      if (!sem->loop_depth && !sem->switch_depth) return sem_fail(sem, "break outside loop");
      *flow = CT_BREAK;
      return TRUE;
    case AST_CONTINUE:
      if (!sem->loop_depth) return sem_fail(sem, "continue outside loop");
      *flow = CT_CONTINUE;
      return TRUE;
    case AST_COMPTIME_IF:
      if (!sem_select_statement(sem, stmt)) return FALSE;
      return ct_stmt(sem, stmt, flow, out);
    case AST_IF: {
      u64 condition;
      if (!ct_checked_expr(sem, stmt->if_stmt.condition, TYPE_BOOL, &condition)) return FALSE;
      struct Ast* branch = condition ? stmt->if_stmt.then_branch : stmt->if_stmt.else_branch;
      return !branch || ct_scoped_stmt(sem, branch, flow, out);
    }
    case AST_BLOCK: {
      int count = sem->locals_count, start = sem->scope_start;
      sem->scope_start = count;
      b8 valid = ct_block_statements(sem, stmt, flow, out);
      sem_restore_locals(sem, count);
      sem->scope_start = start;
      return valid;
    }
    case AST_CALL:
      if (stmt->call.asm_type) return sem_fail(sem, "inline assembly cannot execute at compile time");
      return sem_fail(sem, "unsupported statement in comptime function");
    default:
      return sem_fail(sem, "unsupported statement in comptime function");
  }
}

// Work in unsigned bit patterns, including at the signed 64-bit limits.
internal u64 ct_integer_intrinsic_lane(enum MathIntrinsic op, enum TypeKind type, u64 a, u64 b) {
  unsigned width = (unsigned)ct_width(type);
  u64 mask = ct_mask(type), sign = 1ULL << (width - 1);
  a &= mask;
  switch (op) {
    case MATH_SATURATING_ADD: case MATH_SATURATING_SUB: {
      b &= mask;
      b8 add = op == MATH_SATURATING_ADD;
      if (!type_is_signed(type)) {
        if (add) return b > mask - a ? mask : a + b;
        return b > a ? 0 : a - b;
      }
      u64 result = (add ? a + b : a - b) & mask;
      b8 overflow = add ? !((a ^ b) & sign) && !!((a ^ result) & sign)
                        : !!((a ^ b) & sign) && !!((a ^ result) & sign);
      return overflow ? (a & sign ? sign : sign - 1) : result;
    }
    case MATH_ROTATE_LEFT: case MATH_ROTATE_RIGHT: {
      unsigned count = (unsigned)(b & (width - 1));
      if (!count) return a;
      if (op == MATH_ROTATE_RIGHT) count = width - count;
      return ((a << count) | (a >> (width - count))) & mask;
    }
    case MATH_POPCOUNT: {
      u64 count = 0;
      while (a) { a &= a - 1; count++; }
      return count;
    }
    case MATH_CLZ: {
      unsigned count = 0;
      while (count < width && !(a & (sign >> count))) count++;
      return count;
    }
    case MATH_CTZ: {
      unsigned count = 0;
      while (count < width && !(a & (1ULL << count))) count++;
      return count;
    }
    case MATH_BITREVERSE: {
      u64 result = 0;
      for (unsigned i = 0; i < width; i++) { result = (result << 1) | (a & 1); a >>= 1; }
      return result;
    }
    case MATH_BSWAP: {
      u64 result = 0;
      for (unsigned i = 0; i < width; i += 8) { result = (result << 8) | (a & 255); a >>= 8; }
      return result;
    }
    default: return 0; // Only validated integer intrinsics reach this helper.
  }
}

internal b8 ct_integer_intrinsic(struct Semantic* sem, struct Ast* expr, enum TypeKind expected, u64* out, u64* aggregate) {
  enum MathIntrinsic op = expr->call.math_intrinsic;
  enum TypeKind result = expr->call.signature->function.return_type;
  b8 vector = type_is_vector(result);
  if (!!aggregate != !!vector) return sem_fail(sem, "comptime integer intrinsic requires matching result context");
  enum TypeKind element = vector ? type_vector_element(result) : result;
  unsigned lanes = vector ? type_vector_lanes(result) : 1;
  u64 a[64], b[64] = {0};
  if (vector) {
    if (!ct_aggregate(sem, expr->call.args[0], result, NULL, 0, a)) return FALSE;
  } else if (!ct_checked_expr(sem, expr->call.args[0], result, a)) return FALSE;
  if (expr->call.arg_count == 2) {
    enum TypeKind count = result;
    if ((op == MATH_ROTATE_LEFT || op == MATH_ROTATE_RIGHT) &&
        !sem_infer_expr(sem, expr->call.args[1], &count)) return FALSE;
    if (type_is_vector(count)) {
      if (!ct_aggregate(sem, expr->call.args[1], count, NULL, 0, b)) return FALSE;
    } else {
      if (!ct_checked_expr(sem, expr->call.args[1], count, b)) return FALSE;
      for (unsigned i = 1; i < lanes; i++) b[i] = b[0];
    }
  }
  sem->active_span = expr->span;
  if (!ct_charge(sem, lanes)) return FALSE;
  for (unsigned i = 0; i < lanes; i++) a[i] = ct_integer_intrinsic_lane(op, element, a[i], b[i]);
  if (vector) { memcpy(aggregate, a, lanes * sizeof(u64)); return TRUE; }
  return ct_convert_value(sem, a[0], result, expected, out);
}

// Use the precision-specific C math entry points, especially fmaf: a
// double FMA followed by a float conversion can round twice. No approximate
// hardware operations are evaluated here.
internal b8 ct_precise_math(struct Semantic* sem, struct Ast* expr, enum TypeKind expected, u64* out, u64* aggregate) {
  enum TypeKind result = expr->call.signature->function.return_type;
  b8 vector = type_is_vector(result);
  if (!!aggregate != !!vector) return sem_fail(sem, "comptime math intrinsic requires matching result context");
  enum TypeKind element = vector ? type_vector_element(result) : result;
  unsigned lanes = vector ? type_vector_lanes(result) : 1;
  u64 args[3][64];
  for (int j = 0; j < expr->call.arg_count; j++) {
    enum TypeKind source;
    if (!sem_infer_expr(sem, expr->call.args[j], &source)) return FALSE;
    if (vector && type_is_vector(source)) {
      if (!ct_aggregate(sem, expr->call.args[j], result, NULL, 0, args[j])) return FALSE;
    } else {
      if (!ct_checked_expr(sem, expr->call.args[j], element, args[j])) return FALSE;
      for (unsigned i = 1; i < lanes; i++) args[j][i] = args[j][0];
    }
  }
  sem->active_span = expr->span;
  if (!ct_charge(sem, lanes)) return FALSE;
  for (unsigned i = 0; i < lanes; i++) {
    u64 bits = args[0][i];
    enum MathIntrinsic op = expr->call.math_intrinsic;
    if (op == MATH_ABS) {
      if (type_is_float(element)) bits &= element == TYPE_R32 ? UINT32_MAX >> 1 : UINT64_MAX >> 1;
      else if (ct_negative(bits, element)) bits = (0ULL - bits) & ct_mask(element);
    } else if (element == TYPE_R32) {
      float x = ct_float(bits), y;
      if (expr->call.fused_multiply_add)
        y = fmaf(x, ct_float(args[1][i]), ct_float(args[2][i]));
      else switch (op) {
        case MATH_SQRT: y = sqrtf(x); break;
        case MATH_FLOOR: y = floorf(x); break;
        case MATH_CEIL: y = ceilf(x); break;
        case MATH_TRUNC: y = truncf(x); break;
        case MATH_ROUND: y = roundf(x); break;
        case MATH_SIN: y = sinf(x); break;
        case MATH_COS: y = cosf(x); break;
        case MATH_TAN: y = tanf(x); break;
        case MATH_ASIN: y = asinf(x); break;
        case MATH_ACOS: y = acosf(x); break;
        case MATH_ATAN: y = atanf(x); break;
        case MATH_RADIANS: y = x * 0.017453292519943295769236907684886f; break;
        case MATH_DEGREES: y = x * 57.295779513082320876798154814105f; break;
        case MATH_EXP: y = expf(x); break;
        case MATH_EXP2: y = exp2f(x); break;
        case MATH_LOG: y = logf(x); break;
        case MATH_LOG2: y = log2f(x); break;
        case MATH_ATAN2: y = atan2f(x, ct_float(args[1][i])); break;
        case MATH_POW: y = powf(x, ct_float(args[1][i])); break;
        default: return sem_fail(sem, "unsupported comptime math intrinsic");
      }
      bits = ct_float_bits(y);
    } else {
      double x = ct_real(bits, element), y;
      if (expr->call.fused_multiply_add)
        y = fma(x, ct_real(args[1][i], element), ct_real(args[2][i], element));
      else switch (op) {
        case MATH_SQRT: y = sqrt(x); break;
        case MATH_FLOOR: y = floor(x); break;
        case MATH_CEIL: y = ceil(x); break;
        case MATH_TRUNC: y = trunc(x); break;
        case MATH_ROUND: y = round(x); break;
        case MATH_SIN: y = sin(x); break;
        case MATH_COS: y = cos(x); break;
        case MATH_TAN: y = tan(x); break;
        case MATH_ASIN: y = asin(x); break;
        case MATH_ACOS: y = acos(x); break;
        case MATH_ATAN: y = atan(x); break;
        case MATH_RADIANS: y = x * 0.017453292519943295769236907684886; break;
        case MATH_DEGREES: y = x * 57.295779513082320876798154814105; break;
        case MATH_EXP: y = exp(x); break;
        case MATH_EXP2: y = exp2(x); break;
        case MATH_LOG: y = log(x); break;
        case MATH_LOG2: y = log2(x); break;
        case MATH_ATAN2: y = atan2(x, ct_real(args[1][i], element)); break;
        case MATH_POW: y = pow(x, ct_real(args[1][i], element)); break;
        default: return sem_fail(sem, "unsupported comptime math intrinsic");
      }
      bits = ct_real_bits(y, element);
    }
    args[0][i] = bits;
  }
  if (vector) { memcpy(aggregate, args[0], lanes * sizeof(u64)); return TRUE; }
  return ct_convert_value(sem, args[0][0], result, expected, out);
}

// Evaluate each constructor argument exactly once, then convert only the
// lanes that contribute to the result. Explicit numeric cast rules apply.
internal b8 ct_vector_constructor(struct Semantic* sem, struct Ast* expr,
                                  enum TypeKind expected, u64* aggregate) {
  enum TypeKind target = expr->call.signature->function.return_type;
  unsigned lanes = type_vector_lanes(target), at = 0;
  enum TypeKind element = type_vector_element(target);
  if (!aggregate || expected != target)
    return sem_fail(sem, "comptime vector constructor requires matching context");
  if (!ct_charge(sem, lanes)) return FALSE;
  for (int i = 0; i < expr->call.arg_count; i++) {
    struct Ast* arg = expr->call.args[i];
    enum TypeKind source;
    u64 data[64];
    if (!sem_infer_expr(sem, arg, &source)) return FALSE;
    if (type_is_vector(source)) {
      unsigned width = type_vector_lanes(source);
      if (!ct_aggregate(sem, arg, source, NULL, 0, data)) return FALSE;
      for (unsigned j = 0; j < width && at < lanes; j++, at++)
        if (!ct_convert_value(sem, data[j], type_vector_element(source), element, aggregate + at)) return FALSE;
    } else {
      u64 converted;
      if (!ct_checked_expr(sem, arg, source, data) ||
          !ct_convert_value(sem, data[0], source, element, &converted)) return FALSE;
      aggregate[at++] = converted;
      if (expr->call.arg_count == 1)
        while (at < lanes) aggregate[at++] = converted;
    }
  }
  return TRUE;
}

internal b8 ct_limit_pair(struct Semantic* sem, enum TypeKind e, b8 min,
    u64 a, u64 b, u64* out) {
  if (type_is_float(e)) {
    double x = ct_real(a, e), y = ct_real(b, e);
    if (x != x) { *out = a; return TRUE; }
    if (y != y) { *out = b; return TRUE; }
    if (x == y) { *out = min ? a | b : a & b; return TRUE; }
  }
  u64 choose;
  if (!ct_binary(sem, min ? BIN_LESS : BIN_GREATER, e, e, TYPE_BOOL, a, b, &choose)) return FALSE;
  *out = choose ? a : b;
  return TRUE;
}

internal b8 ct_limits(struct Semantic* sem, struct Ast* expr, enum TypeKind expected,
    u64* out, u64* aggregate) {
  enum MathIntrinsic op = expr->call.math_intrinsic;
  enum TypeKind type = expr->call.signature->function.return_type;
  b8 vector = type_is_vector(type);
  if (!!aggregate != !!vector) return sem_fail(sem, "comptime limits require matching result context");
  enum TypeKind e = vector ? type_vector_element(type) : type;
  unsigned lanes = vector ? type_vector_lanes(type) : 1;
  u64 args[3][64], result;
  for (int j = 0; j < expr->call.arg_count; j++) {
    enum TypeKind source;
    if (!sem_infer_expr(sem, expr->call.args[j], &source)) return FALSE;
    if (type_is_vector(source)) {
      if (!ct_aggregate(sem, expr->call.args[j], type, NULL, 0, args[j])) return FALSE;
    } else {
      if (!ct_checked_expr(sem, expr->call.args[j], e, args[j])) return FALSE;
      for (unsigned i = 1; i < lanes; i++) args[j][i] = args[j][0];
    }
  }
  sem->active_span = expr->span;
  if (!ct_charge(sem, lanes * (op == MATH_CLAMP || op == MATH_SATURATE ? 2 : 1))) return FALSE;
  for (unsigned i = 0; i < lanes; i++) {
    u64 a = args[0][i];
    if (op == MATH_MIN || op == MATH_MAX) {
      if (!ct_limit_pair(sem, e, op == MATH_MIN, a, args[1][i], &result)) return FALSE;
    } else {
      u64 low = op == MATH_SATURATE ? 0 : args[1][i];
      u64 high = op == MATH_SATURATE ? (type_is_float(e) ? ct_real_bits(1.0, e) : 1) : args[2][i];
      if (!ct_limit_pair(sem, e, FALSE, a, low, &result) ||
          !ct_limit_pair(sem, e, TRUE, result, high, &result)) return FALSE;
    }
    if (vector) aggregate[i] = result;
  }
  return vector ? TRUE : ct_convert_value(sem, result, type, expected, out);
}

internal b8 ct_simd_eval(struct Semantic* sem, struct Ast* expr, enum TypeKind expected, u64* out, u64* aggregate) {
  if (!sem_check_call(sem, expr)) return FALSE;
  if (expr->call.vector_constructor) return ct_vector_constructor(sem, expr, expected, aggregate);
  if (expr->call.tail_mask) {
    enum TypeKind result = expr->call.signature->function.return_type;
    if (!aggregate || expected != result)
      return sem_fail(sem, "comptime tail_mask requires a matching mask result");
    u64 remaining;
    unsigned lanes = type_vector_lanes(result);
    if (!ct_checked_expr(sem, expr->call.args[1], TYPE_USIZE, &remaining) ||
        !ct_charge(sem, lanes)) return FALSE;
    for (unsigned i = 0; i < lanes; i++) aggregate[i] = i < remaining;
    return TRUE;
  }
  if (expr->call.fused_multiply_add ||
      (expr->call.math_intrinsic >= MATH_SQRT && expr->call.math_intrinsic <= MATH_ROUND) ||
      (expr->call.math_intrinsic >= MATH_SIN && expr->call.math_intrinsic <= MATH_POW))
    return ct_precise_math(sem, expr, expected, out, aggregate);
  if (expr->call.math_intrinsic >= MATH_MIN && expr->call.math_intrinsic <= MATH_SATURATE)
    return ct_limits(sem, expr, expected, out, aggregate);
  if (expr->call.math_intrinsic) return ct_integer_intrinsic(sem, expr, expected, out, aggregate);
  enum TypeKind source;
  if (!sem_infer_expr(sem, expr->call.args[0], &source)) return FALSE;
  unsigned lanes = type_vector_lanes(source);
  enum TypeKind element = type_vector_element(source);
  enum TypeKind result = expr->call.signature->function.return_type;
  if (!!aggregate != !!type_is_vector(result))
    return sem_fail(sem, "comptime SIMD result requires matching context");
  u64 a[64], b[64], c[64];
  if (!ct_aggregate(sem, expr->call.args[0], source, NULL, 0, a)) return FALSE;
  if (expr->call.vector_compaction) {
    if (!ct_aggregate(sem, expr->call.args[1], type_mask(lanes), NULL, 0, b) ||
        !ct_charge(sem, lanes)) return FALSE;
    unsigned pos = 0;
    for (unsigned i = 0; i < lanes; i++) aggregate[i] = 0;
    for (unsigned i = 0; i < lanes; i++) {
      if (!b[i]) continue;
      if (expr->call.vector_compaction == 1) aggregate[pos++] = a[i];
      else aggregate[i] = a[pos++];
    }
    return TRUE;
  }
  if (expr->call.vector_select) {
    if (!ct_aggregate(sem, expr->call.args[1], result, NULL, 0, b) ||
        !ct_aggregate(sem, expr->call.args[2], result, NULL, 0, c) || !ct_charge(sem, lanes)) return FALSE;
    for (unsigned i = 0; i < lanes; i++) aggregate[i] = a[i] ? b[i] : c[i];
    return TRUE;
  }
  if (expr->call.vector_shuffle_sources) {
    unsigned sources = expr->call.vector_shuffle_sources;
    if (sources == 2 && !ct_aggregate(sem, expr->call.args[1], source, NULL, 0, b)) return FALSE;
    unsigned count = type_vector_lanes(result);
    if (!ct_charge(sem, count)) return FALSE;
    for (unsigned i = 0; i < count; i++) {
      u64 index = expr->call.args[sources + i]->comptime.bits;
      if (index >= (u64)lanes * sources) return sem_fail(sem, "shuffle lane index out of bounds");
      aggregate[i] = index < lanes ? a[index] : b[index - lanes];
    }
    return TRUE;
  }
  enum VectorReduction op = expr->call.vector_reduction;
  if (op == VECTOR_REDUCE_DOT) {
    if (!ct_aggregate(sem, expr->call.args[1], source, NULL, 0, b) ||
        !ct_charge(sem, lanes)) return FALSE;
    for (unsigned i = 0; i < lanes; i++)
      if (!ct_binary(sem, BIN_MUL, element, element, element, a[i], b[i], a + i)) return FALSE;
    op = VECTOR_REDUCE_ADD;
  }
  sem->active_span = expr->span;
  while (lanes > 1) {
    unsigned half = lanes / 2;
    unsigned tail = lanes & 1;
    u64 last = tail ? a[lanes - 1] : 0;
    if (!ct_charge(sem, half)) return FALSE;
    for (unsigned i = 0; i < half; i++) {
      u64 x = a[2*i], y = a[2*i+1], choose;
      if (op == VECTOR_REDUCE_ADD) {
        if (!ct_binary(sem, BIN_ADD, element, element, element, x, y, a + i)) return FALSE;
      } else if (op == VECTOR_REDUCE_ANY) a[i] = !!(x | y);
      else if (op == VECTOR_REDUCE_ALL) a[i] = !!(x & y);
      else {
        b8 min = op == VECTOR_REDUCE_MIN;
        if (type_is_float(element)) {
          double dx = ct_real(x, element), dy = ct_real(y, element);
          if (dx != dx) { a[i] = x; continue; }
          if (dy != dy) { a[i] = y; continue; }
          if (dx == dy) { a[i] = min ? x | y : x & y; continue; }
        }
        if (!ct_binary(sem, min ? BIN_LESS : BIN_GREATER, element, element, TYPE_BOOL, x, y, &choose)) return FALSE;
        a[i] = choose ? x : y;
      }
    }
    if (tail) a[half] = last;
    lanes = half + tail;
  }
  return ct_convert_value(sem, a[0], element, expected, out);
}

internal b8 ct_call(struct Semantic* sem, struct Ast* expr, enum TypeKind expected, u64* out) {
  return ct_call_impl(sem, expr, expected, out, NULL, NULL);
}

internal b8 ct_call_impl(struct Semantic* sem, struct Ast* expr, enum TypeKind expected, u64* out, u64* aggregate, const u64* receiver) {
  sem->active_span = expr->span;
  if (ct_simd_call(sem, expr)) return ct_simd_eval(sem, expr, expected, out, aggregate);
  if (!ct_call_target(sem, expr)) return FALSE;
  if (sem->ct_depth >= 64) return sem_fail(sem, "comptime call depth limit exceeded");
  struct Ast* fn = expr->call.signature;
  if (!!aggregate != (fn->function.return_shape > 0 || ct_aggregate_type(fn->function.return_type)))
    return sem_fail(sem, "comptime aggregate result requires an aggregate context");
  if (expr->call.arg_count != fn->function.parameter_count)
    return sem_fail(sem, "incorrect comptime function argument count");
  // Keep the caller's lexical scope isolated. Compiler-side storage only;
  // this frame never appears in the compiled program.
  // Contexts only: returned aggregate payloads live in the outer evaluation arena.
  struct CompilerArenaMark mark = compiler_arena_mark(sem->frame_scratch);
  struct Semantic* frame = compiler_arena_alloc(sem->frame_scratch, sizeof(*frame), FALSE);
  if (!frame) return sem_fail(sem, "out of memory creating comptime frame");
  sem_init_child(frame, sem);
  if (sem_custom_operator(fn)) frame->method_owner = sem_find_struct(frame, fn->function.method_owner);
  frame->return_type = fn->function.return_type;
  frame->return_shape = fn->function.return_shape;
  frame->return_struct_name = NULL;
  frame->ct_result = aggregate;
  if (fn->function.return_type == TYPE_STRUCT) {
    struct StructDef* def = sem_resolve_struct(sem, fn->function.return_struct_name, fn->function.return_struct_tagged);
    if (!def) { compiler_arena_rewind(sem->frame_scratch, mark); return FALSE; }
    frame->return_struct_name = def->name;
  }
  frame->ct_frame = TRUE;
  frame->ct_depth++;
  frame->loop_depth = 0;
  frame->switch_depth = 0;
  b8 valid = TRUE;
  enum CtFlow flow = CT_NORMAL;
  u64 bits = 0;
  for (int step = 0; step < fn->function.parameter_count && valid; step++) {
    int i = expr->call.reverse_operator ? fn->function.parameter_count - 1 - step : step;
    struct Parameter* param = &fn->function.parameters[i];
    if (param->array_length > 0) {
      struct Ast* arg = expr->call.args[i];
      enum TypeKind actual; const char* name; i64 length; u64* data;
      // Resolve once in the caller. The callee sees only its declared prefix.
      // ct_place rejects runtime globals, raw pointers and persistent storage.
      if (!sem->ct_frame) {
        valid = sem_fail(sem, "comptime bounded borrow requires mutable automatic array storage"); break;
      }
      valid = sem_check_pointer(sem, arg, param->type, NULL, param->array_length) &&
        ct_place(sem, arg, &actual, &name, &length, &data);
      if (!valid) break;
      if (actual != param->type || name || length < param->array_length) {
        valid = sem_fail(sem, "comptime bounded borrow has incompatible type or bounds"); break;
      }
      valid = sem_add_local(frame, param->name, param->type);
      if (valid) {
        struct SemanticLocal* local = sem_local_at(frame, frame->locals_count - 1);
        local->ct_data = data;
        local->array_length = param->array_length;
        local->borrowed = TRUE;
      }
    } else if (param->type == TYPE_STRUCT) {
      struct StructDef* def = sem_resolve_struct(sem, param->struct_name, param->struct_tagged);
      u64 count;
      valid = def && ct_slots(sem, TYPE_STRUCT, def->name, 0, &count);
      u64* data = valid ? ct_alloc(sem, count) : NULL;
      if (data && i == 0 && receiver) memcpy(data, receiver, (size_t)count * sizeof(u64));
      valid = data && ((i == 0 && receiver) || ct_aggregate(sem, expr->call.args[i], TYPE_STRUCT, def->name, 0, data)) &&
              sem_add_local(frame, param->name, TYPE_STRUCT);
      if (valid) {
        sem_local_at(frame, frame->locals_count - 1)->ct_data = data;
        sem_local_at(frame, frame->locals_count - 1)->struct_name = def->name;
      }
    } else if (type_is_vector(param->type)) {
      u64* data = ct_alloc(sem, type_vector_lanes(param->type));
      valid = data && ct_aggregate(sem, expr->call.args[i], param->type, NULL, 0, data) &&
              sem_add_local(frame, param->name, param->type);
      if (valid) sem_local_at(frame, frame->locals_count - 1)->ct_data = data;
    } else {
      valid = ct_checked_expr(sem, expr->call.args[i], param->type, &bits) &&
              sem_add_local(frame, param->name, param->type);
      if (valid) sem_local_at(frame, frame->locals_count - 1)->ct_bits = bits;
    }
  }
  struct Ast* body = fn->function.body;
  if (valid) valid = ct_block_statements(frame, body, &flow, &bits);
  if (valid && flow != CT_RETURN) valid = sem_fail(frame, "comptime function did not return a value");
  compiler_arena_rewind(sem->frame_scratch, mark);
  if (!valid) return FALSE;
  sem->active_span = expr->span;
  return aggregate ? TRUE : ct_convert_value(sem, bits, fn->function.return_type, expected, out);
}

internal struct Ast* ct_materialize(struct Semantic* sem, struct SourceSpan span, enum TypeKind type, const char* name, i64 shape, u64** data, struct Ast* root) {
  struct Ast* expr = root ? root : sem_alloc(sem, sizeof(*expr));
  if (!expr) { sem_fail(sem, "out of memory materializing comptime aggregate"); return NULL; }
  expr->span = span;
  if (shape > 0 || ct_aggregate_type(type)) {
    struct StructDef* def = type == TYPE_STRUCT ? sem_find_struct(sem, name) : NULL;
    int count = shape > 0 ? (int)shape_array_count(shape) : type_is_vector(type) ? (int)type_vector_lanes(type) : def->field_count;
    expr->kind = shape > 0 ? AST_ARRAY_LITERAL : AST_STRUCT_LITERAL;
    expr->struct_literal.count = count;
    expr->struct_literal.nominal_name = name;
    expr->struct_literal.vector_type = !shape && type_is_vector(type) ? type : TYPE_INVALID;
    expr->struct_literal.values = sem_alloc(sem, (size_t)count * sizeof(struct Ast*));
    if (!expr->struct_literal.values) { sem_fail(sem, "out of memory materializing comptime aggregate"); return NULL; }
    for (int i = 0; i < count; i++) {
      enum TypeKind member_type = type; const char* member_name = name;
      i64 member_shape = shape > 0 ? shape_deref(shape) : 0;
      if (!shape && type_is_vector(type)) member_type = type_vector_element(type);
      else if (!shape) {
        struct StructField* field = &def->fields[i]; member_type = field->type;
        member_shape = field->array_length;
        member_name = member_type == TYPE_STRUCT ? sem_resolve_struct(sem, field->struct_name, field->struct_tagged)->name : NULL;
      }
      expr->struct_literal.values[i] = ct_materialize(sem, span, member_type, member_name, member_shape, data, NULL);
      if (!expr->struct_literal.values[i]) return NULL;
    }
  } else {
    expr->kind = AST_COMPTIME_VALUE; expr->comptime.type = type; expr->comptime.bits = *(*data)++;
  }
  return expr;
}

b8 sem_fold_aggregate(struct Semantic* sem, struct Ast* expr, enum TypeKind type, const char* name, i64 length) {
  u64 budget = 100000, count;
  u64* previous_steps = sem->ct_steps;
  struct CompilerArenaMark mark = compiler_arena_mark(sem->ct_scratch);
  struct CompilerArena* previous_allocations = sem->ct_allocations;
  b8 previous_frame = sem->ct_frame;
  if (!previous_steps) {
    sem->ct_steps = &budget; sem->ct_allocations = sem->ct_scratch;
    if (profile_observer) profile_observer(TRUE, 0);
  }
  sem->ct_frame = FALSE;
  b8 valid = ct_slots(sem, type, name, length, &count);
  u64* data = valid ? ct_alloc(sem, count) : NULL;
  valid = data && ct_aggregate(sem, expr->comptime.operand, type, name, length, data);
  if (valid) {
    struct Ast temporary = {0};
    struct Ast* folded = ct_materialize(sem, expr->span, type, name, length, &data, &temporary);
    if (folded) { *expr = *folded; }
    else valid = FALSE;
  }
  sem->ct_frame = previous_frame; sem->ct_steps = previous_steps; sem->ct_allocations = previous_allocations;
  if (!previous_steps) compiler_arena_rewind(sem->ct_scratch, mark);
  if (!previous_steps && profile_observer) profile_observer(FALSE, 100000 - budget);
  return valid;
}

b8 sem_comptime(struct Semantic* sem, struct Ast* expr, enum TypeKind* result) {
  struct Ast* operand = expr->comptime.operand;
  u64 budget = 100000, bits = 0;
  u64* previous_steps = sem->ct_steps;
  b8 previous_frame = sem->ct_frame;
  struct CompilerArenaMark mark = compiler_arena_mark(sem->ct_scratch);
  struct CompilerArena* previous_allocations = sem->ct_allocations;
  if (!previous_steps) {
    sem->ct_steps = &budget; sem->ct_allocations = sem->ct_scratch;
    if (profile_observer) profile_observer(TRUE, 0);
  }
  // An explicit comptime expression in a runtime function cannot capture
  // parameters, even if that function happens to be called at comptime.
  sem->ct_frame = FALSE;
  b8 valid = ct_validate(sem, operand) && sem_infer_expr(sem, operand, result);
  if (valid && type_is_vector(*result)) {
    u64 values[64];
    valid = ct_aggregate(sem, operand, *result, NULL, 0, values);
    if (valid) {
      u64* cursor = values;
      struct Ast temporary = {0};
      struct Ast* folded = ct_materialize(sem, expr->span, *result, NULL, 0, &cursor, &temporary);
      if (folded) { *expr = *folded; }
      else valid = FALSE;
    }
    sem->ct_frame = previous_frame; sem->ct_steps = previous_steps; sem->ct_allocations = previous_allocations;
    if (!previous_steps) compiler_arena_rewind(sem->ct_scratch, mark);
    if (!previous_steps && profile_observer) profile_observer(FALSE, 100000 - budget);
    return valid;
  }
  if (valid && !ct_type(*result)) {
    sem->active_span = expr->span;
    valid = sem_fail(sem, "unsupported comptime result type");
  }
  if (valid) valid = sem_check_expr(sem, operand, *result) && ct_eval(sem, operand, *result, &bits);
  sem->ct_frame = previous_frame;
  sem->ct_steps = previous_steps;
  sem->ct_allocations = previous_allocations;
  if (!previous_steps) compiler_arena_rewind(sem->ct_scratch, mark);
  if (!previous_steps && profile_observer) profile_observer(FALSE, 100000 - budget);
  if (!valid) return FALSE;
  expr->kind = AST_COMPTIME_VALUE;
  expr->comptime.type = *result;
  expr->comptime.bits = bits;
  return TRUE;
}
