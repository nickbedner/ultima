#include "parser.h"
#include "ultima_base.h"

#include <errno.h>
#include <math.h>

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
  advance(p);
}

static struct Ast* parse_expression(struct Parser* p);

// Called after consuming the function name. Supports zero or more arguments.
internal struct Ast* parse_call(struct Parser* p, char* name, struct SourceSpan name_span) {
  expect(p, TOK_LPAREN, "Expected '(' after function name");

  struct Ast** args = malloc(sizeof(struct Ast*) * 32);
  int count = 0;

  if (p->current.kind != TOK_RPAREN) {
    do {
      if (count == 32)
        error(p, "Too many function arguments");
      args[count++] = parse_expression(p);
    } while (match(p, TOK_COMMA));
  }

  expect(p, TOK_RPAREN, "Expected ')' after arguments");
  struct Ast* node = malloc(sizeof(struct Ast));
  node->kind = AST_CALL;
  node->span = name_span;
  node->call.callee = name;
  node->call.args = args;
  node->call.arg_count = count;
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

static struct Ast* parse_primary(struct Parser* p) {
  struct Ast* node;
  struct SourceSpan start_span = p->current.span;

  if (p->current.kind == TOK_STRING_LITERAL) {
    node = malloc(sizeof(struct Ast));
    node->kind = AST_STRING;
    node->span = start_span;
    node->string_value = decode_quoted(p, p->current, FALSE, NULL);
    advance(p);
    return node;
  }

  if (p->current.kind == TOK_CHAR_LITERAL) {
    node = malloc(sizeof(struct Ast));
    node->kind = AST_CHAR;
    node->span = start_span;
    char* decoded = decode_quoted(p, p->current, TRUE, &node->char_value);
    free(decoded);
    advance(p);
    return node;
  }

  if (p->current.kind == TOK_TRUE || p->current.kind == TOK_FALSE) {
    node = malloc(sizeof(struct Ast));
    node->kind = AST_BOOL;
    node->span = start_span;
    node->bool_value = p->current.kind == TOK_TRUE;
    advance(p);
    return node;
  }

  if (p->current.kind == TOK_FLOAT) {
    node = malloc(sizeof(struct Ast));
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
    node = malloc(sizeof(struct Ast));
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
      return parse_call(p, name, name_span);

    if (match(p, TOK_DOT)) {
      if (p->current.kind != TOK_IDENT)
        error(p, "Expected field name after '.'");
      char* field = token_to_string(p->current);
      advance(p);
      node = malloc(sizeof(struct Ast));
      node->kind = AST_FIELD;
      node->span = name_span;
      node->field.object = name;
      node->field.field = field;
      return node;
    }

    if (match(p, TOK_LBRACKET)) {
      struct Ast* offset = parse_expression(p);
      expect(p, TOK_RBRACKET, "Expected ']' after array index");
      node = malloc(sizeof(struct Ast));
      node->kind = AST_INDEX;
      node->span = name_span;
      node->index.name = name;
      node->index.offset = offset;
      return node;
    }

    node = malloc(sizeof(struct Ast));
    node->kind = AST_IDENT;
    node->span = name_span;
    node->name = name;
    return node;
  }

  if (match(p, TOK_LPAREN)) {
    node = parse_expression(p);
    expect(p, TOK_RPAREN, "Expected ')'");
    return node;
  }

  error(p, "Expected expression");
  return NULL;
}

static struct Ast* parse_unary(struct Parser* p) {
  struct SourceSpan start_span = p->current.span;
  if (match(p, TOK_BANG)) {
    struct Ast* node = malloc(sizeof(struct Ast));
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

    struct Ast* node = malloc(sizeof(struct Ast));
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

    struct Ast* node = malloc(sizeof(struct Ast));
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

    struct Ast* node = malloc(sizeof(struct Ast));
    node->kind = AST_BINARY;
    node->span = left->span;
    node->binary.op = op;
    node->binary.left = left;
    node->binary.right = right;

    left = node;
  }

  return left;
}

static struct Ast* parse_comparison(struct Parser* p) {
  struct Ast* left = parse_addition(p);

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
    struct Ast* right = parse_addition(p);
    struct Ast* node = malloc(sizeof(struct Ast));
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
    struct Ast* node = malloc(sizeof(struct Ast));
    node->kind = AST_BINARY;
    node->span = left->span;
    node->binary.op = op;
    node->binary.left = left;
    node->binary.right = right;
    left = node;
  }

  return left;
}

