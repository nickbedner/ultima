#include <assert.h>
#include <math.h>
#include <stdio.h>
#include "parser.h"

int main(void) {
  struct Lexer lexer;
  init_lexer(&lexer, "r32 x = .5; r64 y = 2.25e-3; i32 z = 12;");
  assert(next_token(&lexer).kind == TOK_R32);
  assert(next_token(&lexer).kind == TOK_IDENT);
  assert(next_token(&lexer).kind == TOK_EQUAL);
  struct Token f = next_token(&lexer);
  assert(f.kind == TOK_FLOAT && f.span.column == 9 && f.span.length == 2);
  assert(next_token(&lexer).kind == TOK_SEMI);
  assert(next_token(&lexer).kind == TOK_R64);
  assert(next_token(&lexer).kind == TOK_IDENT);
  assert(next_token(&lexer).kind == TOK_EQUAL);
  assert(next_token(&lexer).kind == TOK_FLOAT);
  assert(next_token(&lexer).kind == TOK_SEMI);
  assert(next_token(&lexer).kind == TOK_I32);
  assert(next_token(&lexer).kind == TOK_IDENT);
  assert(next_token(&lexer).kind == TOK_EQUAL);
  assert(next_token(&lexer).kind == TOK_INT);

  struct Parser parser;
  parser_init(&parser, "r32 identity(r32 x) { return -x; }"
      "i64 main() { r32 a = -1.25; r64 b = .5e1; a += 2.0; return 0; }");
  struct Ast* fn = parse_program(&parser);
  assert(fn->kind == AST_FUNCTION && fn->function.return_type == TYPE_R32);
  assert(fn->function.parameters[0].type == TYPE_R32);
  assert(fn->function.body->block.statements[0]->return_value->kind == AST_UNARY);
  struct Ast* main_fn = fn->function.next;
  struct Ast* a = main_fn->function.body->block.statements[0];
  struct Ast* b = main_fn->function.body->block.statements[1];
  assert(a->var_decl.type == TYPE_R32);
  assert(a->var_decl.value->kind == AST_FLOAT);
  assert(fabs(a->var_decl.value->float_value + 1.25) < 0.000001);
  assert(b->var_decl.type == TYPE_R64);
  assert(b->var_decl.value->kind == AST_FLOAT);
  assert(fabs(b->var_decl.value->float_value - 5.0) < 0.000001);
  assert(main_fn->function.body->block.statements[2]->assign.op == ASSIGN_ADD);
  puts("Floating-point lexer and parser tests passed");
  return 0;
}
