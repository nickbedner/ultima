#include "compiler_native_internal.h"
#include <llvm-c/Analysis.h>
#include <llvm-c/Error.h>
#include <llvm-c/Transforms/PassBuilder.h>

static inline void verify_llvm(LLVMModuleRef mod) {
  char* error = NULL;
  if (LLVMVerifyModule(mod, LLVMAbortProcessAction, &error)) {
    fprintf(stderr, "LLVM verify error: %s\n", error);
    LLVMDisposeMessage(error);
    exit(1);
  }
  if (error) LLVMDisposeMessage(error);
}

internal unsigned fn_attr_kind(const char* name) {
  return LLVMGetEnumAttributeKindForName(name, strlen(name));
}

void fn_attr_set(LLVMContextRef ctx, LLVMValueRef fn, const char* name, b8 enable) {
  unsigned kind = fn_attr_kind(name);
  if (enable) LLVMAddAttributeAtIndex(fn, LLVMAttributeFunctionIndex,
    LLVMCreateEnumAttribute(ctx, kind, 0));
  else LLVMRemoveEnumAttributeAtIndex(fn, LLVMAttributeFunctionIndex, kind);
}

internal b8 fn_attr_has(LLVMValueRef fn, const char* name) {
  return LLVMGetEnumAttributeAtIndex(fn, LLVMAttributeFunctionIndex, fn_attr_kind(name)) != NULL;
}

// LLVM's default pipelines include target-aware analyses, but no fast-math flags
// are enabled. Run only for explicitly selected optimized levels.
void optimize_llvm(LLVMModuleRef mod, LLVMTargetMachineRef machine, const char* pipeline) {
  verify_llvm(mod);
  LLVMPassBuilderOptionsRef options = LLVMCreatePassBuilderOptions();
  LLVMErrorRef error = LLVMRunPasses(mod, pipeline, machine, options);
  LLVMDisposePassBuilderOptions(options);
  if (error) {
    char* message = LLVMGetErrorMessage(error);
    fprintf(stderr, "LLVM optimization failed: %s\n", message);
    LLVMDisposeErrorMessage(message);
    exit(1);
  }
  verify_llvm(mod);
}

// LLVM 19's C API exposes module pipelines, not a per-function pass runner.
// Function-only pipelines skip optnone bodies. Temporarily shield all other
// definitions, retaining their original inlining/optimization attributes.
// No module or CGSCC passes run in these local pipelines.
void optimize_local_level(struct Codegen* cg, unsigned policy) {
  const char* pipelines[] = {
    NULL, NULL,
    "function(sroa,early-cse,instcombine,simplifycfg)",
    "function(sroa,early-cse,instcombine,simplifycfg,gvn,dse,adce,instcombine,simplifycfg)",
    "function(sroa,early-cse,instcombine,simplifycfg,gvn,dse,adce,loop-simplify,lcssa,loop-vectorize,slp-vectorizer,loop-unroll,instcombine,simplifycfg)"
  };
  if (!cg->function_count) return;
  struct CompilerArenaMark mark = compiler_arena_mark(cg->scratch);
  LLVMValueRef* selected = compiler_storage_alloc(cg->scratch, (size_t)cg->function_count, sizeof(*selected), FALSE);
  unsigned selected_count = 0;
  for (int i = 0; i < cg->function_count; i++) {
    struct Function* f = &cg->functions[i];
    if (f->ast->function.optimize_policy != policy) continue;
    LLVMValueRef value = LLVMGetNamedFunction(cg->mod, f->name);
    if (value && LLVMCountBasicBlocks(value)) selected[selected_count++] = value;
  }
  if (!selected_count) { compiler_arena_rewind(cg->scratch, mark); return; }
  struct Guard { LLVMValueRef fn; b8 optnone, noinline, alwaysinline, selected; };
  unsigned count = 0;
  for (LLVMValueRef f = LLVMGetFirstFunction(cg->mod); f; f = LLVMGetNextFunction(f))
    if (LLVMCountBasicBlocks(f)) count++;
  struct Guard* guards = compiler_storage_alloc(cg->scratch, count, sizeof(*guards), TRUE);
  unsigned index = 0;
  for (LLVMValueRef f = LLVMGetFirstFunction(cg->mod); f; f = LLVMGetNextFunction(f)) {
    if (!LLVMCountBasicBlocks(f)) continue;
    struct Guard* g = &guards[index++];
    g->fn = f;
    g->optnone = fn_attr_has(f, "optnone");
    g->noinline = fn_attr_has(f, "noinline");
    g->alwaysinline = fn_attr_has(f, "alwaysinline");
    for (unsigned j = 0; j < selected_count; j++) if (selected[j] == f) g->selected = TRUE;
    if (g->selected) fn_attr_set(cg->context, f, "optnone", FALSE);
    else {
      if (g->alwaysinline) fn_attr_set(cg->context, f, "alwaysinline", FALSE);
      if (!g->noinline) fn_attr_set(cg->context, f, "noinline", TRUE);
      if (!g->optnone) fn_attr_set(cg->context, f, "optnone", TRUE);
    }
  }
  optimize_llvm(cg->mod, cg->target_machine, pipelines[policy]);
  for (unsigned i = 0; i < count; i++) {
    struct Guard* g = &guards[i];
    fn_attr_set(cg->context, g->fn, "optnone", g->optnone);
    fn_attr_set(cg->context, g->fn, "noinline", g->noinline);
    fn_attr_set(cg->context, g->fn, "alwaysinline", g->alwaysinline);
  }
  compiler_arena_rewind(cg->scratch, mark);
}

const char* optimization_pipeline(enum OptimizationLevel level) {
  switch (level) {
    case OPT_DEV: return "always-inline,function(sroa,early-cse,instcombine,simplifycfg)";
    case OPT_O1: return "default<O1>";
    case OPT_O2: return "default<O2>";
    case OPT_O3: return "default<O3>";
    case OPT_OS: return "default<Os>";
    case OPT_OZ: return "default<Oz>";
    default: return NULL;
  }
}

LLVMCodeGenOptLevel optimization_codegen(enum OptimizationLevel level) {
  switch (level) {
    case OPT_O0: return LLVMCodeGenLevelNone;
    case OPT_DEV: case OPT_O1: return LLVMCodeGenLevelLess;
    case OPT_O3: return LLVMCodeGenLevelAggressive;
    default: return LLVMCodeGenLevelDefault;
  }
}

void native_verify(struct NativeCompilation* native) {
  verify_llvm(native->layout->mod);
}
