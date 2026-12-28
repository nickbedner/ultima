#include <limits.h>
#include <math.h>
#include <stddef.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "semantic_internal.h"
#include "integer.h"
#include "numeric.h"
#include "target_options.h"

void semantic_scratch_dispose(struct SemanticScratch* scratch) {
  compiler_arena_dispose(&scratch->prefix);
  compiler_arena_dispose(&scratch->comptime);
  compiler_arena_dispose(&scratch->frames);
}

internal void* prefix_copy(struct CompilerArena* allocations, const void* source, size_t size);

b8 sem_fail(struct Semantic* sem, const char* message, ...) {
  va_list args;
  va_start(args, message);
  diagnostic_error_v(sem->active_span, message, args);
  va_end(args);
  return FALSE;
}

// Native C signatures are deliberately restricted until aggregate and
// narrow-integer ABI lowering is supported.
internal b8 external_scalar_type(enum TypeKind type) {
  return type == TYPE_I32 || type == TYPE_U32 ||
         type == TYPE_I64 || type == TYPE_U64 || type_is_float(type) || type_is_callback(type);
}

b8 semantic_analyze(struct Ast* program, struct CompilerArena* storage) {
  return semantic_analyze_unit(program, TRUE, storage);
}

internal b8 sem_overload_eligible(struct Ast* fn) {
  // Ordinary instance methods share the overload machinery too, but their
  // implicit pointer receiver is fixed by the qualified method name.
  if (fn->function.is_external ||
      fn->function.naked || fn->function.cpu_features || fn->function.return_length_expr ||
      fn->function.return_shape || type_is_callback(fn->function.return_type) ||
      strcmp(fn->function.name, "main") == 0) return FALSE;
  int first = fn->function.method_owner && !sem_custom_operator(fn) ? 1 : 0;
  if (first && (fn->function.parameter_count < 1 ||
      fn->function.parameters[0].type != TYPE_STRUCT ||
      fn->function.parameters[0].array_length != ARRAY_RAW_POINTER)) return FALSE;
  for (int i = first; i < fn->function.parameter_count; i++) {
    struct Parameter* p = &fn->function.parameters[i];
    if (p->array_length || p->length_expr || type_is_callback(p->type)) return FALSE;
  }
  return TRUE;
}

internal b8 sem_same_parameters(struct Semantic* sem, struct Ast* a, struct Ast* b) {
  if (a->function.parameter_count != b->function.parameter_count) return FALSE;
  for (int i = 0; i < a->function.parameter_count; i++) {
    struct Parameter* x = &a->function.parameters[i];
    struct Parameter* y = &b->function.parameters[i];
    if (!sem_signature_type(sem, x->type, x->struct_name, x->struct_tagged, x->array_length,
        y->type, y->struct_name, y->struct_tagged, y->array_length)) return FALSE;
  }
  return TRUE;
}

internal b8 sem_declaration_matches(struct Semantic* sem, struct Ast* a, struct Ast* b) {
  if (a->function.nodiscard != b->function.nodiscard ||
      a->function.is_internal != b->function.is_internal ||
      a->function.parameter_count != b->function.parameter_count ||
      !sem_signature_type(sem, a->function.return_type, a->function.return_struct_name,
        a->function.return_struct_tagged, a->function.return_shape, b->function.return_type,
        b->function.return_struct_name, b->function.return_struct_tagged, b->function.return_shape)) return FALSE;
  for (int i = 0; i < a->function.parameter_count; i++) {
    struct Parameter* x = &a->function.parameters[i];
    struct Parameter* y = &b->function.parameters[i];
    if (!sem_signature_type(sem, x->type, x->struct_name, x->struct_tagged, x->array_length,
      y->type, y->struct_name, y->struct_tagged, y->array_length)) return FALSE;
  }
  return TRUE;
}

b8 semantic_analyze_unit(struct Ast* program, b8 require_main, struct CompilerArena* storage) {
  return semantic_analyze_unit_with_layout(program, require_main, NULL, NULL, storage);
}

