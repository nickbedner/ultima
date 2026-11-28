#include <assert.h>
#include <stdio.h>

#include "parser.h"

int main(void) {
  struct Lexer lexer;
  init_lexer(&lexer, "i8 i16 i32 i64 u8 u16 u32 u64");
  const enum TokenKind tokens[] = {
    TOK_I8, TOK_I16, TOK_I32, TOK_I64,
    TOK_U8, TOK_U16, TOK_U32, TOK_U64
  };
  for (int i = 0; i < 8; i++)
    assert(next_token(&lexer).kind == tokens[i]);
  assert(next_token(&lexer).kind == TOK_EOF);

  struct Parser parser;
  parser_init(&parser,
    "u64 maximum() { return 18446744073709551615; }"
    "i64 main() { i64 minimum = -9223372036854775808; return 0; }");
  struct Ast* first = parse_program(&parser);
  assert(first->function.return_type == TYPE_U64);
  struct Ast* maximum = first->function.body->block.statements[0]->return_value;
  assert(maximum->kind == AST_INT);
  assert(maximum->integer_magnitude == UINT64_MAX);
  assert(maximum->integer_negative == FALSE);
  struct Ast* second = first->function.next;
  assert(second->function.return_type == TYPE_I64);
  struct Ast* minimum = second->function.body->block.statements[0]->var_decl.value;
  assert(minimum->kind == AST_INT);
  assert(minimum->integer_magnitude == (1ULL << 63));
  assert(minimum->integer_negative == TRUE);
  assert(minimum->int_value == INT64_MIN);

  puts("Integer type parser test passed");
  return 0;
}
