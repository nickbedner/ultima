#include <assert.h>
#include <stdio.h>
#include "parser.h"

int main(void) {
  struct Lexer lexer;
  init_lexer(&lexer, "/ /= % %= * *= // comment\n/");
  const enum TokenKind tokens[] = {
    TOK_SLASH, TOK_SLASH_EQUAL, TOK_PERCENT, TOK_PERCENT_EQUAL,
    TOK_STAR, TOK_STAR_EQUAL, TOK_SLASH, TOK_EOF
  };
  for (int i = 0; i < (int)(sizeof(tokens) / sizeof(tokens[0])); i++)
    assert(next_token(&lexer).kind == tokens[i]);

  struct Parser parser;
  parser_init(&parser,
    "i64 main() {"
    "  i32 a = 10 + 20 / 5 % 3 * 2;"
    "  a *= 2; a /= 3; a %= 5;"
    "  for (i32 i = 16; i > 0; i /= 2) a += i;"
    "  return 0;"
    "}");
  struct Ast* fn = parse_program(&parser);
  struct Ast* body = fn->function.body;
  assert(body->block.count == 6);
  struct Ast* add = body->block.statements[0]->var_decl.value;
  assert(add->kind == AST_BINARY && add->binary.op == BIN_ADD);
  struct Ast* multiply = add->binary.right;
  assert(multiply->kind == AST_BINARY && multiply->binary.op == BIN_MUL);
  assert(multiply->binary.left->kind == AST_BINARY &&
         multiply->binary.left->binary.op == BIN_MOD);
  assert(multiply->binary.left->binary.left->kind == AST_BINARY &&
         multiply->binary.left->binary.left->binary.op == BIN_DIV);
  assert(body->block.statements[1]->assign.op == ASSIGN_MUL);
  assert(body->block.statements[2]->assign.op == ASSIGN_DIV);
  assert(body->block.statements[3]->assign.op == ASSIGN_MOD);
  struct Ast* for_stmt = body->block.statements[4];
  assert(for_stmt->kind == AST_FOR);
  assert(for_stmt->for_stmt.increment->assign.op == ASSIGN_DIV);
  puts("Division, remainder, compound assignment parser tests passed");
  return 0;
}
