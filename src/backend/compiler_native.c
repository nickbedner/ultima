#include "compiler_native_internal.h"
#include "target_options.h"
#include "compiler_profile.h"
#include "compiler_object_cache.h"

internal LLVMValueRef declare_native_function(struct Codegen* cg, struct Ast* fn,
                                               LLVMTypeRef fn_type, b8 opaque_naked) {
  LLVMValueRef llvm_fn = LLVMAddFunction(cg->mod,
    fn->function_link_name ? fn->function_link_name : fn->function.name, fn_type);
  if ((fn->function.is_internal || fn->function_link_name) && !opaque_naked) LLVMSetLinkage(llvm_fn, LLVMInternalLinkage);
  if (fn->function.naked && !opaque_naked) {
    LLVMAddAttributeAtIndex(llvm_fn, LLVMAttributeFunctionIndex,
      LLVMCreateEnumAttribute(cg->context, LLVMGetEnumAttributeKindForName("naked", 5), 0));
    LLVMAddAttributeAtIndex(llvm_fn, LLVMAttributeFunctionIndex,
      LLVMCreateEnumAttribute(cg->context, LLVMGetEnumAttributeKindForName("noinline", 8), 0));
  }
  if (fn->function.inline_policy == 1) fn_attr_set(cg->context, llvm_fn, "alwaysinline", TRUE);
  if (fn->function.inline_policy == 2 || fn->function.optimize_policy)
    fn_attr_set(cg->context, llvm_fn, "noinline", TRUE);
  // Explicit-level bodies are initially shielded from the general pipeline.
  if (fn->function.optimize_policy) fn_attr_set(cg->context, llvm_fn, "optnone", TRUE);
  // Ultima names do not imply C library semantics.
  if (cg->optimizing) LLVMAddAttributeAtIndex(llvm_fn, LLVMAttributeFunctionIndex,
    LLVMCreateStringAttribute(cg->context, "no-builtins", 11, "", 0));
  if (fn->function.cpu_features || cg->lto) {
    char* base = LLVMGetTargetMachineFeatureString(cg->target_machine);
    char* cpu = LLVMGetTargetMachineCPU(cg->target_machine);
    const char* extra = fn->function.cpu_features ? fn->function.cpu_features : "";
    size_t length = strlen(base) + strlen(extra) + 2;
    struct CompilerArenaMark mark = compiler_arena_mark(cg->scratch);
    char* features = compiler_storage_alloc(cg->scratch, length, 1, FALSE);
    snprintf(features, length, "%s%s%s", base, *base && *extra ? "," : "", extra);
    // Bitcode can be optimized on a different target machine by LLD. Pin
    // even unspecialized functions to the selected baseline CPU and features.
    const char* selected_cpu = *cpu ? cpu : (cg->lto ?
      (target_native_arch() == NATIVE_ARCH_X64 ? "x86-64" : "generic") : "");
    if (*selected_cpu) LLVMAddAttributeAtIndex(llvm_fn, LLVMAttributeFunctionIndex,
      LLVMCreateStringAttribute(cg->context, "target-cpu", 10, selected_cpu, (unsigned)strlen(selected_cpu)));
    LLVMAddAttributeAtIndex(llvm_fn, LLVMAttributeFunctionIndex,
      LLVMCreateStringAttribute(cg->context, "target-features", 15, features, (unsigned)strlen(features)));
    // Preserve explicit dispatch boundaries even if IR optimization is added later.
    if (fn->function.cpu_features) LLVMAddAttributeAtIndex(llvm_fn, LLVMAttributeFunctionIndex,
      LLVMCreateEnumAttribute(cg->context, LLVMGetEnumAttributeKindForName("noinline", 8), 0));
    compiler_arena_rewind(cg->scratch, mark);
    LLVMDisposeMessage(cpu);
    LLVMDisposeMessage(base);
  }
  return llvm_fn;
}

