#pragma once
#include "semantic.h"

// Native target selection and compilation. No LLVM types cross this boundary.
enum OptimizationLevel { OPT_LEGACY, OPT_O0, OPT_O1, OPT_O2, OPT_O3, OPT_OS, OPT_OZ, OPT_DEV };

struct TargetOptions {
  enum OptimizationLevel optimization;
  b8 lto, thin_lto, debug, pgo;
  const char* profile;
  const char* cpu;
  const char* features;
};

struct ObjectCache;
struct Codegen;

// Caller owns the scratch arena; LLVM state and layout storage are created
// lazily on the first ABI query or explicit prepare. Dispose before rewinding
// or releasing scratch, and before releasing the AST's parser/semantic storage.
struct NativeCompilation {
  struct TargetOptions options;
  struct CompilerArena* scratch;
  struct Codegen* layout;
  struct CompilerArenaMark storage_mark;
};

// Conditional prefixes have a separate, short-lived native layout context.
struct NativeConditionContext {
  struct CompilerArena* backend_scratch;
  struct TargetOptions options;
  struct SemanticScratch scratch;
};

unsigned target_options_asm_width(const struct TargetOptions* options);
b8 target_options_supported(const struct TargetOptions* options);
b8 native_cache_prepare(struct ObjectCache* cache, const struct TargetOptions* options,
                        const char* cwd, const char* clang_path);
void native_prepare(struct NativeCompilation* native, struct StructDef* structs);
u64 native_query(void* context, struct StructDef* structs, struct Ast* query);
b8 native_select_condition(void* context, struct Ast* prefix, struct Ast* condition, b8* selected);
void native_set_identity(struct NativeCompilation* native, const char* identity, size_t length);
void native_generate(struct NativeCompilation* native, struct Ast* program,
                     const char* debug_path, const char* debug_directory);
void native_verify(struct NativeCompilation* native);
b8 native_emit(struct NativeCompilation* native, struct CompilerArena* driver,
               const char* clang_path, char* obj_path);
void native_dispose(struct NativeCompilation* native);
