#include <assert.h>
#include <stdio.h>
#include "parser.h"
#include "semantic.h"

static void verify(const char* source, b8 expected) {
  struct Parser parser;
  parser_init(&parser, source);
  struct CompilerArena storage = {0};
  struct Ast* program = parse_program(&parser);
  b8 actual = semantic_analyze(program, &storage);
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
  assert(actual == expected);
}

int main(void) {
  verify("void f() { return; } i64 main() { f(); return 0; }", TRUE);
  verify("void f() { } i64 main() { f(); return 0; }", TRUE);
  verify("void f(bool b) { if (b) return; } i64 main() { f(true); return 0; }", TRUE);
  verify("void f() { return 1; } i64 main() { return 0; }", FALSE);
  verify("void f() { } i64 main() { i32 n = f(); return 0; }", FALSE);
  verify("i32 f() { return; } i64 main() { print(f()); return 0; }", FALSE);
  puts("Void semantic tests passed");
  return 0;
}
