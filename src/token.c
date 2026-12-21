#include "token.h"

#include <stdlib.h>

void init_lexer(struct Lexer* l, const char* source) {
  l->source = source;
  l->file = diagnostic_source_file(source);
  l->start = source;
  l->current = source;
  l->line = 1;
  l->column = 1;
  l->token_line = 1;
  l->token_column = 1;
}

static bool is_at_end(struct Lexer* l) {
  return *l->current == '\0';
}

static char advance(struct Lexer* l) {
  char c = *l->current++;
  if (c == '\n') {
    l->line++;
    l->column = 1;
  } else {
    l->column++;
  }
  return c;
}

static char peek(struct Lexer* l) {
  return *l->current;
}

static char peek_next(struct Lexer* l) {
  if (is_at_end(l))
    return '\0';

  return l->current[1];
}

static void skip_whitespace(struct Lexer* l) {
  while (true) {
    char c = peek(l);

    if (c == ' ' || c == '\r' || c == '\t' || c == '\n')
      advance(l);
    else if (c == '/' && peek_next(l) == '/') {
      while (!is_at_end(l) && peek(l) != '\n')
        advance(l);
    } else
      break;
  }
}

static struct SourceSpan lexer_span(struct Lexer* l, int length) {
  return (struct SourceSpan){l->token_line, l->token_column, length, l->file, l->source};
}

static struct Token make_token(struct Lexer* l, enum TokenKind kind) {
  struct Token t;
  t.kind = kind;
  t.start = l->start;
  t.length = (int)(l->current - l->start);
  t.span = lexer_span(l, t.length > 0 ? t.length : 1);
  return t;
}

static bool match_keyword(const char* start, int length, const char* keyword) {
  return strlen(keyword) == (size_t)length && strncmp(start, keyword, length) == 0;
}

static struct Token identifier(struct Lexer* l) {
  while (isalnum(peek(l)) || peek(l) == '_')
    advance(l);

  int length = (int)(l->current - l->start);

  if (match_keyword(l->start, length, "i8"))
    return make_token(l, TOK_I8);
  if (match_keyword(l->start, length, "i16"))
    return make_token(l, TOK_I16);
  if (match_keyword(l->start, length, "u8"))
    return make_token(l, TOK_U8);
  if (match_keyword(l->start, length, "u16"))
    return make_token(l, TOK_U16);
  if (match_keyword(l->start, length, "u32"))
    return make_token(l, TOK_U32);
  if (match_keyword(l->start, length, "u64"))
    return make_token(l, TOK_U64);
  if (match_keyword(l->start, length, "usize"))
    return make_token(l, TOK_USIZE);
  if (match_keyword(l->start, length, "isize"))
    return make_token(l, TOK_ISIZE);
  if (match_keyword(l->start, length, "r32") || match_keyword(l->start, length, "f32"))
    return make_token(l, TOK_R32);
  if (match_keyword(l->start, length, "r64") || match_keyword(l->start, length, "f64"))
    return make_token(l, TOK_R64);
  if (match_keyword(l->start, length, "i32"))
    return make_token(l, TOK_I32);
  if (match_keyword(l->start, length, "i64"))
    return make_token(l, TOK_I64);
  if (match_keyword(l->start, length, "char"))
    return make_token(l, TOK_CHAR);
  if (match_keyword(l->start, length, "str"))
    return make_token(l, TOK_STR);
  if (match_keyword(l->start, length, "bool"))
    return make_token(l, TOK_BOOL);
  if (match_keyword(l->start, length, "void"))
    return make_token(l, TOK_VOID);
  if (match_keyword(l->start, length, "true"))
    return make_token(l, TOK_TRUE);
  if (match_keyword(l->start, length, "null"))
    return make_token(l, TOK_NULL);
  if (match_keyword(l->start, length, "false"))
    return make_token(l, TOK_FALSE);
  if (match_keyword(l->start, length, "if"))
    return make_token(l, TOK_IF);
  if (match_keyword(l->start, length, "else"))
    return make_token(l, TOK_ELSE);
  if (match_keyword(l->start, length, "while"))
    return make_token(l, TOK_WHILE);
  if (match_keyword(l->start, length, "for"))
    return make_token(l, TOK_FOR);
  if (match_keyword(l->start, length, "break"))
    return make_token(l, TOK_BREAK);
  if (match_keyword(l->start, length, "continue"))
    return make_token(l, TOK_CONTINUE);
  if (match_keyword(l->start, length, "return"))
    return make_token(l, TOK_RETURN);
  if (match_keyword(l->start, length, "struct"))
    return make_token(l, TOK_STRUCT);
  if (match_keyword(l->start, length, "global"))
    return make_token(l, TOK_GLOBAL);
  if (match_keyword(l->start, length, "internal"))
    return make_token(l, TOK_INTERNAL);
  if (match_keyword(l->start, length, "persist"))
    return make_token(l, TOK_PERSIST);
  if (match_keyword(l->start, length, "const"))
    return make_token(l, TOK_CONST);
  if (match_keyword(l->start, length, "comptime"))
    return make_token(l, TOK_COMPTIME);
  if (match_keyword(l->start, length, "extern"))
    return make_token(l, TOK_EXTERN);
  if (match_keyword(l->start, length, "alias"))
    return make_token(l, TOK_ALIAS);

