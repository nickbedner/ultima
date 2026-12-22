#include <assert.h>
#include <stdio.h>
#include "parser.h"
#include "semantic.h"

static int valid(const char* source) {
  struct Parser parser;
  parser_init(&parser, source);
  struct CompilerArena storage = {0};
  b8 actual = semantic_analyze(parse_program(&parser), &storage);
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
  return actual;
}

int main(void) {
  assert(valid("struct S { i32 x; }; i64 main(){ struct S s = {1}; s.x = 2; print(s.x); return 0; }"));
  assert(valid("i64 main(){ struct S s = {1}; return 0; } struct S { i32 x; };"));
  assert(!valid("struct S { i32 x; }; i64 main(){ struct S s = {true}; return 0; }"));
  assert(!valid("struct S { i32 x; }; i64 main(){ struct S s = {1}; print(s.other); return 0; }"));
  assert(!valid("struct S { i32 x; }; i64 main(){ struct S s = {1}; print(s); return 0; }"));
  assert(!valid("struct S { i32 x; }; i64 main(){ S s = {1}; return 0; }"));
  assert(valid("struct S alias S { i32 x; }; i64 main(){ S s = {1}; struct S t = {2}; return 0; }"));
  assert(valid("struct S alias Renamed { i32 x; }; i64 main(){ Renamed s = {1}; struct S t = {2}; return 0; }"));
  assert(!valid("struct S alias Renamed { i32 x; }; i64 main(){ S s = {1}; return 0; }"));
  assert(valid("struct S alias S { i32 x; }; S copy(S s){ return s; } i64 main(){ S a={1}; S b=copy(a); a=b; return 0; }"));
  assert(valid("struct S { i32 x; }; struct S copy(struct S s){ return s; } i64 main(){ struct S a={1}; struct S b=copy(a); return 0; }"));
  assert(!valid("struct S alias S { i32 x; }; struct T alias T { i32 x; }; i64 main(){ S s={1}; T t={2}; s=t; return 0; }"));
  assert(valid("struct P alias P { i32 x; }; struct H alias H { P p; }; i64 main(){ H h={{1}}; h.p.x=3; print(h.p.x); return 0; }"));
  assert(valid("struct P alias P { i32 x; }; i64 main(){ P[2] a={{1},{2}}; print(a[1].x); return 0; }"));
  assert(!valid("struct P alias P { P p; }; i64 main(){ return 0; }"));
  puts("Struct semantic tests passed");
  return 0;
}
