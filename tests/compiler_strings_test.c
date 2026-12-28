#undef NDEBUG
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "parser.h"
#include "compiler_hash.h"

static void hash_test(void) {
  const char bytes[] = {'a', 0, (char)0xff, 'z'};
  assert(compiler_hash_bytes("", 0) == UINT64_C(0xcbf29ce484222325));
  assert(compiler_hash_name("hello") == UINT64_C(0xa430d84680aabd0b));
  assert(compiler_hash_bytes("hello!", 5) == compiler_hash_name("hello"));
  assert(compiler_hash_bytes(bytes, sizeof(bytes)) == UINT64_C(0xa9d4ef820c0b1761));
  assert(compiler_hash_name(bytes) == compiler_hash_bytes(bytes, 1));
  char name[] = "hello";
  assert(compiler_name_equal(name, "hello"));
  assert(!compiler_name_equal(name, "Hello"));
}

static void pool_test(void) {
  struct CompilerArenaStats stats = {0};
  struct CompilerStrings strings = {.arena.stats = &stats}, other = {0};
  char input[] = "position_3";
  char* first = compiler_string_intern(&strings, input, strlen(input));
  assert(first && first != input);
  input[0] = 'x';
  assert(!strcmp(first, "position_3"));
  assert(compiler_string_intern(&strings, "position_3!", 10) == first);
  assert(compiler_string_intern(&strings, "Position_3", 10) != first);
  char* empty = compiler_string_intern(&strings, "", 0);
  assert(empty && *empty == 0 && compiler_string_intern(&strings, "x", 0) == empty);
  assert(!compiler_string_intern(&strings, "", SIZE_MAX));
  assert(!compiler_string_copy(&strings, "", SIZE_MAX));
  char* saved[4096];
  char name[64];
  for (unsigned i = 0; i < 4096; ++i) {
    int len = snprintf(name, sizeof(name), "symbol_%u", i);
    saved[i] = compiler_string_intern(&strings, name, (size_t)len);
    assert(saved[i] && !strcmp(saved[i], name));
  }
  for (unsigned i = 0; i < 4096; ++i) {
    int len = snprintf(name, sizeof(name), "symbol_%u", i);
    assert(compiler_string_intern(&strings, name, (size_t)len) == saved[i]);
  }
  assert(strings.count == 4099 && strings.requests == 8197);
  assert(strings.input_bytes > strings.unique_bytes);
  assert(compiler_string_intern(&strings, "position_3", 10) == first);
  assert(compiler_string_intern(&other, "position_3", 10) != first);
  char* copied = compiler_string_copy(&strings, first, 10);
  assert(copied != first && !strcmp(copied, first));
  assert(stats.blocks < 100 && stats.live_bytes > 0);
  compiler_strings_dispose(&strings);
  assert(!stats.live_bytes && !strings.entries && !strings.capacity);
  compiler_strings_dispose(&strings);
  compiler_strings_dispose(&other);
}

static void parser_test(void) {
  struct Parser parser;
  struct CompilerArenaStats stats = {0};
  parser_init(&parser, "u32 identity(u32 position) { u32 local = position; return local; } "
                       "str text() { str local = \"line\\n\"; return local; } "
                       "i64 main() { return 0; }");
  parser.strings.arena.stats = &stats;
  struct Ast* fn = parse_program(&parser);
  struct Ast* decl = fn->function.body->block.statements[0];
  assert(decl->var_decl.value->name == fn->function.parameters[0].name);
  struct Ast* text = fn->function.next->function.body->block.statements[0];
  assert(text->var_decl.name == decl->var_decl.name);
  assert(!strcmp(text->var_decl.value->string_value, "line\n"));
  assert(parser.strings.requests > parser.strings.count);
  parser_dispose(&parser);
  assert(!stats.live_bytes);
  parser_init(&parser, "i64 main() { return 0; }");
  assert(parse_program(&parser));
  parser_dispose(&parser);
}

int main(void) {
  hash_test();
  pool_test();
  parser_test();
  puts("Compiler string pool and parser lifetime passed");
  return 0;
}
