#include "semantic_internal.h"
#include "integer.h"
#include "numeric.h"
#include "target_options.h"
#include <limits.h>
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>

b8 sem_custom_operator(struct Ast* fn) {
  return fn && fn->function.method_owner && fn->function.method_name &&
    strncmp(fn->function.method_name, "$operator_", 10) == 0;
}

// Lower a custom subscript after resolving its base's nominal type. Value
// results are calls; writable results are dereferences of pointer calls.
// Existing call machinery handles conversions and argument evaluation order.
b8 sem_lower_custom_index(struct Semantic* sem, struct Ast* expr,
    const char* name, b8 read, b8* handled, enum TypeKind* type, const char** result_name) {
  *handled = FALSE;
  struct StructDef* owner = sem_find_struct(sem, name);
  if (!owner) return TRUE;
  const char* op = "$operator_index";
  struct Ast* target = owner->method_index ? sem_name_get(owner->method_index, op) : NULL;
  if (!owner->method_index) {
    for (int i = 0; i < sem->function_count; i++) {
      struct Ast* candidate = sem->functions[i].declaration;
      if (sem_custom_operator(candidate) && compiler_name_equal(candidate->function.method_owner, name) &&
          compiler_name_equal(candidate->function.method_name, op)) { target = candidate; break; }
    }
  }
  if (!sem_custom_operator(target)) return TRUE;
  b8 writable = target->function.return_shape == ARRAY_RAW_POINTER;
  if (!read && !writable) return sem_fail(sem, "custom indexing result is not addressable");
  enum TypeKind index_type;
  if (!sem_infer_expr(sem, expr->index.offset, &index_type)) return FALSE;
  if (!type_is_integer(index_type)) return sem_fail(sem, "custom index must be an integer");
  struct Ast** args = sem_alloc(sem, 2 * sizeof(*args));
  if (!args) return sem_fail(sem, "out of memory lowering custom index");
  args[0] = expr->index.base; args[1] = expr->index.offset;
  struct SourceSpan span = expr->span;
  struct Ast* call = expr;
  if (writable) {
    // Use the same explicit address-of checks as a mutable method. In
    // particular, a temporary or split record cannot supply this receiver.
    struct Ast* address = sem_alloc(sem, sizeof(*address));
    call = sem_alloc(sem, sizeof(*call));
    if (!address || !call) return sem_fail(sem, "out of memory lowering writable index");
    memset(address, 0, sizeof(*address));
    address->kind = AST_UNARY;
    address->span = args[0]->span;
    address->unary.op = UN_ADDRESS_OF;
    address->unary.operand = args[0];
    args[0] = address;
  }
  memset(call, 0, sizeof(*call));
  call->span = span;
  call->kind = AST_CALL;
  call->call.callee = target->function.name;
  call->call.args = args;
  call->call.arg_count = 2;
  if (!sem_check_call(sem, call)) return FALSE;
  struct Ast* sig = call->call.signature;
  if (writable) {
    // Rewrite to *(operator(&receiver, index)). All later place operations
    // (including nested fields and address-of) see a normal raw dereference.
    struct Ast* zero = sem_alloc(sem, sizeof(*zero));
    if (!zero) return sem_fail(sem, "out of memory lowering writable index");
    memset(zero, 0, sizeof(*zero));
    zero->kind = AST_INT;
    zero->span = span;
    memset(expr, 0, sizeof(*expr));
    expr->kind = AST_INDEX;
    expr->span = span;
    expr->index.base = call;
    expr->index.offset = zero;
    expr->index.explicit_deref = TRUE;
  }
  *type = sig->function.return_type;
  *result_name = NULL;
  if (*type == TYPE_STRUCT) {
    struct StructDef* def = sem_resolve_struct(sem, sig->function.return_struct_name, sig->function.return_struct_tagged);
    if (!def) return FALSE;
    *result_name = def->name;
  }
  *handled = TRUE;
  return TRUE;
}

