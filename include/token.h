#pragma once

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "diagnostic.h"
#include "compiler_arena.h"

enum TokenKind {
  TOK_INT,
  TOK_FLOAT,
  TOK_CHAR_LITERAL,
  TOK_STRING_LITERAL,
  TOK_IDENT,
  TOK_I32,
  TOK_I64,
  TOK_I8,
  TOK_I16,
  TOK_U8,
  TOK_U16,
  TOK_U32,
  TOK_U64,
  TOK_R32,
  TOK_R64,
  TOK_BOOL,
  TOK_VOID,
  TOK_CHAR,
  TOK_STR,
  TOK_TRUE,
  TOK_FALSE,
  TOK_NULL,
  TOK_IF,
  TOK_ELSE,
  TOK_WHILE,
  TOK_FOR,
  TOK_BREAK,
  TOK_CONTINUE,
  TOK_RETURN,
  TOK_STRUCT,
  TOK_UNION,
  TOK_ALIAS,
  TOK_LPAREN,
  TOK_RPAREN,
  TOK_LBRACE,
  TOK_RBRACE,
  TOK_LBRACKET,
  TOK_RBRACKET,
  TOK_SEMI,
  TOK_COMMA,
  TOK_DOT,
  TOK_RANGE, // Inclusive switch interval delimiter.
  TOK_ARROW,
  TOK_EQUAL,
  TOK_PLUS,
  TOK_MINUS,
  TOK_STAR,
  TOK_SLASH,
  TOK_PERCENT,
  TOK_PLUS_PLUS,
  TOK_MINUS_MINUS,
  TOK_PLUS_EQUAL,
  TOK_MINUS_EQUAL,
  TOK_STAR_EQUAL,
  TOK_SLASH_EQUAL,
  TOK_PERCENT_EQUAL,
  TOK_EQUAL_EQUAL,
  TOK_BANG_EQUAL,
  TOK_BANG,
  TOK_AMPERSAND,
  TOK_AND_AND,
  TOK_OR_OR,
  TOK_LESS,
  TOK_LESS_EQUAL,
  TOK_GREATER,
  TOK_GREATER_EQUAL,
  TOK_USIZE,
  TOK_ISIZE,
  TOK_PIPE,
  TOK_CARET,
  TOK_TILDE,
  TOK_SHIFT_LEFT,
  TOK_SHIFT_RIGHT,
  TOK_AND_EQUAL,
  TOK_OR_EQUAL,
  TOK_XOR_EQUAL,
  TOK_SHIFT_LEFT_EQUAL,
  TOK_SHIFT_RIGHT_EQUAL,
  TOK_GLOBAL,
  TOK_INTERNAL,
  TOK_PERSIST,
  TOK_THREAD_LOCAL,
  TOK_EXTERN,
  TOK_AT,
  TOK_COMPTIME,
  TOK_CONST,
  TOK_ENUM,
  TOK_COLON,
  TOK_SIMD,
  TOK_MASK,
  TOK_DOLLAR,
  TOK_HASH,
  TOK_SWITCH, TOK_CASE, TOK_DEFAULT,
  TOK_EOF
};

struct Token {
  enum TokenKind kind;
  const char* start;
  int length;
  struct SourceSpan span;
};

struct TokenCache;
struct TokenCacheStats {
  size_t hits, misses, writes;
};

struct Lexer {
  const char* start;
  const char* current;
  const char* source;
  const char* file;
  int line;
  int column;
  int token_line;
  int token_column;
  struct TokenCache* cache;
  size_t cache_index;
  bool asm_pending;
  unsigned asm_depth;
};

void init_lexer(struct Lexer* l, const char* source);
struct Token next_token(struct Lexer* l);
void token_cache_begin(struct Lexer* l, const char* directory, size_t source_length,
                       struct TokenCacheStats* stats, struct CompilerArena* arena);
void token_cache_end(struct Lexer* l);
