#include "parser.h"
#include "cpu_features.h"
#include "target_options.h"
#include "ultima_base.h"

#include <errno.h>
#include <math.h>
#ifdef _WIN32
#include <windows.h>
#include <io.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

static void error(struct Parser* p, const char* msg) {
  diagnostic_error(p->current.span, "Parse error: %s", msg);
  exit(1);
}

static void advance(struct Parser* p) {
  p->current = next_token(&p->lexer);
}

internal b8 match(struct Parser* p, enum TokenKind kind) {
  if (p->current.kind == kind) {
    advance(p);
    return TRUE;
  }

  return FALSE;
}

static void expect(struct Parser* p, enum TokenKind kind, const char* msg) {
  if (!match(p, kind)) error(p, msg);
}

static char* token_to_string(struct Token t) {
  char* s = malloc(t.length + 1);
  memcpy(s, t.start, t.length);
  s[t.length] = 0;

  return s;
}

void parser_init(struct Parser* p, const char* source) {
  diagnostic_set_default_source(source);
  init_lexer(&p->lexer, source);
  p->loop_depth = 0;
  p->callbacks = NULL;
  p->callback_count = 0;
  static struct EnumMember orders[] = {
    {"RELAXED", ORDER_RELAXED}, {"ACQUIRE", ORDER_ACQUIRE},
    {"RELEASE", ORDER_RELEASE}, {"ACQ_REL", ORDER_ACQ_REL},
    {"SEQ_CST", ORDER_SEQ_CST}
  };
  static struct EnumMember features[] = {
#define CPU_MEMBER(name) {#name, CPU_FEATURE_##name},
    ULTIMA_CPU_FEATURES(CPU_MEMBER)
#undef CPU_MEMBER
  };
  static struct EnumDef feature_type = {
    .name = "cpu_feature", .type = TYPE_CPU_FEATURE,
    .members = features, .member_count = CPU_FEATURE_COUNT
  };
  static struct EnumDef order_type = {
    .name = "memory_order", .type = TYPE_MEMORY_ORDER,
    .members = orders, .member_count = 5, .next = &feature_type
  };
  p->enums = &order_type;
  p->enum_count = 0;
  p->input_path = NULL;
  p->allow_empty_unit = FALSE;
  p->condition = NULL;
  p->condition_context = NULL;
  p->dependency = NULL;
  p->dependency_context = NULL;
  p->header_cache = NULL;
  p->cache_stats = (struct TokenCacheStats){0};
  advance(p);
}

static struct Ast* parse_expression(struct Parser* p);
static struct Ast* parse_statement(struct Parser* p);
static struct Ast* parse_statement_inner(struct Parser* p);

internal b8 token_is_name(struct Token token, const char* name) {
  return token.kind == TOK_IDENT && (size_t)token.length == strlen(name) &&
    memcmp(token.start, name, token.length) == 0;
}

internal b8 comptime_if_start(struct Parser* p) {
  if (p->current.kind != TOK_AT) return FALSE;
  struct Lexer look = p->lexer;
  return next_token(&look).kind == TOK_COMPTIME && next_token(&look).kind == TOK_IF;
}

internal struct Ast* parse_comptime_condition(struct Parser* p) {
  expect(p, TOK_AT, "Expected '@'");
  expect(p, TOK_COMPTIME, "Expected comptime");
  expect(p, TOK_IF, "Expected if");
  expect(p, TOK_LPAREN, "Expected '(' after @comptime if");
  struct Ast* condition = parse_expression(p);
  expect(p, TOK_RPAREN, "Expected ')' after @comptime if condition");
  return condition;
}

internal struct CallbackType* parser_callback(struct Parser* p, struct Token token) {
  for (struct CallbackType* cb = p->callbacks; cb; cb = cb->next)
    if (token_is_name(token, cb->name)) return cb;
  return NULL;
}

internal struct EnumDef* parser_enum(struct Parser* p, struct Token token) {
  for (struct EnumDef* def = p->enums; def; def = def->next)
    if (token_is_name(token, def->name)) return def;
  return NULL;
}

internal struct EnumDef* parser_enum_name(struct Parser* p, const char* name) {
  for (struct EnumDef* def = p->enums; def; def = def->next)
    if (strcmp(name, def->name) == 0) return def;
  return NULL;
}

internal b8 named_call_start(struct Parser* p, const char* name) {
  if (!token_is_name(p->current, name)) return FALSE;
  struct Lexer look = p->lexer;
  return next_token(&look).kind == TOK_LPAREN;
}
internal b8 is_type_token(enum TokenKind kind);
internal enum TypeKind parse_type_reference(struct Parser* p, char** struct_name, b8* tagged);
internal i64 parse_array_length(struct Parser* p, b8 parameter, struct Ast** bound);

// Look past a balanced bracket expression without consuming parser tokens.
internal enum TokenKind after_brackets(struct Lexer look) {
  int depth = 1;
  while (depth) {
    enum TokenKind kind = next_token(&look).kind;
    if (kind == TOK_EOF || kind == TOK_SEMI || kind == TOK_RBRACE) return TOK_EOF;
    if (kind == TOK_LBRACKET) depth++;
    if (kind == TOK_RBRACKET) depth--;
  }
  return next_token(&look).kind;
}

// A cast begins with a primitive type or an explicit struct tag. An alias
// pointer cast has an unambiguous identifier followed by stars and ')'.
internal b8 is_cast_start(struct Parser* p) {
  if (p->current.kind != TOK_LPAREN) return FALSE;
  struct Lexer look = p->lexer;
  struct Token first = next_token(&look);
  if (is_type_token(first.kind) || (first.kind == TOK_STRUCT || first.kind == TOK_UNION)) return TRUE;
  if (first.kind != TOK_IDENT) return FALSE;
  struct Token next = next_token(&look);
  if (next.kind == TOK_RPAREN && parser_enum(p, first)) return TRUE;
  if (next.kind != TOK_STAR) return FALSE;
  do { next = next_token(&look); } while (next.kind == TOK_STAR);
  return next.kind == TOK_RPAREN;
}

internal struct Ast* parse_type_expr(struct Parser* p, enum ASTKind kind,
                                    struct SourceSpan span) {
  struct Ast* node = calloc(1, sizeof(struct Ast));
  node->kind = kind;
  node->span = span;
  expect(p, TOK_LPAREN, "Expected '(' before type");
  node->type_expr.type = parse_type_reference(p, &node->type_expr.struct_name,
                                            &node->type_expr.tagged);
  node->type_expr.shape = parse_array_length(p, FALSE, kind == AST_CAST ? NULL : &node->type_expr.length_expr);
  expect(p, TOK_RPAREN, "Expected ')' after type");
  return node;
}

// Primitive/tagged types and alias pointer types are syntactically distinct.
// Bare names and name[expression] need semantic resolution in the current scope.
internal struct Ast* parse_layout_query(struct Parser* p, enum ASTKind kind,
                                       struct SourceSpan span) {
  if (is_cast_start(p)) return parse_type_expr(p, kind, span);
  struct Ast* node = calloc(1, sizeof(struct Ast));
  node->kind = kind;
  node->span = span;
  expect(p, TOK_LPAREN, "Expected '(' before type or expression");
  if (p->current.kind == TOK_IDENT) {
    struct Lexer look = p->lexer;
    struct Token next = next_token(&look);
    if (next.kind == TOK_RPAREN) node->type_expr.ambiguous_name = TRUE;
    else if (next.kind == TOK_LBRACKET && after_brackets(look) == TOK_RPAREN)
      node->type_expr.ambiguous_name = TRUE;
  }
  node->type_expr.operand = parse_expression(p);
  expect(p, TOK_RPAREN, "Expected ')' after type or expression");
  return node;
}

// Called after consuming the function name. Supports zero or more arguments.
internal struct Ast* parse_call(struct Parser* p, char* name, struct SourceSpan name_span) {
  expect(p, TOK_LPAREN, "Expected '(' after function name");

  // A shuffle can take two vectors and up to 64 constant lane indices.
  int capacity = name && strcmp(name, "shuffle") == 0 ? 66 : 32;
  struct Ast** args = malloc(sizeof(struct Ast*) * (size_t)capacity);
  int count = 0;

  if (p->current.kind != TOK_RPAREN) {
    do {
      if (count == capacity)
        error(p, "Too many function arguments");
      args[count++] = parse_expression(p);
    } while (match(p, TOK_COMMA));
  }

  expect(p, TOK_RPAREN, "Expected ')' after arguments");
  struct Ast* node = calloc(1, sizeof(struct Ast));
  node->kind = AST_CALL;
  node->span = name_span;
  node->call.callee = name;
  node->call.args = args;
  node->call.arg_count = count;
  node->call.receiver = NULL;
  node->call.indirect = NULL;
  node->call.signature = NULL;
  node->call.callback_type = TYPE_INVALID;
  return node;
}

// Decode backslash escapes; string literals cannot contain embedded NULs.
// Character literals require exactly one ASCII byte after decoding.
internal char* decode_quoted(struct Parser* p, struct Token token,
                             b8 character, u8* char_value) {
  char* text = malloc((size_t)token.length);
  int length = 0;
  for (int i = 1; i < token.length - 1; i++) {
    unsigned char value = (unsigned char)token.start[i];
    if (value == '\\') {
      i++;
      if (i >= token.length - 1)
        error(p, "Unterminated escape sequence");
      switch (token.start[i]) {
        case 'n': value = '\n'; break;
        case 'r': value = '\r'; break;
        case 't': value = '\t'; break;
        case '0': value = '\0'; break;
        case '\\': value = '\\'; break;
        case '\'': value = '\''; break;
        case '\"': value = '\"'; break;
        default: error(p, "Unsupported escape sequence");
      }
    }
    if (!character && value == 0)
      error(p, "String literal cannot contain NUL bytes");
    text[length++] = (char)value;
  }
  text[length] = 0;
  if (character) {
    if (length != 1 || (unsigned char)text[0] > 127)
      error(p, "char literal must contain exactly one ASCII byte");
    *char_value = (u8)text[0];
  }
  return text;
}