// First register every function so later declarations and recursion work.
internal void declare_functions(struct Codegen* cg, struct Ast* program, b8 optimize) {
  size_t count = 0;
  for (struct Ast* fn = program; fn; fn = fn->function.next) {
    if (fn->function.merged_declaration) continue;
    if (count == INT_MAX) { fprintf(stderr, "function record count exceeds addressable index range\n"); exit(1); }
    count++;
  }
  if (!count) return;
  cg->functions = compiler_storage_alloc(cg->scratch, count, sizeof(*cg->functions), TRUE);
  cg->function_slots_capacity = backend_index_capacity(count);
  if (cg->function_slots_capacity)
    cg->function_slots = compiler_storage_alloc(cg->scratch, cg->function_slots_capacity, sizeof(*cg->function_slots), TRUE);
  for (struct Ast* fn = program; fn; fn = fn->function.next) {
    if (fn->function.merged_declaration) continue;
    if (fn->kind != AST_FUNCTION ||
        (fn->function.body && fn->function.body->kind != AST_BLOCK)) {
      fprintf(stderr, "expected function declaration\n");
      exit(1);
    }
    const char* symbol = fn->function_link_name ? fn->function_link_name : fn->function.name;
    if (strcmp(fn->function.name, "print") == 0 ||
        functions_find(cg, symbol)) {
      fprintf(stderr, "duplicate function: %s\n", fn->function.name);
      exit(1);
    }

    if (strcmp(fn->function.name, "main") == 0) {
      if (fn->function.return_type != TYPE_I64 || fn->function.return_shape || fn->function.parameter_count != 0) {
        fprintf(stderr, "main must be i64 main()\n");
        exit(1);
      }
    }

    LLVMTypeRef fn_type = codegen_signature(cg, fn);
    LLVMValueRef llvm_fn = declare_native_function(cg, fn, fn_type, optimize && fn->function.naked);

    struct Function* registered = &cg->functions[cg->function_count++];
    registered->name = symbol;
    registered->ast = fn;
    registered->return_type = fn->function.return_type;
    registered->llvm_type = fn_type;
    registered->llvm_fn = llvm_fn;
    backend_index_append(cg->function_slots, cg->function_slots_capacity, cg->functions, sizeof(cg->functions[0]),
      offsetof(struct Function, name), cg->function_count);
  }

}