internal b8 sem_analyze(struct Ast* program, b8 require_main,
                       SemanticLayoutQuery query, void* context,
                       struct Ast* condition, b8* selected,
                       struct CompilerArena* storage,
                       unsigned base_asm_width, struct SemanticScratch* scratch) {
  struct SemanticFunction small_functions[SEM_NAME_INDEX_THRESHOLD];
  struct SemanticLocal small_globals[SEM_NAME_INDEX_THRESHOLD];
  struct Semantic sem = {0};
  struct SemanticSymbols symbols = {0};
  sem.symbols = &symbols;
  // Count declarations (including prototypes and methods) before registration.
  // Stable records are required because the name index borrows their addresses.
  sem.functions = small_functions;
  sem.root_locals = small_globals;
  sem.ct_scratch = &scratch->comptime;
  sem.frame_scratch = &scratch->frames;
  sem.asm_width = base_asm_width;
  sem.storage = storage;
  sem.layout_query = query;
  sem.layout_context = context;
  b8 found_main = FALSE;
  size_t function_capacity = 0;
  for (struct Ast* fn = program; fn; fn = fn->function.next) {
    if (fn->function.merged_declaration) continue;
    if (function_capacity == INT_MAX) return sem_fail(&sem, "function record count exceeds addressable index range");
    function_capacity++;
  }
  if (function_capacity > SEM_NAME_INDEX_THRESHOLD) {
    if (function_capacity > SIZE_MAX / sizeof(*sem.functions))
      return sem_fail(&sem, "function record storage exceeds addressable range");
    sem.functions = compiler_arena_alloc(storage, function_capacity * sizeof(*sem.functions), FALSE);
    if (!sem.functions) return sem_fail(&sem, "out of memory allocating function records");
  }
  sem.struct_defs = program && program->function.program ? program->function.program->struct_defs : NULL;
  sem.type_aliases = program && program->function.program ? program->function.program->type_aliases : NULL;
  sem.callbacks = program && program->function.program ? program->function.program->callbacks : NULL;
  sem.enums = program && program->function.program ? program->function.program->enums : NULL;
  // Type lists are immutable for this analysis, including a copied conditional
  // prefix. Build each namespace independently only above the small-list cutoff.
  size_t tags = 0, aliases = 0, enums = 0, callbacks = 0;
  for (struct StructDef* def = sem.struct_defs; def; def = def->next) {
    tags++;
    def->method_index = NULL;
    def->layout_state = 0;
    if (def->index_field) sem.has_custom_index = TRUE;
    if (def->alias) aliases++;
  }
  for (struct EnumDef* def = sem.enums; def; def = def->next) enums++;
  for (struct CallbackType* cb = sem.callbacks; cb; cb = cb->next) callbacks++;
  for (struct StructDef* def = sem.struct_defs; def; def = def->next) {
    if ((tags >= SEM_NAME_INDEX_THRESHOLD && !sem_name_insert(storage, &symbols.tags, def->name, def)) ||
        (def->alias && aliases >= SEM_NAME_INDEX_THRESHOLD && !sem_name_insert(storage, &symbols.aliases, def->alias, def)))
      return sem_fail(&sem, "out of memory indexing struct names");
  }
  if (enums >= SEM_NAME_INDEX_THRESHOLD)
    for (struct EnumDef* def = sem.enums; def; def = def->next)
      if (!sem_name_insert(storage, &symbols.enums, def->name, def))
        return sem_fail(&sem, "out of memory indexing enum names");
  if (callbacks >= SEM_NAME_INDEX_THRESHOLD) {
    if (callbacks > SIZE_MAX / sizeof(*symbols.callback_types))
      return sem_fail(&sem, "callback table exceeds addressable range");
    symbols.callback_types = compiler_arena_alloc(storage, callbacks * sizeof(*symbols.callback_types), TRUE);
    if (!symbols.callback_types) return sem_fail(&sem, "out of memory indexing callback types");
    symbols.callback_count = callbacks;
    for (struct CallbackType* cb = sem.callbacks; cb; cb = cb->next) {
      size_t ordinal = (size_t)(cb->type - TYPE_CALLBACK_BASE);
      if (!type_is_callback(cb->type) || ordinal >= callbacks || symbols.callback_types[ordinal])
        return sem_fail(&sem, "invalid callback type ID");
      symbols.callback_types[ordinal] = cb;
      if (!sem_name_insert(storage, &symbols.callbacks, cb->name, cb))
        return sem_fail(&sem, "out of memory indexing callback names");
    }
  }
  size_t type_alias_count = 0;
  for (struct TypeAlias* alias = sem.type_aliases; alias; alias = alias->next) {
    type_alias_count++;
    if (!alias->shape && type_is_enum(alias->type))
      symbols.has_scalar_enum_aliases = TRUE;
    sem.active_span = alias->span;
    if (sem_find_struct_alias(&sem, alias->name) || sem_callback_name(&sem, alias->name) || sem_enum_name(&sem, alias->name))
      return sem_fail(&sem, "duplicate type alias: %s", alias->name);
  }
  // The parser rejects duplicate alias names. Retain the old conflict scan
  // for externally constructed ASTs containing duplicates.
  if (type_alias_count >= SEM_NAME_INDEX_THRESHOLD) {
    for (struct TypeAlias* alias = sem.type_aliases; alias; alias = alias->next) {
      size_t before = symbols.type_aliases.count;
      if (!sem_name_insert(storage, &symbols.type_aliases, alias->name, alias))
        return sem_fail(&sem, "out of memory indexing type aliases");
      if (symbols.type_aliases.count == before)
        symbols.duplicate_type_aliases = TRUE;
    }
  }
  for (struct EnumDef* def = sem.enums; def; def = def->next) {
    sem.active_span = def->span;
    if (sem_find_struct(&sem, def->name) || sem_find_struct_alias(&sem, def->name) || sem_callback_name(&sem, def->name))
      return sem_fail(&sem, "duplicate enum type: %s", def->name);
  }
  for (struct CallbackType* cb = sem.callbacks; cb; cb = cb->next) {
    struct Ast* sig = cb->signature;
    sem.active_span = sig->span;
    if (sem_find_struct_alias(&sem, cb->name)) return sem_fail(&sem, "duplicate callback type: %s", cb->name);
    enum TypeKind type = sig->function.return_type;
    if (type == TYPE_STRUCT && !sem_resolve_struct(&sem, sig->function.return_struct_name, sig->function.return_struct_tagged)) return FALSE;
    if (!sig->function.return_shape && type != TYPE_VOID && !external_scalar_type(type))
      return sem_fail(&sem, "unsupported callback return type: %s", type_name(type));
    if (!sig->function.return_shape && type == TYPE_VOID && sig->function.nodiscard)
      return sem_fail(&sem, "@nodiscard requires a non-void return type");
    for (int i = 0; i < sig->function.parameter_count; i++) {
      struct Parameter* param = &sig->function.parameters[i];
      sem.active_span = param->span;
      if (param->type == TYPE_STRUCT && !sem_resolve_struct(&sem, param->struct_name, param->struct_tagged)) return FALSE;
      if (!param->array_length && param->type != TYPE_STR && !external_scalar_type(param->type))
        return sem_fail(&sem, "unsupported callback parameter type: %s", type_name(param->type));
    }
  }
  for (struct StructDef* def = sem.struct_defs; def; def = def->next) {
    sem.active_span = def->span;
    if (sem_find_struct(&sem, def->name) != def)
      return sem_fail(&sem, "duplicate struct: %s", def->name);
    if (def->alias && sem_find_struct_alias(&sem, def->alias) != def)
      return sem_fail(&sem, "duplicate struct alias: %s", def->alias);
    if (def->alias && strcmp(def->alias, "print") == 0)
      return sem_fail(&sem, "reserved struct alias: print");
    if (strcmp(def->name, "print") == 0)
      return sem_fail(&sem, "reserved struct name: print");
  }

  for (struct StructDef* def = sem.struct_defs; def; def = def->next)
    if (!sem_check_struct_layout(&sem, def)) return FALSE;

  for (struct StructDef* def = sem.struct_defs; def; def = def->next) {
    // Generated physical block counts are ordinary one-dimensional extents.
    // An enormous count must not be mistaken for an encoded array shape.
    if ((struct_is_native_aosoa(def) || struct_is_component_aosoa(def)) &&
        (shape_is_multi_array(def->fields[0].array_length) || shape_is_pointer_array(def->fields[0].array_length))) {
      sem.active_span = def->span;
      return sem_fail(&sem, "struct object size exceeds native addressable range");
    }
    if (!def->is_union) {
      u64 align;
      sem.active_span = def->span;
      if (sem_element_size(&sem, TYPE_STRUCT, def->name, &align) >= (u64)PTRDIFF_MAX)
        return sem_fail(&sem, "struct object size exceeds native addressable range");
    }
    if (def->is_union) {
      struct StructField* first = &def->fields[0];
      sem.active_span = first->span;
      if (first->array_length || ((first->type == TYPE_STRUCT || type_is_vector(first->type)) && !first->is_pointer))
        return sem_fail(&sem, "union first member must be a scalar or pointer");
      u64 align;
      if (sem_element_size(&sem, TYPE_STRUCT, def->name, &align) >= (u64)PTRDIFF_MAX)
        return sem_fail(&sem, "union object size exceeds native addressable range");
    }
    for (int i = 0; i < def->constant_count; i++) {
      struct StructConstant* constant = &def->constants[i];
      sem.active_span = constant->span;
      if (sem_find_field(def, constant->name) || sem_find_constant(def, constant->name) != constant)
        return sem_fail(&sem, "duplicate struct member: %s", constant->name);
      if (!sem_check_struct_expr(&sem, constant->value, def->name)) return FALSE;
    }
  }

  // Pass 1: register every signature so forward calls and recursion work.
  for (struct Ast* fn = program; fn; fn = fn->function.next) {
    sem.active_span = fn->span;
    if (fn->function.merged_declaration) continue;
    if (fn->kind != AST_FUNCTION ||
        (fn->function.body && fn->function.body->kind != AST_BLOCK))
      return sem_fail(&sem, "expected function declaration");
    if (atomic_op(fn->function.name)) return sem_fail(&sem, "reserved atomic intrinsic name: %s", fn->function.name);
    if (strncmp(fn->function.name, "rt_", 3) == 0)
      return sem_fail(&sem, "reserved runtime function name: %s", fn->function.name);
    if (!fn->function.is_internal && fn->function.body && real_math_native_symbol(fn->function.name))
      return sem_fail(&sem, "reserved native math symbol: %s (use internal for a custom function)", fn->function.name);
    if (strcmp(fn->function.name, "print") == 0 ||
        sem_type_alias(&sem, fn->function.name) || sem_find_struct(&sem, fn->function.name) ||
        sem_find_struct_alias(&sem, fn->function.name) || sem_callback_name(&sem, fn->function.name) || sem_enum_name(&sem, fn->function.name))
      return sem_fail(&sem, "duplicate function: %s", fn->function.name);

    if (fn->function.method_owner) {
      if (sem_custom_operator(fn)) {
        sem.has_custom_operators = TRUE;
        if (fn->function.symmetric) sem.has_symmetric_operators = TRUE;
        if (strcmp(fn->function.method_name, "$operator_index") == 0) sem.has_custom_index = TRUE;
        if (strcmp(fn->function.method_name, "$operator_index_set") == 0) sem.has_index_setter = TRUE;
      }
      struct StructDef* owner = sem_find_struct(&sem, fn->function.method_owner);
      if (owner && owner->index_field && (!strcmp(fn->function.method_name, "$operator_index") ||
          !strcmp(fn->function.method_name, "$operator_index_set")))
        return sem_fail(&sem, "@index field cannot coexist with a custom indexing operator");
      if (sem_find_field(owner, fn->function.method_name) ||
          sem_find_constant(owner, fn->function.method_name))
        return sem_fail(&sem, "duplicate struct member: %s", fn->function.method_name);
    }
    if (strcmp(fn->function.name, "main") == 0) {
      if (fn->function.is_external)
        return sem_fail(&sem, "main cannot be external");
      if (fn->function.is_internal)
        return sem_fail(&sem, "main cannot be internal");
      if (!fn->function.body) return sem_fail(&sem, "main requires a definition");
      found_main = TRUE;
      if (fn->function.return_type != TYPE_I64 || fn->function.return_shape || fn->function.parameter_count != 0)
        return sem_fail(&sem, "main must be i64 main()");
    }

    if (fn->function.return_type == TYPE_STRUCT &&
        !sem_resolve_struct(&sem, fn->function.return_struct_name,
                            fn->function.return_struct_tagged))
      return FALSE;
    if (shape_is_array_pointer(fn->function.return_shape)) {
      struct StructDef* def = fn->function.return_type == TYPE_STRUCT ? sem_resolve_struct(&sem, fn->function.return_struct_name, fn->function.return_struct_tagged) : NULL;
      if (!sem_check_array_size(&sem, fn->function.return_type, def ? def->name : NULL, fn->function.return_shape)) return FALSE;
    }
    if (fn->function.return_shape > 0) {
      if (fn->function.return_type == TYPE_VOID) return sem_fail(&sem, "void cannot be an array element");
      if (fn->function.is_external) return sem_fail(&sem, "external functions cannot return fixed arrays");
      struct StructDef* def = fn->function.return_type == TYPE_STRUCT ? sem_resolve_struct(&sem, fn->function.return_struct_name, fn->function.return_struct_tagged) : NULL;
      if (!sem_check_array_size(&sem, fn->function.return_type, def ? def->name : NULL, fn->function.return_shape)) return FALSE;
    }
    if (fn->function.nodiscard && fn->function.return_type == TYPE_VOID &&
        !fn->function.return_shape)
      return sem_fail(&sem, "@nodiscard requires a non-void return type");
    if (fn->function.is_external && !fn->function.return_shape &&
        fn->function.return_type != TYPE_VOID &&
        !external_scalar_type(fn->function.return_type))
      return sem_fail(&sem, "unsupported external return type: %s", type_name(fn->function.return_type));
    for (int i = 0; i < fn->function.parameter_count; i++) {
      struct Parameter* param = &fn->function.parameters[i];
      sem.active_span = param->span;
      if (fn->function.is_external && !param->array_length &&
          param->type != TYPE_STR && !external_scalar_type(param->type))
        return sem_fail(&sem, "unsupported external parameter type: %s", type_name(param->type));
      struct StructDef* def = param->type == TYPE_STRUCT
        ? sem_resolve_struct(&sem, param->struct_name, param->struct_tagged) : NULL;
      if (param->type == TYPE_STRUCT && !def) return FALSE;
      if (!sem_check_array_size(&sem, param->type, def ? def->name : NULL,
                                param->array_length)) return FALSE;
    }
    struct SemanticFunction* group = sem_find_function(&sem, fn->function.name);
    struct SemanticFunction* previous = group;
    if (group && sem_overload_eligible(group->declaration) && sem_overload_eligible(fn)) {
      // Preserve prototype merging for identical parameter types only.
      while (previous && !sem_same_parameters(&sem, previous->declaration, fn))
        previous = previous->overload_next;
    } else if (group && group->overload_next) {
      return sem_fail(&sem, "incompatible function declaration in overload set: %s", fn->function.name);
    }
    if (previous) {
      struct Ast* old = previous->declaration;
      if (old->function.is_external || fn->function.is_external ||
          (old->function.body && fn->function.body))
        return sem_fail(&sem, "duplicate function: %s", fn->function.name);
      if (fn->function.body) {
        old->function.merged_declaration = TRUE;
        previous->declaration = fn;
      } else fn->function.merged_declaration = TRUE;
    } else {
      struct SemanticFunction* entry = &sem.functions[sem.function_count++];
      *entry = (struct SemanticFunction){fn->function.name, fn, NULL};
      if (group) {
        entry->overload_next = group->overload_next;
        group->overload_next = entry;
      }
      if (symbols.functions.capacity) {
        if (!sem_name_insert(storage, &symbols.functions, fn->function.name, &sem.functions[sem.function_count - 1]))
          return sem_fail(&sem, "out of memory indexing function names");
      } else if (sem.function_count == SEM_NAME_INDEX_THRESHOLD) {
        for (int i = 0; i < sem.function_count; i++)
          if (!sem_name_insert(storage, &symbols.functions, sem.functions[i].name, &sem.functions[i]))
            return sem_fail(&sem, "out of memory indexing function names");
      }
    }
  }
  if (require_main && !found_main) {
    sem.active_span = program ? program->span : (struct SourceSpan){1, 1, 1};
    return sem_fail(&sem, "missing main function");
  }

  // A first-stage overload set is local to its compilation unit. Give each
  // canonical definition a private native symbol before checking any calls.
  for (int i = 0; i < sem.function_count; i++) {
    struct SemanticFunction* f = &sem.functions[i];
    if (!f->overload_next || sem_find_function(&sem, f->name) != f) continue;
    unsigned ordinal = 0;
    for (struct SemanticFunction* member = f; member; member = member->overload_next) {
      struct Ast* fn = member->declaration;
      if (!fn->function.body || !sem_overload_eligible(fn)) {
        sem.active_span = fn->span;
        return sem_fail(&sem, "incompatible function declaration: %s (overloads require local definitions)", f->name);
      }
      size_t length = strlen(f->name) + 48;
      char* symbol = sem_alloc(&sem, length);
      if (!symbol) return sem_fail(&sem, "out of memory naming overload");
      snprintf(symbol, length, "$overload$%s$%u", f->name, ordinal++);
      fn->function_link_name = symbol;
    }
  }

  // Index canonical method declarations only after prototype merging. The
  // index borrows compilation ASTs, never stack-local SemanticFunction records.
  if (sem.function_count >= SEM_NAME_INDEX_THRESHOLD) {
    for (int i = 0; i < sem.function_count; i++) {
      struct Ast* method = sem.functions[i].declaration;
      if (!method->function.method_owner) continue;
      struct StructDef* owner = sem_find_struct(&sem, method->function.method_owner);
      if (!owner->method_index) {
        owner->method_index = compiler_arena_alloc(storage, sizeof(*owner->method_index), TRUE);
        if (!owner->method_index) return sem_fail(&sem, "out of memory indexing methods");
      }
      if (!sem_name_insert(storage, owner->method_index, method->function.method_name, method))
        return sem_fail(&sem, "out of memory indexing methods");
    }
  }

  // A writable pointer getter would allow bypassing setter policy through
  // nested writes and address taking. Require a value getter or no getter.
  if (sem.has_index_setter) for (int i = 0; i < sem.function_count; i++) {
    struct Ast* fn = sem.functions[i].declaration;
    if (!sem_custom_operator(fn) || strcmp(fn->function.method_name, "$operator_index_set")) continue;
    struct Ast* getter = sem_operator_member(&sem, fn->function.method_owner, "$operator_index");
    if (getter && getter->function.return_shape) {
      sem.active_span = fn->span;
      return sem_fail(&sem, "custom indexing setter cannot coexist with a pointer-returning index operator");
    }
  }

  // File-scope storage is visible in every function; initializers are constant.
  size_t global_capacity = 0;
  for (struct Ast* decl = program->function.program->globals; decl; decl = decl->storage_next) {
    if (global_capacity == INT_MAX) return sem_fail(&sem, "binding count exceeds addressable index range");
    global_capacity++;
  }
  if (global_capacity > SEM_NAME_INDEX_THRESHOLD) {
    if (global_capacity > SIZE_MAX / sizeof(*sem.root_locals))
      return sem_fail(&sem, "global binding storage exceeds addressable range");
    sem.root_locals = compiler_arena_alloc(storage, global_capacity * sizeof(*sem.root_locals), FALSE);
    if (!sem.root_locals) return sem_fail(&sem, "out of memory allocating global bindings");
  }
  sem.collecting_globals = TRUE;
  for (struct Ast* decl = program->function.program->globals; decl; decl = decl->storage_next) {
    const char* name = (decl->kind == AST_VAR_DECL || decl->kind == AST_CONST_DECL) ? decl->var_decl.name :
      decl->kind == AST_ARRAY_DECL ? decl->array_decl.name : decl->struct_var.name;
    sem.active_span = decl->span;
    if (strcmp(name, "print") == 0 || sem_find_function(&sem, name) ||
        sem_type_alias(&sem, name) || sem_find_struct_alias(&sem, name) || sem_callback_name(&sem, name) || sem_enum_name(&sem, name))
      return sem_fail(&sem, "duplicate file-scope name: %s", name);
    if (!sem_check_stmt(&sem, decl)) return FALSE;
    sem_local_at(&sem, sem.locals_count - 1)->file_scope = TRUE;
    sem.global_count = sem.locals_count;
    if (symbols.globals.capacity) {
      struct SemanticLocal* local = &sem.root_locals[sem.global_count - 1];
      if (!sem_name_insert(storage, &symbols.globals, local->name, local))
        return sem_fail(&sem, "out of memory indexing file-scope names");
    } else if (sem.global_count == SEM_NAME_INDEX_THRESHOLD) {
      for (int i = 0; i < sem.global_count; i++)
        if (!sem_name_insert(storage, &symbols.globals, sem.root_locals[i].name, &sem.root_locals[i]))
          return sem_fail(&sem, "out of memory indexing file-scope names");
    }
  }

  sem.collecting_globals = FALSE;
  if (condition) return sem_select_condition(&sem, condition, selected);

  // Resolve every signature against file-scope constants, then compare all
  // prototypes with the canonical declaration. Calls from earlier initializers
  // may already have resolved individual signatures on demand.
  for (struct Ast* fn = program; fn; fn = fn->function.next) {
    if (!fn->function.name) continue;
    if (!sem_resolve_signature(&sem, fn)) return FALSE;
    if (fn->function.naked) {
      sem.active_span = fn->span;
      if (target_native_arch() == NATIVE_ARCH_OTHER)
        return sem_fail(&sem, "@naked requires native x86-64 or ARM64");
      if (!(fn->function.return_type == TYPE_VOID && !fn->function.return_shape) &&
          !sem_naked_abi_type(fn->function.return_type, fn->function.return_shape))
        return sem_fail(&sem, "@naked requires 32- or 64-bit scalar or raw pointer ABI types");
      for (int i = 0; i < fn->function.parameter_count; i++) {
        struct Parameter* param = &fn->function.parameters[i];
        if (!sem_naked_abi_type(param->type, param->array_length)) {
          sem.active_span = param->span;
          return sem_fail(&sem, "@naked requires 32- or 64-bit scalar or raw pointer ABI types");
        }
      }
    }
    if (fn->function.cpu_features && !sem_cpu_boundary_safe(fn)) {
      sem.active_span = fn->span;
      return sem_fail(&sem, "@cpu functions require scalar or pointer call boundaries");
    }
    struct SemanticFunction* canonical = sem_find_function(&sem, fn->function.name);
    if (canonical && canonical->overload_next) {
      while (canonical && !sem_same_parameters(&sem, canonical->declaration, fn))
        canonical = canonical->overload_next;
      if (!canonical) return sem_fail(&sem, "incompatible function declaration: %s", fn->function.name);
    }
    if (canonical && canonical->declaration != fn &&
        !sem_resolve_signature(&sem, canonical->declaration)) return FALSE;
    if (canonical && canonical->declaration != fn &&
        !sem_declaration_matches(&sem, canonical->declaration, fn)) {
      sem.active_span = fn->span;
      return sem_fail(&sem, "incompatible function declaration: %s", fn->function.name);
    }
  }

  // Pass 2: check all function bodies before LLVM module creation.
  for (int f = 0; f < sem.function_count; f++) {
    struct Ast* fn = sem.functions[f].declaration;
    if (!fn->function.body) continue;
    // The parser has checked the assembly-only body; no Ultima locals,
    // expression evaluation or implicit return are permitted here.
    if (fn->function.naked) continue;
    sem.specialized_body = fn->function.cpu_features != NULL;
    sem.asm_width = target_asm_width(base_asm_width, fn->function.cpu_features);
    sem.method_owner = fn->function.method_owner ? sem_find_struct(&sem, fn->function.method_owner) : NULL;
    sem_restore_locals(&sem, sem.global_count);
    sem.scope_start = sem.global_count;
    sem.escape_scope = NULL;
    sem.ct_escape_target = NULL;
    sem.loop_depth = 0;
    sem.switch_depth = 0;
    sem.return_type = fn->function.return_type;
    sem.return_shape = fn->function.return_shape;
    sem.return_struct_name = NULL;
    if (sem.return_type == TYPE_STRUCT) {
      struct StructDef* def = sem_resolve_struct(&sem,
        fn->function.return_struct_name, fn->function.return_struct_tagged);
      if (!def) return FALSE;
      sem.return_struct_name = def->name;
    }
    sem.active_span = fn->span;

    // Parameters and declarations in the outermost body share one scope.
    for (int i = 0; i < fn->function.parameter_count; i++) {
      struct Parameter* param = &fn->function.parameters[i];
      sem.active_span = param->span;
      if (!sem_add_array(&sem, param->name, param->type, param->array_length))
        return FALSE;
      sem_local_at(&sem, sem.locals_count - 1)->borrowed = param->array_length != 0;
      if (param->type == TYPE_STRUCT) {
        struct StructDef* def = sem_resolve_struct(&sem,
          param->struct_name, param->struct_tagged);
        if (!def) return FALSE;
        sem_local_at(&sem, sem.locals_count - 1)->struct_name = def->name;
      }
    }

    struct Ast* body = fn->function.body;
    for (int i = 0; i < body->block.count; i++) {
      if (!sem_check_stmt(&sem, body->block.statements[i]))
        return FALSE;
    }

    if ((fn->function.return_type != TYPE_VOID || fn->function.return_shape) &&
        strcmp(fn->function.name, "main") != 0 && !sem_guarantees_return(body)) {
      sem.active_span = fn->span;
      return sem_fail(&sem, "missing return in function: %s", fn->function.name);
    }
  }

  return TRUE;
}