// Postfix operators bind more tightly than unary/binary expressions.
internal struct Ast* parse_postfix(struct Parser* p, struct Ast* base) {
  for (;;) {
    if (p->current.kind == TOK_LPAREN) {
      struct Ast* call = parse_call(p, "$indirect", base->span);
      call->call.indirect = base;
      base = call;
    } else if (match(p, TOK_LBRACKET)) {
      struct Ast* offset = parse_expression(p);
      expect(p, TOK_RBRACKET, "Expected ']' after array index");
      struct Ast* node = calloc(1, sizeof(struct Ast));
      node->kind = AST_INDEX;
      node->span = base->span;
      node->index.base = base;
      node->index.offset = offset;
      base = node;
    } else if (p->current.kind == TOK_DOT || p->current.kind == TOK_ARROW) {
      b8 arrow = p->current.kind == TOK_ARROW;
      advance(p);
      if (arrow) {
        // Lower p->field to a dereference followed by ordinary field access.
        struct Ast* zero = calloc(1, sizeof(struct Ast));
        zero->kind = AST_INT;
        zero->span = base->span;
        struct Ast* deref = calloc(1, sizeof(struct Ast));
        deref->kind = AST_INDEX;
        deref->span = base->span;
        deref->index.base = base;
        deref->index.offset = zero;
        deref->index.arrow_deref = TRUE;
        base = deref;
      }
      if (p->current.kind != TOK_IDENT)
        error(p, "Expected field name after '.'");
      char* field = token_to_string(p->current);
      advance(p);
      struct EnumDef* def = !arrow && base->kind == AST_IDENT ? parser_enum_name(p, base->name) : NULL;
      if (def) {
        int i = 0;
        while (i < def->member_count && strcmp(field, def->members[i].name) != 0) i++;
        if (i < def->member_count) {
          free(base->name);
          base->kind = AST_COMPTIME_VALUE;
          base->comptime.type = def->type;
          base->comptime.bits = def->members[i].bits;
          free(field);
          continue;
        }
      }
      if (p->current.kind == TOK_LPAREN) {
        struct Ast* call = parse_call(p, field, base->span);
        call->call.receiver = base;
        base = call;
        continue;
      }
      struct Ast* node = calloc(1, sizeof(struct Ast));
      node->kind = AST_FIELD;
      node->span = base->span;
      node->field.base = base;
      node->field.field = field;
      base = node;
    } else {
      return base;
    }
  }
}

// Braced struct initializers may nest inside structs and arrays of structs.
internal struct Ast* parse_struct_literal(struct Parser* p) {
  struct SourceSpan span = p->current.span;
  expect(p, TOK_LBRACE, "Expected '{' for struct initializer");
  struct Ast* node = calloc(1, sizeof(struct Ast));
  node->kind = AST_STRUCT_LITERAL;
  node->span = span;
  node->struct_literal.values = calloc(64, sizeof(struct Ast*));
  while (p->current.kind != TOK_RBRACE) {
    if (node->struct_literal.count == 64)
      error(p, "Too many struct initializer values");
    node->struct_literal.values[node->struct_literal.count++] =
      p->current.kind == TOK_LBRACE ? parse_struct_literal(p) : parse_expression(p);
    if (!match(p, TOK_COMMA)) break;
  }
  expect(p, TOK_RBRACE, "Expected '}' after struct initializer");
  return node;
}

static struct Ast* parse_primary(struct Parser* p) {
  struct Ast* node;
  struct SourceSpan start_span = p->current.span;

  if (named_call_start(p, "size") || named_call_start(p, "alignment")) {
    enum ASTKind kind = token_is_name(p->current, "size") ? AST_SIZE : AST_ALIGNMENT;
    advance(p);
    return parse_layout_query(p, kind, start_span);
  }

  if (named_call_start(p, "bitcast")) {
    advance(p);
    node = calloc(1, sizeof(struct Ast));
    node->kind = AST_CAST;
    node->span = start_span;
    node->type_expr.reinterpret_bits = TRUE;
    expect(p, TOK_LPAREN, "Expected '(' after bitcast");
    node->type_expr.type = parse_type_reference(p, &node->type_expr.struct_name,
                                               &node->type_expr.tagged);
    node->type_expr.shape = parse_array_length(p, FALSE, NULL);
    expect(p, TOK_COMMA, "Expected ',' before bitcast value");
    node->type_expr.operand = parse_expression(p);
    expect(p, TOK_RPAREN, "Expected ')' after bitcast value");
    return node;
  }

  if (named_call_start(p, "offset")) {
    advance(p);
    node = calloc(1, sizeof(struct Ast));
    node->kind = AST_OFFSET;
    node->span = start_span;
    expect(p, TOK_LPAREN, "Expected '(' after offset");
    node->type_expr.type = parse_type_reference(p, &node->type_expr.struct_name,
                                              &node->type_expr.tagged);
    expect(p, TOK_COMMA, "Expected ',' before offset field");
    if (p->current.kind != TOK_IDENT) error(p, "Expected field name in offset");
    node->type_expr.offset_field = token_to_string(p->current);
    advance(p);
    expect(p, TOK_RPAREN, "Expected ')' after offset field");
    return node;
  }

  if (p->current.kind == TOK_STRING_LITERAL) {
    node = calloc(1, sizeof(struct Ast));
    node->kind = AST_STRING;
    node->span = start_span;
    node->string_value = decode_quoted(p, p->current, FALSE, NULL);
    advance(p);
    return node;
  }

  if (p->current.kind == TOK_CHAR_LITERAL) {
    node = calloc(1, sizeof(struct Ast));
    node->kind = AST_CHAR;
    node->span = start_span;
    char* decoded = decode_quoted(p, p->current, TRUE, &node->char_value);
    free(decoded);
    advance(p);
    return node;
  }

  if (match(p, TOK_NULL)) {
    node = calloc(1, sizeof(struct Ast));
    node->kind = AST_NULL;
    node->span = start_span;
    return node;
  }

  if (p->current.kind == TOK_TRUE || p->current.kind == TOK_FALSE) {
    node = calloc(1, sizeof(struct Ast));
    node->kind = AST_BOOL;
    node->span = start_span;
    node->bool_value = p->current.kind == TOK_TRUE;
    advance(p);
    return node;
  }

  if (p->current.kind == TOK_FLOAT) {
    node = calloc(1, sizeof(struct Ast));
    node->kind = AST_FLOAT;
    node->span = start_span;
    char* text = token_to_string(p->current);
    char* end;
    errno = 0;
    node->float_value = strtod(text, &end);
    if (*end != '\0' || !isfinite(node->float_value))
      error(p, "Floating-point literal is invalid or out of range");
    free(text);
    advance(p);
    return node;
  }

  if (p->current.kind == TOK_INT) {
    node = calloc(1, sizeof(struct Ast));
    node->kind = AST_INT;
    node->span = start_span;

    char* text = token_to_string(p->current);
    char* end;
    errno = 0;
    node->integer_magnitude = (u64)strtoull(text, &end, 10);
    node->integer_negative = FALSE;
    if (errno == ERANGE || *end != '\0')
      error(p, "Integer literal exceeds u64 range");
    node->int_value = node->integer_magnitude <= INT64_MAX
      ? (i64)node->integer_magnitude : 0;

    free(text);
    advance(p);
    return node;
  }

  if (p->current.kind == TOK_IDENT) {
    struct SourceSpan name_span = p->current.span;
    char* name = token_to_string(p->current);
    advance(p);

    if (p->current.kind == TOK_LPAREN)
      return parse_postfix(p, parse_call(p, name, name_span));

    node = calloc(1, sizeof(struct Ast));
    node->kind = AST_IDENT;
    node->span = name_span;
    node->name = name;
    return parse_postfix(p, node);
  }

  if (match(p, TOK_LPAREN)) {
    node = parse_expression(p);
    expect(p, TOK_RPAREN, "Expected ')'");
    return parse_postfix(p, node);
  }

  error(p, "Expected expression");
  return NULL;
}

static struct Ast* parse_unary(struct Parser* p) {
  struct SourceSpan start_span = p->current.span;
  if (match(p, TOK_AT)) {
    expect(p, TOK_COMPTIME, "Expected 'comptime' after '@' in expression");
    struct Ast* node = calloc(1, sizeof(struct Ast));
    node->kind = AST_COMPTIME;
    node->span = start_span;
    node->comptime.operand = parse_unary(p);
    return node;
  }
  if (p->current.kind == TOK_COMPTIME)
    error(p, "Use @comptime to evaluate an expression at compile time");
  if (is_cast_start(p)) {
    struct Ast* node = parse_type_expr(p, AST_CAST, start_span);
    node->type_expr.operand = parse_unary(p);
    return node;
  }
  if (match(p, TOK_STAR)) {
    struct Ast* node = calloc(1, sizeof(struct Ast));
    struct Ast* zero = calloc(1, sizeof(struct Ast));
    zero->kind = AST_INT;
    zero->span = start_span;
    node->kind = AST_INDEX;
    node->span = start_span;
    node->index.base = parse_unary(p);
    node->index.offset = zero;
    return node;
  }
  if (match(p, TOK_AMPERSAND)) {
    struct Ast* node = calloc(1, sizeof(struct Ast));
    node->kind = AST_UNARY;
    node->span = start_span;
    node->unary.op = UN_ADDRESS_OF;
    node->unary.operand = parse_unary(p);
    return node;
  }
  if (match(p, TOK_TILDE)) {
    struct Ast* node = calloc(1, sizeof(struct Ast));
    node->kind = AST_UNARY;
    node->span = start_span;
    node->unary.op = UN_BIT_NOT;
    node->unary.operand = parse_unary(p);
    return node;
  }
  if (match(p, TOK_BANG)) {
    struct Ast* node = calloc(1, sizeof(struct Ast));
    node->kind = AST_UNARY;
    node->span = start_span;
    node->unary.op = UN_LOGICAL_NOT;
    node->unary.operand = parse_unary(p);
    return node;
  }

  if (match(p, TOK_MINUS)) {
    struct Ast* operand = parse_unary(p);

    if (operand->kind == AST_FLOAT) {
      operand->float_value = -operand->float_value;
      if (start_span.line == operand->span.line) {
        operand->span.column = start_span.column;
        operand->span.length += start_span.length;
      }
      return operand;
    }

    // Fold negative literals before range checks, including INT64_MIN.
    if (operand->kind == AST_INT) {
      operand->integer_negative = !operand->integer_negative;
      if (operand->integer_negative &&
          operand->integer_magnitude > (1ULL << 63))
        error(p, "Negative integer literal exceeds i64 range");
      if (operand->integer_negative) {
        operand->int_value = operand->integer_magnitude == (1ULL << 63)
          ? INT64_MIN : -(i64)operand->integer_magnitude;
      } else {
        operand->int_value = operand->integer_magnitude <= INT64_MAX
          ? (i64)operand->integer_magnitude : 0;
      }
      if (start_span.line == operand->span.line) {
        operand->span.column = start_span.column;
        operand->span.length += start_span.length;
      }
      return operand;
    }

    struct Ast* node = calloc(1, sizeof(struct Ast));
    node->kind = AST_UNARY;
    node->span = start_span;
    node->unary.op = UN_NEGATE;
    node->unary.operand = operand;
    return node;
  }