// Find an operator owner without imposing a numeric context on its value.
internal b8 sem_operator_owner(struct Semantic* sem, struct Ast* left, const char** result) {
  *result = NULL;
  sem_lower_implicit_field(sem, left);
  sem_lower_constant(sem, left);
  sem_lower_scalar_constant(sem, left);
  sem_lower_target(sem, left);
  if (!sem_lower_custom_operator(sem, left)) return FALSE;
  enum TypeKind type = TYPE_INVALID;
  const char* name = NULL;
  i64 shape = 0;
  if (left->kind == AST_IDENT) {
    struct SemanticLocal* local = sem_find_local(sem, left->name);
    if (!local || local->type != TYPE_STRUCT || local->array_length) return TRUE;
    type = local->type; name = local->struct_name;
  } else if (left->kind == AST_FIELD || left->kind == AST_INDEX) {
    if (!sem_resolve_access(sem, left, &type, &name, &shape, TRUE)) return FALSE;
  } else if (left->kind == AST_CALL) {
    if (!sem_check_call(sem, left)) return FALSE;
    struct Ast* sig = left->call.signature;
    if (!sig || sig->function.return_type != TYPE_STRUCT || sig->function.return_shape) return TRUE;
    struct StructDef* def = sem_resolve_struct(sem, sig->function.return_struct_name, sig->function.return_struct_tagged);
    if (!def) return FALSE;
    type = TYPE_STRUCT; name = def->name;
  } else if (left->kind == AST_STRUCT_LITERAL && left->struct_literal.nominal_name) {
    type = TYPE_STRUCT; name = left->struct_literal.nominal_name;
  }
  if (type == TYPE_STRUCT && !shape && name) *result = name;
  return TRUE;
}

struct Ast* sem_operator_member(struct Semantic* sem, const char* name, const char* op) {
  if (!name) return NULL;
  struct StructDef* owner = sem_find_struct(sem, name);
  if (!owner) return NULL;
  struct Ast* target = owner->method_index ? sem_name_get(owner->method_index, op) : NULL;
  if (!owner->method_index) {
    for (int i = 0; i < sem->function_count; i++) {
      struct Ast* candidate = sem->functions[i].declaration;
      if (sem_custom_operator(candidate) && compiler_name_equal(candidate->function.method_owner, name) &&
          compiler_name_equal(candidate->function.method_name, op)) { target = candidate; break; }
    }
  }
  return sem_custom_operator(target) ? target : NULL;
}

// A setter is an explicit write action, not an addressable element. Only
// direct bracket assignment dispatches to it. Reuse ordinary call checking
// for the mutable receiver, index conversion and contextual value typing.
b8 sem_lower_index_setter(struct Semantic* sem, struct Ast* stmt,
    struct Ast* base, const char* name, b8* handled) {
  *handled = FALSE;
  struct Ast* setter = sem_operator_member(sem, name, "$operator_index_set");
  if (!setter) return TRUE;
  if (stmt->index_assign.op != ASSIGN_SET)
    return sem_fail(sem, "custom indexing setter supports only direct '=' assignment");
  if (sem->ct_frame) return sem_fail(sem, "custom indexing setter is runtime-only");
  enum TypeKind index_type;
  if (!sem_infer_expr(sem, stmt->index_assign.offset, &index_type)) return FALSE;
  if (!type_is_integer(index_type)) return sem_fail(sem, "custom index must be an integer");
  struct Ast** args = sem_alloc(sem, 3 * sizeof(*args));
  struct Ast* address = sem_alloc(sem, sizeof(*address));
  if (!args || !address) return sem_fail(sem, "out of memory lowering indexing setter");
  memset(address, 0, sizeof(*address));
  address->kind = AST_UNARY;
  address->span = base->span;
  address->unary.op = UN_ADDRESS_OF;
  address->unary.operand = base;
  args[0] = address;
  args[1] = stmt->index_assign.offset;
  args[2] = stmt->index_assign.value;
  struct SourceSpan span = stmt->span;
  memset(stmt, 0, sizeof(*stmt));
  stmt->kind = AST_CALL;
  stmt->span = span;
  stmt->call.callee = setter->function.name;
  stmt->call.args = args;
  stmt->call.arg_count = 3;
  *handled = TRUE;
  return sem_check_call(sem, stmt);
}

