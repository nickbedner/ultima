#include "token.h"

int main(void) {
  const char* source = "= == != < <= > >=";

  struct Lexer lexer;
  init_lexer(&lexer, source);

  struct Token token;

  do {
    token = next_token(&lexer);

    if (token.kind != TOK_EOF)
      printf("%.*s -> %d\n", token.length, token.start, token.kind);

  } while (token.kind != TOK_EOF);

  return 0;
}