  return parse_primary(p);
}

static struct Ast* parse_multiplication(struct Parser* p) {
  struct Ast* left = parse_unary(p);

  while (p->current.kind == TOK_STAR || p->current.kind == TOK_SLASH ||
         p->current.kind == TOK_PERCENT) {
    enum BinaryOp op = p->current.kind == TOK_STAR ? BIN_MUL :
                       p->current.kind == TOK_SLASH ? BIN_DIV : BIN_MOD;
    advance(p);
    struct Ast* right = parse_unary(p);

    struct Ast* node = calloc(1, sizeof(struct Ast));
    node->kind = AST_BINARY;
    node->span = left->span;
    node->binary.op = op;
    node->binary.left = left;
    node->binary.right = right;

    left = node;
  }

  return left;
}

static struct Ast* parse_addition(struct Parser* p) {
  struct Ast* left = parse_multiplication(p);

  while (p->current.kind == TOK_PLUS || p->current.kind == TOK_MINUS) {
    enum BinaryOp op = p->current.kind == TOK_PLUS ? BIN_ADD : BIN_SUB;
    advance(p);
    struct Ast* right = parse_multiplication(p);

    struct Ast* node = calloc(1, sizeof(struct Ast));
    node->kind = AST_BINARY;
    node->span = left->span;
    node->binary.op = op;
    node->binary.left = left;
    node->binary.right = right;

    left = node;
  }

  return left;
}

static struct Ast* parse_shift(struct Parser* p) {
  struct Ast* left = parse_addition(p);
  while (p->current.kind == TOK_SHIFT_LEFT || p->current.kind == TOK_SHIFT_RIGHT) {
    enum BinaryOp op = p->current.kind == TOK_SHIFT_LEFT ? BIN_SHIFT_LEFT : BIN_SHIFT_RIGHT;
    advance(p);
    struct Ast* node = calloc(1, sizeof(struct Ast));
    node->kind = AST_BINARY;
    node->span = left->span;
    node->binary.op = op;
    node->binary.left = left;
    node->binary.right = parse_addition(p);
    left = node;
  }
  return left;
}

static struct Ast* parse_comparison(struct Parser* p) {
  struct Ast* left = parse_shift(p);

  while (p->current.kind == TOK_LESS || p->current.kind == TOK_LESS_EQUAL ||
         p->current.kind == TOK_GREATER || p->current.kind == TOK_GREATER_EQUAL) {
    enum BinaryOp op;

    switch (p->current.kind) {
      case TOK_LESS:          op = BIN_LESS; break;
      case TOK_LESS_EQUAL:    op = BIN_LESS_EQUAL; break;
      case TOK_GREATER:       op = BIN_GREATER; break;
      case TOK_GREATER_EQUAL: op = BIN_GREATER_EQUAL; break;
      default: error(p, "Expected comparison operator"); return NULL;
    }

    advance(p);
    struct Ast* right = parse_shift(p);
    struct Ast* node = calloc(1, sizeof(struct Ast));
    node->kind = AST_BINARY;
    node->span = left->span;
    node->binary.op = op;
    node->binary.left = left;
    node->binary.right = right;
    left = node;
  }

  return left;
}

static struct Ast* parse_equality(struct Parser* p) {
  struct Ast* left = parse_comparison(p);

  while (p->current.kind == TOK_EQUAL_EQUAL || p->current.kind == TOK_BANG_EQUAL) {
    enum BinaryOp op = p->current.kind == TOK_EQUAL_EQUAL ? BIN_EQUAL : BIN_NOT_EQUAL;
    advance(p);

    struct Ast* right = parse_comparison(p);
    struct Ast* node = calloc(1, sizeof(struct Ast));
    node->kind = AST_BINARY;
    node->span = left->span;
    node->binary.op = op;
    node->binary.left = left;
    node->binary.right = right;
    left = node;
  }

  return left;
}

static struct Ast* parse_bit_and(struct Parser* p) {
  struct Ast* left = parse_equality(p);
  while (match(p, TOK_AMPERSAND)) {
    struct Ast* node = calloc(1, sizeof(struct Ast));
    node->kind = AST_BINARY;
    node->span = left->span;
    node->binary.op = BIN_BIT_AND;
    node->binary.left = left;
    node->binary.right = parse_equality(p);
    left = node;
  }
  return left;
}

static struct Ast* parse_bit_xor(struct Parser* p) {
  struct Ast* left = parse_bit_and(p);
  while (match(p, TOK_CARET)) {
    struct Ast* node = calloc(1, sizeof(struct Ast));
    node->kind = AST_BINARY;
    node->span = left->span;
    node->binary.op = BIN_BIT_XOR;
    node->binary.left = left;
    node->binary.right = parse_bit_and(p);
    left = node;
  }
  return left;
}

static struct Ast* parse_bit_or(struct Parser* p) {
  struct Ast* left = parse_bit_xor(p);
  while (match(p, TOK_PIPE)) {
    struct Ast* node = calloc(1, sizeof(struct Ast));
    node->kind = AST_BINARY;
    node->span = left->span;
    node->binary.op = BIN_BIT_OR;
    node->binary.left = left;
    node->binary.right = parse_bit_xor(p);
    left = node;
  }
  return left;
}

// Precedence follows C for logical, bitwise, comparison and arithmetic operators.
static struct Ast* parse_logical_and(struct Parser* p) {
  struct Ast* left = parse_bit_or(p);
  while (match(p, TOK_AND_AND)) {
    struct Ast* right = parse_bit_or(p);
    struct Ast* node = calloc(1, sizeof(struct Ast));
    node->kind = AST_BINARY;
    node->span = left->span;
    node->binary.op = BIN_LOGICAL_AND;
    node->binary.left = left;
    node->binary.right = right;
    left = node;
  }
  return left;
}

static struct Ast* parse_logical_or(struct Parser* p) {
  struct Ast* left = parse_logical_and(p);
  while (match(p, TOK_OR_OR)) {
    struct Ast* right = parse_logical_and(p);
    struct Ast* node = calloc(1, sizeof(struct Ast));
    node->kind = AST_BINARY;
    node->span = left->span;
    node->binary.op = BIN_LOGICAL_OR;
    node->binary.left = left;
    node->binary.right = right;
    left = node;
  }
  return left;
}

static struct Ast* parse_expression(struct Parser* p) {
  return parse_logical_or(p);
}

internal b8 is_type_token(enum TokenKind kind) {
  switch (kind) {
    case TOK_I8: case TOK_I16: case TOK_I32: case TOK_I64:
    case TOK_U8: case TOK_U16: case TOK_U32: case TOK_U64:
    case TOK_USIZE: case TOK_ISIZE:
    case TOK_R32: case TOK_R64:
    case TOK_BOOL: case TOK_VOID:
    case TOK_CHAR: case TOK_STR: case TOK_VECTOR: case TOK_MASK: return TRUE;
    default: return FALSE;
  }
}

internal enum TypeKind parse_type(struct Parser* p) {
  enum TypeKind type;
  if (match(p, TOK_MASK)) {
    i64 lanes = parse_array_length(p, FALSE, NULL);
    if (lanes < 2 || lanes > 64 || (lanes & (lanes - 1)))
      error(p, "Mask lane count must be a power of two from 2 to 64");
    return type_mask((unsigned)lanes);
  }
  if (match(p, TOK_VECTOR)) {
    if (p->current.kind == TOK_VECTOR) error(p, "Vector element must be a numeric scalar type");
    enum TypeKind element = parse_type(p);
    if (!type_is_numeric(element)) error(p, "Vector element must be a numeric scalar type");
    i64 lanes = parse_array_length(p, FALSE, NULL);
    unsigned width = type_is_float(element) ? (element == TYPE_R32 ? 32 : 64) : (unsigned)type_width(element);
    if (lanes < 2 || lanes > 64 || (lanes & (lanes - 1)) || (u64)lanes * width > 512)
      error(p, "Vector lane count must be a power of two, at least 2, with total width at most 512 bits");
    return type_vector(element, (unsigned)lanes);
  }

  switch (p->current.kind) {
    case TOK_I8:  type = TYPE_I8; break;
    case TOK_I16: type = TYPE_I16; break;
    case TOK_U8:  type = TYPE_U8; break;
    case TOK_U16: type = TYPE_U16; break;
    case TOK_U32: type = TYPE_U32; break;
    case TOK_U64: type = TYPE_U64; break;
    case TOK_USIZE: type = TYPE_USIZE; break;
    case TOK_ISIZE: type = TYPE_ISIZE; break;

    case TOK_R32: type = TYPE_R32; break;
    case TOK_R64: type = TYPE_R64; break;

    case TOK_I32:
      type = TYPE_I32;
      break;

    case TOK_I64:
      type = TYPE_I64;
      break;

    case TOK_CHAR:
      type = TYPE_CHAR;
      break;

    case TOK_STR:
      type = TYPE_STR;
      break;

    case TOK_BOOL:
      type = TYPE_BOOL;
      break;

    case TOK_VOID:
      type = TYPE_VOID;
      break;

    default:
      error(p, "Expected type");
      return TYPE_INVALID;
  }

  advance(p);
  return type;
}

// Struct tags and aliases can be used as type names in function signatures.
internal enum TypeKind parse_type_reference(struct Parser* p,
    char** struct_name, b8* tagged) {
  *struct_name = NULL;
  *tagged = FALSE;
  if (p->current.kind == TOK_STRUCT || p->current.kind == TOK_UNION) {
    *tagged = p->current.kind == TOK_UNION ? AGGREGATE_UNION : AGGREGATE_STRUCT;
    advance(p);
    if (p->current.kind != TOK_IDENT)
      error(p, "Expected struct type name");
    *struct_name = token_to_string(p->current);
    advance(p);
    return TYPE_STRUCT;
  }
  if (p->current.kind == TOK_IDENT) {
    struct CallbackType* cb = parser_callback(p, p->current);
    if (cb) { advance(p); return cb->type; }
    struct EnumDef* en = parser_enum(p, p->current);
    if (en) { advance(p); return en->type; }
    *struct_name = token_to_string(p->current);
    advance(p);
    return TYPE_STRUCT;
  }
  return parse_type(p);
}