  return make_token(l, TOK_IDENT);
}

static struct Token number(struct Lexer* l, bool leading_dot) {
  bool floating = leading_dot;
  while (isdigit((unsigned char)peek(l)))
    advance(l);

  if (!leading_dot && peek(l) == '.') {
    floating = true;
    advance(l);
    while (isdigit((unsigned char)peek(l)))
      advance(l);
  }

  if (peek(l) == 'e' || peek(l) == 'E') {
    floating = true;
    advance(l);
    if (peek(l) == '+' || peek(l) == '-') advance(l);
    if (!isdigit((unsigned char)peek(l))) {
      diagnostic_error(lexer_span(l, (int)(l->current - l->start)), "Invalid floating-point exponent");
      exit(1);
    }
    while (isdigit((unsigned char)peek(l))) advance(l);
  }

  return make_token(l, floating ? TOK_FLOAT : TOK_INT);
}

struct Token next_token(struct Lexer* l) {
  skip_whitespace(l);
  l->start = l->current;
  l->token_line = l->line;
  l->token_column = l->column;

  if (is_at_end(l))
    return make_token(l, TOK_EOF);

  char c = advance(l);

  if (isalpha(c) || c == '_')
    return identifier(l);
  if (isdigit((unsigned char)c))
    return number(l, false);
  if (c == '.' && isdigit((unsigned char)peek(l)))
    return number(l, true);

  // Preserve escapes while scanning; the parser decodes their contents.
  if (c == '\"' || c == '\'') {
    char quote = c;
    while (!is_at_end(l) && peek(l) != quote) {
      if (peek(l) == '\n' || peek(l) == '\r') {
        diagnostic_error(lexer_span(l, (int)(l->current - l->start)), "Unterminated quoted literal");
        exit(1);
      }
      if (peek(l) == '\\') {
        advance(l);
        if (is_at_end(l) || peek(l) == '\n' || peek(l) == '\r') {
          diagnostic_error(lexer_span(l, (int)(l->current - l->start)), "Unterminated escape sequence");
          exit(1);
        }
      }
      advance(l);
    }
    if (is_at_end(l)) {
      diagnostic_error(lexer_span(l, (int)(l->current - l->start)), "Unterminated quoted literal");
      exit(1);
    }
    advance(l);
    return make_token(l, quote == '\"' ? TOK_STRING_LITERAL : TOK_CHAR_LITERAL);
  }