b8 semantic_analyze_unit_with_layout(struct Ast* program, b8 require_main,
                                    SemanticLayoutQuery query, void* context,
                                    struct CompilerArena* storage) {
  return semantic_analyze_unit_with_target(program, require_main, query, context, 128, storage);
}

b8 semantic_analyze_unit_with_target(struct Ast* program, b8 require_main,
                                    SemanticLayoutQuery query, void* context,
                                    unsigned asm_width, struct CompilerArena* storage) {
  struct SemanticScratch scratch = {0};
  b8 valid = semantic_analyze_unit_with_scratch(program, require_main, query, context, asm_width, &scratch, storage);
  semantic_scratch_dispose(&scratch);
  return valid;
}

b8 semantic_analyze_unit_with_scratch(struct Ast* program, b8 require_main,
                                    SemanticLayoutQuery query, void* context,
                                    unsigned asm_width, struct SemanticScratch* scratch,
                                    struct CompilerArena* storage) {
  return sem_analyze(program, require_main, query, context, NULL, NULL, storage, asm_width, scratch);
}

// Conditional selection must not lower the real program's still-unresolved AST.
// Copy the parsed prefix, including all mutable child arrays and function bodies.
internal void* prefix_copy(struct CompilerArena* allocations, const void* source, size_t size) {
  void* data = compiler_arena_alloc(allocations, size, source == NULL);
  if (!data) { fprintf(stderr, "out of memory copying conditional prefix\n"); exit(1); }
  if (source) memcpy(data, source, size);
  return data;
}

