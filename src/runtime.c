#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>

#include "../include/ultima_base.h"

void rt_print_i32(i32 value) {
  printf("%" PRId32 "\n", value);
}

void rt_print_i64(i64 value) {
  printf("%" PRId64 "\n", value);
}

void rt_print_u64(u64 value) {
  printf("%" PRIu64 "\n", value);
}

void rt_print_r32(r32 value) {
  printf("%.9g\n", (double)value);
}

void rt_print_r64(r64 value) {
  printf("%.17g\n", value);
}

void rt_print_char(i32 value) {
  putchar((unsigned char)value);
  putchar('\n');
}

void rt_print_str(const char* value) {
  puts(value);
}

void rt_print_bool(i32 value) {
  puts(value ? "true" : "false");
}

// Called from generated code when a signed division or remainder is invalid.
// Exit before execution reaches LLVM sdiv/srem, which otherwise has undefined behavior.
void rt_arithmetic_error(i32 reason) {
  if (reason == 1)
    fputs("runtime error: division by zero\n", stderr);
  else if (reason == 2)
    fputs("runtime error: signed division overflow\n", stderr);
  else if (reason == 4)
    fputs("runtime error: shift count out of range\n", stderr);
  else
    fputs("runtime error: floating-point cast out of range\n", stderr);
  exit(1);
}

// Never return: generated bounds checks end in unreachable after this call.
void rt_bounds_error(i64 index, i64 length) {
  fprintf(stderr, "runtime error: array index out of bounds (index %" PRId64 ", length %" PRId64 ")\n",
          index, length);
  exit(1);
}