internal struct Ast* parse_block(struct Parser* p);

internal b8 is_update_token(enum TokenKind kind) {
  return kind == TOK_EQUAL || kind == TOK_PLUS_EQUAL ||
         kind == TOK_MINUS_EQUAL || kind == TOK_STAR_EQUAL ||
         kind == TOK_SLASH_EQUAL || kind == TOK_PERCENT_EQUAL ||
         kind == TOK_AND_EQUAL || kind == TOK_OR_EQUAL || kind == TOK_XOR_EQUAL ||
         kind == TOK_SHIFT_LEFT_EQUAL || kind == TOK_SHIFT_RIGHT_EQUAL ||
         kind == TOK_PLUS_PLUS || kind == TOK_MINUS_MINUS;
}

// Assignment and postfix updates are statements, not value expressions.
internal struct Ast* parse_update(struct Parser* p, char* name, struct SourceSpan name_span, b8 semicolon) {
  enum AssignOp op;
  struct Ast* value = NULL;

  switch (p->current.kind) {
    case TOK_EQUAL:       op = ASSIGN_SET; break;
    case TOK_PLUS_EQUAL:  op = ASSIGN_ADD; break;
    case TOK_MINUS_EQUAL:   op = ASSIGN_SUB; break;
    case TOK_STAR_EQUAL:    op = ASSIGN_MUL; break;
    case TOK_SLASH_EQUAL:   op = ASSIGN_DIV; break;
    case TOK_PERCENT_EQUAL: op = ASSIGN_MOD; break;
    case TOK_AND_EQUAL: op = ASSIGN_BIT_AND; break;
    case TOK_OR_EQUAL: op = ASSIGN_BIT_OR; break;
    case TOK_XOR_EQUAL: op = ASSIGN_BIT_XOR; break;
    case TOK_SHIFT_LEFT_EQUAL: op = ASSIGN_SHIFT_LEFT; break;
    case TOK_SHIFT_RIGHT_EQUAL: op = ASSIGN_SHIFT_RIGHT; break;
    case TOK_PLUS_PLUS:   op = ASSIGN_INC; break;
    case TOK_MINUS_MINUS: op = ASSIGN_DEC; break;
    default: error(p, "Expected assignment or update operator"); return NULL;
  }
  advance(p);

  if (op != ASSIGN_INC && op != ASSIGN_DEC)
    value = parse_expression(p);

  if (semicolon)
    expect(p, TOK_SEMI, "Expected ';' after assignment");

  struct Ast* node = calloc(1, sizeof(struct Ast));
  node->kind = AST_ASSIGN;
  node->span = name_span;
  node->assign.op = op;
  node->assign.name = name;
  node->assign.value = value;
  return node;
}

// Positive lengths describe owned arrays or bounded borrowed parameters.
internal i64 parse_array_length(struct Parser* p, b8 parameter, struct Ast** bound) {
  if (bound) *bound = NULL;
  if (match(p, TOK_STAR)) {
    i64 depth = 1;
    while (match(p, TOK_STAR)) depth++;
    return shape_pointer(depth);
  }
  if (!match(p, TOK_LBRACKET)) return 0;
  if (parameter && match(p, TOK_RBRACKET)) return ARRAY_UNSIZED;
  struct Lexer look = p->lexer;
  if (p->current.kind == TOK_RBRACKET)
    error(p, "Array length must be a positive integer expression");
  if (p->current.kind != TOK_INT || next_token(&look).kind != TOK_RBRACKET) {
    if (!bound) error(p, "Array length must be a positive integer literal in this type context");
    *bound = parse_expression(p);
    expect(p, TOK_RBRACKET, "Expected ']' after array length");
    return 1; // Positive array shape until semantic resolution.
  }
  char* digits = token_to_string(p->current);
  char* end = NULL;
  errno = 0;
  unsigned long long length = strtoull(digits, &end, 10);
  if (errno || *end || !length || length > INT64_MAX)
    error(p, "Array length must be a positive representable integer");
  free(digits);
  advance(p);
  expect(p, TOK_RBRACKET, "Expected ']' after array length");
  return (i64)length;
}

internal struct Ast* parse_array_initializer(struct Parser* p, enum TypeKind type,
    char* name, struct SourceSpan span, i64 length, struct Ast* bound, char* struct_name, b8 tagged) {
  struct Ast* node = calloc(1, sizeof(struct Ast));
  node->kind = AST_ARRAY_DECL;
  node->span = span;
  node->array_decl.type = type;
  node->array_decl.name = name;
  node->array_decl.length = length;
  node->array_decl.length_expr = bound;
  node->array_decl.struct_name = struct_name;
  node->array_decl.tagged = tagged;
  if (length > 0 && match(p, TOK_LBRACE)) {
    // Allocate according to the number of written initializers, not the bound.
    int capacity = 0;
    while (p->current.kind != TOK_RBRACE) {
      int count = node->array_decl.value_count;
      if (!bound && count == length) error(p, "Too many array initializer values");
      if (count == capacity) {
        if (capacity > INT32_MAX / 2) error(p, "Too many explicit initializers");
        capacity = capacity ? capacity * 2 : 16;
        struct Ast** items = realloc(node->array_decl.values,
          (size_t)capacity * sizeof(struct Ast*));
        if (!items) error(p, "Out of memory for array initializer");
        node->array_decl.values = items;
      }
      node->array_decl.values[count] = (type == TYPE_STRUCT || type_is_vector(type)) && p->current.kind == TOK_LBRACE
        ? parse_struct_literal(p) : parse_expression(p);
      node->array_decl.value_count++;
      if (!match(p, TOK_COMMA)) break;
    }
    expect(p, TOK_RBRACE, "Expected '}' after array initializer");
    if (!bound && node->array_decl.value_count != length)
      error(p, "Array initializer must have exactly the declared number of values");
  } else {
    node->array_decl.initializer = parse_expression(p);
  }
  expect(p, TOK_SEMI, "Expected ';' after array declaration");
  return node;
}

internal struct Ast* parse_struct_variable(struct Parser* p) {
  struct SourceSpan span = p->current.span;
  b8 tagged = AGGREGATE_ALIAS;
  if (p->current.kind == TOK_STRUCT || p->current.kind == TOK_UNION) {
    tagged = p->current.kind == TOK_UNION ? AGGREGATE_UNION : AGGREGATE_STRUCT;
    advance(p);
  }
  if (p->current.kind != TOK_IDENT)
    error(p, "Expected struct type name");
  char* struct_name = token_to_string(p->current);
  advance(p);
  struct Ast* bound = NULL;
  i64 length = parse_array_length(p, FALSE, &bound);
  if (p->current.kind != TOK_IDENT)
    error(p, "Expected variable name after struct type");
  char* name = token_to_string(p->current);
  advance(p);
  if (p->current.kind == TOK_LBRACKET)
    error(p, "Array length must follow the type, e.g. Player[5] players");
  expect(p, TOK_EQUAL, "Expected '=' before struct initializer");
  if (length)
    return parse_array_initializer(p, TYPE_STRUCT, name, span, length, bound, struct_name, tagged);
  struct Ast* initializer = p->current.kind == TOK_LBRACE
    ? parse_struct_literal(p) : parse_expression(p);
  expect(p, TOK_SEMI, "Expected ';' after struct declaration");
  struct Ast* node = calloc(1, sizeof(struct Ast));
  node->kind = AST_STRUCT_VAR_DECL;
  node->span = span;
  node->struct_var.struct_name = struct_name;
  node->struct_var.tagged = tagged;
  node->struct_var.name = name;
  if (initializer->kind == AST_STRUCT_LITERAL) {
    node->struct_var.values = initializer->struct_literal.values;
    node->struct_var.value_count = initializer->struct_literal.count;
  } else {
    node->struct_var.value = initializer;
  }
  return node;
}

static struct Ast* parse_statement(struct Parser* p) {
  u32 requested = 0;
  struct Ast* alignment_expr = NULL;
  b8 tls = match(p, TOK_THREAD_LOCAL);
  b8 persistent = tls || match(p, TOK_PERSIST);
  if (named_call_start(p, "align")) {
    advance(p);
    expect(p, TOK_LPAREN, "Expected '(' after align");
    struct Lexer look = p->lexer;
    if (p->current.kind == TOK_INT && next_token(&look).kind == TOK_RPAREN) {
      char* digits = token_to_string(p->current);
      errno = 0;
      char* end;
      u64 amount = strtoull(digits, &end, 10);
      if (errno || *end || !amount || amount > (1ULL << 29) || (amount & (amount - 1)))
        error(p, "align requires a positive power-of-two integer at most 536870912");
      free(digits);
      requested = (u32)amount;
      advance(p);
    } else {
      if (p->current.kind == TOK_RPAREN) error(p, "align requires an integer expression");
      alignment_expr = parse_expression(p);
    }
    expect(p, TOK_RPAREN, "Expected ')' after align");
    if (!persistent) {
      tls = match(p, TOK_THREAD_LOCAL);
      persistent = tls || match(p, TOK_PERSIST);
    }
    if (!is_type_token(p->current.kind) && p->current.kind != TOK_STRUCT && p->current.kind != TOK_UNION &&
        p->current.kind != TOK_IDENT)
      error(p, "align requires a local declaration");
  }
  struct Ast* node = parse_statement_inner(p);
  if ((requested || alignment_expr || persistent) && node->kind != AST_VAR_DECL && node->kind != AST_ARRAY_DECL &&
      node->kind != AST_STRUCT_VAR_DECL)
    error(p, tls ? "thread_local requires a variable declaration" : persistent ? "persist requires a variable declaration" : "align requires a local declaration");
  node->explicit_alignment = requested;
  node->alignment_expr = alignment_expr;
  node->persistent_storage = persistent;
  node->thread_local_storage = tls;
  node->storage_next = NULL;
  return node;
}

