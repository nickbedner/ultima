// Semantic-only benchmark: parse a fresh AST before every timed analysis.
#include "parser.h"
#include "semantic.h"
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

int main(int argc, char** argv) {
  unsigned mode = argc > 1 ? (unsigned)atoi(argv[1]) : 0;
  unsigned repeats = argc > 2 ? (unsigned)atoi(argv[2]) : 40;
  if (mode > 2 || !repeats)
    return 2;
  const unsigned alias_counts[] = {0, 12, 256};
  const size_t capacity = 512 * 1024;
  char* source = malloc(capacity);
  if (!source)
    return 1;
  size_t used = 0;
  for (unsigned i = 0; i < alias_counts[mode]; i++) {
    int n = snprintf(source + used, capacity - used,
      "alias i32 ScalarAliasWithLongName%u;\n", i);
    if (n < 0 || (size_t)n >= capacity - used) {
      free(source);
      return 1;
    }
    used += (size_t)n;
  }
  if (mode == 2) {
    int n = snprintf(source + used, capacity - used,
      "enum State : u32 { A, B } alias State Status;\n");
    if (n < 0 || (size_t)n >= capacity - used) {
      free(source);
      return 1;
    }
    used += (size_t)n;
  }
  int n = snprintf(source + used, capacity - used,
    "i32 helper(i32 a) { return a + 1; }\n");
  if (n < 0 || (size_t)n >= capacity - used) {
    free(source);
    return 1;
  }
  used += (size_t)n;
  for (unsigned i = 0; i < 1000; i++) {
    n = snprintf(source + used, capacity - used,
      "i32 fn_%u(i32 input) { %s accumulator = input; i32 b = helper(accumulator); "
      "i32 c = helper(b); accumulator += c; return helper(accumulator); }\n",
      i, mode ? "ScalarAliasWithLongName0" : "i32");
    if (n < 0 || (size_t)n >= capacity - used) {
      free(source);
      return 1;
    }
    used += (size_t)n;
  }
  clock_t elapsed = 0;
  for (unsigned i = 0; i < repeats; i++) {
    struct Parser parser;
    struct CompilerArena storage = {0};
    parser_init(&parser, source);
    struct Ast* program = parse_program(&parser);
    clock_t start = clock();
    b8 valid = semantic_analyze_unit(program, FALSE, &storage);
    elapsed += clock() - start;
    compiler_arena_dispose(&storage);
    parser_dispose(&parser);
    if (!valid) {
      free(source);
      return 1;
    }
  }
  printf("mode=%u aliases=%u bytes=%zu repeats=%u seconds=%.6f\n",
    mode, alias_counts[mode] + (mode == 2), used, repeats,
    (double)elapsed / CLOCKS_PER_SEC);
  free(source);
  return 0;
}
