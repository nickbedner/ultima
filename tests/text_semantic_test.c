#include <assert.h>
#include <stdio.h>
#include "parser.h"
#include "semantic.h"

static void check(const char* source, b8 valid) {
  struct Parser parser;
  parser_init(&parser, source);
  struct Ast* ast = parse_program(&parser);
  assert(semantic_analyze(ast) == valid);
}

int main(void) {
  check("str f(str s) { return s; } i64 main() { print(f(\"x\")); return 0; }", TRUE);
  check("char f(char c) { return c; } i64 main() { print(f('A')); return 0; }", TRUE);
  check("i64 main() { char c = 'A'; print(c == 'A'); return 0; }", TRUE);
  check("i64 main() { str a = \"a\"; str b = a; a = b; return 0; }", TRUE);
  check("i64 main() { char c = \"A\"; return 0; }", FALSE);
  check("i64 main() { str a = \"a\"; a += \"b\"; return 0; }", FALSE);
  check("i64 main() { print(\"a\" == \"a\"); return 0; }", FALSE);
  puts("Character and string semantic tests passed");
  return 0;
}
