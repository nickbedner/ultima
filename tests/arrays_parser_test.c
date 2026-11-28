#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "parser.h"

int main(void) {
  struct Lexer lexer;
  init_lexer(&lexer, "i32[2] v = {1,2}; v[0] = 3;");
  assert(next_token(&lexer).kind == TOK_I32);
  assert(next_token(&lexer).kind == TOK_LBRACKET);
  assert(next_token(&lexer).kind == TOK_INT);
  assert(next_token(&lexer).kind == TOK_RBRACKET);
  assert(next_token(&lexer).kind == TOK_IDENT);
  assert(next_token(&lexer).kind == TOK_EQUAL);
  assert(next_token(&lexer).kind == TOK_LBRACE);
  assert(next_token(&lexer).kind == TOK_INT);
  assert(next_token(&lexer).kind == TOK_COMMA);
  assert(next_token(&lexer).kind == TOK_INT);
  assert(next_token(&lexer).kind == TOK_RBRACE);
  assert(next_token(&lexer).kind == TOK_SEMI);

  struct Parser parser;
  parser_init(&parser,
    "i64 main() { i32[2] v = {1,2}; v[1] = v[0]; print(v[1]); return 0; }");
  struct Ast* fn = parse_program(&parser);
  struct Ast* body = fn->function.body;
  assert(body->block.count == 4);
  struct Ast* decl = body->block.statements[0];
  assert(decl->kind == AST_ARRAY_DECL);
  assert(decl->array_decl.type == TYPE_I32);
  assert(decl->array_decl.length == 2);
  assert(decl->array_decl.value_count == 2);
  assert(strcmp(decl->array_decl.name, "v") == 0);
  struct Ast* store = body->block.statements[1];
  assert(store->kind == AST_INDEX_ASSIGN);
  assert(store->index_assign.offset->kind == AST_INT);
  assert(store->index_assign.value->kind == AST_INDEX);
  assert(body->block.statements[2]->call.args[0]->kind == AST_INDEX);
  puts("Array lexer/parser tests passed");
  return 0;
}
