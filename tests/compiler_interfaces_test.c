// These interface headers must compile without the grammar, AST or LLVM headers.
#include "compiler_native.h"
#include "parser_sources.h"
#include "compiler_link.h"
#include "compiler_process.h"
#include "compiler_pdb.h"
#include "compiler_thinlto.h"

#ifdef AST_FIELD_SWIZZLE_ORDINAL
#error Compiler request interfaces must not include the AST implementation
#endif

// An opaque AST and parser can be borrowed without exposing their definitions.
_Static_assert(sizeof(struct NativeCompilation) > 0, "native request state is complete");
_Static_assert(sizeof(struct NativeConditionContext) > 0, "condition context is complete");
_Static_assert(sizeof(struct ParserSources) == 2 * sizeof(void*), "source traversal state");

// The AST stores only the member-index representation, not lookup algorithms.
#include "ast.h"
// This ordinary identifier would conflict if the algorithm leaked through ast.h.
typedef int compiler_member_find;
_Static_assert(sizeof(struct CompilerMemberIndex) > 0, "member index storage is complete");
