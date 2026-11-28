#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "parser.h"

int main(void) {
  const char* source =
    "i64 main() { i32 result = add(10, mult(2, 3)); print(result); return 0; }"
    "i32 add(i32 a, i32 b) { return a + b; }"
    "i32 mult(i32 a, i32 b) { return a * b; }";

  struct Parser p;
  parser_init(&p, source);
  struct Ast* program = parse_program(&p);

  assert(program->kind == AST_FUNCTION);
  assert(strcmp(program->function.name, "main") == 0);
  assert(program->function.return_type == TYPE_I64);
  assert(program->function.parameter_count == 0);

  struct Ast* declaration = program->function.body->block.statements[0];
  assert(declaration->kind == AST_VAR_DECL);
  assert(declaration->var_decl.value->kind == AST_CALL);
  assert(declaration->var_decl.value->call.arg_count == 2);
  assert(declaration->var_decl.value->call.args[1]->kind == AST_CALL);

  struct Ast* add = program->function.next;
  assert(strcmp(add->function.name, "add") == 0);
  assert(add->function.return_type == TYPE_I32);
  assert(add->function.parameter_count == 2);
  assert(strcmp(add->function.parameters[0].name, "a") == 0);
  assert(add->function.parameters[1].type == TYPE_I32);

  struct Ast* mult = add->function.next;
  assert(strcmp(mult->function.name, "mult") == 0);
  assert(mult->function.next == NULL);

  struct Lexer lexer;
  init_lexer(&lexer, ",");
  assert(next_token(&lexer).kind == TOK_COMMA);

  puts("Function parser tests passed");
  return 0;
}