// Rewrite user-defined operators to ordinary direct calls. Builtin operations
// stay in their existing contextual type-checking path.
b8 sem_lower_custom_operator(struct Semantic* sem, struct Ast* expr) {
  if (!sem->has_custom_operators) return TRUE;
  if (expr->kind == AST_INDEX && sem->has_custom_index) {
    enum TypeKind type; const char* name; i64 shape;
    return sem_resolve_access(sem, expr, &type, &name, &shape, TRUE);
  }
  if (expr->kind != AST_BINARY && expr->kind != AST_UNARY) return TRUE;
  b8 unary = expr->kind == AST_UNARY;
  const char* op;
  if (unary) {
    switch (expr->unary.op) {
      case UN_NEGATE: op = "$operator_neg"; break;
      case UN_LOGICAL_NOT: op = "$operator_not"; break;
      case UN_BIT_NOT: op = "$operator_bit_not"; break;
      default: return TRUE;
    }
  } else switch (expr->binary.op) {
    case BIN_ADD: op = "$operator_add"; break;
    case BIN_SUB: op = "$operator_sub"; break;
    case BIN_MUL: op = "$operator_mul"; break;
    case BIN_DIV: op = "$operator_div"; break;
    case BIN_EQUAL: op = "$operator_eq"; break;
    case BIN_NOT_EQUAL: op = "$operator_ne"; break;
    case BIN_LESS: op = "$operator_lt"; break;
    case BIN_LESS_EQUAL: op = "$operator_le"; break;
    case BIN_GREATER: op = "$operator_gt"; break;
    case BIN_GREATER_EQUAL: op = "$operator_ge"; break;
    default: return TRUE;
  }
  struct Ast* left = unary ? expr->unary.operand : expr->binary.left;
  struct Ast* right = unary ? NULL : expr->binary.right;
  const char* name;
  if (!sem_operator_owner(sem, left, &name)) return FALSE;
  struct Ast* target = sem_operator_member(sem, name, op);
  b8 reverse = FALSE;
  // Only explicit symmetric scalar signatures participate in reverse dispatch.
  // Keep the original left-operand dispatch and native operators otherwise.
  if (!target && !name && !unary && sem->has_symmetric_operators &&
      (expr->binary.op == BIN_ADD || expr->binary.op == BIN_MUL)) {
    const char* right_name;
    if (!sem_operator_owner(sem, right, &right_name)) return FALSE;
    struct Ast* candidate = sem_operator_member(sem, right_name, op);
    if (candidate) {
      struct SemanticFunction* group = sem_find_function(sem, candidate->function.name);
      for (struct SemanticFunction* f = group; f; f = f->overload_next)
        if (f->declaration->function.symmetric) { target = candidate; reverse = TRUE; break; }
    }
  }
  if (!target) return TRUE;
  int count = unary ? 1 : 2;
  struct Ast** args = sem_alloc(sem, count * sizeof(*args));
  if (!args) return sem_fail(sem, "out of memory lowering custom operator");
  args[0] = reverse ? right : left;
  if (!unary) args[1] = reverse ? left : right;
  struct SourceSpan span = expr->span;
  memset(expr, 0, sizeof(*expr));
  expr->span = span;
  expr->kind = AST_CALL;
  expr->call.callee = target->function.name;
  expr->call.args = args;
  expr->call.arg_count = count;
  expr->call.reverse_operator = reverse;
  return sem_check_call(sem, expr);
}

// Value arguments may be nominal aggregate values as well as scalars or SIMD.
b8 sem_value_argument(struct Semantic* sem, struct Ast* arg,
    enum TypeKind* type, const char** name) {
  *name = NULL;
  sem_lower_implicit_field(sem, arg);
  sem_lower_constant(sem, arg);
  sem_lower_scalar_constant(sem, arg);
  sem_lower_target(sem, arg);
  if (!sem_lower_custom_operator(sem, arg)) return FALSE;
  if (arg->kind == AST_IDENT || arg->kind == AST_FIELD || arg->kind == AST_INDEX) {
    i64 shape;
    if (!sem_resolve_access(sem, arg, type, name, &shape, TRUE)) return FALSE;
    if (shape) return sem_fail(sem, "value argument requires values, not arrays or pointers");
    return TRUE;
  }
  if (arg->kind == AST_STRUCT_LITERAL && arg->struct_literal.nominal_name &&
      !type_is_vector(arg->struct_literal.vector_type)) {
    *type = TYPE_STRUCT; *name = arg->struct_literal.nominal_name;
    return TRUE;
  }
  if (arg->kind == AST_BINARY && (arg->binary.op == BIN_ADD || arg->binary.op == BIN_SUB ||
      arg->binary.op == BIN_MUL || arg->binary.op == BIN_DIV)) {
    b8 handled;
    if (!sem_pointer_binary(sem, arg, &handled, type)) return FALSE;
    if (handled) return TRUE;
    return sem_value_binary(sem, arg, type, name);
  } else if (!sem_infer_expr(sem, arg, type)) return FALSE;
  if (*type == TYPE_STRUCT && arg->kind == AST_CALL) {
    struct Ast* sig = arg->call.signature;
    struct StructDef* def = sem_resolve_struct(sem, sig->function.return_struct_name,
      sig->function.return_struct_tagged);
    if (!def) return FALSE;
    *name = def->name;
  }
  return TRUE;
}

