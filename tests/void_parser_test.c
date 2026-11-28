#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "parser.h"

int main(void) {
  struct Lexer lexer;
  init_lexer(&lexer, "void vendor() { return; }");
  assert(next_token(&lexer).kind == TOK_VOID);

  const char* source =
    "void simple() { return; }"
    "void falling() { }"
    "i64 main() { simple(); falling(); return 0; }";
  struct Parser parser;
  parser_init(&parser, source);
  struct Ast* program = parse_program(&parser);
  assert(program->function.return_type == TYPE_VOID);
  assert(program->function.body->block.count == 1);
  struct Ast* ret = program->function.body->block.statements[0];
  assert(ret->kind == AST_RETURN);
  assert(ret->return_value == NULL);
  struct Ast* falling = program->function.next;
  assert(falling->function.return_type == TYPE_VOID);
  assert(falling->function.body->block.count == 0);
  struct Ast* main_fn = falling->function.next;
  assert(main_fn->function.return_type == TYPE_I64);
  assert(main_fn->function.body->block.statements[0]->kind == AST_CALL);
  assert(main_fn->function.body->block.statements[1]->kind == AST_CALL);
  assert(main_fn->function.body->block.statements[2]->kind == AST_RETURN);
  assert(main_fn->function.body->block.statements[2]->return_value->kind == AST_INT);
  puts("Void parser tests passed");
  return 0;
}