static struct Ast* parse_statement_inner(struct Parser* p) {
  struct SourceSpan start_span = p->current.span;
  if (match(p, TOK_CONST)) {
    struct Ast* node = calloc(1, sizeof(*node));
    node->kind = AST_CONST_DECL;
    node->span = start_span;
    node->var_decl.type = TYPE_INVALID;
    struct Lexer look = p->lexer;
    if (is_type_token(p->current.kind) || (p->current.kind == TOK_STRUCT || p->current.kind == TOK_UNION) ||
        (p->current.kind == TOK_IDENT && next_token(&look).kind != TOK_EQUAL)) {
      node->var_decl.type = parse_type_reference(p, &node->var_decl.struct_name, &node->var_decl.tagged);
      node->var_decl.length = parse_array_length(p, FALSE, &node->var_decl.length_expr);
      if (node->var_decl.length < 0) error(p, "const cannot declare a pointer");
    }
    if (p->current.kind != TOK_IDENT) error(p, "Expected constant name");
    node->var_decl.name = token_to_string(p->current);
    advance(p);
    expect(p, TOK_EQUAL, "Expected '=' after constant name");
    if (node->var_decl.length > 0 && p->current.kind == TOK_LBRACE) {
      struct Ast* array = parse_array_initializer(p, node->var_decl.type, node->var_decl.name, start_span,
        node->var_decl.length, node->var_decl.length_expr, node->var_decl.struct_name, node->var_decl.tagged);
      struct Ast* literal = calloc(1, sizeof(*literal));
      literal->kind = AST_ARRAY_LITERAL;
      literal->span = start_span;
      literal->struct_literal.values = array->array_decl.values;
      literal->struct_literal.count = array->array_decl.value_count;
      node->var_decl.value = literal;
      free(array);
      return node;
    }
    node->var_decl.value = p->current.kind == TOK_LBRACE ? parse_struct_literal(p) : parse_expression(p);
    expect(p, TOK_SEMI, "Expected ';' after constant declaration");
    return node;
  }
  if (comptime_if_start(p)) {
    struct Ast* node = calloc(1, sizeof(*node));
    node->kind = AST_COMPTIME_IF;
    node->span = start_span;
    node->if_stmt.condition = parse_comptime_condition(p);
    node->if_stmt.then_branch = parse_block(p);
    if (match(p, TOK_ELSE)) node->if_stmt.else_branch = parse_block(p);
    return node;
  }
  // A braced block is a statement and owns its own local variables.
  if (p->current.kind == TOK_LBRACE)
    return parse_block(p);

  // Braced blocks or individual statements are both valid branch bodies.
  // A following else binds to the nearest unmatched if.
  if (match(p, TOK_IF)) {
    expect(p, TOK_LPAREN, "Expected '(' after if");
    struct Ast* condition = parse_expression(p);
    expect(p, TOK_RPAREN, "Expected ')' after if condition");

    struct Ast* then_branch = parse_statement(p);
    struct Ast* else_branch = NULL;

    if (match(p, TOK_ELSE))
      else_branch = parse_statement(p);

    struct Ast* node = calloc(1, sizeof(struct Ast));
    node->kind = AST_IF;
    node->span = start_span;
    node->if_stmt.condition = condition;
    node->if_stmt.then_branch = then_branch;
    node->if_stmt.else_branch = else_branch;
    return node;
  }

  // while (condition) statement; or while (condition) { ... }
  if (match(p, TOK_WHILE)) {
    expect(p, TOK_LPAREN, "Expected '(' after while");
    struct Ast* condition = parse_expression(p);
    expect(p, TOK_RPAREN, "Expected ')' after while condition");

    p->loop_depth++;
    struct Ast* body = parse_statement(p);
    p->loop_depth--;

    struct Ast* node = calloc(1, sizeof(struct Ast));
    node->kind = AST_WHILE;
    node->span = start_span;
    node->while_stmt.condition = condition;
    node->while_stmt.body = body;
    return node;
  }

  // for (initializer; condition; increment) statement
  // Any clause may be omitted. The initializer can declare a scoped variable.
  if (match(p, TOK_FOR)) {
    expect(p, TOK_LPAREN, "Expected '(' after for");

    struct Ast* initializer = NULL;
    if (!match(p, TOK_SEMI)) {
      // A declaration/assignment includes the first semicolon.
      initializer = parse_statement(p);
      if (initializer->kind != AST_VAR_DECL && initializer->kind != AST_ASSIGN)
        error(p, "Expected declaration or assignment in for initializer");
    }

    struct Ast* condition = NULL;
    if (!match(p, TOK_SEMI)) {
      condition = parse_expression(p);
      expect(p, TOK_SEMI, "Expected ';' after for condition");
    }

    struct Ast* increment = NULL;
    if (p->current.kind != TOK_RPAREN) {
      if (p->current.kind != TOK_IDENT)
        error(p, "Expected assignment in for increment");

      struct SourceSpan name_span = p->current.span;
      char* name = token_to_string(p->current);
      advance(p);
      if (!is_update_token(p->current.kind))
        error(p, "Expected '=' in for increment");
      increment = parse_update(p, name, name_span, FALSE);
    }

    expect(p, TOK_RPAREN, "Expected ')' after for clauses");

    p->loop_depth++;
    struct Ast* body = parse_statement(p);
    p->loop_depth--;

    struct Ast* node = calloc(1, sizeof(struct Ast));
    node->kind = AST_FOR;
    node->span = start_span;
    node->for_stmt.initializer = initializer;
    node->for_stmt.condition = condition;
    node->for_stmt.increment = increment;
    node->for_stmt.body = body;
    return node;
  }

  if (match(p, TOK_BREAK)) {
    if (p->loop_depth == 0)
      error(p, "break outside loop");

    expect(p, TOK_SEMI, "Expected ';' after break");
    struct Ast* node = calloc(1, sizeof(struct Ast));
    node->kind = AST_BREAK;
    node->span = start_span;
    return node;
  }

  if (match(p, TOK_CONTINUE)) {
    if (p->loop_depth == 0)
      error(p, "continue outside loop");

    expect(p, TOK_SEMI, "Expected ';' after continue");
    struct Ast* node = calloc(1, sizeof(struct Ast));
    node->kind = AST_CONTINUE;
    node->span = start_span;
    return node;
  }

  // Tagged struct declarations require `struct`; aliases use their own type name.
  if ((p->current.kind == TOK_STRUCT || p->current.kind == TOK_UNION))
    return parse_struct_variable(p);
  struct CallbackType* cb = parser_callback(p, p->current);
  struct EnumDef* en = parser_enum(p, p->current);
  enum TypeKind named_type = cb ? cb->type : en ? en->type : TYPE_INVALID;
  if (named_type != TYPE_INVALID) {
    struct Lexer look = p->lexer;
    enum TokenKind next = next_token(&look).kind;
    if (next == TOK_LBRACKET) {
      if (after_brackets(look) != TOK_IDENT) named_type = TYPE_INVALID;
    } else if (next != TOK_IDENT && next != TOK_STAR) named_type = TYPE_INVALID;
  }
  if (p->current.kind == TOK_IDENT && named_type == TYPE_INVALID) {
    struct Lexer lookahead = p->lexer;
    struct Token following = next_token(&lookahead);
    if (following.kind == TOK_IDENT || following.kind == TOK_STAR)
      return parse_struct_variable(p);
    if (following.kind == TOK_LBRACKET) {
      if (after_brackets(lookahead) == TOK_IDENT)
        return parse_struct_variable(p);
    }
  }

  // Local declarations use a type-first syntax: i32 value or i32[5] values.
  if (is_type_token(p->current.kind) || named_type != TYPE_INVALID) {
    enum TypeKind type;
    if (named_type != TYPE_INVALID) { type = named_type; advance(p); }
    else type = parse_type(p);
    struct Ast* bound = NULL;
    i64 array_length = parse_array_length(p, FALSE, &bound);
    if (type == TYPE_VOID && !shape_is_pointer(array_length))
      error(p, "void is not allowed for variables");

    if (p->current.kind != TOK_IDENT)
      error(p, "Expected identifier");

    struct SourceSpan name_span = p->current.span;
    char* name = token_to_string(p->current);
    advance(p);

    // Keep declarations unambiguous: brackets belong to the type, not the name.
    if (p->current.kind == TOK_LBRACKET)
      error(p, "Array length must follow the type, e.g. i32[5] values");

    if (array_length != 0) {
      expect(p, TOK_EQUAL, "Expected '=' before array initializer");
      return parse_array_initializer(p, type, name, name_span, array_length, bound, NULL, FALSE);
    }

    expect(p, TOK_EQUAL, "Expected '='");

    struct Ast* value = type_is_vector(type) && p->current.kind == TOK_LBRACE
      ? parse_struct_literal(p) : parse_expression(p);
    expect(p, TOK_SEMI, "Expected ';'");

    struct Ast* node = calloc(1, sizeof(struct Ast));
    node->kind = AST_VAR_DECL;
    node->span = name_span;
    node->var_decl.type = type;
    node->var_decl.name = name;
    node->var_decl.value = value;

    return node;
  }

  // A void function uses return; while value-returning functions use return expr;.
  if (p->current.kind == TOK_RETURN) {
    advance(p);

    if (p->current.kind == TOK_RBRACE)
      error(p, "Expected ';' after return");
    struct Ast* value = p->current.kind == TOK_SEMI
      ? NULL : parse_expression(p);
    expect(p, TOK_SEMI, "Expected ';' after return");

    struct Ast* node = calloc(1, sizeof(struct Ast));
    node->kind = AST_RETURN;
    node->span = start_span;
    node->return_value = value;

    return node;
  }

  if (p->current.kind == TOK_STAR) {
    struct Ast* target = parse_unary(p);
    expect(p, TOK_EQUAL, "Expected '=' after dereference");
    struct Ast* value = parse_expression(p);
    expect(p, TOK_SEMI, "Expected ';' after assignment");
    struct Ast* node = calloc(1, sizeof(struct Ast));
    node->kind = AST_INDEX_ASSIGN;
    node->span = target->span;
    node->index_assign.base = target->index.base;
    node->index_assign.offset = target->index.offset;
    node->index_assign.value = value;
    return node;
  }

  // Assignment or function call, both beginning with an identifier.
  if (p->current.kind == TOK_IDENT) {
    struct SourceSpan name_span = p->current.span;
    char* name = token_to_string(p->current);
    advance(p);

    if (is_update_token(p->current.kind))
      return parse_update(p, name, name_span, TRUE);

    struct Ast* base;
    if (p->current.kind == TOK_LPAREN) {
      base = parse_call(p, name, name_span);
    } else {
      base = calloc(1, sizeof(struct Ast));
      base->kind = AST_IDENT;
      base->span = name_span;
      base->name = name;
    }
    struct Ast* target = parse_postfix(p, base);
    if (target->kind == AST_FIELD || target->kind == AST_INDEX) {
      expect(p, TOK_EQUAL, target->kind == AST_FIELD
        ? "Expected '=' after struct field" : "Expected '=' after array index");
      struct Ast* value = parse_expression(p);
      expect(p, TOK_SEMI, "Expected ';' after assignment");
      struct Ast* node = calloc(1, sizeof(struct Ast));
      node->span = name_span;
      if (target->kind == AST_FIELD) {
        node->kind = AST_FIELD_ASSIGN;
        node->field_assign.base = target->field.base;
        node->field_assign.field = target->field.field;
        node->field_assign.value = value;
      } else {
        node->kind = AST_INDEX_ASSIGN;
        node->index_assign.base = target->index.base;
        node->index_assign.offset = target->index.offset;
        node->index_assign.value = value;
      }
      return node;
    }

    if (target->kind != AST_CALL)
      error(p, "Expected '(' after function name");
    expect(p, TOK_SEMI, "Expected ';'");
    return target;
  }