// Precedence (low to high): ||, &&, equality, comparison, +/-, */%, unary.
static struct Ast* parse_logical_and(struct Parser* p) {
  struct Ast* left = parse_equality(p);
  while (match(p, TOK_AND_AND)) {
    struct Ast* right = parse_equality(p);
    struct Ast* node = malloc(sizeof(struct Ast));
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
    struct Ast* node = malloc(sizeof(struct Ast));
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
    case TOK_R32: case TOK_R64:
    case TOK_BOOL: case TOK_VOID:
    case TOK_CHAR: case TOK_STR: return TRUE;
    default: return FALSE;
  }
}

internal enum TypeKind parse_type(struct Parser* p) {
  enum TypeKind type;

  switch (p->current.kind) {
    case TOK_I8:  type = TYPE_I8; break;
    case TOK_I16: type = TYPE_I16; break;
    case TOK_U8:  type = TYPE_U8; break;
    case TOK_U16: type = TYPE_U16; break;
    case TOK_U32: type = TYPE_U32; break;
    case TOK_U64: type = TYPE_U64; break;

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
  if (match(p, TOK_STRUCT)) {
    *tagged = TRUE;
    if (p->current.kind != TOK_IDENT)
      error(p, "Expected struct type name");
    *struct_name = token_to_string(p->current);
    advance(p);
    return TYPE_STRUCT;
  }
  if (p->current.kind == TOK_IDENT) {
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
    case TOK_PLUS_PLUS:   op = ASSIGN_INC; break;
    case TOK_MINUS_MINUS: op = ASSIGN_DEC; break;
    default: error(p, "Expected assignment or update operator"); return NULL;
  }
  advance(p);

  if (op != ASSIGN_INC && op != ASSIGN_DEC)
    value = parse_expression(p);

  if (semicolon)
    expect(p, TOK_SEMI, "Expected ';' after assignment");

  struct Ast* node = malloc(sizeof(struct Ast));
  node->kind = AST_ASSIGN;
  node->span = name_span;
  node->assign.op = op;
  node->assign.name = name;
  node->assign.value = value;
  return node;
}

internal struct Ast* parse_struct_variable(struct Parser* p) {
  struct SourceSpan type_span = p->current.span;
  b8 tagged = match(p, TOK_STRUCT);
  if (p->current.kind != TOK_IDENT)
    error(p, "Expected struct type name");
  char* struct_name = token_to_string(p->current);
  advance(p);
  if (p->current.kind != TOK_IDENT)
    error(p, "Expected variable name after struct type");
  char* name = token_to_string(p->current);
  advance(p);
  expect(p, TOK_EQUAL, "Expected '=' before struct initializer");
  struct Ast** values = NULL;
  struct Ast* value = NULL;
  int count = 0;
  if (match(p, TOK_LBRACE)) {
    values = malloc(sizeof(struct Ast*) * 64);
    if (p->current.kind != TOK_RBRACE) {
      do {
        if (count == 64) error(p, "Too many struct initializer values");
        values[count++] = parse_expression(p);
      } while (match(p, TOK_COMMA) && p->current.kind != TOK_RBRACE);
    }
    expect(p, TOK_RBRACE, "Expected '}' after struct initializer");
  } else {
    value = parse_expression(p);
  }
  expect(p, TOK_SEMI, "Expected ';' after struct declaration");
  struct Ast* node = malloc(sizeof(struct Ast));
  node->kind = AST_STRUCT_VAR_DECL;
  node->span = type_span;
  node->struct_var.struct_name = struct_name;
  node->struct_var.tagged = tagged;
  node->struct_var.name = name;
  node->struct_var.values = values;
  node->struct_var.value_count = count;
  node->struct_var.value = value;
  return node;
}

static struct Ast* parse_statement(struct Parser* p) {
  struct SourceSpan start_span = p->current.span;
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

    struct Ast* node = malloc(sizeof(struct Ast));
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

    struct Ast* node = malloc(sizeof(struct Ast));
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

    struct Ast* node = malloc(sizeof(struct Ast));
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
    struct Ast* node = malloc(sizeof(struct Ast));
    node->kind = AST_BREAK;
    node->span = start_span;
    return node;
  }

  if (match(p, TOK_CONTINUE)) {
    if (p->loop_depth == 0)
      error(p, "continue outside loop");

    expect(p, TOK_SEMI, "Expected ';' after continue");
    struct Ast* node = malloc(sizeof(struct Ast));
    node->kind = AST_CONTINUE;
    node->span = start_span;
    return node;
  }

  // Tagged struct declarations require `struct`; aliases use their own type name.
  if (p->current.kind == TOK_STRUCT)
    return parse_struct_variable(p);
  if (p->current.kind == TOK_IDENT) {
    struct Lexer lookahead = p->lexer;
    struct Token following = next_token(&lookahead);
    if (following.kind == TOK_IDENT)
      return parse_struct_variable(p);
  }

