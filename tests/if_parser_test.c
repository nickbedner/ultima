#include <assert.h>
#include <stdio.h>

#include "parser.h"

int main(void) {
  const char* source =
    "i64 main() {"
    "  bool ready = true;"
    "  if (ready) { print(1); }"
    "  else if (false) { print(2); }"
    "  else { if (true) { return 3; } }"
    "  return 0;"
    "}";

  struct Parser parser;
  parser_init(&parser, source);
  struct Ast* function = parse_program(&parser);
  struct Ast* body = function->function.body;

  assert(body->kind == AST_BLOCK);
  assert(body->block.count == 3);

  struct Ast* first_if = body->block.statements[1];
  assert(first_if->kind == AST_IF);
  assert(first_if->if_stmt.condition->kind == AST_IDENT);
  assert(first_if->if_stmt.then_branch->kind == AST_BLOCK);
  assert(first_if->if_stmt.then_branch->block.count == 1);

  struct Ast* second_if = first_if->if_stmt.else_branch;
  assert(second_if->kind == AST_IF);
  assert(second_if->if_stmt.condition->kind == AST_BOOL);
  assert(second_if->if_stmt.then_branch->kind == AST_BLOCK);

  struct Ast* final_else = second_if->if_stmt.else_branch;
  assert(final_else->kind == AST_BLOCK);
  assert(final_else->block.count == 1);
  assert(final_else->block.statements[0]->kind == AST_IF);

  puts("If parser tests passed");
  return 0;
}