internal void codegen_function(struct Codegen* cg, struct Function* fn) {
  struct Ast* ast = fn->ast;
  locals_restore(cg, cg->global_count);
  cg->scope_start = cg->global_count;
  cg->loop_continue = NULL;
  cg->loop_break = NULL;
  cg->escape_scope = NULL;
  cg->defers = cg->break_cleanup_stop = cg->continue_cleanup_stop = NULL;
  cg->cleanup_visible_plus_one = 0;
  cg->current_return_type = fn->return_type;
  cg->current_return_shape = ast->function.return_shape;
  cg->current_return_struct_name = NULL;
  if (fn->return_type == TYPE_STRUCT) {
    struct CodegenStruct* def = structs_resolve(cg,
      ast->function.return_struct_name, ast->function.return_struct_tagged);
    cg->current_return_struct_name = def->name;
  }

  LLVMBasicBlockRef entry = LLVMAppendBasicBlockInContext(cg->context, fn->llvm_fn, "entry");
  LLVMPositionBuilderAtEnd(cg->builder, entry);

  if (ast->function.naked) {
    if (cg->debug.builder) LLVMSetCurrentDebugLocation2(cg->builder, NULL);
    // Do not materialize formal parameters, returns, or any stack slots.
    // The programmer owns the complete native ABI and control flow.
    struct Ast* call = ast->function.body->block.statements[0];
    char* text = call->call.args[0]->string_value;
    char constraints[] = "";
    LLVMTypeRef signature = LLVMFunctionType(LLVMVoidTypeInContext(cg->context), NULL, 0, false);
    LLVMValueRef block = LLVMGetInlineAsm(signature, text, strlen(text), constraints,
      0, true, false, target_native_arch() == NATIVE_ARCH_ARM64 ? LLVMInlineAsmDialectATT : LLVMInlineAsmDialectIntel, false);
    LLVMBuildCall2(cg->builder, signature, block, NULL, 0, "");
    LLVMBuildUnreachable(cg->builder);
    return;
  }

  if (cg->debug.builder) {
    // Describe supported signatures, including aggregate and pointer returns.
    // Borrowed parameters have pointer storage even when a bound is specified.
    unsigned count = (unsigned)ast->function.parameter_count + 1;
    LLVMMetadataRef local_buffer[33];
    struct CompilerArenaMark mark = compiler_arena_mark(cg->scratch);
    LLVMMetadataRef* types = count <= 33 ? local_buffer : compiler_arena_alloc(cg->scratch,
      (size_t)count * sizeof(*types), FALSE);
    types[0] = codegen_debug_type(cg, fn->return_type, ast->function.return_struct_name,
      ast->function.return_struct_tagged, ast->function.return_shape, FALSE);
    b8 complete = types[0] || (fn->return_type == TYPE_VOID && !ast->function.return_shape);
    for (unsigned i = 1; i < count && complete; i++) {
      struct Parameter* param = &ast->function.parameters[i - 1];
      types[i] = codegen_debug_type(cg, param->type, param->struct_name,
        param->struct_tagged, param->array_length, TRUE);
      if (!types[i]) complete = FALSE;
    }
    compiler_debug_function(&cg->debug, cg->builder, fn->llvm_fn, ast->function.name,
      ast->span, ast->function.is_internal, complete ? types : NULL, complete ? count : 0);
    compiler_arena_rewind(cg->scratch, mark);
  }

  // Store the incoming LLVM parameters in ordinary Ultima local variables.
  for (int i = 0; i < ast->function.parameter_count; i++) {
    struct Parameter* param = &ast->function.parameters[i];
    LLVMValueRef value = LLVMGetParam(fn->llvm_fn, (unsigned)i);
    LLVMTypeRef param_type = param->array_length ? LLVMPointerTypeInContext(cg->context, 0)
      : codegen_declared_type(cg, param->type, param->struct_name, param->struct_tagged);
    LLVMValueRef slot = codegen_alloca(cg, param_type, param->name);
    LLVMBuildStore(cg->builder, value, slot);
    if (cg->debug.builder)
      compiler_debug_typed_variable(&cg->debug, cg->builder, slot, param->name,
        codegen_debug_type(cg, param->type, param->struct_name, param->struct_tagged,
          param->array_length, TRUE), param->span, (unsigned)i + 1);
    locals_put(cg, param->name, slot, param->type);
    locals_at(cg, cg->locals_count - 1)->array_length = param->array_length;
    locals_at(cg, cg->locals_count - 1)->borrowed = param->array_length != 0;
    if (param->type == TYPE_STRUCT) {
      struct CodegenStruct* def = structs_resolve(cg,
        param->struct_name, param->struct_tagged);
      locals_at(cg, cg->locals_count - 1)->struct_name = def->name;
    }
  }

  // Parameters and top-level locals share a scope, so same-name declarations fail.
  struct Ast* block = ast->function.body;
  for (int i = 0; i < block->block.count; i++) {
    if (LLVMGetBasicBlockTerminator(LLVMGetInsertBlock(cg->builder)))
      break;
    codegen_stmt(cg, block->block.statements[i]);
  }

  if (!LLVMGetBasicBlockTerminator(LLVMGetInsertBlock(cg->builder))) {
    codegen_emit_defers(cg, NULL);
    // Void functions may fall off the end; main keeps its implicit return 0.
    if (fn->return_type == TYPE_VOID && !ast->function.return_shape) {
      LLVMBuildRetVoid(cg->builder);
      return;
    }
    if (strcmp(ast->function.name, "main") != 0) {
      fprintf(stderr, "missing return in function: %s\n", ast->function.name);
      exit(1);
    }
    LLVMBuildRet(cg->builder, LLVMConstInt(cg->i64, 0, false));
  }
}