  // Local declarations use a type-first syntax: i32 value or i32[5] values.
  if (is_type_token(p->current.kind)) {
    enum TypeKind type = parse_type(p);
    if (type == TYPE_VOID)
      error(p, "void is not allowed for variables");

    int array_length = 0;
    if (match(p, TOK_LBRACKET)) {
      if (p->current.kind != TOK_INT)
        error(p, "Array length must be a positive integer literal");
      char* length_text = token_to_string(p->current);
      char* end = NULL;
      errno = 0;
      unsigned long long length = strtoull(length_text, &end, 10);
      if (errno || *end || length == 0 || length > 4096)
        error(p, "Array length must be between 1 and 4096");
      free(length_text);
      advance(p);
      expect(p, TOK_RBRACKET, "Expected ']' after array length");
      array_length = (int)length;
    }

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
      expect(p, TOK_LBRACE, "Expected '{' for array initializer");
      struct Ast** values = malloc(sizeof(struct Ast*) * (size_t)array_length);
      int count = 0;
      if (p->current.kind != TOK_RBRACE) {
        do {
          if (count == array_length)
            error(p, "Too many array initializer values");
          values[count++] = parse_expression(p);
        } while (match(p, TOK_COMMA) && p->current.kind != TOK_RBRACE);
      }
      expect(p, TOK_RBRACE, "Expected '}' after array initializer");
      if (count != array_length)
        error(p, "Array initializer must have exactly the declared number of values");
      expect(p, TOK_SEMI, "Expected ';' after array declaration");
      struct Ast* array = malloc(sizeof(struct Ast));
      array->kind = AST_ARRAY_DECL;
      array->span = name_span;
      array->array_decl.type = type;
      array->array_decl.name = name;
      array->array_decl.length = array_length;
      array->array_decl.values = values;
      array->array_decl.value_count = count;
      return array;
    }

    expect(p, TOK_EQUAL, "Expected '='");

    struct Ast* value = parse_expression(p);
    expect(p, TOK_SEMI, "Expected ';'");

    struct Ast* node = malloc(sizeof(struct Ast));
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

    struct Ast* node = malloc(sizeof(struct Ast));
    node->kind = AST_RETURN;
    node->span = start_span;
    node->return_value = value;

    return node;
  }

  // Assignment or function call, both beginning with an identifier.
  if (p->current.kind == TOK_IDENT) {
    struct SourceSpan name_span = p->current.span;
    char* name = token_to_string(p->current);
    advance(p);

    if (is_update_token(p->current.kind))
      return parse_update(p, name, name_span, TRUE);

    if (match(p, TOK_DOT)) {
      if (p->current.kind != TOK_IDENT)
        error(p, "Expected field name after '.'");
      char* field = token_to_string(p->current);
      advance(p);
      expect(p, TOK_EQUAL, "Expected '=' after struct field");
      struct Ast* value = parse_expression(p);
      expect(p, TOK_SEMI, "Expected ';' after field assignment");
      struct Ast* node = malloc(sizeof(struct Ast));
      node->kind = AST_FIELD_ASSIGN;
      node->span = name_span;
      node->field_assign.object = name;
      node->field_assign.field = field;
      node->field_assign.value = value;
      return node;
    }

    if (match(p, TOK_LBRACKET)) {
      struct Ast* offset = parse_expression(p);
      expect(p, TOK_RBRACKET, "Expected ']' after array index");
      expect(p, TOK_EQUAL, "Expected '=' after array index");
      struct Ast* value = parse_expression(p);
      expect(p, TOK_SEMI, "Expected ';' after array assignment");
      struct Ast* node = malloc(sizeof(struct Ast));
      node->kind = AST_INDEX_ASSIGN;
      node->span = name_span;
      node->index_assign.name = name;
      node->index_assign.offset = offset;
      node->index_assign.value = value;
      return node;
    }

    struct Ast* node = parse_call(p, name, name_span);
    expect(p, TOK_SEMI, "Expected ';'");
    return node;
  }

  error(p, "Unknown statement");
  return NULL;
}

internal struct Ast* parse_block(struct Parser* p) {
  struct SourceSpan start_span = p->current.span;
  expect(p, TOK_LBRACE, "Expected '{'");

  struct Ast** statements = malloc(sizeof(struct Ast*) * 256);
  int count = 0;

  while (p->current.kind != TOK_RBRACE) {
    if (p->current.kind == TOK_EOF)
      error(p, "Expected '}' before end of file");

    if (count == 256)
      error(p, "Too many statements in block");

    statements[count++] = parse_statement(p);
  }