internal struct Ast* prefix_ast(struct CompilerArena* allocations, struct Ast* src);
internal struct Ast** prefix_values(struct CompilerArena* allocations, struct Ast** src, int count, int capacity) {
  if (!src) return NULL;
  struct Ast** dst = prefix_copy(allocations, NULL, sizeof(*dst) * (size_t)capacity);
  for (int i = 0; i < count; i++) dst[i] = prefix_ast(allocations, src[i]);
  return dst;
}

internal struct Ast* prefix_ast(struct CompilerArena* allocations, struct Ast* src) {
  if (!src) return NULL;
  struct Ast* dst = prefix_copy(allocations, src, sizeof(*dst));
#define CHILD(field) dst->field = prefix_ast(allocations, src->field)
#define VALUES(field, count, capacity) dst->field = prefix_values(allocations, src->field, src->count, capacity)
  switch (src->kind) {
    case AST_INDEX: CHILD(index.base); CHILD(index.offset); break;
    case AST_UNARY: CHILD(unary.operand); break;
    case AST_BINARY: CHILD(binary.left); CHILD(binary.right); break;
    case AST_COMPTIME: CHILD(comptime.operand); break;
    case AST_LAYOUT_SIZE: case AST_LAYOUT_ALIGNMENT:
    case AST_TYPE_INFO:
    case AST_SIZE: case AST_ALIGNMENT: case AST_OFFSET: case AST_CAST:
      CHILD(type_expr.operand); CHILD(type_expr.length_expr); break;
    case AST_FIELD: CHILD(field.base); break;
    case AST_FIELD_ASSIGN: CHILD(field_assign.base); CHILD(field_assign.value); break;
    case AST_INDEX_ASSIGN: CHILD(index_assign.base); CHILD(index_assign.offset); CHILD(index_assign.value); break;
    case AST_ASSIGN: CHILD(assign.value); break;
    case AST_VAR_DECL: case AST_CONST_DECL:
      CHILD(var_decl.value); CHILD(var_decl.length_expr); CHILD(alignment_expr); break;
    case AST_ARRAY_DECL:
      CHILD(array_decl.initializer); CHILD(array_decl.length_expr); CHILD(alignment_expr);
      VALUES(array_decl.values, array_decl.value_count, src->array_decl.value_count); break;
    case AST_STRUCT_VAR_DECL:
      CHILD(struct_var.value); CHILD(alignment_expr);
      VALUES(struct_var.values, struct_var.value_count, src->struct_var.value_count); break;
    case AST_STRUCT_LITERAL: case AST_ARRAY_LITERAL:
      VALUES(struct_literal.values, struct_literal.count, src->struct_literal.count);
      if (src->struct_literal.designators) {
        dst->struct_literal.designators = prefix_copy(allocations, src->struct_literal.designators,
          sizeof(struct AstDesignator) * (size_t)src->struct_literal.count);
        for (int i = 0; i < src->struct_literal.count; i++) {
          struct AstDesignator* d = dst->struct_literal.designators+i;
          const struct AstDesignator* s = src->struct_literal.designators+i;
          for (;;) {
            d->index = prefix_ast(allocations, s->index);
            if (!s->next) break;
            d->next = prefix_copy(allocations, s->next, sizeof(*d));
            d = d->next; s = s->next;
          }
        }
      }
      break;
    case AST_CALL:
      CHILD(call.receiver); CHILD(call.indirect);
      if (src->call.assembly) dst->call.assembly = prefix_copy(allocations, src->call.assembly, sizeof(struct AstAssembly));
      VALUES(call.args, call.arg_count, src->call.arg_count); break;
    case AST_RETURN: CHILD(return_value); break;
    case AST_IF: case AST_COMPTIME_IF:
      CHILD(if_stmt.condition); CHILD(if_stmt.then_branch); CHILD(if_stmt.else_branch); break;
    case AST_SWITCH: case AST_SWITCH_EXPR: CHILD(switch_stmt.selector); CHILD(switch_stmt.cases); break;
    case AST_SWITCH_CASE:
      if (src->switch_case.label_count) {
        dst->switch_case.labels = prefix_copy(allocations, src->switch_case.labels,
          sizeof(struct AstSwitchLabel) * (size_t)src->switch_case.label_count);
        for (int i = 0; i < src->switch_case.label_count; i++) {
          dst->switch_case.labels[i].expression = prefix_ast(allocations, src->switch_case.labels[i].expression);
          dst->switch_case.labels[i].upper = prefix_ast(allocations, src->switch_case.labels[i].upper);
        }
      }
      CHILD(switch_case.body); break;
    case AST_LOOP_LABEL: case AST_DEFER: CHILD(escape_stmt.body); break;
    case AST_WHILE: CHILD(while_stmt.condition); CHILD(while_stmt.body); break;
    case AST_FOR: CHILD(for_stmt.initializer); CHILD(for_stmt.condition); CHILD(for_stmt.increment); CHILD(for_stmt.body); CHILD(for_stmt.iteration_source); break;
    case AST_BLOCK: VALUES(block.statements, block.count, src->block.count); break;
    case AST_FUNCTION:
      CHILD(function.body); CHILD(function.return_length_expr);
      if (src->function.program) dst->function.program = prefix_copy(allocations, src->function.program, sizeof(struct AstProgram));
      if (src->function.parameter_count) {
        dst->function.parameters = prefix_copy(allocations, src->function.parameters,
          sizeof(struct Parameter) * (size_t)src->function.parameter_count);
        for (int i = 0; i < src->function.parameter_count; i++)
          dst->function.parameters[i].length_expr = prefix_ast(allocations, src->function.parameters[i].length_expr);
      }
      dst->function.next = NULL; break;
    default: break;
  }
#undef CHILD
#undef VALUES
  return dst;
}

