#include <assert.h>
#include <stdio.h>

#include "parser.h"

int main(void) {
  struct Lexer lexer;
  init_lexer(&lexer, "! != && || // skip me\ntrue");
  const enum TokenKind kinds[] = {
    TOK_BANG, TOK_BANG_EQUAL, TOK_AND_AND, TOK_OR_OR, TOK_TRUE, TOK_EOF
  };
  for (int i = 0; i < (int)(sizeof(kinds) / sizeof(kinds[0])); i++)
    assert(next_token(&lexer).kind == kinds[i]);

  const char* source =
    "i64 main() {"
    "  bool a = true || false && !false == true;"
    "  bool b = !(true || false) && !!false;"
    "  return 0;"
    "}";
  struct Parser parser;
  parser_init(&parser, source);
  struct Ast* function = parse_program(&parser);
  struct Ast* block = function->function.body;
  assert(block->block.count == 3);
  struct Ast* a = block->block.statements[0]->var_decl.value;
  assert(a->kind == AST_BINARY && a->binary.op == BIN_LOGICAL_OR);
  assert(a->binary.right->binary.op == BIN_LOGICAL_AND);
  struct Ast* equality = a->binary.right->binary.right;
  assert(equality->binary.op == BIN_EQUAL);
  assert(equality->binary.left->kind == AST_UNARY);
  assert(equality->binary.left->unary.op == UN_LOGICAL_NOT);

  struct Ast* b = block->block.statements[1]->var_decl.value;
  assert(b->kind == AST_BINARY && b->binary.op == BIN_LOGICAL_AND);
  assert(b->binary.left->kind == AST_UNARY);
  assert(b->binary.left->unary.operand->binary.op == BIN_LOGICAL_OR);
  assert(b->binary.right->kind == AST_UNARY);
  assert(b->binary.right->unary.operand->kind == AST_UNARY);

  puts("Logical operator lexer and parser tests passed");
  return 0;
}