// After custom operator lowering, only ordinary numeric/SIMD arithmetic remains.
b8 sem_value_binary(struct Semantic* sem, struct Ast* expr,
    enum TypeKind* type, const char** name) {
  enum TypeKind a, b;
  const char* an; const char* bn;
  *name = NULL;
  if (!sem_value_argument(sem, expr->binary.left, &a, &an) ||
      !sem_value_argument(sem, expr->binary.right, &b, &bn)) return FALSE;
  if (a == TYPE_STRUCT || b == TYPE_STRUCT)
    return sem_fail(sem, "struct arithmetic requires a matching custom operator");
  return sem_infer_binary_values(sem, expr, a, b, type);
}

// Resolve the same binary overload as an ordinary expression, but keep the
// destination place separate so runtime/CT lowering can select it once.
b8 sem_struct_update(struct Semantic* sem, const char* name,
    enum AssignOp op, struct Ast* rhs, struct Ast* place, struct Ast** selected) {
  *selected = NULL;
  struct StructDef* owner = sem_find_struct(sem, name);
  const char* member;
  switch (op) {
    case ASSIGN_ADD: member = "$operator_add"; break;
    case ASSIGN_SUB: member = "$operator_sub"; break;
    case ASSIGN_MUL: member = "$operator_mul"; break;
    case ASSIGN_DIV: member = "$operator_div"; break;
    default: return sem_fail(sem, "unsupported custom compound operator");
  }
  if (place->kind == AST_INDEX && place->index.soa_source)
    return sem_fail(sem, "custom compound assignment requires a contiguous record place");
  struct Ast* target = owner && owner->method_index ? sem_name_get(owner->method_index, member) : NULL;
  if (owner && !owner->method_index) {
    for (int i = 0; i < sem->function_count; i++) {
      struct Ast* candidate = sem->functions[i].declaration;
      if (sem_custom_operator(candidate) && compiler_name_equal(candidate->function.method_owner, name) &&
          compiler_name_equal(candidate->function.method_name, member)) { target = candidate; break; }
    }
  }
  if (!sem_custom_operator(target))
    return sem_fail(sem, "compound assignment requires a matching binary operator");
  struct Ast* args[2] = {place, rhs};
  struct Ast call = {0};
  call.kind = AST_CALL; call.span = place->span;
  call.call.callee = target->function.name; call.call.args = args; call.call.arg_count = 2;
  if (!sem_check_call(sem, &call)) return FALSE;
  struct Ast* sig = call.call.signature;
  struct StructDef* result = sig->function.return_type == TYPE_STRUCT && !sig->function.return_shape
    ? sem_resolve_struct(sem, sig->function.return_struct_name, sig->function.return_struct_tagged) : NULL;
  if (result != owner) return sem_fail(sem, "custom compound operator must return destination type");
  *selected = sig;
  return TRUE;
}

