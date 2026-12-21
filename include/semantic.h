#pragma once

#include "ast.h"
#include "ultima_base.h"

// Validate a whole program before creating an LLVM module.
// Returns FALSE after printing the first semantic error to stderr.
b8 semantic_analyze(struct Ast* program);
b8 semantic_analyze_unit(struct Ast* program, b8 require_main);
