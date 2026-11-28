#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "parser.h"

int main(void) {
  const char* source =
    "i64 main() {"
    " i32 i = -2147483648;"
    " i += 10; i -= 2; i++; i--;"
    " i32 value = 2 - 3 * -4;"
    " i32 negated = -i;"
    " for (i32 j = 0; j < 3; j++) i += j;"
    " for (; i < 1; i -= 1) break;"
    " return 0;"
    "}";

  struct Parser p;
  parser_init(&p, source);
  struct Ast* program = parse_program(&p);
  struct Ast* block = program->function.body;

  assert(block->block.count == 10);
  struct Ast* negative = block->block.statements[0];
  assert(negative->kind == AST_VAR_DECL);
  assert(negative->var_decl.value->kind == AST_INT);
  assert(negative->var_decl.value->int_value == -2147483648LL);

  assert(block->block.statements[1]->assign.op == ASSIGN_ADD);
  assert(block->block.statements[2]->assign.op == ASSIGN_SUB);
  assert(block->block.statements[3]->assign.op == ASSIGN_INC);
  assert(block->block.statements[3]->assign.value == NULL);
  assert(block->block.statements[4]->assign.op == ASSIGN_DEC);
  assert(block->block.statements[4]->assign.value == NULL);

  struct Ast* expression = block->block.statements[5]->var_decl.value;
  assert(expression->kind == AST_BINARY);
  assert(expression->binary.op == BIN_SUB);
  assert(expression->binary.right->binary.op == BIN_MUL);
  assert(expression->binary.right->binary.right->int_value == -4);

  struct Ast* unary = block->block.statements[6]->var_decl.value;
  assert(unary->kind == AST_UNARY);
  assert(unary->unary.op == UN_NEGATE);
  assert(unary->unary.operand->kind == AST_IDENT);

  struct Ast* loop = block->block.statements[7];
  assert(loop->kind == AST_FOR);
  assert(loop->for_stmt.increment->assign.op == ASSIGN_INC);
  assert(loop->for_stmt.body->assign.op == ASSIGN_ADD);

  struct Ast* second_loop = block->block.statements[8];
  assert(second_loop->kind == AST_FOR);
  assert(second_loop->for_stmt.increment->assign.op == ASSIGN_SUB);

  struct Lexer lexer;
  init_lexer(&lexer, "+ ++ += - -- -= == != <= >=");
  const enum TokenKind expected[] = {
    TOK_PLUS, TOK_PLUS_PLUS, TOK_PLUS_EQUAL,
    TOK_MINUS, TOK_MINUS_MINUS, TOK_MINUS_EQUAL,
    TOK_EQUAL_EQUAL, TOK_BANG_EQUAL, TOK_LESS_EQUAL, TOK_GREATER_EQUAL,
    TOK_EOF
  };
  for (int i = 0; i < (int)(sizeof(expected) / sizeof(expected[0])); i++)
    assert(next_token(&lexer).kind == expected[i]);

  puts("Update operator parser tests passed");
  return 0;
}
