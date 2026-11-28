#include <assert.h>
#include <stdio.h>

#include "parser.h"

int main(void) {
  const char* source =
    "i64 main() {"
    " i32 count = 0;"
    " while (count < 3) {"
    "   count = count + 1;"
    "   while (false) { print(count); }"
    " }"
    " return 0;"
    "}";

  struct Parser parser;
  parser_init(&parser, source);
  struct Ast* fn = parse_program(&parser);
  struct Ast* statements = fn->function.body;
  assert(statements->block.count == 3);

  struct Ast* outer = statements->block.statements[1];
  assert(outer->kind == AST_WHILE);
  assert(outer->while_stmt.condition->kind == AST_BINARY);
  assert(outer->while_stmt.condition->binary.op == BIN_LESS);
  assert(outer->while_stmt.body->kind == AST_BLOCK);
  assert(outer->while_stmt.body->block.count == 2);
  assert(outer->while_stmt.body->block.statements[0]->kind == AST_ASSIGN);

  struct Ast* inner = outer->while_stmt.body->block.statements[1];
  assert(inner->kind == AST_WHILE);
  assert(inner->while_stmt.condition->kind == AST_BOOL);
  assert(inner->while_stmt.condition->bool_value == 0);

  puts("While parser tests passed");
  return 0;
}
