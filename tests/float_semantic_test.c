#include <assert.h>
#include <stdio.h>
#include "parser.h"
#include "semantic.h"

static void check(const char* source, b8 valid) {
  struct Parser parser;
  parser_init(&parser, source);
  struct CompilerArena storage = {0};
  struct Ast* ast = parse_program(&parser);
  b8 actual = semantic_analyze(ast, &storage);
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
  assert(actual == valid);
}

int main(void) {
  check("r64 f(r32 x) { return x; } i64 main() { print(f(3.5)); return 0; }", TRUE);
  check("i64 main() { r32 x = 1.25; r64 y = x; print(y); return 0; }", TRUE);
  check("i64 main() { r32 x = 1.25; x *= 2.0; x /= 2.0; return 0; }", TRUE);
  check("i64 main() { r64 x = 1.25; r32 y = x; return 0; }", FALSE);
  check("i64 main() { r32 x = 1.0; x %= 2.0; return 0; }", FALSE);
  check("i64 main() { r64 x = 1.0; i32 y = x; return 0; }", FALSE);
  puts("Floating-point semantic analysis tests passed");
  return 0;
}