  error(p, "Unknown statement");
  return NULL;
}

// Only a final expression in the outer function body is eligible.
// Its semicolon is optional. Look ahead without consuming tokens so multiplication and
// dereference are not mistaken for declarations or assignments.
internal b8 is_tail_expression(struct Parser* p) {
  if (comptime_if_start(p)) return FALSE;
  switch (p->current.kind) {
    case TOK_IDENT: case TOK_INT: case TOK_FLOAT: case TOK_STRING_LITERAL:
    case TOK_CHAR_LITERAL: case TOK_TRUE: case TOK_FALSE: case TOK_NULL:
    case TOK_LPAREN: case TOK_STAR: case TOK_AMPERSAND: case TOK_MINUS:
    case TOK_BANG: case TOK_TILDE: case TOK_AT: case TOK_COMPTIME: break;
    default: return FALSE;
  }
  struct Lexer look = p->lexer;
  for (;;) {
    enum TokenKind kind = next_token(&look).kind;
    if (kind == TOK_RBRACE) return TRUE;
    if (kind == TOK_SEMI) return next_token(&look).kind == TOK_RBRACE;
    if (kind == TOK_LBRACE || kind == TOK_EOF) return FALSE;
  }
}

internal struct Ast* parse_function_block(struct Parser* p, b8 expression) {
  struct SourceSpan start_span = p->current.span;
  expect(p, TOK_LBRACE, "Expected '{'");

  struct Ast** statements = malloc(sizeof(struct Ast*) * 256);
  int count = 0;
  b8 has_tail = FALSE;

  while (p->current.kind != TOK_RBRACE) {
    if (p->current.kind == TOK_EOF)
      error(p, "Expected '}' before end of file");

    if (count == 256)
      error(p, "Too many statements in block");

    if (expression && is_tail_expression(p)) {
      struct Ast* node = calloc(1, sizeof(struct Ast));
      node->kind = AST_RETURN;
      node->span = p->current.span;
      node->return_value = parse_expression(p);
      match(p, TOK_SEMI);
      if (p->current.kind != TOK_RBRACE)
        error(p, "Expected '}' after @expression result");
      statements[count++] = node;
      has_tail = TRUE;
      break;
    }
    statements[count++] = parse_statement(p);
  }

  if (expression && !has_tail)
    error(p, "@expression requires a final expression");
  expect(p, TOK_RBRACE, "Expected '}'");

  struct Ast* block = calloc(1, sizeof(struct Ast));
  block->kind = AST_BLOCK;
  block->span = start_span;
  block->block.statements = statements;
  block->block.count = count;

  return block;
}

internal struct Ast* parse_block(struct Parser* p) {
  return parse_function_block(p, FALSE);
}

internal void parse_attributes(struct Parser* p, b8* nodiscard, b8* expression, char** cpu_features) {
  while (match(p, TOK_AT)) {
    if (token_is_name(p->current, "nodiscard")) {
      if (*nodiscard) error(p, "Duplicate @nodiscard attribute");
      *nodiscard = TRUE;
    } else if (token_is_name(p->current, "expression")) {
      if (*expression) error(p, "Duplicate @expression attribute");
      *expression = TRUE;
    } else if (token_is_name(p->current, "cpu")) {
      if (!cpu_features) error(p, "@cpu requires a function definition");
      if (*cpu_features) error(p, "Duplicate @cpu attribute");
      advance(p);
      expect(p, TOK_LPAREN, "Expected '(' after @cpu");
      if (p->current.kind != TOK_STRING_LITERAL) error(p, "@cpu requires a feature string literal");
      char* features = decode_quoted(p, p->current, FALSE, NULL);
      if (!target_features_valid(features)) error(p, "Invalid @cpu feature list (expected +feature,-feature)");
      b8 x64 = FALSE, arm64 = FALSE;
#if defined(__x86_64__) || defined(_M_X64)
      x64 = TRUE;
#elif defined(__aarch64__) || defined(_M_ARM64)
      arm64 = TRUE;
#endif
      if (target_unsupported_feature(features, x64, arm64))
        error(p, "Unsupported @cpu feature for native target");
      *cpu_features = features;
      advance(p);
      expect(p, TOK_RPAREN, "Expected ')' after @cpu feature string");
      continue;
    } else {
      error(p, "Unknown function attribute");
    }
    advance(p);
  }
}

static struct Ast* parse_function(struct Parser* p, char* owner) {
  b8 nodiscard = FALSE;
  b8 expression = FALSE;
  char* cpu_features = NULL;
  parse_attributes(p, &nodiscard, &expression, &cpu_features);
  b8 is_internal = match(p, TOK_INTERNAL);
  if (is_internal) parse_attributes(p, &nodiscard, &expression, &cpu_features);
  b8 is_external = match(p, TOK_EXTERN);
  if (is_internal && (is_external || owner))
    error(p, "internal requires a file-scope function definition");
  char* return_struct_name;
  b8 return_struct_tagged;
  enum TypeKind return_type = parse_type_reference(p,
    &return_struct_name, &return_struct_tagged);
  struct Ast* return_length_expr = NULL;
  i64 return_shape = parse_array_length(p, FALSE, &return_length_expr);

  if (p->current.kind != TOK_IDENT)
    error(p, "Expected function name");
  if (token_is_name(p->current, "size") || token_is_name(p->current, "alignment") ||
      token_is_name(p->current, "offset") || token_is_name(p->current, "align"))
    error(p, "Reserved layout function name");

  struct SourceSpan name_span = p->current.span;
  char* name = token_to_string(p->current);
  advance(p);

  if (!match(p, TOK_LPAREN))
    error(p, "Unexpected token after function");
  struct Parameter* params = calloc(32, sizeof(struct Parameter));
  int count = 0;
  if (owner) {
    if (is_external) error(p, "struct methods cannot be external");
    params[count++] = (struct Parameter){ARRAY_RAW_POINTER, TYPE_STRUCT,
      "$self", name_span, owner, TRUE};
  }

  if (p->current.kind != TOK_RPAREN) {
    do {
      if (count == 32)
        error(p, "Too many function parameters");

      char* parameter_struct_name;
      b8 parameter_struct_tagged;
      enum TypeKind type = parse_type_reference(p,
        &parameter_struct_name, &parameter_struct_tagged);
      struct Ast* length_expr = NULL;
      i64 array_length = parse_array_length(p, TRUE, &length_expr);
      if (type == TYPE_VOID && !shape_is_pointer(array_length))
        error(p, "void is not allowed for parameters");
      if (p->current.kind != TOK_IDENT)
        error(p, "Expected parameter name");

      struct SourceSpan param_span = p->current.span;
      char* param_name = token_to_string(p->current);
      advance(p);

      // Parameter names are unique within the function's outermost scope.
      for (int i = 0; i < count; i++) {
        if (strcmp(params[i].name, param_name) == 0)
          error(p, "Duplicate parameter name");
      }

      params[count].array_length = array_length;
      params[count].length_expr = length_expr;
      params[count].type = type;
      params[count].name = param_name;
      params[count].span = param_span;
      params[count].struct_name = parameter_struct_name;
      params[count].struct_tagged = parameter_struct_tagged;
      count++;
    } while (match(p, TOK_COMMA));
  }

  expect(p, TOK_RPAREN, "Expected ')' after parameters");
  parse_attributes(p, &nodiscard, &expression, &cpu_features);
  b8 declaration = p->current.kind == TOK_SEMI;
  if (cpu_features && (is_external || declaration))
    error(p, "@cpu requires a function definition");
  if (cpu_features && !owner && strcmp(name, "main") == 0)
    error(p, "@cpu cannot specialize main");
  if (expression && (is_external || declaration))
    error(p, "@expression requires a function body");
  if (declaration && (owner || is_internal))
    error(p, "function declaration requires external linkage and file scope");
  if (expression && return_type == TYPE_VOID && !return_shape)
    error(p, "@expression requires a non-void return type");
  struct Ast* body = NULL;
  if (is_external)
    expect(p, TOK_SEMI, "Expected ';' after external function declaration");
  else if (declaration)
    advance(p);
  else
    body = parse_function_block(p, expression);

  struct Ast* fn = calloc(1, sizeof(struct Ast));
  fn->kind = AST_FUNCTION;
  fn->span = name_span;
  fn->function.method_owner = owner;
  fn->function.method_name = owner ? name : NULL;
  if (owner) {
    size_t length = strlen(owner) + strlen(name) + 2;
    char* qualified = malloc(length);
    snprintf(qualified, length, "%s.%s", owner, name);
    name = qualified;
  }
  fn->function.name = name;
  fn->function.return_type = return_type;
  fn->function.return_shape = return_shape;
  fn->function.return_length_expr = return_length_expr;
  fn->function.signature_state = 0;
  fn->function.return_struct_name = return_struct_name;
  fn->function.return_struct_tagged = return_struct_tagged;
  fn->function.parameters = params;
  fn->function.parameter_count = count;
  fn->function.body = body;
  fn->function.is_external = is_external;
  fn->function.is_internal = is_internal;
  fn->function.merged_declaration = FALSE;
  fn->function.globals = NULL;
  fn->function.nodiscard = nodiscard;
  fn->function.cpu_features = cpu_features;
  fn->function.next = NULL;
  fn->function.struct_defs = NULL;
  return fn;
}

internal b8 constant_initializer(struct Ast* value) {
  switch (value->kind) {
    case AST_INT: case AST_FLOAT: case AST_BOOL: case AST_CHAR:
    case AST_STRING: case AST_NULL: case AST_COMPTIME_VALUE: return TRUE;
    case AST_UNARY:
      return value->unary.op == UN_NEGATE &&
        (value->unary.operand->kind == AST_INT || value->unary.operand->kind == AST_FLOAT);
    case AST_STRUCT_LITERAL:
      for (int i = 0; i < value->struct_literal.count; i++)
        if (!constant_initializer(value->struct_literal.values[i])) return FALSE;
      return TRUE;
    default: return FALSE;
  }
}

