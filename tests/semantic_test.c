#include <assert.h>
#include <stdio.h>

#include "parser.h"
#include "semantic.h"

static void check_program(const char* source, b8 expected) {
  struct Parser parser;
  parser_init(&parser, source);
  struct Ast* program = parse_program(&parser);
  b8 actual = semantic_analyze(program);
  assert(actual == expected);
}

int main(void) {
  // Forward calls, recursion, function parameters and lexical scopes.
  check_program(
    "i64 main() { i32 x = twice(5); print(x); return 0; }"
    "i32 twice(i32 value) { return value * 2; }", TRUE);
  check_program(
    "i32 factorial(i32 n) { if (n <= 1) return 1; "
    "return n * factorial(n - 1); }"
    "i64 main() { print(factorial(5)); return 0; }", TRUE);
  check_program(
    "i64 main() { i32 i = 0; while (i < 5) {"
    "i32 shadow = i; if (shadow > 3) break; i++; } "
    "return 0; }", TRUE);
  check_program(
    "i64 main() { i32 n = 2; { i64 n = 50; print(n); }"
    "print(n); return 0; }", TRUE);
  check_program(
    "bool positive(i64 n) { return n > 0; }"
    "i64 main() { bool value = positive(30);"
    "if (value) print(1); return 0; }", TRUE);
  // The analyzer checks unreachable statements, even if codegen skips them.
  check_program(
    "i64 main() { return 0; i32 unused = 7; unused++; }", TRUE);

  check_program("i32 helper() { return 1; }", FALSE); // missing main
  check_program("i64 main() { return 0; } i64 main() { return 0; }", FALSE);
  check_program("i32 main() { return 0; }", FALSE);
  check_program("i64 main() { i32 x = true; return 0; }", FALSE);
  check_program("i64 main() { bool x = 1; return 0; }", FALSE);
  check_program("i64 main() { print(missing); return 0; }", FALSE);
  check_program("i64 main() { i32 x = 1; i32 x = 2; return 0; }", FALSE);
  check_program("i64 main() { { i32 x = 1; } print(x); return 0; }", FALSE);
  check_program("i64 main() { return 0; print(missing); }", FALSE);
  check_program("i64 main() { return 0; i32 bad = true; }", FALSE);
  check_program("i64 main() { return 0; if (1) print(1); }", FALSE);
  check_program("i64 main() { return 0; bool flag = false; flag++; }", FALSE);
  check_program("i64 main() { nope(1); return 0; }", FALSE);
  check_program("i32 f(i32 x) { return x; }"
                "i64 main() { print(f()); return 0; }", FALSE);
  check_program("i32 f(i32 x) { return x; }"
                "i64 main() { print(f(true)); return 0; }", FALSE);
  check_program("i64 main() { bool x = true == 2; return 0; }", FALSE);
  check_program("i64 main() { while (1) print(1); return 0; }", FALSE);
  check_program("i64 main() { for (i32 i = 0; 5; i++) print(i); return 0; }", FALSE);
  check_program("i64 main() { i64 x = 5000000000; i32 y = x; return 0; }", FALSE);
  check_program("i64 main() { i32 x = 5000000000; return 0; }", FALSE);
  check_program("i32 f(bool b) { if (b) return 1; }"
                "i64 main() { return 0; }", FALSE);
  check_program("i32 f() { return true; } i64 main() { return 0; }", FALSE);
  check_program("i64 main() { for (i32 i = 0; i < 3; i++) print(i);"
                "print(i); return 0; }", FALSE);
  check_program("i64 main() { if (true) i32 inside = 1;"
                "print(inside); return 0; }", FALSE);

  puts("semantic analyzer: valid and invalid AST cases verified");
  return 0;
}
