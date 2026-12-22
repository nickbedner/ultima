#include <assert.h>
#include <string.h>
#include <stdio.h>
#include "parser.h"

int main(void) {
  struct Lexer lexer;
  init_lexer(&lexer, "struct Player { i32 health; }; p.health = 1;");
  assert(next_token(&lexer).kind == TOK_STRUCT);
  assert(next_token(&lexer).kind == TOK_IDENT);
  assert(next_token(&lexer).kind == TOK_LBRACE);
  assert(next_token(&lexer).kind == TOK_I32);
  assert(next_token(&lexer).kind == TOK_IDENT);
  assert(next_token(&lexer).kind == TOK_SEMI);
  assert(next_token(&lexer).kind == TOK_RBRACE);
  assert(next_token(&lexer).kind == TOK_SEMI);
  assert(next_token(&lexer).kind == TOK_IDENT);
  assert(next_token(&lexer).kind == TOK_DOT);
  assert(next_token(&lexer).kind == TOK_IDENT);
  struct Parser p;
  parser_init(&p, "struct Player { i32 health; str name; }; i64 main() { struct Player item = {1, \"x\"}; item.health = 2; print(item.name); return 0; }");
  struct Ast* program = parse_program(&p);
  assert(program->function.program->struct_defs != NULL);
  assert(program->function.program->struct_defs->field_count == 2);
  assert(strcmp(program->function.program->struct_defs->name, "Player") == 0);
  struct Ast* block = program->function.body;
  assert(block->block.statements[0]->kind == AST_STRUCT_VAR_DECL);
  assert(block->block.statements[0]->struct_var.tagged);
  assert(program->function.program->struct_defs->alias == NULL);
  struct Parser alias_parser;
  parser_init(&alias_parser, "struct vec3 alias vec3 { r32 x; }; i64 main(){ vec3 a = {1.0}; struct vec3 b = {2.0}; return 0; }");
  struct Ast* alias_program = parse_program(&alias_parser);
  assert(strcmp(alias_program->function.program->struct_defs->alias, "vec3") == 0);
  assert(!alias_program->function.body->block.statements[0]->struct_var.tagged);
  assert(alias_program->function.body->block.statements[1]->struct_var.tagged);
  assert(block->block.statements[1]->kind == AST_FIELD_ASSIGN);
  assert(block->block.statements[2]->call.args[0]->kind == AST_FIELD);
  struct Parser value_parser;
  parser_init(&value_parser,
    "struct S alias S { i32 x; }; S copy(struct S s) { S t = s; return t; } i64 main(){ S a = {1}; S b = copy(a); return 0; }");
  struct Ast* functions = parse_program(&value_parser);
  assert(functions->function.return_type == TYPE_STRUCT);
  assert(strcmp(functions->function.return_struct_name, "S") == 0);
  assert(!functions->function.return_struct_tagged);
  assert(functions->function.parameters[0].type == TYPE_STRUCT);
  assert(functions->function.parameters[0].struct_tagged);
  assert(strcmp(functions->function.parameters[0].struct_name, "S") == 0);
  assert(functions->function.body->block.statements[0]->struct_var.value->kind == AST_IDENT);
  assert(functions->function.next->function.body->block.statements[1]->struct_var.value->kind == AST_CALL);
  struct Parser nested_parser;
  parser_init(&nested_parser, "struct P alias P { i32 x; }; struct H alias H { P p; }; i64 main(){ H a={{1}}; P[2] points={{1},{2}}; points[0].x=4; print(a.p.x); return 0; }");
  struct Ast* nested = parse_program(&nested_parser);
  assert(nested->function.program->struct_defs->next->fields[0].type == TYPE_STRUCT);
  assert(nested->function.body->block.statements[1]->kind == AST_ARRAY_DECL);
  assert(nested->function.body->block.statements[1]->array_decl.type == TYPE_STRUCT);
  assert(nested->function.body->block.statements[2]->kind == AST_FIELD_ASSIGN);
  assert(nested->function.body->block.statements[2]->field_assign.base->kind == AST_INDEX);
  puts("Struct parser tests passed");
  return 0;
}