internal struct StructDef* parse_struct_definition(struct Parser* p,
    struct Ast** first_method, struct Ast** last_method) {
  struct SourceSpan span = p->current.span;
  b8 is_union = match(p, TOK_UNION);
  if (!is_union) expect(p, TOK_STRUCT, "Expected 'struct'");
  if (p->current.kind != TOK_IDENT)
    error(p, "Expected struct name");
  char* name = token_to_string(p->current);
  advance(p);
  char* alias = NULL;
  if (match(p, TOK_ALIAS)) {
    if (p->current.kind != TOK_IDENT)
      error(p, "Expected alias name after 'alias'");
    alias = token_to_string(p->current);
    advance(p);
  }
  expect(p, TOK_LBRACE, "Expected '{' after struct name or alias");
  struct StructField* fields = malloc(sizeof(struct StructField) * 64);
  int count = 0;
  struct StructConstant* constants = calloc(64, sizeof(struct StructConstant));
  int constant_count = 0;
  while (p->current.kind != TOK_RBRACE) {
    if (p->current.kind == TOK_AT) {
      if (is_union) error(p, "Union methods are not supported yet");
      struct Ast* method = parse_function(p, name);
      if (*last_method) (*last_method)->function.next = method;
      else *first_method = method;
      *last_method = method;
      continue;
    }
    if (p->current.kind == TOK_CONST) {
      if (is_union) error(p, "Union member constants are not supported yet");
      advance(p);
      if (constant_count == 64) error(p, "Too many struct constants");
      if (p->current.kind != TOK_IDENT) error(p, "Expected struct constant name");
      struct SourceSpan constant_span = p->current.span;
      char* constant_name = token_to_string(p->current);
      advance(p);
      expect(p, TOK_EQUAL, "Expected '=' after struct constant name");
      struct Ast* value = parse_struct_literal(p);
      if (!constant_initializer(value)) error(p, "Struct constant requires literal values");
      expect(p, TOK_SEMI, "Expected ';' after struct constant");
      constants[constant_count++] = (struct StructConstant){constant_name, value, constant_span};
      continue;
    }
    struct Parser saved = *p;
    if (count == 64)
      error(p, "Too many struct fields");
    if (!is_type_token(p->current.kind) &&
        p->current.kind != TOK_STRUCT && p->current.kind != TOK_UNION && p->current.kind != TOK_IDENT)
      error(p, "Expected struct field type");
    char* field_struct_name = NULL;
    b8 field_tagged = FALSE;
    enum TypeKind type = parse_type_reference(p, &field_struct_name, &field_tagged);
    i64 is_pointer = 0;
    while (match(p, TOK_STAR)) is_pointer++;
    i64 array_length = 0;
    if (p->current.kind == TOK_LBRACKET) {
      if (!is_union) error(p, "Array fields are not supported yet");
      if (is_pointer) error(p, "Arrays of pointer fields are not supported yet");
      array_length = parse_array_length(p, FALSE, NULL);
    }
    if (p->current.kind != TOK_IDENT)
      error(p, "Expected struct field name");
    struct Lexer look = p->lexer;
    if (next_token(&look).kind == TOK_LPAREN) {
      if (is_union) error(p, "Union methods are not supported yet");
      *p = saved;
      struct Ast* method = parse_function(p, name);
      if (*last_method) (*last_method)->function.next = method;
      else *first_method = method;
      *last_method = method;
      continue;
    }
    if (type == TYPE_VOID && !is_pointer)
      error(p, "struct field cannot be void");
    do {
      if (count == 64) error(p, "Too many struct fields");
      if (p->current.kind != TOK_IDENT) error(p, "Expected struct field name");
      struct SourceSpan field_span = p->current.span;
      char* field_name = token_to_string(p->current);
      advance(p);
      for (int i = 0; i < count; i++)
        if (strcmp(fields[i].name, field_name) == 0)
          error(p, "Duplicate struct field name");
      fields[count++] = (struct StructField){field_name, type, field_span,
        field_struct_name, field_tagged, is_pointer, array_length};
    } while (match(p, TOK_COMMA));
    expect(p, TOK_SEMI, "Expected ';' after struct field");
  }
  expect(p, TOK_RBRACE, "Expected '}' after struct fields");
  match(p, TOK_SEMI);
  if (count == 0)
    error(p, "Struct must declare at least one field");
  struct StructDef* def = malloc(sizeof(struct StructDef));
  *def = (struct StructDef){name, alias, fields, count, span, NULL, constants, constant_count, is_union};
  return def;
}

internal void parse_enum_definition(struct Parser* p) {
  struct SourceSpan span = p->current.span;
  expect(p, TOK_ENUM, "Expected enum");
  if (p->current.kind != TOK_IDENT) error(p, "Expected enum name");
  if (parser_enum(p, p->current) || parser_callback(p, p->current) ||
      token_is_name(p->current, "print") || token_is_name(p->current, "target") ||
      token_is_name(p->current, "size") || token_is_name(p->current, "alignment") ||
      token_is_name(p->current, "offset") || token_is_name(p->current, "align") ||
      token_is_name(p->current, "callback") || token_is_name(p->current, "include"))
    error(p, "Duplicate or reserved enum name");
  if (p->enum_count == 128) error(p, "Too many enum definitions");
  struct EnumDef* def = calloc(1, sizeof(*def));
  def->name = token_to_string(p->current);
  def->span = span;
  advance(p);
  expect(p, TOK_COLON, "Expected ':' before enum underlying integer type");
  enum TypeKind underlying = parse_type(p);
  if (!type_is_integer(underlying)) error(p, "Enum underlying type must be an integer");
  def->type = (enum TypeKind)(TYPE_ENUM_BASE + p->enum_count++ * 32 + underlying);
  expect(p, TOK_LBRACE, "Expected '{' after enum underlying type");
  def->members = calloc(256, sizeof(*def->members));
  int width = type_width(underlying);
  u64 mask = width == 64 ? UINT64_MAX : (1ULL << width) - 1;
  u64 maximum = type_is_signed(underlying) ? mask >> 1 : mask;
  u64 previous = 0;
  while (p->current.kind != TOK_RBRACE) {
    if (p->current.kind != TOK_IDENT) error(p, "Expected enum member name");
    if (def->member_count == 256) error(p, "Too many enum members");
    char* name = token_to_string(p->current);
    for (int i = 0; i < def->member_count; i++)
      if (strcmp(name, def->members[i].name) == 0) error(p, "Duplicate enum member");
    advance(p);
    u64 bits = 0;
    if (match(p, TOK_EQUAL)) {
      struct Ast* literal = parse_unary(p);
      if (literal->kind != AST_INT) error(p, "Enum member value must be an integer literal");
      if (!type_literal_fits(underlying, literal->integer_magnitude, literal->integer_negative))
        error(p, "Enum member value does not fit underlying type");
      bits = (literal->integer_negative ? 0ULL - literal->integer_magnitude : literal->integer_magnitude) & mask;
      free(literal);
    } else if (def->member_count) {
      if (previous == maximum) error(p, "Implicit enum member value exceeds underlying type");
      bits = (previous + 1) & mask;
    }
    previous = bits;
    def->members[def->member_count++] = (struct EnumMember){name, bits};
    if (!match(p, TOK_COMMA)) break;
  }
  expect(p, TOK_RBRACE, "Expected '}' after enum members");
  match(p, TOK_SEMI);
  if (!def->member_count) error(p, "Enum must declare at least one member");
  def->next = p->enums;
  p->enums = def;
}

// A callback declaration introduces a named native function-pointer type.
internal void parse_callback_type(struct Parser* p) {
  struct SourceSpan span = p->current.span;
  advance(p);
  struct Ast* sig = calloc(1, sizeof(struct Ast));
  sig->kind = AST_FUNCTION;
  sig->span = span;
  sig->function.return_type = parse_type_reference(p, &sig->function.return_struct_name,
    &sig->function.return_struct_tagged);
  i64 depth = 0;
  while (match(p, TOK_STAR)) depth++;
  sig->function.return_shape = shape_pointer(depth);
  if (p->current.kind != TOK_IDENT) error(p, "Expected callback type name");
  if (parser_callback(p, p->current) || parser_enum(p, p->current) || token_is_name(p->current, "print") ||
      token_is_name(p->current, "size") || token_is_name(p->current, "alignment") ||
      token_is_name(p->current, "offset") || token_is_name(p->current, "align") ||
      token_is_name(p->current, "callback")) error(p, "Duplicate or reserved callback type name");
  sig->function.name = token_to_string(p->current);
  advance(p);
  expect(p, TOK_LPAREN, "Expected '(' after callback type name");
  sig->function.parameters = calloc(32, sizeof(struct Parameter));
  if (p->current.kind != TOK_RPAREN) do {
    if (sig->function.parameter_count == 32) error(p, "Too many callback parameters");
    struct Parameter* param = &sig->function.parameters[sig->function.parameter_count++];
    param->span = p->current.span;
    param->type = parse_type_reference(p, &param->struct_name, &param->struct_tagged);
    depth = 0;
    while (match(p, TOK_STAR)) depth++;
    param->array_length = shape_pointer(depth);
    if (p->current.kind == TOK_IDENT) { param->name = token_to_string(p->current); advance(p); }
  } while (match(p, TOK_COMMA));
  expect(p, TOK_RPAREN, "Expected ')' after callback parameters");
  b8 expression = FALSE;
  parse_attributes(p, &sig->function.nodiscard, &expression, NULL);
  if (expression) error(p, "@expression requires a function body");
  expect(p, TOK_SEMI, "Expected ';' after callback declaration");
  if (p->callback_count == 128) error(p, "Too many callback types");
  struct CallbackType* cb = calloc(1, sizeof(struct CallbackType));
  cb->name = sig->function.name;
  cb->signature = sig;
  cb->type = (enum TypeKind)(TYPE_CALLBACK_BASE + p->callback_count++);
  cb->next = p->callbacks;
  p->callbacks = cb;
}

struct IncludeIdentity {
#ifdef _WIN32
  DWORD volume, high, low;
#else
  dev_t device;
  ino_t inode;
#endif
  struct IncludeIdentity* next;
};

struct IncludeFrame {
  struct Lexer lexer;
  struct Token token;
  struct IncludeFrame* previous;
};