// Resolve an overload without speculative semantic checks or diagnostics.
// Infer each argument once; validate the winning signature normally afterward.
struct Ast* sem_select_overload(struct Semantic* sem, struct SemanticFunction* group,
                                         struct Ast* call) {
  if (!group->overload_next && !call->call.reverse_operator) return group->declaration;
  // All instance methods in a qualified overload set share the exact same
  // implicit pointer receiver. It is checked as a pointer after selection,
  // not inferred as a value or ranked against explicit arguments.
  int first = group->declaration->function.method_owner &&
    !sem_custom_operator(group->declaration) ? 1 : 0;
  struct Ast* best = NULL;
  int best_cost = INT_MAX;
  b8 ambiguous = FALSE;
  b8 arity = FALSE;
  for (struct SemanticFunction* f = group; f; f = f->overload_next)
    if (f->declaration->function.parameter_count == call->call.arg_count) arity = TRUE;
  if (!arity) {
    sem_fail(sem, "no matching overload (argument count): %s", call->call.callee);
    return NULL;
  }
  struct OverloadArg { enum TypeKind type; const char* name; } small[16];
  struct OverloadArg* args = small;
  struct CompilerArenaMark mark = compiler_arena_mark(sem->frame_scratch);
  if (call->call.arg_count > 16) {
    if ((size_t)call->call.arg_count > SIZE_MAX / sizeof(*args)) {
      sem_fail(sem, "overload argument storage exceeds addressable range"); return NULL;
    }
    args = compiler_arena_alloc(sem->frame_scratch, (size_t)call->call.arg_count * sizeof(*args), FALSE);
    if (!args) { sem_fail(sem, "out of memory resolving overload"); return NULL; }
  }
  for (int i = first; i < call->call.arg_count; i++) {
    if (!sem_value_argument(sem, call->call.args[i], &args[i].type, &args[i].name)) {
      compiler_arena_rewind(sem->frame_scratch, mark);
      return NULL;
    }
  }
  for (struct SemanticFunction* f = group; f; f = f->overload_next) {
    struct Ast* fn = f->declaration;
    if (fn->function.parameter_count != call->call.arg_count ||
        (call->call.reverse_operator && !fn->function.symmetric)) continue;
    int cost = 0;
    b8 viable = TRUE;
    for (int i = first; i < call->call.arg_count; i++) {
      struct Parameter* p = &fn->function.parameters[i];
      struct Ast* arg = call->call.args[i];
      if (p->type == TYPE_STRUCT) {
        struct StructDef* def = sem_resolve_struct(sem, p->struct_name, p->struct_tagged);
        if (!def || args[i].type != TYPE_STRUCT || !args[i].name ||
            !compiler_name_equal(def->name, args[i].name)) { viable = FALSE; break; }
        continue;
      }
      if (p->type == args[i].type) continue;
      b8 conversion;
      if (arg->kind == AST_INT)
        conversion = type_is_float(p->type) ? numeric_literal_fits_float(arg, p->type) :
          (type_is_integer(p->type) && type_literal_fits(p->type, arg->integer_magnitude, arg->integer_negative));
      else if (arg->kind == AST_FLOAT)
        conversion = type_is_float(p->type) && numeric_literal_fits_float(arg, p->type);
      else conversion = type_can_widen(args[i].type, p->type);
      if (!conversion) { viable = FALSE; break; }
      cost++;
    }
    if (!viable) continue;
    if (cost < best_cost) { best = fn; best_cost = cost; ambiguous = FALSE; }
    else if (cost == best_cost) ambiguous = TRUE;
  }
  compiler_arena_rewind(sem->frame_scratch, mark);
  sem->active_span = call->span;
  if (!best) { sem_fail(sem, "no matching overload: %s", call->call.callee); return NULL; }
  if (ambiguous) { sem_fail(sem, "ambiguous overload: %s", call->call.callee); return NULL; }
  return best;
}