internal void codegen_module_from_ast(struct Codegen* layout, struct Ast* program, const char* pipeline,
    const char* debug_path, const char* debug_directory, b8 external_opt) {
  double ir_started = profile_begin();
  struct Codegen cg = *layout;
  b8 requested_inline = FALSE, requested_local = FALSE;
  for (struct Ast* fn = program; fn; fn = fn->function.next) {
    if (fn->function.inline_policy == 1) requested_inline = TRUE;
    if (fn->function.optimize_policy > 1) requested_local = TRUE;
  }
  cg.optimizing = external_opt || pipeline != NULL || requested_inline || requested_local;
  LLVMContextRef context = cg.context;
  LLVMModuleRef mod = cg.mod;
  cg.builder = LLVMCreateBuilderInContext(context);
  if (debug_path) {
#ifdef _WIN32
    b8 codeview = TRUE;
#else
    b8 codeview = FALSE;
#endif
    compiler_debug_begin(&cg.debug, mod, context, debug_path, debug_directory, cg.optimizing, codeview);
    codegen_debug_composites(&cg, program->function.program);
  }

  LLVMTypeRef cpu_supports_args[] = {cg.i32};
  cg.cpu_supports_type = LLVMFunctionType(cg.i32, cpu_supports_args, 1, false);
  cg.cpu_supports_fn = LLVMAddFunction(mod, "rt_cpu_supports", cg.cpu_supports_type);

  LLVMTypeRef print_i32_args[] = {cg.i32};
  cg.print_i32_type = LLVMFunctionType(
    LLVMVoidTypeInContext(context), print_i32_args, 1, false);
  cg.print_i32_fn = LLVMAddFunction(mod, "rt_print_i32", cg.print_i32_type);

  LLVMTypeRef print_i64_args[] = {cg.i64};
  cg.print_i64_type = LLVMFunctionType(
    LLVMVoidTypeInContext(context), print_i64_args, 1, false);
  cg.print_i64_fn = LLVMAddFunction(mod, "rt_print_i64", cg.print_i64_type);

  LLVMTypeRef print_u64_args[] = {cg.i64};
  cg.print_u64_type = LLVMFunctionType(
    LLVMVoidTypeInContext(context), print_u64_args, 1, false);
  cg.print_u64_fn = LLVMAddFunction(mod, "rt_print_u64", cg.print_u64_type);

  LLVMTypeRef print_char_args[] = {cg.i32};
  cg.print_char_type = LLVMFunctionType(
    LLVMVoidTypeInContext(context), print_char_args, 1, false);
  cg.print_char_fn = LLVMAddFunction(mod, "rt_print_char", cg.print_char_type);

  LLVMTypeRef print_str_args[] = {LLVMPointerTypeInContext(context, 0)};
  cg.print_str_type = LLVMFunctionType(
    LLVMVoidTypeInContext(context), print_str_args, 1, false);
  cg.print_str_fn = LLVMAddFunction(mod, "rt_print_str", cg.print_str_type);

  LLVMTypeRef print_bool_args[] = {cg.i32};
  cg.print_bool_type = LLVMFunctionType(
    LLVMVoidTypeInContext(context), print_bool_args, 1, false);
  cg.print_bool_fn = LLVMAddFunction(mod, "rt_print_bool", cg.print_bool_type);

  LLVMTypeRef print_r32_args[] = {LLVMFloatTypeInContext(context)};
  cg.print_r32_type = LLVMFunctionType(
    LLVMVoidTypeInContext(context), print_r32_args, 1, false);
  cg.print_r32_fn = LLVMAddFunction(mod, "rt_print_r32", cg.print_r32_type);

  LLVMTypeRef print_r64_args[] = {LLVMDoubleTypeInContext(context)};
  cg.print_r64_type = LLVMFunctionType(
    LLVMVoidTypeInContext(context), print_r64_args, 1, false);
  cg.print_r64_fn = LLVMAddFunction(mod, "rt_print_r64", cg.print_r64_type);

  LLVMTypeRef arithmetic_error_args[] = {cg.i32};
  cg.arithmetic_error_type = LLVMFunctionType(
    LLVMVoidTypeInContext(context), arithmetic_error_args, 1, false);
  cg.arithmetic_error_fn = LLVMAddFunction(mod, "rt_arithmetic_error",
                                            cg.arithmetic_error_type);

  LLVMTypeRef bounds_args[2] = {cg.i64, cg.i64};
  cg.bounds_error_type = LLVMFunctionType(
    LLVMVoidTypeInContext(context), bounds_args, 2, false);
  cg.bounds_error_fn = LLVMAddFunction(mod, "rt_bounds_error", cg.bounds_error_type);

  declare_functions(&cg, program, cg.optimizing);
  for (struct Ast* decl = program->function.program->globals; decl; decl = decl->storage_next)
    if (decl->kind == AST_CONST_DECL) codegen_const_decl(&cg, decl);
    else codegen_persistent(&cg, decl);
  cg.global_count = cg.locals_count;

  for (int i = 0; i < cg.function_count; i++)
    if (cg.functions[i].ast->function.body && !(cg.optimizing && cg.functions[i].ast->function.naked))
      codegen_function(&cg, &cg.functions[i]);

  // Finalize debug metadata before verifier/optimizer passes. Naked bodies
  // emitted after IPO intentionally carry no source debug metadata.
  compiler_debug_finish(&cg.debug, cg.builder);
  profile_end(PROF_IR, ir_started);
  if (cg.optimizing) {
    double opt_started = profile_begin();
    // Naked bodies contain an IR unreachable after handwritten assembly. Optimizing
    // them as ordinary IR would allow LLVM to infer noreturn and erase callers.
    // Keep their declarations opaque, including internal ones, until IPO is done.
    if (pipeline) optimize_llvm(mod, cg.target_machine, pipeline);
    else if (requested_inline && !external_opt) optimize_llvm(mod, cg.target_machine, "always-inline");
    if (requested_local) {
      for (unsigned policy = 2; policy <= 4; policy++) optimize_local_level(&cg, policy);
      // Positive overrides are now optimized; remove their temporary shields
      // before machine-code generation. Keep their explicit noinline boundary.
      for (int i = 0; i < cg.function_count; i++) {
        struct Function* f = &cg.functions[i];
        if (f->ast->function.optimize_policy <= 1) continue;
        LLVMValueRef value = LLVMGetNamedFunction(mod, f->name);
        if (value) fn_attr_set(context, value, "optnone", FALSE);
      }
    }
    profile_end(PROF_OPT, opt_started);
    ir_started = profile_begin();
    for (int i = 0; i < cg.function_count; i++) {
      struct Function* fn = &cg.functions[i];
      if (!fn->ast->function.naked || !fn->ast->function.body) continue;
      fn->llvm_fn = LLVMGetNamedFunction(mod, fn->name);
      if (!fn->llvm_fn) {
        fn->llvm_fn = declare_native_function(&cg, fn->ast, fn->llvm_type, FALSE);
      } else {
        if (fn->ast->function.is_internal) LLVMSetLinkage(fn->llvm_fn, LLVMInternalLinkage);
        LLVMAddAttributeAtIndex(fn->llvm_fn, LLVMAttributeFunctionIndex,
          LLVMCreateEnumAttribute(context, LLVMGetEnumAttributeKindForName("naked", 5), 0));
        LLVMAddAttributeAtIndex(fn->llvm_fn, LLVMAttributeFunctionIndex,
          LLVMCreateEnumAttribute(context, LLVMGetEnumAttributeKindForName("noinline", 8), 0));
      }
      codegen_function(&cg, fn);
    }
    profile_end(PROF_IR, ir_started);
  }

  LLVMDisposeBuilder(cg.builder);
}

