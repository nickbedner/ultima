#include <assert.h>
#include <stdio.h>

#include "parser.h"

int main(void) {
  const char* source =
    "i64 main() {"
    "  bool a = 2 + 3 * 4 == 14;"
    "  bool b = true != false;"
    "  bool c = 10 < 20;"
    "  return 0;"
    "}";

  struct Parser parser;
  parser_init(&parser, source);
  struct Ast* function = parse_program(&parser);
  struct Ast* block = function->function.body;

  assert(block->block.count == 4);

  struct Ast* a = block->block.statements[0];
  assert(a->var_decl.type == TYPE_BOOL);
  assert(a->var_decl.value->binary.op == BIN_EQUAL);
  assert(a->var_decl.value->binary.left->binary.op == BIN_ADD);
  assert(a->var_decl.value->binary.left->binary.right->binary.op == BIN_MUL);

  struct Ast* b = block->block.statements[1];
  assert(b->var_decl.type == TYPE_BOOL);
  assert(b->var_decl.value->binary.op == BIN_NOT_EQUAL);
  assert(b->var_decl.value->binary.left->kind == AST_BOOL);
  assert(b->var_decl.value->binary.left->bool_value == TRUE);
  assert(b->var_decl.value->binary.right->bool_value == FALSE);

  struct Ast* c = block->block.statements[2];
  assert(c->var_decl.value->binary.op == BIN_LESS);

  puts("Bool parser tests passed");
  return 0;
}
