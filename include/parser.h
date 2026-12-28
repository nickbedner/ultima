#pragma once

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ast.h"
#include "compiler_arena.h"
#include "compiler_strings.h"
#include "token.h"

typedef b8 (*ParserCondition)(void* context, struct Ast* prefix,
                              struct Ast* condition, b8* result);

typedef void (*ParserDependency)(void* context, const char* path);
// Observe bytes from actual open source files, including identity-guard skips.
typedef void (*ParserSourceSnapshot)(void* context, const char* path, FILE* file,
                                     const char* bytes, size_t length);

struct ParserTypeName;
struct Parser {
  struct CompilerArena nodes;
  struct Ast* node_batch_next;
  unsigned node_batch_remaining;
  struct CompilerStrings strings;
  struct CompilerArena sources, tokens, temporary;
  struct CompilerArena arrays, builders, metadata;
  struct Lexer lexer;
  struct Token current;
  int loop_depth, switch_depth;
  struct CallbackType* callbacks;
  int callback_count;
  struct EnumDef* enums;
  int enum_count;
  unsigned distinct_count;
  struct EnumDef* builtin_enums;
  struct ParserTypeName* type_names;
  struct TypeAlias* type_aliases;
  size_t type_name_count, type_name_capacity;
  struct StructDef* record_defs; // Earlier source records, for local SoA declarations.
  struct StructDef* soa_defs; // Private column-storage types.
  const char* input_path;
  b8 allow_empty_unit;
  ParserCondition condition;
  void* condition_context;
  ParserDependency dependency;
  void* dependency_context;
  ParserSourceSnapshot snapshot;
  void* snapshot_context;
  b8 uses_assembly;
  const char* header_cache;
  struct TokenCacheStats cache_stats;
};

void parser_init(struct Parser* p, const char* source);
// On return, parsing-only builders, metadata, temporary storage and token caches have
// been released. The AST, source bytes and interned names remain valid.
struct Ast* parse_program(struct Parser* p);

// Invalidates AST nodes, strings, and source storage owned by this parser.
// Source text borrowed by parser_init is not freed.
void parser_dispose(struct Parser* p);
