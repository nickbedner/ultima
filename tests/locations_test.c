#include <assert.h>
#include <stdio.h>
#include "parser.h"

int main(void) {
  const char* text =
    "i64 main() {\r\n"
    "  // skip this comment\r\n"
    "  bool ok = true;\r\n"
    "  if (ok)\r\n"
    "    print(1);\r\n"
    "  return 0;\r\n"
    "}\r\n";
  struct Lexer lexer;
  init_lexer(&lexer, text);
  struct Token token = next_token(&lexer);
  assert(token.kind == TOK_I64 && token.span.line == 1 && token.span.column == 1);
  while (token.kind != TOK_TRUE && token.kind != TOK_EOF)
    token = next_token(&lexer);
  assert(token.kind == TOK_TRUE);
  assert(token.span.line == 3 && token.span.column == 13 && token.span.length == 4);

  struct Parser parser;
  parser_init(&parser, text);
  struct Ast* fn = parse_program(&parser);
  assert(fn->span.line == 1 && fn->span.column == 5); // main
  assert(fn->function.body->block.count == 3);
  struct Ast* decl = fn->function.body->block.statements[0];
  assert(decl->kind == AST_VAR_DECL && decl->span.line == 3 && decl->span.column == 8);
  assert(decl->var_decl.value->span.line == 3 && decl->var_decl.value->span.column == 13);
  struct Ast* branch = fn->function.body->block.statements[1];
  assert(branch->kind == AST_IF && branch->span.line == 4 && branch->span.column == 3);
  assert(branch->if_stmt.condition->span.line == 4 && branch->if_stmt.condition->span.column == 7);
  assert(branch->if_stmt.then_branch->kind == AST_CALL);
  assert(branch->if_stmt.then_branch->span.line == 5 && branch->if_stmt.then_branch->span.column == 5);
  puts("source locations: lexer and AST positions verified");
  return 0;
}
