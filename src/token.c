#include "token.h"

#include <stdlib.h>
#include <limits.h>
#include <errno.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

#ifndef ULTIMA_LEXER_VERSION
#define ULTIMA_LEXER_VERSION "unversioned"
#endif

void init_lexer(struct Lexer* l, const char* source) {
  l->source = source;
  l->file = diagnostic_source_file(source);
  l->start = source;
  l->current = source;
  l->line = 1;
  l->column = 1;
  l->token_line = 1;
  l->token_column = 1;
  l->cache = NULL;
  l->cache_index = 0;
  l->asm_pending = false;
  l->asm_depth = 0;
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
  if (match_keyword(l->start, length, "mask"))
    return make_token(l, TOK_MASK);
  if (match_keyword(l->start, length, "vector"))
    return make_token(l, TOK_VECTOR);
  if (match_keyword(l->start, length, "enum"))
    return make_token(l, TOK_ENUM);
  if (match_keyword(l->start, length, "union"))
    return make_token(l, TOK_UNION);
  if (match_keyword(l->start, length, "struct"))
    return make_token(l, TOK_STRUCT);
  if (match_keyword(l->start, length, "global"))
    return make_token(l, TOK_GLOBAL);
  if (match_keyword(l->start, length, "internal"))
    return make_token(l, TOK_INTERNAL);
  if (match_keyword(l->start, length, "thread_local"))
    return make_token(l, TOK_THREAD_LOCAL);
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

static struct Token lex_token(struct Lexer* l) {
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
    case '$': if (l->asm_depth) return make_token(l, TOK_DOLLAR); break;
    case '#': if (l->asm_depth) return make_token(l, TOK_HASH); break;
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

    case ':': return make_token(l, TOK_COLON);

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

#define TOKEN_CACHE_MAX_SOURCE (16u * 1024u * 1024u)
#define TOKEN_CACHE_MAX_TOKENS (2u * 1024u * 1024u)

struct CachedToken {
  uint32_t kind, offset, length, line, column;
};

struct TokenCache {
  struct CachedToken* tokens;
  size_t count, capacity, source_length;
  char* path;
  bool loaded, failed;
  struct TokenCacheStats* stats;
  struct CompilerArena* arena;
  struct CompilerArenaMark mark;
};

static const char cache_magic[] = "ULTIMA-TOKENS-1:" ULTIMA_LEXER_VERSION;

static uint64_t cache_hash(const void* data, size_t length) {
  const unsigned char* bytes = data;
  uint64_t hash = UINT64_C(14695981039346656037);
  while (length >= sizeof(uint64_t)) {
    uint64_t word;
    memcpy(&word, bytes, sizeof(word));
    hash ^= word;
    hash *= UINT64_C(1099511628211);
    bytes += sizeof(word);
    length -= sizeof(word);
  }
  while (length--) {
    hash ^= *bytes++;
    hash *= UINT64_C(1099511628211);
  }
  return hash;
}

static bool cache_read(struct TokenCache* cache, const char* source) {
  FILE* file = fopen(cache->path, "rb");
  if (!file) return false;
  char magic[sizeof(cache_magic)];
  uint64_t source_length, count, checksum;
  struct CompilerArenaMark mark = compiler_arena_mark(cache->arena);
  struct CachedToken* tokens = NULL;
  bool ok = false;
  if (fread(magic, sizeof(magic), 1, file) != 1 || memcmp(magic, cache_magic, sizeof(magic)) ||
      fread(&source_length, sizeof(source_length), 1, file) != 1 || source_length != cache->source_length ||
      fread(&count, sizeof(count), 1, file) != 1 || !count || count > TOKEN_CACHE_MAX_TOKENS || count > source_length + 1 ||
      fread(&checksum, sizeof(checksum), 1, file) != 1) goto done;
  char chunk[8192];
  for (size_t offset = 0; offset < cache->source_length;) {
    size_t n = cache->source_length - offset;
    if (n > sizeof(chunk)) n = sizeof(chunk);
    if (fread(chunk, 1, n, file) != n || memcmp(chunk, source + offset, n)) goto done;
    offset += n;
  }
  tokens = compiler_arena_alloc(cache->arena, (size_t)count * sizeof(*tokens), FALSE);
  if (!tokens || fread(tokens, sizeof(*tokens), (size_t)count, file) != count ||
      fgetc(file) != EOF || ferror(file) || cache_hash(tokens, (size_t)count * sizeof(*tokens)) != checksum) goto done;
  uint32_t end = 0;
  for (size_t i = 0; i < (size_t)count; i++) {
    struct CachedToken t = tokens[i];
    if (t.kind > TOK_EOF || t.offset < end || t.offset > source_length ||
        t.length > source_length - t.offset || !t.line || !t.column ||
        t.line > source_length + 1 || t.column > source_length + 1 ||
        (i + 1 == count ? (t.kind != TOK_EOF || t.length || t.offset != source_length)
                        : (t.kind == TOK_EOF || !t.length))) goto done;
    end = t.offset + t.length;
  }
  cache->tokens = tokens;
  cache->count = cache->capacity = (size_t)count;
  cache->loaded = true;
  tokens = NULL;
  ok = true;
done:
  if (!ok && tokens) compiler_arena_rewind(cache->arena, mark);
  fclose(file);
  return ok;
}

void token_cache_begin(struct Lexer* l, const char* directory, size_t source_length,
                       struct TokenCacheStats* stats, struct CompilerArena* arena) {
  if (!*directory || source_length > TOKEN_CACHE_MAX_SOURCE ||
      strcmp(ULTIMA_LEXER_VERSION, "unversioned") == 0) return;
  size_t length = strlen(directory);
  if (length > SIZE_MAX - 100) return;
  struct CompilerArenaMark mark = compiler_arena_mark(arena);
  struct TokenCache* cache = compiler_arena_alloc(arena, sizeof(*cache), TRUE);
  if (!cache) return;
  cache->arena = arena;
  cache->mark = mark;
  cache->path = compiler_arena_alloc(arena, length + 100, FALSE);
  if (!cache->path) { compiler_arena_rewind(arena, mark); return; }
  snprintf(cache->path, length + 100, "%s/ultima-tokens-%.16s-%016llx.cache", directory,
           ULTIMA_LEXER_VERSION, (unsigned long long)cache_hash(l->source, source_length));
  cache->source_length = source_length;
  cache->stats = stats;
  if (cache_read(cache, l->source)) stats->hits++;
  else stats->misses++;
  l->cache = cache;
}

static bool cache_write(struct TokenCache* cache, const char* source) {
  size_t length = strlen(cache->path);
  if (length > SIZE_MAX - 64) return false;
  char* temp = compiler_arena_alloc(cache->arena, length + 64, FALSE);
  if (!temp) return false;
#ifdef _WIN32
  unsigned long pid = GetCurrentProcessId();
#else
  unsigned long pid = (unsigned long)getpid();
#endif
  FILE* file = NULL;
  for (unsigned i = 0; i < 100; i++) {
    snprintf(temp, length + 64, "%s.tmp.%lu.%u", cache->path, pid, i);
    file = fopen(temp, "wbx");
    if (file || errno != EEXIST) break;
  }
  if (!file) return false;
  uint64_t source_length = cache->source_length, count = cache->count;
  uint64_t checksum = cache_hash(cache->tokens, cache->count * sizeof(*cache->tokens));
  bool ok = fwrite(cache_magic, sizeof(cache_magic), 1, file) == 1 &&
            fwrite(&source_length, sizeof(source_length), 1, file) == 1 &&
            fwrite(&count, sizeof(count), 1, file) == 1 &&
            fwrite(&checksum, sizeof(checksum), 1, file) == 1 &&
            fwrite(source, 1, cache->source_length, file) == cache->source_length &&
            fwrite(cache->tokens, sizeof(*cache->tokens), cache->count, file) == cache->count;
  if (fclose(file)) ok = false;
  if (ok) {
#ifdef _WIN32
    ok = MoveFileExA(temp, cache->path, MOVEFILE_REPLACE_EXISTING) != 0;
#else
    ok = rename(temp, cache->path) == 0;
#endif
  }
  if (!ok) remove(temp);
  return ok;
}

void token_cache_end(struct Lexer* l) {
  struct TokenCache* cache = l->cache;
  if (!cache) return;
  if (!cache->loaded && !cache->failed && cache->count &&
      cache->tokens[cache->count - 1].kind == TOK_EOF && cache_write(cache, l->source))
    cache->stats->writes++;
  struct CompilerArena* arena = cache->arena;
  struct CompilerArenaMark mark = cache->mark;
  l->cache = NULL;
  compiler_arena_rewind(arena, mark);
}

static struct Token next_token_cached(struct Lexer* l) {
  struct TokenCache* cache = l->cache;
  if (!cache || cache->failed) return lex_token(l);
  if (l->cache_index < cache->count || (cache->count && cache->tokens[cache->count - 1].kind == TOK_EOF)) {
    size_t index = l->cache_index < cache->count ? l->cache_index++ : cache->count - 1;
    struct CachedToken t = cache->tokens[index];
    l->start = l->source + t.offset;
    l->current = l->start + t.length;
    l->token_line = l->line = (int)t.line;
    l->token_column = (int)t.column;
    l->column = (int)(t.column + t.length);
    return make_token(l, (enum TokenKind)t.kind);
  }
  struct Token token = lex_token(l);
  if (cache->count == cache->capacity) {
    size_t capacity = cache->capacity ? cache->capacity * 2 : 256;
    if (capacity > TOKEN_CACHE_MAX_TOKENS) { cache->failed = true; return token; }
    struct CachedToken* tokens = compiler_arena_alloc(cache->arena, capacity * sizeof(*tokens), FALSE);
    if (!tokens) { cache->failed = true; return token; }
    if (cache->count) memcpy(tokens, cache->tokens, cache->count * sizeof(*tokens));
    cache->tokens = tokens;
    cache->capacity = capacity;
  }
  cache->tokens[cache->count++] = (struct CachedToken){token.kind, (uint32_t)(token.start - l->source),
    (uint32_t)token.length, (uint32_t)token.span.line, (uint32_t)token.span.column};
  l->cache_index++;
  return token;
}

// Track native assembly braces on both cold lexing and cache replay.
// Lookahead copies the Lexer, so its contextual state remains independent.
struct Token next_token(struct Lexer* l) {
  struct Token token = next_token_cached(l);
  if (l->asm_depth) {
    if (token.kind == TOK_LBRACE) l->asm_depth++;
    else if (token.kind == TOK_RBRACE) l->asm_depth--;
    l->asm_pending = false;
  } else {
    if (l->asm_pending && token.kind == TOK_LBRACE) l->asm_depth = 1;
    l->asm_pending = token.kind == TOK_IDENT && token.length == 3 &&
                     !memcmp(token.start, "asm", 3);
  }
  return token;
}
