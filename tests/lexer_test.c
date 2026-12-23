#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "token.h"

static int check_token(struct Lexer* lexer, enum TokenKind kind, const char* spelling,
                       int line, int column) {
  struct Token token = next_token(lexer);
  int length = (int)strlen(spelling);
  if (token.kind != kind || token.length != length ||
      memcmp(token.start, spelling, length) || token.span.line != line ||
      token.span.column != column || token.span.length != (length ? length : 1) ||
      token.span.source != lexer->source || token.start != lexer->current - length ||
      token.span.file != lexer->file) {
    fprintf(stderr, "Expected token %d '%s' at %d:%d, got %d '%.*s' at %d:%d\n",
            kind, spelling, line, column, token.kind, token.length, token.start,
            token.span.line, token.span.column);
    return 0;
  }
  return 1;
}

static int test_keywords(void) {
  static const struct { const char* spelling; enum TokenKind kind; } cases[] = {
    {"i8", TOK_I8}, {"i16", TOK_I16}, {"i32", TOK_I32}, {"i64", TOK_I64},
    {"u8", TOK_U8}, {"u16", TOK_U16}, {"u32", TOK_U32}, {"u64", TOK_U64},
    {"usize", TOK_USIZE}, {"isize", TOK_ISIZE}, {"r32", TOK_R32}, {"f32", TOK_R32},
    {"r64", TOK_R64}, {"f64", TOK_R64}, {"char", TOK_CHAR}, {"str", TOK_STR},
    {"bool", TOK_BOOL}, {"void", TOK_VOID}, {"true", TOK_TRUE}, {"false", TOK_FALSE},
    {"null", TOK_NULL}, {"if", TOK_IF}, {"else", TOK_ELSE}, {"while", TOK_WHILE},
    {"for", TOK_FOR}, {"switch", TOK_SWITCH}, {"case", TOK_CASE}, {"default", TOK_DEFAULT}, {"break", TOK_BREAK}, {"continue", TOK_CONTINUE}, {"return", TOK_RETURN},
    {"mask", TOK_MASK}, {"simd", TOK_SIMD}, {"vector", TOK_IDENT}, {"enum", TOK_ENUM}, {"union", TOK_UNION},
    {"struct", TOK_STRUCT}, {"global", TOK_GLOBAL}, {"internal", TOK_INTERNAL},
    {"thread_local", TOK_THREAD_LOCAL}, {"persist", TOK_PERSIST}, {"const", TOK_CONST},
    {"comptime", TOK_COMPTIME}, {"extern", TOK_EXTERN}, {"alias", TOK_ALIAS}
  };
  for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
    struct Lexer lexer;
    // Exact-size allocation: a fixed-width comparison must not overread.
    size_t n = strlen(cases[i].spelling);
    char* source = malloc(n + 1);
    if (!source) return 0;
    memcpy(source, cases[i].spelling, n + 1);
    init_lexer(&lexer, source);
    int ok = check_token(&lexer, cases[i].kind, source, 1, 1) &&
             check_token(&lexer, TOK_EOF, "", 1, (int)n + 1);
    free(source);
    if (!ok) return 0;
    char near[64];
    snprintf(near, sizeof(near), "%s_", cases[i].spelling);
    init_lexer(&lexer, near);
    if (!check_token(&lexer, TOK_IDENT, near, 1, 1)) return 0;
    snprintf(near, sizeof(near), "_%s", cases[i].spelling);
    init_lexer(&lexer, near);
    if (!check_token(&lexer, TOK_IDENT, near, 1, 1)) return 0;
    strcpy(near, cases[i].spelling);
    near[n - 1] = 'X';
    init_lexer(&lexer, near);
    if (!check_token(&lexer, TOK_IDENT, near, 1, 1)) return 0;
  }
  return 1;
}

