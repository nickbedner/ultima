#include <assert.h>
#include <stdio.h>

#include "parser.h"

int main(void) {
  const char* source =
    "i64 main() {"
    " for (i32 i = 0; i < 3; i = i + 1) print(i);"
    " for (;;) break;"
    " return 0;"
    "}";

  struct Parser parser;
  parser_init(&parser, source);
  struct Ast* program = parse_program(&parser);
  struct Ast* block = program->function.body;

  assert(block->kind == AST_BLOCK);
  assert(block->block.count == 3);

  struct Ast* loop = block->block.statements[0];
  assert(loop->kind == AST_FOR);
  assert(loop->for_stmt.initializer->kind == AST_VAR_DECL);
  assert(loop->for_stmt.condition->kind == AST_BINARY);
  assert(loop->for_stmt.increment->kind == AST_ASSIGN);
  assert(loop->for_stmt.body->kind == AST_CALL);

  struct Ast* infinite = block->block.statements[1];
  assert(infinite->kind == AST_FOR);
  assert(infinite->for_stmt.initializer == NULL);
  assert(infinite->for_stmt.condition == NULL);
  assert(infinite->for_stmt.increment == NULL);
  assert(infinite->for_stmt.body->kind == AST_BREAK);

  struct Lexer lexer;
  init_lexer(&lexer, "for format");
  assert(next_token(&lexer).kind == TOK_FOR);
  assert(next_token(&lexer).kind == TOK_IDENT);

  puts("For loop parser tests passed");
  return 0;
}