  expect(p, TOK_RBRACE, "Expected '}'");

  struct Ast* block = malloc(sizeof(struct Ast));
  block->kind = AST_BLOCK;
  block->span = start_span;
  block->block.statements = statements;
  block->block.count = count;

  return block;
}

static struct Ast* parse_function(struct Parser* p) {
  char* return_struct_name;
  b8 return_struct_tagged;
  enum TypeKind return_type = parse_type_reference(p,
    &return_struct_name, &return_struct_tagged);

  if (p->current.kind != TOK_IDENT)
    error(p, "Expected function name");

  struct SourceSpan name_span = p->current.span;
  char* name = token_to_string(p->current);
  advance(p);

  if (!match(p, TOK_LPAREN))
    error(p, "Unexpected token after function");
  struct Parameter* params = malloc(sizeof(struct Parameter) * 32);
  int count = 0;

  if (p->current.kind != TOK_RPAREN) {
    do {
      if (count == 32)
        error(p, "Too many function parameters");

      char* parameter_struct_name;
      b8 parameter_struct_tagged;
      enum TypeKind type = parse_type_reference(p,
        &parameter_struct_name, &parameter_struct_tagged);
      if (type == TYPE_VOID)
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

      params[count].type = type;
      params[count].name = param_name;
      params[count].span = param_span;
      params[count].struct_name = parameter_struct_name;
      params[count].struct_tagged = parameter_struct_tagged;
      count++;
    } while (match(p, TOK_COMMA));
  }

  expect(p, TOK_RPAREN, "Expected ')' after parameters");
  struct Ast* body = parse_block(p);

  struct Ast* fn = malloc(sizeof(struct Ast));
  fn->kind = AST_FUNCTION;
  fn->span = name_span;
  fn->function.name = name;
  fn->function.return_type = return_type;
  fn->function.return_struct_name = return_struct_name;
  fn->function.return_struct_tagged = return_struct_tagged;
  fn->function.parameters = params;
  fn->function.parameter_count = count;
  fn->function.body = body;
  fn->function.next = NULL;
  fn->function.struct_defs = NULL;
  return fn;
}

internal struct StructDef* parse_struct_definition(struct Parser* p) {
  struct SourceSpan span = p->current.span;
  expect(p, TOK_STRUCT, "Expected 'struct'");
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
  while (p->current.kind != TOK_RBRACE) {
    if (count == 64)
      error(p, "Too many struct fields");
    if (!is_type_token(p->current.kind))
      error(p, "Expected primitive field type");
    enum TypeKind type = parse_type(p);
    if (type == TYPE_VOID)
      error(p, "struct field cannot be void");
    if (p->current.kind == TOK_LBRACKET)
      error(p, "Array fields are not supported yet");
    if (p->current.kind != TOK_IDENT)
      error(p, "Expected struct field name");
    struct SourceSpan field_span = p->current.span;
    char* field_name = token_to_string(p->current);
    advance(p);
    for (int i = 0; i < count; i++)
      if (strcmp(fields[i].name, field_name) == 0)
        error(p, "Duplicate struct field name");
    expect(p, TOK_SEMI, "Expected ';' after struct field");
    fields[count++] = (struct StructField){field_name, type, field_span};
  }
  expect(p, TOK_RBRACE, "Expected '}' after struct fields");
  expect(p, TOK_SEMI, "Expected ';' after struct definition");
  if (count == 0)
    error(p, "Struct must declare at least one field");
  struct StructDef* def = malloc(sizeof(struct StructDef));
  *def = (struct StructDef){name, alias, fields, count, span, NULL};
  return def;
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

  while (p->current.kind != TOK_EOF) {
    if (p->current.kind == TOK_STRUCT) {
      struct Lexer lookahead = p->lexer;
      next_token(&lookahead);
      struct Token after_name = next_token(&lookahead);
      if (after_name.kind == TOK_LBRACE || after_name.kind == TOK_ALIAS) {
        if (struct_count++ == 128)
          error(p, "Too many struct definitions");
        struct StructDef* def = parse_struct_definition(p);
        if (last_struct) last_struct->next = def;
        else first_struct = def;
        last_struct = def;
        continue;
      }
    }
    if (!is_type_token(p->current.kind) &&
        p->current.kind != TOK_STRUCT && p->current.kind != TOK_IDENT)
      error(p, "Unexpected token after function");

    if (count++ == 128)
      error(p, "Too many functions");

    struct Ast* fn = parse_function(p);
    if (last)
      last->function.next = fn;
    else
      first = fn;
    last = fn;
  }

  if (!first)
    error(p, "Expected function");

  first->function.struct_defs = first_struct;
  return first;
}
