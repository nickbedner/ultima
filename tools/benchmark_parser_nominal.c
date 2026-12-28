// Standalone parser-only benchmark. Build with the same flags for both revisions.
#include "parser.h"
#include <assert.h>
#include <time.h>

int main(int argc, char** argv) {
  unsigned mode = argc > 1 ? (unsigned)atoi(argv[1]) : 0;
  unsigned repeats = argc > 2 ? (unsigned)atoi(argv[2]) : 60;
  if (mode > 2 || !repeats)
    return 2;
  // 1000 functions, each under 512 bytes, plus the declarations.
  const size_t capacity = 1000 * 512 + 1024;
  char* source = malloc(capacity);
  if (!source)
    return 1;
  size_t used = (size_t)snprintf(source, capacity,
    "alias i32 CounterValueWithLongName; enum State : u32 { A,B } callback i32 Callback(i32);\n");
  const char* bodies[] = {
    "CounterValueWithLongName accumulatorWithLongName = input; accumulatorWithLongName += input; accumulatorWithLongName += input; accumulatorWithLongName += input; return accumulatorWithLongName; }\n",
    "i32 a = input; a += input; a += input; return a; }\n",
    "State value = State.A; CounterValueWithLongName x = input; memory_order order = memory_order.RELAXED; return x; }\n"
  };
  for (unsigned i = 0; i < 1000; i++) {
    int n = snprintf(source + used, capacity - used, "i32 fn_%u(i32 input) { %s", i, bodies[mode]);
    if (n < 0 || (size_t)n >= capacity - used) {
      free(source);
      return 1;
    }
    used += (size_t)n;
  }
  unsigned long long checksum = 0;
  clock_t start = clock();
  for (unsigned i = 0; i < repeats; i++) {
    struct Parser parser;
    parser_init(&parser, source);
    struct Ast* function = parse_program(&parser);
    for (; function; function = function->function.next) {
      checksum += (unsigned)function->function.body->block.count;
    }
    parser_dispose(&parser);
  }
  double seconds = (double)(clock() - start) / CLOCKS_PER_SEC;
  printf("mode=%u bytes=%zu repeats=%u checksum=%llu seconds=%.6f\n",
    mode, used, repeats, checksum, seconds);
  free(source);
  return checksum == (unsigned long long)repeats * 1000 * (mode == 0 ? 5 : 4) ? 0 : 1;
}
