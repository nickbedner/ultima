#pragma once

#include "ast.h"
#include "compiler_arena.h"
#include "ultima_base.h"

// Validate a whole program before creating an LLVM module.
// Returns FALSE after printing the first semantic error to stderr.
// Caller owns zero-initialized storage for semantic nodes and data. The
// lowered program borrows this storage until its last consumer (e.g. LLVM
// code generation) finishes. Dispose it on success or rejection; a rejected
// program may be partially lowered. The parser's own storage must also live.
b8 semantic_analyze(struct Ast* program, struct CompilerArena* storage);
b8 semantic_analyze_unit(struct Ast* program, b8 require_main, struct CompilerArena* storage);

// The driver supplies native ABI layout information for resolved type queries.
typedef u64 (*SemanticLayoutQuery)(void* context, struct StructDef* structs,
                                   struct Ast* query);
b8 semantic_analyze_unit_with_layout(struct Ast* program, b8 require_main,
                                    SemanticLayoutQuery query, void* context,
                                    struct CompilerArena* storage);

// Driver entry point with the configured baseline inline-assembly register width.
b8 semantic_analyze_unit_with_target(struct Ast* program, b8 require_main,
                                    SemanticLayoutQuery query, void* context,
                                    unsigned asm_width, struct CompilerArena* storage);

// Evaluate a file-scope branch against the declarations preceding it.
b8 semantic_select_file_condition(struct Ast* prefix, struct Ast* condition,
                                  SemanticLayoutQuery query, void* context, b8* selected);

// Optional observer of top-level bounded constant evaluation (single-threaded driver).
typedef void (*SemanticProfileObserver)(b8 begin, u64 steps);
void semantic_set_profile_observer(SemanticProfileObserver observer);

// Caller-owned scratch storage for a single compilation. Zero initialization
// is sufficient; dispose after parsing and semantic analysis have completed.
struct SemanticScratch {
  struct CompilerArena prefix, comptime, frames;
};
void semantic_scratch_dispose(struct SemanticScratch* scratch);
b8 semantic_analyze_unit_with_scratch(struct Ast* program, b8 require_main,
                                    SemanticLayoutQuery query, void* context,
                                    unsigned asm_width, struct SemanticScratch* scratch,
                                    struct CompilerArena* storage);
b8 semantic_select_file_condition_with_scratch(struct Ast* prefix, struct Ast* condition,
                                    SemanticLayoutQuery query, void* context, b8* selected,
                                    struct SemanticScratch* scratch);