static int test_spans(void) {
  const char* source = " \t// ignored\r\n\tfoo_123  1.25e-12 .5 2. 42\r\n"
                       "\nasm { $ # { } } \"a\\\"b\" '\\n' / // tail";
  struct Lexer lexer;
  diagnostic_set_source("lexer-fixture.ult", source);
  init_lexer(&lexer, source);
  if (!check_token(&lexer, TOK_IDENT, "foo_123", 2, 2) ||
      !check_token(&lexer, TOK_FLOAT, "1.25e-12", 2, 11) ||
      !check_token(&lexer, TOK_FLOAT, ".5", 2, 20) ||
      !check_token(&lexer, TOK_FLOAT, "2.", 2, 23) ||
      !check_token(&lexer, TOK_INT, "42", 2, 26) ||
      !check_token(&lexer, TOK_IDENT, "asm", 4, 1)) return 0;
  struct Lexer lookahead = lexer;
  if (!check_token(&lookahead, TOK_LBRACE, "{", 4, 5) || lookahead.asm_depth != 1 || lexer.asm_depth != 0 ||
      !check_token(&lexer, TOK_LBRACE, "{", 4, 5) ||
      !check_token(&lexer, TOK_DOLLAR, "$", 4, 7) ||
      !check_token(&lexer, TOK_HASH, "#", 4, 9) ||
      !check_token(&lexer, TOK_LBRACE, "{", 4, 11) ||
      !check_token(&lexer, TOK_RBRACE, "}", 4, 13) ||
      !check_token(&lexer, TOK_RBRACE, "}", 4, 15) || lexer.asm_depth != 0 ||
      !check_token(&lexer, TOK_STRING_LITERAL, "\"a\\\"b\"", 4, 17) ||
      !check_token(&lexer, TOK_CHAR_LITERAL, "'\\n'", 4, 24) ||
      !check_token(&lexer, TOK_SLASH, "/", 4, 29) ||
      !check_token(&lexer, TOK_EOF, "", 4, 38) ||
      !check_token(&lexer, TOK_EOF, "", 4, 38)) return 0;
  // CR is whitespace, not a line break; comments terminate only at LF or NUL.
  init_lexer(&lexer, "\r\tA\rB//x\rC\nD");
  return check_token(&lexer, TOK_IDENT, "A", 1, 3) &&
         check_token(&lexer, TOK_IDENT, "B", 1, 5) &&
         check_token(&lexer, TOK_IDENT, "D", 2, 1) &&
         check_token(&lexer, TOK_EOF, "", 2, 2);
}

// Standalone lexer-only benchmark. The checksum makes token-stream changes
// visible when comparing independently compiled baseline and optimized binaries.
static int benchmark(const char* path, int repeats) {
  FILE* file = fopen(path, "rb");
  if (!file) return 1;
  if (fseek(file, 0, SEEK_END)) { fclose(file); return 1; }
  long size = ftell(file);
  if (size <= 0 || size > 100000000 || fseek(file, 0, SEEK_SET)) { fclose(file); return 1; }
  char* source = malloc((size_t)size + 1);
  if (!source) { fclose(file); return 1; }
  size_t read = fread(source, 1, (size_t)size, file);
  fclose(file);
  if (read != (size_t)size || memchr(source, 0, read)) { free(source); return 1; }
  source[read] = 0;
  unsigned long long checksum = 0, count = 0;
  clock_t start = clock();
  for (int i = 0; i < repeats; ++i) {
    struct Lexer lexer;
    init_lexer(&lexer, source);
    for (;;) {
      struct Token t = next_token(&lexer);
      checksum += (unsigned)t.kind + (unsigned)t.length + (unsigned)t.span.column + (unsigned)t.span.line;
      ++count;
      if (t.kind == TOK_EOF) break;
    }
  }
  double elapsed = (double)(clock() - start) / CLOCKS_PER_SEC;
  printf("bytes=%llu tokens=%llu checksum=%llu seconds=%.6f MiB/s=%.2f\n",
         (unsigned long long)read * (unsigned)repeats, count, checksum, elapsed,
         elapsed > 0 ? (double)read * repeats / (1024.0 * 1024.0 * elapsed) : 0.0);
  free(source);
  return 0;
}

int main(int argc, char** argv) {
  if (argc == 4 && !strcmp(argv[1], "--benchmark")) {
    char* end;
    long repeats = strtol(argv[3], &end, 10);
    if (*end || repeats < 1 || repeats > 100000) return 1;
    return benchmark(argv[2], (int)repeats);
  }
  if (argc != 1) return 1;
  const char* source = "= == != < <= > >= + * // ignored\n 42";
  const enum TokenKind expected[] = {
    TOK_EQUAL, TOK_EQUAL_EQUAL, TOK_BANG_EQUAL,
    TOK_LESS, TOK_LESS_EQUAL, TOK_GREATER, TOK_GREATER_EQUAL,
    TOK_PLUS, TOK_STAR, TOK_INT, TOK_EOF
  };
  struct Lexer lexer;
  init_lexer(&lexer, source);
  for (int i = 0; i < (int)(sizeof(expected) / sizeof(expected[0])); i++) {
    struct Token token = next_token(&lexer);
    if (token.kind != expected[i]) {
      fprintf(stderr, "Token %d: expected %d, got %d\n", i, expected[i], token.kind);
      return 1;
    }
  }
  if (!test_keywords() || !test_spans()) return 1;
  puts("Lexer tests passed");
  return 0;
}