b8 sem_check_call(struct Semantic* sem, struct Ast* call) {
  sem->active_span = call->span;
  if (!call->call.receiver && !call->call.indirect && call->call.callee && sem_type_alias(sem, call->call.callee)) {
    enum TypeKind target = sem_vector_constructor_type(sem, call);
    if (target != TYPE_INVALID) return sem_check_vector_constructor(sem, call, target);
  }
  if (sem_is_view_copy(sem, call)) return sem_check_view_copy(sem, call);
  if (sem_is_view_bind(sem, call)) return sem_check_view_bind(sem, call);
  if (call->call.asm_type) return sem_check_asm(sem, call);
  enum TypeKind constructor = sem_vector_constructor_type(sem, call);
  if (constructor != TYPE_INVALID) return sem_check_vector_constructor(sem, call, constructor);
  if (!call->call.receiver && !call->call.indirect) {
    enum AtomicOp op = atomic_op(call->call.callee);
    if (op) return sem_check_atomic(sem, call, op);
    if (strcmp(call->call.callee, "cpu_supports") == 0 &&
        !sem_find_function(sem, call->call.callee) && !sem_find_local(sem, call->call.callee) &&
        !(sem->method_owner && sem_find_field(sem->method_owner, call->call.callee)))
      return sem_check_cpu_supports(sem, call);
    if (strcmp(call->call.callee, "tail_mask") == 0 &&
        !sem_find_function(sem, call->call.callee) && !sem_find_local(sem, call->call.callee) &&
        !(sem->method_owner && sem_find_field(sem->method_owner, call->call.callee)))
      return sem_check_tail_mask(sem, call);
    if ((strcmp(call->call.callee, "vector_compress") == 0 ||
         strcmp(call->call.callee, "vector_expand") == 0) &&
        !sem_find_function(sem, call->call.callee) && !sem_find_local(sem, call->call.callee) &&
        !(sem->method_owner && sem_find_field(sem->method_owner, call->call.callee)))
      return sem_check_vector_compaction(sem, call);
    if (strcmp(call->call.callee, "select") == 0 &&
        !sem_find_function(sem, call->call.callee) && !sem_find_local(sem, call->call.callee) &&
        !(sem->method_owner && sem_find_field(sem->method_owner, call->call.callee)))
      return sem_check_vector_select(sem, call);
    if (strcmp(call->call.callee, "shuffle") == 0 &&
        !sem_find_function(sem, call->call.callee) && !sem_find_local(sem, call->call.callee) &&
        !(sem->method_owner && sem_find_field(sem->method_owner, call->call.callee)))
      return sem_check_vector_shuffle(sem, call);
    if (strcmp(call->call.callee, "fma") == 0 &&
        !sem_find_function(sem, call->call.callee) && !sem_find_local(sem, call->call.callee) &&
        !(sem->method_owner && sem_find_field(sem->method_owner, call->call.callee)))
      return sem_check_fma(sem, call);
    enum MathIntrinsic math = math_intrinsic_op(call->call.callee);
    if (math && !sem_find_function(sem, call->call.callee) && !sem_find_local(sem, call->call.callee) &&
        !(sem->method_owner && sem_find_field(sem->method_owner, call->call.callee)))
      return sem_check_math(sem, call, math);
    enum VectorReduction reduction = vector_reduction_op(call->call.callee);
    if (reduction && !sem_find_function(sem, call->call.callee) &&
        !sem_find_local(sem, call->call.callee) &&
        !(sem->method_owner && sem_find_field(sem->method_owner, call->call.callee)))
      return sem_check_vector_reduction(sem, call, reduction);
    if (vector_memory_op(call->call.callee) &&
        !sem_find_function(sem, call->call.callee) && !sem_find_local(sem, call->call.callee) &&
        !(sem->method_owner && sem_find_field(sem->method_owner, call->call.callee)))
      return sem_check_vector_memory(sem, call);
  }
  if (!call->call.indirect && !call->call.receiver && !call->call.signature) {
    struct SemanticLocal* local = sem_find_local(sem, call->call.callee);
    struct StructField* field = sem->method_owner && !sem_has_lexical_local(sem, call->call.callee)
      ? sem_find_field(sem->method_owner, call->call.callee) : NULL;
    if ((field && type_is_callback(field->type) && !field->is_pointer && !field->array_length) ||
        (!field && local && type_is_callback(local->type) && !local->array_length)) {
      struct Ast* target = sem_alloc(sem, sizeof(struct Ast));
      target->kind = AST_IDENT;
      target->span = call->span;
      target->name = call->call.callee;
      sem_lower_implicit_field(sem, target);
      call->call.indirect = target;
    }
  }
  if (call->call.receiver) {
    enum TypeKind type;
    const char* name;
    i64 shape;
    if (sem_const_root(sem, call->call.receiver)) return sem_fail(sem, "constant cannot be a mutable method receiver");
    if (!sem_resolve_place(sem, call->call.receiver, &type, &name, &shape)) return FALSE;
    if (type != TYPE_STRUCT || shape)
      return sem_fail(sem, "method call requires an addressable struct instance");
    struct StructDef* owner = sem_find_struct(sem, name);
    struct StructField* field = sem_find_field(owner, call->call.callee);
    if (field && type_is_callback(field->type) && !field->is_pointer && !field->array_length) {
      struct Ast* target = sem_alloc(sem, sizeof(struct Ast));
      target->kind = AST_FIELD;
      target->span = call->span;
      target->field.base = call->call.receiver;
      target->field.field = call->call.callee;
      call->call.indirect = target;
      call->call.receiver = NULL;
    } else {
      struct Ast* method = owner->method_index ? sem_name_get(owner->method_index, call->call.callee) : NULL;
      if (!owner->method_index && sem->function_count < SEM_NAME_INDEX_THRESHOLD) {
        for (int i = 0; i < sem->function_count; i++) {
          struct Ast* candidate = sem->functions[i].declaration;
          if (candidate->function.method_owner &&
              compiler_name_equal(candidate->function.method_owner, name) &&
              compiler_name_equal(candidate->function.method_name, call->call.callee)) {
            method = candidate;
            break;
          }
        }
      }
      if (!method) return sem_fail(sem, "unknown struct method: %s", call->call.callee);
      if (call->call.arg_count == INT_MAX || (size_t)call->call.arg_count + 1 > SIZE_MAX / sizeof(struct Ast*))
        return sem_fail(sem, "too many method arguments");
      struct Ast* address = sem_alloc(sem, sizeof(struct Ast));
      if (!address) return sem_fail(sem, "out of memory lowering method receiver");
      address->kind = AST_UNARY;
      address->span = call->call.receiver->span;
      address->unary.op = UN_ADDRESS_OF;
      address->unary.operand = call->call.receiver;
      // Parsed argument arrays are exact-sized, including zero arguments.
      struct Ast** args = sem_alloc(sem, ((size_t)call->call.arg_count + 1) * sizeof(*args));
      if (!args) return sem_fail(sem, "out of memory lowering method arguments");
      if (call->call.arg_count)
        memcpy(args + 1, call->call.args, (size_t)call->call.arg_count * sizeof(*args));
      args[0] = address;
      call->call.args = args;
      call->call.arg_count++;
      call->call.callee = method->function.name;
      call->call.receiver = NULL;
    }
  }
  struct Ast* declaration;
  if (call->call.indirect) {
    enum TypeKind type;
    if (!sem_infer_expr(sem, call->call.indirect, &type)) return FALSE;
    struct CallbackType* cb = sem_callback_type(sem, type);
    if (!cb) return sem_fail(sem, "indirect call requires a callback value");
    if (!sem_check_expr(sem, call->call.indirect, type)) return FALSE;
    call->call.callback_type = type;
    declaration = cb->signature;
  } else {
    struct SemanticFunction* function = sem_find_function(sem, call->call.callee);
    if (!function) return sem_fail(sem, "unknown function: %s", call->call.callee);
    declaration = sem_select_overload(sem, function, call);
    if (!declaration) return FALSE;
  }
  if (!sem_resolve_signature(sem, declaration)) return FALSE;
  if (sem->specialized_body && !sem->ct_steps && !sem_cpu_boundary_safe(declaration))
    return sem_fail(sem, "@cpu functions require scalar or pointer call boundaries");
  call->call.signature = declaration;
  if (call->call.arg_count != declaration->function.parameter_count)
    return sem_fail(sem, "wrong number of arguments to %s", call->call.callee);

  for (int i = 0; i < call->call.arg_count; i++) {
    struct Parameter* param = &declaration->function.parameters[i];
    if (param->array_length) {
      struct StructDef* def = param->type == TYPE_STRUCT
        ? sem_resolve_struct(sem, param->struct_name, param->struct_tagged) : NULL;
      if (param->type == TYPE_STRUCT && !def) return FALSE;
      if (!sem_check_pointer(sem, call->call.args[i], param->type,
          def ? def->name : NULL, param->array_length)) return FALSE;
    } else if (param->type == TYPE_STRUCT) {
      struct StructDef* def = sem_resolve_struct(sem,
        param->struct_name, param->struct_tagged);
      if (!def || !sem_check_struct_expr(sem, call->call.args[i], def->name))
        return FALSE;
    } else if (!sem_check_expr(sem, call->call.args[i], param->type))
      return FALSE;
  }
  return TRUE;
}
