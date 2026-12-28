// Time only the compile-time evaluator via its existing profile observer.
#include "parser.h"
#include "semantic.h"
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static clock_t started, elapsed;
static u64 charged;
static unsigned evaluations;

static void observe(b8 begin, u64 steps) {
  if (begin) {
    started = clock();
  } else {
    elapsed += clock() - started;
    charged += steps;
    evaluations++;
  }
}

int main(int argc, char** argv) {
  unsigned mode = argc > 1 ? (unsigned)atoi(argv[1]) : 0;
  unsigned repeats = argc > 2 ? (unsigned)atoi(argv[2]) : 200;
  if (mode > 2 || !repeats)
    return 2;
  const char* sources[] = {
    "i32 fill() { i32[1] a = 7; return a[0]; } const RESULT = fill(); i64 main() { return 0; }",
    "i32 fill() { i32[16001] a = 7; return a[0]+a[8000]+a[16000]; } const RESULT = fill(); i64 main() { return 0; }",
    "struct Item alias Item { i32 x,y,z; } "
    "i32 fill() { Item value = {2,3,4}; Item[5001] a = value; return a[0].x+a[2500].y+a[5000].z; } "
    "const RESULT = fill(); i64 main() { return 0; }"
  };
  const u64 expected[] = {7, 21, 9};
  for (unsigned i = 0; i < repeats; i++) {
    struct Parser parser;
    struct CompilerArena storage = {0};
    parser_init(&parser, sources[mode]);
    struct Ast* program = parse_program(&parser);
    semantic_set_profile_observer(observe);
    b8 valid = semantic_analyze(program, &storage);
    semantic_set_profile_observer(NULL);
    if (valid)
      valid = program->function.program->globals->var_decl.value->comptime.bits == expected[mode];
    compiler_arena_dispose(&storage);
    parser_dispose(&parser);
    if (!valid)
      return 1;
  }
  printf("mode=%u repeats=%u evaluations=%u steps=%llu seconds=%.6f\n",
    mode, repeats, evaluations, (unsigned long long)charged, (double)elapsed / CLOCKS_PER_SEC);
  return 0;
}
