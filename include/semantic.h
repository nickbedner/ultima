#pragma once

#include "ast.h"
#include "ultima_base.h"

// Validate a whole program before creating an LLVM module.
// Returns FALSE after printing the first semantic error to stderr.
b8 semantic_analyze(struct Ast* program);
b8 semantic_analyze_unit(struct Ast* program, b8 require_main);

// The driver supplies native ABI layout information for resolved type queries.
typedef u64 (*SemanticLayoutQuery)(void* context, struct StructDef* structs,
                                   struct Ast* query);
b8 semantic_analyze_unit_with_layout(struct Ast* program, b8 require_main,
                                    SemanticLayoutQuery query, void* context);

// Evaluate a file-scope branch against the declarations preceding it.
b8 semantic_select_file_condition(struct Ast* prefix, struct Ast* condition,
                                  SemanticLayoutQuery query, void* context, b8* selected);