b8 semantic_select_file_condition(struct Ast* prefix, struct Ast* condition,
                                  SemanticLayoutQuery query, void* context, b8* selected) {
  struct SemanticScratch scratch = {0};
  b8 valid = semantic_select_file_condition_with_scratch(prefix, condition, query, context, selected, &scratch);
  semantic_scratch_dispose(&scratch);
  return valid;
}

b8 semantic_select_file_condition_with_scratch(struct Ast* prefix, struct Ast* condition,
                                  SemanticLayoutQuery query, void* context, b8* selected,
                                  struct SemanticScratch* scratch) {
  struct CompilerArena* allocations = &scratch->prefix;
  struct CompilerArenaMark mark = compiler_arena_mark(allocations);
  struct Ast* root = prefix_ast(allocations, prefix);
  struct Ast** next = &root->function.next;
  for (struct Ast* fn = prefix->function.next; fn; fn = fn->function.next) {
    *next = prefix_ast(allocations, fn); next = &(*next)->function.next;
  }
  *next = NULL;
  next = &root->function.program->globals;
  for (struct Ast* decl = prefix->function.program->globals; decl; decl = decl->storage_next) {
    *next = prefix_ast(allocations, decl); next = &(*next)->storage_next;
  }
  *next = NULL;
  struct StructDef** def_next = &root->function.program->struct_defs;
  for (struct StructDef* def = prefix->function.program->struct_defs; def; def = def->next) {
    struct StructDef* copy = prefix_copy(allocations, def, sizeof(*copy));
    copy->method_index = NULL;
    copy->fields = prefix_copy(allocations, def->fields, sizeof(*def->fields) * (size_t)def->field_count);
    copy->constants = prefix_copy(allocations, def->constants, sizeof(*def->constants) * (size_t)def->constant_count);
    for (int i = 0; i < def->constant_count; i++) copy->constants[i].value = prefix_ast(allocations, def->constants[i].value);
    *def_next = copy; def_next = &copy->next;
  }
  *def_next = NULL;
  struct CallbackType** cb_next = &root->function.program->callbacks;
  for (struct CallbackType* cb = prefix->function.program->callbacks; cb; cb = cb->next) {
    struct CallbackType* copy = prefix_copy(allocations, cb, sizeof(*copy));
    copy->signature = prefix_ast(allocations, cb->signature);
    *cb_next = copy; cb_next = &copy->next;
  }
  *cb_next = NULL;
  b8 valid = sem_analyze(root, FALSE, query, context, prefix_ast(allocations, condition), selected, allocations, 128, scratch);
  compiler_arena_rewind(allocations, mark);
  return valid;
}
