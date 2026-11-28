#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "parser.h"

int main(void) {
  struct Lexer lexer;
  init_lexer(&lexer, "str s = \"hi\\nthere\"; char c = '\\'';");
  assert(next_token(&lexer).kind == TOK_STR);
  assert(next_token(&lexer).kind == TOK_IDENT);
  assert(next_token(&lexer).kind == TOK_EQUAL);
  struct Token text = next_token(&lexer);
  assert(text.kind == TOK_STRING_LITERAL);
  assert(text.span.column == 9);
  assert(text.span.length == 11);
  assert(next_token(&lexer).kind == TOK_SEMI);
  assert(next_token(&lexer).kind == TOK_CHAR);
  assert(next_token(&lexer).kind == TOK_IDENT);
  assert(next_token(&lexer).kind == TOK_EQUAL);
  assert(next_token(&lexer).kind == TOK_CHAR_LITERAL);
  assert(next_token(&lexer).kind == TOK_SEMI);

  struct Parser parser;
  parser_init(&parser,
    "str echo(str s) { return s; } "
    "i64 main() { str name = \"a\\tb\"; char x = '\\n'; print(name); return 0; }");
  struct Ast* fn = parse_program(&parser);
  assert(fn->function.return_type == TYPE_STR);
  assert(fn->function.parameters[0].type == TYPE_STR);
  struct Ast* body = fn->function.next->function.body;
  assert(body->block.statements[0]->var_decl.type == TYPE_STR);
  assert(body->block.statements[0]->var_decl.value->kind == AST_STRING);
  assert(strcmp(body->block.statements[0]->var_decl.value->string_value, "a\tb") == 0);
  assert(body->block.statements[1]->var_decl.type == TYPE_CHAR);
  assert(body->block.statements[1]->var_decl.value->kind == AST_CHAR);
  assert(body->block.statements[1]->var_decl.value->char_value == 10);
  puts("Character and string parser tests passed");
  return 0;
}
