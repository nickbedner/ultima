#pragma once

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ast.h"
#include "token.h"

typedef b8 (*ParserCondition)(void* context, struct Ast* prefix,
                              struct Ast* condition, b8* result);

typedef void (*ParserDependency)(void* context, const char* path);

struct Parser {
  struct Lexer lexer;
  struct Token current;
  int loop_depth;
  struct CallbackType* callbacks;
  int callback_count;
  struct EnumDef* enums;
  int enum_count;
  const char* input_path;
  b8 allow_empty_unit;
  ParserCondition condition;
  void* condition_context;
  ParserDependency dependency;
  void* dependency_context;
  const char* header_cache;
  struct TokenCacheStats cache_stats;
};

void parser_init(struct Parser* p, const char* source);
struct Ast* parse_program(struct Parser* p);
