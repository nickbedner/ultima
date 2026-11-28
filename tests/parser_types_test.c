#include <assert.h>
#include <stdio.h>

#include "parser.h"

int main(void) {
  const char* source =
    "i64 main() {"
    "  i32 health = 100;"
    "  i64 score = (2 + 3) * 4;"
    "  i32 lives = 3;"
    "  return 0;"
    "}";

  struct Parser parser;
  parser_init(&parser, source);
  struct Ast* function = parse_program(&parser);

  assert(function->kind == AST_FUNCTION);
  assert(function->function.body->kind == AST_BLOCK);
  assert(function->function.body->block.count == 4);

  struct Ast* health = function->function.body->block.statements[0];
  struct Ast* score = function->function.body->block.statements[1];
  struct Ast* lives = function->function.body->block.statements[2];

  assert(health->kind == AST_VAR_DECL);
  assert(health->var_decl.type == TYPE_I32);
  assert(score->kind == AST_VAR_DECL);
  assert(score->var_decl.type == TYPE_I64);
  assert(score->var_decl.value->kind == AST_BINARY);
  assert(score->var_decl.value->binary.op == BIN_MUL);
  assert(score->var_decl.value->binary.left->binary.op == BIN_ADD);
  assert(lives->kind == AST_VAR_DECL);
  assert(lives->var_decl.type == TYPE_I32);

  puts("Parser type tests passed");
  return 0;
}
