#include <assert.h>
#include <stdio.h>
#include "parser.h"
#include "semantic.h"

static int check(const char* source) {
  struct Parser parser;
  parser_init(&parser, source);
  struct CompilerArena storage = {0};
  b8 actual = semantic_analyze(parse_program(&parser), &storage);
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
  return actual;
}

int main(void) {
  assert(check("i64 main() { i32[2] a = {1,2}; print(a[1]); return 0; }"));
  assert(check("i64 main() { bool[1] a = {true}; a[0] = false; return 0; }"));
  assert(!check("i64 main() { i32[2] a = {1,2}; print(a[2]); return 0; }"));
  assert(!check("i64 main() { i32[2] a = {1,2}; print(a); return 0; }"));
  assert(!check("i64 main() { i32 a = 1; print(a[0]); return 0; }"));
  assert(!check("i64 main() { i32[2] a = {1,true}; return 0; }"));
  puts("Array semantic tests passed");
  return 0;
}
