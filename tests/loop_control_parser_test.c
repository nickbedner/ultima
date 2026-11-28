#include <assert.h>
#include <stdio.h>

#include "parser.h"

int main(void) {
  const char* source =
    "i64 main() {"
    " i32 count = 0;"
    " while (count < 3)"
    "   if (count == 0) { count = count + 1; continue; }"
    "   else break;"
    " if (true) print(count);"
    " return 0;"
    "}";

  struct Parser parser;
  parser_init(&parser, source);
  struct Ast* program = parse_program(&parser);
  struct Ast* body = program->function.body;

  assert(body->kind == AST_BLOCK);
  assert(body->block.count == 4);
  struct Ast* loop = body->block.statements[1];
  assert(loop->kind == AST_WHILE);
  assert(loop->while_stmt.body->kind == AST_IF);

  struct Ast* branch = loop->while_stmt.body;
  assert(branch->if_stmt.then_branch->kind == AST_BLOCK);
  assert(branch->if_stmt.then_branch->block.count == 2);
  assert(branch->if_stmt.then_branch->block.statements[1]->kind == AST_CONTINUE);
  assert(branch->if_stmt.else_branch->kind == AST_BREAK);

  struct Ast* unbraced = body->block.statements[2];
  assert(unbraced->kind == AST_IF);
  assert(unbraced->if_stmt.then_branch->kind == AST_CALL);

  // The keyword scanner must return two distinct control-flow tokens.
  struct Lexer lexer;
  init_lexer(&lexer, "break continue breakpoint continued");
  assert(next_token(&lexer).kind == TOK_BREAK);
  assert(next_token(&lexer).kind == TOK_CONTINUE);
  assert(next_token(&lexer).kind == TOK_IDENT);
  assert(next_token(&lexer).kind == TOK_IDENT);

  puts("Loop control parser tests passed");
  return 0;
}