  switch (c) {
    case '@': return make_token(l, TOK_AT);
    case '(': {
      return make_token(l, TOK_LPAREN);
    }

    case ')': {
      return make_token(l, TOK_RPAREN);
    }

    case '{': {
      return make_token(l, TOK_LBRACE);
    }

    case '[': {
      return make_token(l, TOK_LBRACKET);
    }

    case ']': {
      return make_token(l, TOK_RBRACKET);
    }

    case '}': {
      return make_token(l, TOK_RBRACE);
    }

    case ';': {
      return make_token(l, TOK_SEMI);
    }

    case ',': {
      return make_token(l, TOK_COMMA);
    }

    case '.': {
      return make_token(l, TOK_DOT);
    }

    case '=': {
      if (peek(l) == '=') {
        advance(l);
        return make_token(l, TOK_EQUAL_EQUAL);
      }
      return make_token(l, TOK_EQUAL);
    }

    case '!': {
      if (peek(l) == '=') {
        advance(l);
        return make_token(l, TOK_BANG_EQUAL);
      }
      return make_token(l, TOK_BANG);
    }

    case '&': {
      if (peek(l) == '&') {
        advance(l);
        return make_token(l, TOK_AND_AND);
      }
      if (peek(l) == '=') { advance(l); return make_token(l, TOK_AND_EQUAL); }
      return make_token(l, TOK_AMPERSAND);
    }

    case '|': {
      if (peek(l) == '|') {
        advance(l);
        return make_token(l, TOK_OR_OR);
      }
      if (peek(l) == '=') { advance(l); return make_token(l, TOK_OR_EQUAL); }
      return make_token(l, TOK_PIPE);
    }

    case '^': {
      if (peek(l) == '=') { advance(l); return make_token(l, TOK_XOR_EQUAL); }
      return make_token(l, TOK_CARET);
    }

    case '~': return make_token(l, TOK_TILDE);

    case '<': {
      if (peek(l) == '<') {
        advance(l);
        if (peek(l) == '=') { advance(l); return make_token(l, TOK_SHIFT_LEFT_EQUAL); }
        return make_token(l, TOK_SHIFT_LEFT);
      }
      if (peek(l) == '=') {
        advance(l);
        return make_token(l, TOK_LESS_EQUAL);
      }
      return make_token(l, TOK_LESS);
    }

    case '>': {
      if (peek(l) == '>') {
        advance(l);
        if (peek(l) == '=') { advance(l); return make_token(l, TOK_SHIFT_RIGHT_EQUAL); }
        return make_token(l, TOK_SHIFT_RIGHT);
      }
      if (peek(l) == '=') {
        advance(l);
        return make_token(l, TOK_GREATER_EQUAL);
      }
      return make_token(l, TOK_GREATER);
    }

    case '+': {
      if (peek(l) == '+') {
        advance(l);
        return make_token(l, TOK_PLUS_PLUS);
      }
      if (peek(l) == '=') {
        advance(l);
        return make_token(l, TOK_PLUS_EQUAL);
      }
      return make_token(l, TOK_PLUS);
    }

    case '-': {
      if (peek(l) == '>') {
        advance(l);
        return make_token(l, TOK_ARROW);
      }
      if (peek(l) == '-') {
        advance(l);
        return make_token(l, TOK_MINUS_MINUS);
      }
      if (peek(l) == '=') {
        advance(l);
        return make_token(l, TOK_MINUS_EQUAL);
      }
      return make_token(l, TOK_MINUS);
    }

    case '*': {
      if (peek(l) == '=') {
        advance(l);
        return make_token(l, TOK_STAR_EQUAL);
      }
      return make_token(l, TOK_STAR);
    }

    case '/': {
      if (peek(l) == '=') {
        advance(l);
        return make_token(l, TOK_SLASH_EQUAL);
      }
      return make_token(l, TOK_SLASH);
    }

    case '%': {
      if (peek(l) == '=') {
        advance(l);
        return make_token(l, TOK_PERCENT_EQUAL);
      }
      return make_token(l, TOK_PERCENT);
    }
  }

  diagnostic_error(lexer_span(l, 1),
                   "Unexpected character: %c", c);
  exit(1);
}