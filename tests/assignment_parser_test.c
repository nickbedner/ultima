#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "parser.h"

int main(void) {
  const char* source =
    "i64 main() {"
    " i32 health = 100;"
    " health = 75;"
    " bool alive = true;"
    " if (alive) { health = health + 25; alive = false; }"
    " print(health);"
    " return 0;"
    "}";

  struct Parser parser;
  parser_init(&parser, source);
  struct Ast* function = parse_program(&parser);
  struct Ast* body = function->function.body;
  assert(body->block.count == 6);

  struct Ast* assignment = body->block.statements[1];
  assert(assignment->kind == AST_ASSIGN);
  assert(strcmp(assignment->assign.name, "health") == 0);
  assert(assignment->assign.value->kind == AST_INT);
  assert(assignment->assign.value->int_value == 75);

  struct Ast* if_stmt = body->block.statements[3];
  assert(if_stmt->kind == AST_IF);
  struct Ast* nested = if_stmt->if_stmt.then_branch;
  assert(nested->block.count == 2);
  assert(nested->block.statements[0]->kind == AST_ASSIGN);
  assert(nested->block.statements[0]->assign.value->kind == AST_BINARY);
  assert(nested->block.statements[1]->kind == AST_ASSIGN);
  assert(nested->block.statements[1]->assign.value->kind == AST_BOOL);

  puts("Assignment parser tests passed");
  return 0;
}
