#pragma once

#include <ctype.h>
#include <stdio.h>
#include <string.h>

enum TokenKind {
  TOK_INT,
  TOK_IDENT,
  TOK_I32,
  TOK_I64,
  TOK_RETURN,
  TOK_LPAREN,
  TOK_RPAREN,
  TOK_LBRACE,
  TOK_RBRACE,
  TOK_SEMI,
  TOK_EQUAL,
  TOK_PLUS,
  TOK_STAR,
  TOK_EQUAL_EQUAL,
  TOK_BANG_EQUAL,
  TOK_LESS,
  TOK_LESS_EQUAL,
  TOK_GREATER,
  TOK_GREATER_EQUAL,
  TOK_EOF
};

struct Token {
  enum TokenKind kind;
  const char* start;
  int length;
};

struct Lexer {
  const char* start;
  const char* current;
};

void init_lexer(struct Lexer* l, const char* source);
struct Token next_token(struct Lexer* l);