unsigned target_options_asm_width(const struct TargetOptions* options) {
  unsigned width = 128;
  if (options->cpu) {
    if (!strcmp(options->cpu, "x86-64-v3")) width = 256;
    else if (!strcmp(options->cpu, "x86-64-v4")) width = 512 | TARGET_ASM_BW;
    else if (!strcmp(options->cpu, "native")) {
      char* features = LLVMGetHostCPUFeatures();
      width = target_asm_width(width, features);
      if (features) LLVMDisposeMessage(features);
    }
  }
  return target_asm_width(width, options->features);
}

b8 target_options_supported(const struct TargetOptions* options) {
  if (!options->cpu && !options->features) return TRUE;
  char* triple = LLVMGetDefaultTargetTriple();
  b8 x64 = strncmp(triple, "x86_64-", 7) == 0 || strncmp(triple, "x86_64h-", 8) == 0;
  b8 arm64 = strncmp(triple, "aarch64-", 8) == 0 || strncmp(triple, "arm64-", 6) == 0 ||
             strncmp(triple, "arm64e-", 7) == 0;
  LLVMDisposeMessage(triple);
  const char* cpu = options->cpu;
  if (cpu && strcmp(cpu, "generic") != 0 && strcmp(cpu, "native") != 0) {
    if (!x64 || (strcmp(cpu, "x86-64") != 0 && strcmp(cpu, "x86-64-v2") != 0 &&
                 strcmp(cpu, "x86-64-v3") != 0 && strcmp(cpu, "x86-64-v4") != 0)) {
      fprintf(stderr, "Unsupported --cpu profile for native target: %s\n", cpu);
      return FALSE;
    }
  }
  if (!options->features) return TRUE;
  const char* bad = target_unsupported_feature(options->features, x64, arm64);
  if (bad) {
    fprintf(stderr, "Unsupported --features flag for native target: %.*s\n", (int)strcspn(bad, ","), bad);
    return FALSE;
  }
  return TRUE;
}