internal b8 include_identity(FILE* file, struct IncludeIdentity* id) {
#ifdef _WIN32
  BY_HANDLE_FILE_INFORMATION info;
  if (!GetFileInformationByHandle((HANDLE)_get_osfhandle(_fileno(file)), &info) ||
      (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return FALSE;
  id->volume = info.dwVolumeSerialNumber;
  id->high = info.nFileIndexHigh;
  id->low = info.nFileIndexLow;
#else
  struct stat info;
  if (fstat(fileno(file), &info) || !S_ISREG(info.st_mode)) return FALSE;
  id->device = info.st_dev;
  id->inode = info.st_ino;
#endif
  return TRUE;
}

internal b8 include_seen(struct IncludeIdentity** seen, FILE* file, struct SourceSpan span) {
  struct IncludeIdentity id;
  if (!include_identity(file, &id)) {
    diagnostic_error(span, "Cannot identify included file");
    exit(1);
  }
  for (struct IncludeIdentity* old = *seen; old; old = old->next) {
#ifdef _WIN32
    if (old->volume == id.volume && old->high == id.high && old->low == id.low) return TRUE;
#else
    if (old->device == id.device && old->inode == id.inode) return TRUE;
#endif
  }
  struct IncludeIdentity* entry = malloc(sizeof(*entry));
  *entry = id;
  entry->next = *seen;
  *seen = entry;
  return FALSE;
}

internal char* include_path(const char* including, const char* name) {
  size_t prefix = 0;
  if (name[0] != '/'
#ifdef _WIN32
      && name[0] != '\\' && !(name[0] && name[1] == ':')
#endif
      ) {
    for (size_t i = 0; including && including[i]; i++)
      if (including[i] == '/'
#ifdef _WIN32
          || including[i] == '\\'
#endif
          ) prefix = i + 1;
  }
  char* path = malloc(prefix + strlen(name) + 1);
  if (prefix) memcpy(path, including, prefix);
  strcpy(path + prefix, name);
  return path;
}

internal void include_file(struct Parser* p, struct IncludeIdentity** seen,
                           struct IncludeFrame** frames) {
  struct SourceSpan span = p->current.span;
  advance(p);
  if (p->current.kind != TOK_STRING_LITERAL) error(p, "Expected include filename");
  char* name = decode_quoted(p, p->current, FALSE, NULL);
  advance(p);
  expect(p, TOK_SEMI, "Expected ';' after include");
  char* path = include_path(p->lexer.file, name);
  free(name);
  FILE* file = fopen(path, "rb");
  if (!file) {
    diagnostic_error(span, "Cannot open included file: %s", path);
    exit(1);
  }
  if (p->dependency) p->dependency(p->dependency_context, path);
  if (include_seen(seen, file, span)) {
    fclose(file);
    free(path);
    return;
  }
  if (fseek(file, 0, SEEK_END)) goto read_error;
  long length = ftell(file);
  if (length < 0 || fseek(file, 0, SEEK_SET)) goto read_error;
  char* source = malloc((size_t)length + 1);
  if (!source || fread(source, 1, (size_t)length, file) != (size_t)length) goto read_error;
  if (memchr(source, 0, (size_t)length)) goto read_error;
  source[length] = 0;
  fclose(file);
  struct IncludeFrame* frame = malloc(sizeof(*frame));
  *frame = (struct IncludeFrame){p->lexer, p->current, *frames};
  *frames = frame;
  diagnostic_set_source(path, source);
  init_lexer(&p->lexer, source);
  if (p->header_cache) token_cache_begin(&p->lexer, p->header_cache, (size_t)length, &p->cache_stats);
  advance(p);
  return;
read_error:
  fclose(file);
  diagnostic_error(span, "Cannot read included file: %s", path);
  exit(1);
}

struct ConditionalFrame {
  const char* source;
  b8 then_branch;
  struct ConditionalFrame* previous;
};

internal void skip_conditional_block(struct Parser* p) {
  expect(p, TOK_LBRACE, "Expected '{' for @comptime if branch");
  unsigned depth = 1;
  while (depth) {
    if (p->current.kind == TOK_EOF) error(p, "Expected '}' for @comptime if branch");
    if (p->current.kind == TOK_LBRACE) depth++;
    if (p->current.kind == TOK_RBRACE) depth--;
    advance(p);
  }
}

internal void enter_conditional_block(struct Parser* p, struct ConditionalFrame** frames, b8 then_branch) {
  expect(p, TOK_LBRACE, "Expected '{' for @comptime if branch");
  struct ConditionalFrame* frame = malloc(sizeof(*frame));
  *frame = (struct ConditionalFrame){p->lexer.source, then_branch, *frames};
  *frames = frame;
}

// Return the first function, linked to later declarations via function.next.
// This also preserves compatibility with existing single-main parser tests.
struct Ast* parse_program(struct Parser* p) {
  struct Ast* first = NULL;
  struct Ast* last = NULL;
  int count = 0;
  struct StructDef* first_struct = NULL;
  struct StructDef* last_struct = NULL;
  int struct_count = 0;
  struct Ast* first_global = NULL;
  struct Ast* last_global = NULL;

  struct IncludeIdentity* seen = NULL;
  struct IncludeFrame* frames = NULL;
  struct ConditionalFrame* conditions = NULL;
  if (p->input_path) {
    if (p->dependency) p->dependency(p->dependency_context, p->input_path);
    FILE* root = fopen(p->input_path, "rb");
    if (root) { include_seen(&seen, root, p->current.span); fclose(root); }
    if (p->lexer.file && strcmp(p->lexer.file, p->input_path) != 0) {
      root = fopen(p->lexer.file, "rb");
      if (root) { include_seen(&seen, root, p->current.span); fclose(root); }
    }
  }
  for (;;) {
    if (p->current.kind == TOK_EOF) {
      if (conditions && conditions->source == p->lexer.source)
        error(p, "Expected '}' for @comptime if branch");
      if (!frames) break;
      token_cache_end(&p->lexer);
      struct IncludeFrame* frame = frames;
      p->lexer = frame->lexer;
      p->current = frame->token;
      frames = frame->previous;
      free(frame);
      diagnostic_set_source(p->lexer.file, p->lexer.source);
      continue;
    }
    if (p->current.kind == TOK_RBRACE && conditions && conditions->source == p->lexer.source) {
      struct ConditionalFrame* frame = conditions;
      conditions = frame->previous;
      advance(p);
      if (frame->then_branch && match(p, TOK_ELSE)) skip_conditional_block(p);
      free(frame);
      continue;
    }
    if (comptime_if_start(p)) {
      struct Ast* condition = parse_comptime_condition(p);
      // Literal booleans need no semantic pass.
      if (!p->condition && condition->kind != AST_BOOL) error(p, "File-scope @comptime if requires semantic evaluation");
      // A synthetic root exposes the declarations parsed so far without changing their links.
      struct Ast prefix = {0};
      prefix.kind = AST_FUNCTION;
      prefix.span = condition->span;
      prefix.function.merged_declaration = TRUE;
      prefix.function.next = first;
      prefix.function.globals = first_global;
      prefix.function.struct_defs = first_struct;
      prefix.function.callbacks = p->callbacks;
      prefix.function.enums = p->enums;
      b8 selected;
      if (condition->kind == AST_BOOL) selected = condition->bool_value;
      else if (!p->condition(p->condition_context, &prefix, condition, &selected)) exit(1);
      if (selected) enter_conditional_block(p, &conditions, TRUE);
      else {
        skip_conditional_block(p);
        if (match(p, TOK_ELSE)) enter_conditional_block(p, &conditions, FALSE);
      }
      continue;
    }
    if (token_is_name(p->current, "include")) { include_file(p, &seen, &frames); continue; }
    if (token_is_name(p->current, "callback")) { parse_callback_type(p); continue; }
    if (p->current.kind == TOK_ENUM) { parse_enum_definition(p); continue; }
    if (p->current.kind == TOK_CONST) {
      struct Ast* decl = parse_statement(p);
      if (last_global) last_global->storage_next = decl;
      else first_global = decl;
      last_global = decl;
      continue;
    }
    if (p->current.kind == TOK_GLOBAL || p->current.kind == TOK_PERSIST || p->current.kind == TOK_THREAD_LOCAL) {
      b8 tls = p->current.kind == TOK_THREAD_LOCAL;
      advance(p);
      struct Ast* decl = parse_statement(p);
      if (decl->kind != AST_VAR_DECL && decl->kind != AST_ARRAY_DECL &&
          decl->kind != AST_STRUCT_VAR_DECL)
        error(p, "global or persist requires a variable declaration");
      if (decl->persistent_storage) error(p, "duplicate storage modifier");
      decl->persistent_storage = TRUE;
      decl->thread_local_storage = tls;
      if (last_global) last_global->storage_next = decl;
      else first_global = decl;
      last_global = decl;
      continue;
    }
    if ((p->current.kind == TOK_STRUCT || p->current.kind == TOK_UNION)) {
      struct Lexer lookahead = p->lexer;
      next_token(&lookahead);
      struct Token after_name = next_token(&lookahead);
      if (after_name.kind == TOK_LBRACE || after_name.kind == TOK_ALIAS) {
        if (struct_count++ == 128)
          error(p, "Too many struct definitions");
        struct StructDef* def = parse_struct_definition(p, &first, &last);
        if (last_struct) last_struct->next = def;
        else first_struct = def;
        last_struct = def;
        continue;
      }
    }
    if (!is_type_token(p->current.kind) &&
        p->current.kind != TOK_STRUCT && p->current.kind != TOK_UNION && p->current.kind != TOK_IDENT &&
        p->current.kind != TOK_EXTERN && p->current.kind != TOK_AT &&
        p->current.kind != TOK_INTERNAL)
      error(p, "Unexpected token after function");

    if (count++ == 128)
      error(p, "Too many functions");

    struct Ast* fn = parse_function(p, NULL);
    if (last)
      last->function.next = fn;
    else
      first = fn;
    last = fn;
  }

  if (!first) {
    if (!p->allow_empty_unit) error(p, "Expected function");
    first = calloc(1, sizeof(*first));
    first->kind = AST_FUNCTION;
    first->span = p->current.span;
    first->function.merged_declaration = TRUE;
  }
  while (seen) {
    struct IncludeIdentity* next = seen->next;
    free(seen);
    seen = next;
  }

  first->function.struct_defs = first_struct;
  first->function.globals = first_global;
  first->function.callbacks = p->callbacks;
  first->function.enums = p->enums;
  return first;
}
