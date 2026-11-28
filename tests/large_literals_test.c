#include <assert.h>
#include <stdio.h>

#include "parser.h"

int main(void) {
  const char* source =
    "i64 main() {"
    "  i64 big = 5000000000;"
    "  i32 small = 12;"
    "  return big;"
    "}";

  struct Parser parser;
  parser_init(&parser, source);
  struct Ast* function = parse_program(&parser);

  struct Ast* big = function->function.body->block.statements[0];
  struct Ast* small = function->function.body->block.statements[1];

  assert(big->var_decl.type == TYPE_I64);
  assert(big->var_decl.value->int_value == 5000000000LL);
  assert(small->var_decl.type == TYPE_I32);
  assert(small->var_decl.value->int_value == 12);

  puts("Large literal parser test passed");
  return 0;
}
