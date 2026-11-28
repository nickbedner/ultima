#include <stdio.h>
#include <string.h>

#include "token.h"

int main(void) {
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
      fprintf(stderr, "Token %d: expected %d, got %d\n", i,
              expected[i], token.kind);
      return 1;
    }
  }

  puts("Lexer tests passed");
  return 0;
}