static inline LLVMTargetMachineRef create_target_machine(LLVMModuleRef mod,
                                                         const struct TargetOptions* options, struct CompilerArena* scratch) {
  struct CompilerArenaMark mark = compiler_arena_mark(scratch);
  char* error = NULL;
  char* triple = LLVMGetDefaultTargetTriple();

  LLVMTargetRef target;
  if (LLVMGetTargetFromTriple(triple, &target, &error)) {
    fprintf(stderr, "Target error: %s\n", error);
    LLVMDisposeMessage(error);
    exit(1);
  }

  // Position-independent objects are needed for global string data when
  // linking with the default PIE toolchain on Unix-like systems.
#ifdef _WIN32
  LLVMRelocMode reloc = LLVMRelocDefault;
#else
  LLVMRelocMode reloc = LLVMRelocPIC;
#endif
  const char* cpu = options->cpu ? options->cpu : "";
  const char* features = options->features ? options->features : "";
  char* host_cpu = NULL;
  char* host_features = NULL;
  char* combined_features = NULL;
  if (strcmp(cpu, "generic") == 0) cpu = "";
  if (strcmp(cpu, "native") == 0) {
    host_cpu = LLVMGetHostCPUName();
    host_features = LLVMGetHostCPUFeatures();
    if (!host_cpu || !*host_cpu || !host_features) {
      fprintf(stderr, "Unable to detect native CPU or features\n");
      exit(1);
    }
    cpu = host_cpu;
    if (*host_features && *features) {
      size_t length = strlen(host_features) + strlen(features) + 2;
      combined_features = compiler_storage_alloc(scratch, length, 1, FALSE);
      snprintf(combined_features, length, "%s,%s", host_features, features);
      features = combined_features;
    } else if (*host_features) {
      features = host_features;
    }
  }
  LLVMTargetMachineRef tm = LLVMCreateTargetMachine(target, triple, cpu, features,
                                                   optimization_codegen(options->optimization), reloc, LLVMCodeModelDefault);
  compiler_arena_rewind(scratch, mark);
  if (host_cpu) LLVMDisposeMessage(host_cpu);
  if (host_features) LLVMDisposeMessage(host_features);
  if (!tm) {
    fprintf(stderr, "Unable to create LLVM target machine\n");
    exit(1);
  }
  LLVMSetTarget(mod, triple);

  LLVMDisposeMessage(triple);
  return tm;
}

void native_prepare(struct NativeCompilation* native, struct StructDef* structs) {
  if (native->layout) return;
  double started = profile_begin();
  static b8 initialized;
  if (!initialized) {
    LLVMInitializeNativeTarget();
    LLVMInitializeNativeAsmPrinter();
    LLVMInitializeNativeAsmParser();
    initialized = TRUE;
  }
  native->storage_mark = compiler_arena_mark(native->scratch);
  struct Codegen* cg = compiler_storage_alloc(native->scratch, 1, sizeof(*cg), TRUE);
  native->layout = cg;
  cg->scratch = native->scratch;
  cg->context = LLVMContextCreate();
  cg->mod = LLVMModuleCreateWithNameInContext("ultima_module", cg->context);
  cg->target_machine = create_target_machine(cg->mod, &native->options, cg->scratch);
  cg->target_data = LLVMCreateTargetDataLayout(cg->target_machine);
  LLVMSetModuleDataLayout(cg->mod, cg->target_data);
  cg->i1 = LLVMInt1TypeInContext(cg->context);
  cg->i32 = LLVMInt32TypeInContext(cg->context);
  cg->i64 = LLVMInt64TypeInContext(cg->context);
  declare_structs(cg, structs);
  profile_end(PROF_TARGET, started);
}

u64 native_query(void* context, struct StructDef* structs, struct Ast* query) {
  struct NativeCompilation* native = context;
  native_prepare(native, structs);
  return native_layout_amount(native->layout, query);
}

void native_dispose(struct NativeCompilation* native) {
  struct Codegen* cg = native->layout;
  if (!cg) return;
  LLVMDisposeTargetData(cg->target_data);
  LLVMDisposeTargetMachine(cg->target_machine);
  LLVMDisposeModule(cg->mod);
  LLVMContextDispose(cg->context);
  compiler_arena_rewind(native->scratch, native->storage_mark);
  native->layout = NULL;
}

b8 native_select_condition(void* context, struct Ast* prefix, struct Ast* condition, b8* selected) {
  // A prefix may not yet contain the final unit's structures; never cache its LLVM types in the final module.
  struct NativeCompilation native = {0};
  struct NativeConditionContext* selection = context;
  native.options = selection->options;
  native.scratch = selection->backend_scratch;
  b8 valid = semantic_select_file_condition_with_scratch(prefix, condition, native_query, &native, selected, &selection->scratch);
  native_dispose(&native);
  return valid;
}

b8 native_cache_prepare(struct ObjectCache* cache, const struct TargetOptions* options,
                        const char* cwd, const char* clang_path) {
  // Capture actual native CPU capabilities when explicitly requested, not
  // merely the string "native", which is different on different hosts.
  char* triple=LLVMGetDefaultTargetTriple();
  b8 host=options->cpu && !strcmp(options->cpu,"native");
  char* cpu=host?LLVMGetHostCPUName():NULL;
  char* features=host?LLVMGetHostCPUFeatures():NULL;
  // prepare allocates the persistent entry name, so do not rewind on success.
  b8 ok=(!host||(cpu&&*cpu&&features)) && object_cache_prepare(cache,cwd,triple,
    options->cpu,options->features,cpu,features,
    (unsigned)options->optimization | (options->thin_lto ? 0x200u : options->lto ? 0x100u : 0u) | (options->debug ? 0x400u : 0u),
    (options->thin_lto || options->pgo) ? clang_path : NULL,
    (const void*)native_cache_prepare,(const void*)LLVMGetDefaultTargetTriple);
  if(triple) LLVMDisposeMessage(triple);
  if(cpu) LLVMDisposeMessage(cpu);
  if(features) LLVMDisposeMessage(features);
  return ok;
}

void native_set_identity(struct NativeCompilation* native, const char* identity, size_t length) {
  LLVMSetModuleIdentifier(native->layout->mod, identity, length);
  LLVMSetSourceFileName(native->layout->mod, identity, length);
}

void native_generate(struct NativeCompilation* native, struct Ast* program,
                     const char* debug_path, const char* debug_directory) {
  struct TargetOptions target_options = native->options;
  // External PGO code generation also needs explicit target attributes.
  native->layout->lto = target_options.lto || target_options.pgo;
  const char* pipeline = target_options.pgo ? NULL : target_options.thin_lto ?
    (target_options.optimization == OPT_O3 ? "thinlto-pre-link<O3>" : "thinlto-pre-link<O2>") : target_options.lto ?
    (target_options.optimization == OPT_O3 ? "lto-pre-link<O3>" : "lto-pre-link<O2>") :
    optimization_pipeline(target_options.optimization);
  codegen_module_from_ast(native->layout, program, pipeline, debug_path,
                         debug_directory, target_options.pgo);
}
