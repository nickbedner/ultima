#include "parser_internal.h"

static struct Ast* parse_block(struct Parser* p);
static struct Ast* parse_statement_inner(struct Parser* p);

internal b8 is_update_token(enum TokenKind kind) {
  return kind == TOK_EQUAL || kind == TOK_PLUS_EQUAL ||
         kind == TOK_MINUS_EQUAL || kind == TOK_STAR_EQUAL ||
         kind == TOK_SLASH_EQUAL || kind == TOK_PERCENT_EQUAL ||
         kind == TOK_AND_EQUAL || kind == TOK_OR_EQUAL || kind == TOK_XOR_EQUAL ||
         kind == TOK_SHIFT_LEFT_EQUAL || kind == TOK_SHIFT_RIGHT_EQUAL ||
         kind == TOK_PLUS_PLUS || kind == TOK_MINUS_MINUS;
}

internal enum AssignOp parse_assign_operator(struct Parser* p) {
  enum AssignOp op;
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
    default: error(p, "Expected assignment or update operator"); return ASSIGN_SET;
  }
  return op;
}

internal enum AssignOp parse_place_assign_operator(struct Parser* p, const char* message) {
  if (!is_update_token(p->current.kind)) error(p, message);
  enum AssignOp op = parse_assign_operator(p);
  advance(p);
  return op;
}

// Assignment and postfix updates are statements, not value expressions.
internal struct Ast* parse_update(struct Parser* p, char* name, struct SourceSpan name_span, b8 semicolon) {
  enum AssignOp op;
  struct Ast* value = NULL;

  op = parse_assign_operator(p);
  advance(p);

  if (op != ASSIGN_INC && op != ASSIGN_DEC)
    value = parser_parse_expression(p);

  if (semicolon)
    expect(p, TOK_SEMI, "Expected ';' after assignment");

  struct Ast* node = parser_node(p);
  node->kind = AST_ASSIGN;
  node->span = name_span;
  node->assign.op = op;
  node->assign.name = name;
  node->assign.value = value;
  return node;
}

// Positive lengths describe owned arrays or bounded borrowed parameters.
// Contextual marker only in a complete declaration initializer. Other uses
// of this spelling (e.g. a function call or parenthesized expression) remain legal.
b8 parser_take_uninitialized(struct Parser* p) {
  if (!token_is_name(p->current, "uninitialized")) return FALSE;
  struct Lexer look = p->lexer;
  if (next_token(&look).kind != TOK_SEMI) return FALSE;
  advance(p);
  return TRUE;
}

internal struct Ast* parse_array_initializer(struct Parser* p, enum TypeKind type,
    char* name, struct SourceSpan span, i64 length, struct Ast* bound, char* struct_name, b8 tagged) {
  struct Ast* node = parser_node(p);
  node->kind = AST_ARRAY_DECL;
  node->span = span;
  node->array_decl.type = type;
  node->array_decl.name = name;
  node->array_decl.length = length;
  node->array_decl.length_expr = bound;
  node->array_decl.struct_name = struct_name;
  node->array_decl.tagged = tagged;
  if (parser_take_uninitialized(p)) {
    node->uninitialized_storage = TRUE;
  } else if (length > 0 && p->current.kind == TOK_LBRACE) {
    struct Ast* literal = parser_parse_struct_literal(p);
    if (shape_is_multi_array(length) || literal->struct_literal.designators) {
      literal->kind = AST_ARRAY_LITERAL;
      node->array_decl.initializer = literal;
    } else {
      // Preserve the original declaration AST and exact-count positional rule.
      node->array_decl.values = literal->struct_literal.values;
      node->array_decl.value_count = literal->struct_literal.count;
      if (!bound && node->array_decl.value_count > shape_array_count(length))
        error(p, "Too many array initializer values");
      if (!bound && node->array_decl.value_count != shape_array_count(length))
        error(p, "Array initializer must have exactly the declared number of values");
    }
  } else {
    node->array_decl.initializer = parser_parse_expression(p);
  }
  expect(p, TOK_SEMI, "Expected ';' after array declaration");
  return node;
}

internal struct Ast* parse_struct_variable(struct Parser* p) {
  struct SourceSpan span = p->current.span;
  b8 tagged;
  char* struct_name;
  i64 base;
  if (parser_parse_shaped_reference(p, &struct_name, &tagged, &base) != TYPE_STRUCT)
    error(p, "Expected aggregate type");
  struct Ast* bound = NULL;
  i64 length = parser_parse_pointer_array_suffix(p, parser_parse_alias_extent(p, base, FALSE, &bound));
  length = parser_parse_multi_array_suffix(p, length, bound);
  length = parser_parse_array_pointer_suffix(p, length, bound);
  if (p->current.kind != TOK_IDENT)
    error(p, "Expected variable name after struct type");
  char* name = token_identifier(p, p->current);
  advance(p);
  if (p->current.kind == TOK_LBRACKET)
    error(p, "Array length must follow the type, e.g. Player[5] players");
  expect(p, TOK_EQUAL, "Expected '=' before struct initializer");
  if (length)
    return parse_array_initializer(p, TYPE_STRUCT, name, span, length, bound, struct_name, tagged);
  b8 uninit = parser_take_uninitialized(p);
  struct Ast* initializer = uninit ? NULL : p->current.kind == TOK_LBRACE
    ? parser_parse_struct_literal(p) : parser_parse_expression(p);
  expect(p, TOK_SEMI, "Expected ';' after struct declaration");
  struct Ast* node = parser_node(p);
  node->kind = AST_STRUCT_VAR_DECL;
  node->span = span;
  node->struct_var.struct_name = struct_name;
  node->struct_var.tagged = tagged;
  node->struct_var.name = name;
  node->uninitialized_storage = uninit;
  if (initializer && initializer->kind == AST_STRUCT_LITERAL && !initializer->struct_literal.designators) {
    node->struct_var.values = initializer->struct_literal.values;
    node->struct_var.value_count = initializer->struct_literal.count;
  } else {
    node->struct_var.value = initializer;
  }
  return node;
}

struct Ast* parser_parse_statement(struct Parser* p) {
  u32 requested = 0;
  struct Ast* alignment_expr = NULL;
  b8 tls = match(p, TOK_THREAD_LOCAL);
  b8 persistent = tls || match(p, TOK_PERSIST);
  if (named_call_start(p, "align")) {
    advance(p);
    expect(p, TOK_LPAREN, "Expected '(' after align");
    struct Lexer look = p->lexer;
    if (p->current.kind == TOK_INT && next_token(&look).kind == TOK_RPAREN) {
      u64 amount;
      if (!token_integer(p->current, &amount) || !amount || amount > (1ULL << 29) || (amount & (amount - 1)))
        error(p, "align requires a positive power-of-two integer at most 536870912");
      requested = (u32)amount;
      advance(p);
    } else {
      if (p->current.kind == TOK_RPAREN) error(p, "align requires an integer expression");
      alignment_expr = parser_parse_expression(p);
    }
    expect(p, TOK_RPAREN, "Expected ')' after align");
    if (!persistent) {
      tls = match(p, TOK_THREAD_LOCAL);
      persistent = tls || match(p, TOK_PERSIST);
    }
    if (!parser_is_type_token(p->current.kind) && p->current.kind != TOK_STRUCT && p->current.kind != TOK_UNION &&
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

internal b8 loop_hint_token(struct Token token) {
  return token_is_name(token, "unroll") || token_is_name(token, "nounroll") ||
    token_is_name(token, "vectorize") || token_is_name(token, "novectorize");
}

// Contextual do requires a braced body, preserving ordinary identifiers.
internal b8 do_loop_start(struct Parser* p) {
  if (!token_is_name(p->current, "do")) return FALSE;
  struct Lexer look = p->lexer;
  return next_token(&look).kind == TOK_LBRACE;
}

internal b8 loop_hint_start(struct Parser* p) {
  if (p->current.kind != TOK_AT) return FALSE;
  struct Lexer look = p->lexer;
  return loop_hint_token(next_token(&look));
}

// Deferred actions have no declarations or control transfers of their own.
internal b8 defer_action_allowed(struct Ast* node) {
  switch (node->kind) {
    case AST_ASSIGN: case AST_FIELD_ASSIGN: case AST_INDEX_ASSIGN:
      return TRUE;
    case AST_CALL: return node->call.asm_type == TYPE_INVALID;
    case AST_BLOCK:
      for (int i = 0; i < node->block.count; i++)
        if (!defer_action_allowed(node->block.statements[i])) return FALSE;
      return TRUE;
    default: return FALSE;
  }
}

// Recognize only the range header prefix; leave C-style for clauses unchanged.
internal b8 array_iteration_start(struct Parser* p) {
  struct Lexer look = p->lexer;
  struct Token token = p->current;
  if (token.kind == TOK_STAR) token = next_token(&look);
  if (token.kind != TOK_IDENT) return FALSE;
  token = next_token(&look);
  if (token.kind == TOK_COMMA) {
    if (next_token(&look).kind != TOK_IDENT) return FALSE;
    token = next_token(&look);
  }
  return token.kind == TOK_COLON;
}

internal struct Ast* parse_array_iteration(struct Parser* p, struct SourceSpan span) {
  struct Ast* node = parser_node(p);
  node->kind = AST_FOR;
  node->span = span;
  node->for_stmt.iteration_pointer = match(p, TOK_STAR);
  node->for_stmt.iteration_value = token_identifier(p, p->current);
  advance(p);
  if (match(p, TOK_COMMA)) {
    if (p->current.kind != TOK_IDENT) error(p, "Expected iteration index name");
    node->for_stmt.iteration_index = token_identifier(p, p->current);
    advance(p);
  }
  expect(p, TOK_COLON, "Expected ':' in array iteration");
  if (p->current.kind != TOK_IDENT) error(p, "Array iteration requires a named array or inline field");
  struct Ast* source = parser_node(p);
  source->kind = AST_IDENT;
  source->span = p->current.span;
  source->name = token_identifier(p, p->current);
  advance(p);
  // Restrict the source to stable named storage paths; no calls, computed
  // indices or pointer dereferences that could change the selected array.
  while (match(p, TOK_DOT)) {
    if (p->current.kind != TOK_IDENT) error(p, "Expected iteration source field name");
    struct Ast* field = parser_node(p);
    field->kind = AST_FIELD;
    field->span = source->span;
    field->field.base = source;
    field->field.field = token_identifier(p, p->current);
    advance(p);
    source = field;
  }
  node->for_stmt.iteration_source = source;
  expect(p, TOK_RPAREN, "Array iteration requires a named array or inline field");
  p->loop_depth++;
  node->for_stmt.body = parser_parse_statement(p);
  p->loop_depth--;
  return node;
}

static struct Ast* parse_statement_inner(struct Parser* p) {
  struct SourceSpan start_span = p->current.span;
  // Labels are contextual: ordinary identifiers and functions named escape
  // remain valid. A label can only prefix a loop, never a declaration.
  if (p->current.kind == TOK_IDENT) {
    struct Lexer look = p->lexer;
    struct Token next = next_token(&look);
    if (token_is_name(p->current, "fallthrough") && next.kind == TOK_SEMI)
      error(p, "fallthrough must be the final direct statement of a non-final switch case");
    if (token_is_name(p->current, "defer") &&
        (next.kind == TOK_IDENT || next.kind == TOK_STAR || next.kind == TOK_LBRACE)) {
      advance(p);
      struct Ast* node = parser_node(p);
      node->kind = AST_DEFER;
      node->span = start_span;
      node->escape_stmt.body = parser_parse_statement(p);
      if (!defer_action_allowed(node->escape_stmt.body))
        error(p, "defer requires calls, assignments or blocks of deferred actions");
      return node;
    }
    if (next.kind == TOK_COLON) {
      struct Ast* label = parser_node(p);
      label->kind = AST_LOOP_LABEL;
      label->span = start_span;
      label->escape_stmt.name = token_identifier(p, p->current);
      advance(p);
      expect(p, TOK_COLON, "Expected ':' after loop label");
      struct Ast* loop = parser_parse_statement(p);
      if (loop->kind != AST_FOR && loop->kind != AST_WHILE)
        error(p, "A loop label must prefix a for or while loop");
      label->escape_stmt.body = loop;
      return label;
    }
    if (token_is_name(p->current, "escape") && next.kind == TOK_INT)
      error(p, "escape requires a named loop label, not a numeric level");
    if (token_is_name(p->current, "escape") && next.kind == TOK_IDENT &&
        next_token(&look).kind == TOK_SEMI) {
      advance(p);
      struct Ast* node = parser_node(p);
      node->kind = AST_ESCAPE;
      node->span = start_span;
      node->escape_stmt.name = token_identifier(p, p->current);
      advance(p);
      expect(p, TOK_SEMI, "Expected ';' after escape target");
      return node;
    }
  }
  if (loop_hint_start(p)) {
    u32 unroll = 0, vectorize = 0;
    while (loop_hint_start(p)) {
      advance(p); // @
      b8 is_vector = token_is_name(p->current, "vectorize") || token_is_name(p->current, "novectorize");
      b8 disable = token_is_name(p->current, "nounroll") || token_is_name(p->current, "novectorize");
      u32* policy = is_vector ? &vectorize : &unroll;
      if (*policy) error(p, "Duplicate or conflicting loop optimization attributes");
      advance(p);
      if (disable) {
        *policy = 1;
        continue;
      }
      expect(p, TOK_LPAREN, "Expected '(' after loop optimization attribute");
      const char* diagnostic = is_vector ? "@vectorize requires a literal power-of-two width from 2 to 64" :
        "@unroll requires a literal count from 2 to 1024";
      if (p->current.kind != TOK_INT) error(p, diagnostic);
      u64 count;
      if (!token_integer(p->current, &count) || count < 2 || count > (is_vector ? 64 : 1024) ||
          (is_vector && (count & (count - 1)))) error(p, diagnostic);
      *policy = (u32)count;
      advance(p);
      expect(p, TOK_RPAREN, "Expected ')' after loop optimization count");
    }
    if (p->current.kind != TOK_FOR && p->current.kind != TOK_WHILE && !do_loop_start(p))
      error(p, "Loop optimization attributes require a for or while loop (including do-while)");
    struct Ast* loop = parse_statement_inner(p);
    loop->loop_unroll = unroll;
    loop->loop_vectorize = vectorize;
    return loop;
  }
  if (match(p, TOK_CONST)) {
    struct Ast* node = parser_node(p);
    node->kind = AST_CONST_DECL;
    node->span = start_span;
    node->var_decl.type = TYPE_INVALID;
    struct Lexer look = p->lexer;
    if (parser_is_type_token(p->current.kind) || (p->current.kind == TOK_STRUCT || p->current.kind == TOK_UNION) ||
        (p->current.kind == TOK_IDENT && next_token(&look).kind != TOK_EQUAL)) {
      i64 base;
      node->var_decl.type = parser_parse_shaped_reference(p, &node->var_decl.struct_name, &node->var_decl.tagged, &base);
      node->var_decl.length = parser_parse_alias_extent(p, base, FALSE, &node->var_decl.length_expr);
      if (shape_is_multi_array(node->var_decl.length) || shape_is_pointer_array(node->var_decl.length))
        error(p, "This constant array shape is not supported");
      if (node->var_decl.length < 0) error(p, "const cannot declare a pointer");
    }
    if (p->current.kind != TOK_IDENT) error(p, "Expected constant name");
    node->var_decl.name = token_identifier(p, p->current);
    advance(p);
    expect(p, TOK_EQUAL, "Expected '=' after constant name");
    if (parser_take_uninitialized(p)) error(p, "uninitialized constants are not supported");
    if (node->var_decl.length > 0 && p->current.kind == TOK_LBRACE) {
      struct Ast* array = parse_array_initializer(p, node->var_decl.type, node->var_decl.name, start_span,
        node->var_decl.length, node->var_decl.length_expr, node->var_decl.struct_name, node->var_decl.tagged);
      struct Ast* literal = parser_node(p);
      literal->kind = AST_ARRAY_LITERAL;
      literal->span = start_span;
      literal->struct_literal.values = array->array_decl.values;
      literal->struct_literal.count = array->array_decl.value_count;
      node->var_decl.value = array->array_decl.initializer ? array->array_decl.initializer : literal;
      // The temporary AST wrapper belongs to the parser arena.
      return node;
    }
    node->var_decl.value = p->current.kind == TOK_LBRACE ? parser_parse_struct_literal(p) : parser_parse_expression(p);
    expect(p, TOK_SEMI, "Expected ';' after constant declaration");
    return node;
  }
  if (parser_comptime_if_start(p)) {
    struct Ast* node = parser_node(p);
    node->kind = AST_COMPTIME_IF;
    node->span = start_span;
    node->if_stmt.condition = parser_parse_comptime_condition(p);
    node->if_stmt.then_branch = parse_block(p);
    if (match(p, TOK_ELSE)) node->if_stmt.else_branch = parse_block(p);
    return node;
  }
  if (parser_pure_asm_start(p)) {
    struct Ast* call = parser_parse_pure_asm(p);
    expect(p, TOK_SEMI, "Expected ';' after assembly");
    return call;
  }
  if (token_is_name(p->current, "asm")) {
    struct Lexer look = p->lexer;
    if (next_token(&look).kind == TOK_LBRACE) {
      advance(p);
      struct Ast* call = parser_parse_asm_block(p, start_span);
      expect(p, TOK_SEMI, "Expected ';' after assembly block");
      return call;
    }
  }
  // A braced block is a statement and owns its own local variables.
  if (p->current.kind == TOK_LBRACE)
    return parse_block(p);

  // Braced blocks or individual statements are both valid branch bodies.
  // A following else binds to the nearest unmatched if.
  if (match(p, TOK_IF)) {
    expect(p, TOK_LPAREN, "Expected '(' after if");
    struct Ast* condition = parser_parse_expression(p);
    expect(p, TOK_RPAREN, "Expected ')' after if condition");

    struct Ast* then_branch = parser_parse_statement(p);
    struct Ast* else_branch = NULL;

    if (match(p, TOK_ELSE))
      else_branch = parser_parse_statement(p);

    struct Ast* node = parser_node(p);
    node->kind = AST_IF;
    node->span = start_span;
    node->if_stmt.condition = condition;
    node->if_stmt.then_branch = then_branch;
    node->if_stmt.else_branch = else_branch;
    return node;
  }

  if (match(p, TOK_SWITCH)) return parser_parse_switch(p, start_span, FALSE);

  // do { ... } while (condition); tests after the body scope has exited.
  if (do_loop_start(p)) {
    advance(p);
    p->loop_depth++;
    struct Ast* body = parser_parse_statement(p);
    p->loop_depth--;
    expect(p, TOK_WHILE, "Expected while after do body");
    expect(p, TOK_LPAREN, "Expected '(' after do-while");
    struct Ast* condition = parser_parse_expression(p);
    expect(p, TOK_RPAREN, "Expected ')' after do-while condition");
    expect(p, TOK_SEMI, "Expected ';' after do-while condition");
    struct Ast* node = parser_node(p);
    node->kind = AST_WHILE;
    node->span = start_span;
    node->while_stmt.condition = condition;
    node->while_stmt.body = body;
    node->while_stmt.post_test = TRUE;
    return node;
  }

  // while (condition) statement; or while (condition) { ... }
  if (match(p, TOK_WHILE)) {
    expect(p, TOK_LPAREN, "Expected '(' after while");
    struct Ast* condition = parser_parse_expression(p);
    expect(p, TOK_RPAREN, "Expected ')' after while condition");

    p->loop_depth++;
    struct Ast* body = parser_parse_statement(p);
    p->loop_depth--;

    struct Ast* node = parser_node(p);
    node->kind = AST_WHILE;
    node->span = start_span;
    node->while_stmt.condition = condition;
    node->while_stmt.body = body;
    node->while_stmt.post_test = FALSE;
    return node;
  }

  // for (initializer; condition; increment) statement
  // Any clause may be omitted. The initializer can declare a scoped variable.
  if (match(p, TOK_FOR)) {
    expect(p, TOK_LPAREN, "Expected '(' after for");
    if (array_iteration_start(p)) return parse_array_iteration(p, start_span);

    struct Ast* initializer = NULL;
    if (!match(p, TOK_SEMI)) {
      // A declaration/assignment includes the first semicolon.
      initializer = parser_parse_statement(p);
      if (initializer->kind != AST_VAR_DECL && initializer->kind != AST_ASSIGN)
        error(p, "Expected declaration or assignment in for initializer");
    }

    struct Ast* condition = NULL;
    if (!match(p, TOK_SEMI)) {
      condition = parser_parse_expression(p);
      expect(p, TOK_SEMI, "Expected ';' after for condition");
    }

    struct Ast* increment = NULL;
    if (p->current.kind != TOK_RPAREN) {
      if (p->current.kind != TOK_IDENT)
        error(p, "Expected assignment in for increment");

      struct SourceSpan name_span = p->current.span;
      char* name = token_identifier(p, p->current);
      advance(p);
      if (!is_update_token(p->current.kind))
        error(p, "Expected '=' in for increment");
      increment = parse_update(p, name, name_span, FALSE);
    }

    expect(p, TOK_RPAREN, "Expected ')' after for clauses");

    p->loop_depth++;
    struct Ast* body = parser_parse_statement(p);
    p->loop_depth--;

    struct Ast* node = parser_node(p);
    node->kind = AST_FOR;
    node->span = start_span;
    node->for_stmt.initializer = initializer;
    node->for_stmt.condition = condition;
    node->for_stmt.increment = increment;
    node->for_stmt.body = body;
    return node;
  }

  if (match(p, TOK_BREAK)) {
    if (p->loop_depth == 0 && p->switch_depth == 0)
      error(p, "break outside loop");

    expect(p, TOK_SEMI, "Expected ';' after break");
    struct Ast* node = parser_node(p);
    node->kind = AST_BREAK;
    node->span = start_span;
    return node;
  }

  if (match(p, TOK_CONTINUE)) {
    if (p->loop_depth == 0)
      error(p, "continue outside loop");

    expect(p, TOK_SEMI, "Expected ';' after continue");
    struct Ast* node = parser_node(p);
    node->kind = AST_CONTINUE;
    node->span = start_span;
    return node;
  }

  if (parser_view_start(p)) return parser_parse_view_variable(p);
  if (parser_aosoa_start(p)) return parser_parse_aosoa_variable(p);
  if (parser_soa_start(p)) return parser_parse_soa_variable(p);

  // Tagged struct declarations require `struct`; aliases use their own type name.
  if ((p->current.kind == TOK_STRUCT || p->current.kind == TOK_UNION))
    return parse_struct_variable(p);
  enum TypeKind named_type = TYPE_INVALID;
  if (p->current.kind == TOK_IDENT) {
    // Probe the following tokens once. Only a declaration-shaped statement
    // needs nominal type lookup; ordinary assignments and calls do not.
    struct Lexer look = p->lexer;
    enum TokenKind next = next_token(&look).kind;
    b8 declaration = next == TOK_IDENT || next == TOK_STAR;
    if (next == TOK_LBRACKET)
      declaration = parser_after_array_brackets(look) == TOK_IDENT;
    if (declaration) {
      named_type = parser_named_value_type(p, p->current);
      if (named_type == TYPE_INVALID)
        return parse_struct_variable(p);
    }
  }

  // Local declarations use a type-first syntax: i32 value or i32[5] values.
  if (parser_is_type_token(p->current.kind) || named_type != TYPE_INVALID) {
    char* nominal;
    b8 tagged;
    i64 base;
    enum TypeKind type = parser_parse_shaped_reference(p, &nominal, &tagged, &base);
    struct Ast* bound = NULL;
    i64 array_length = parser_parse_pointer_array_suffix(p, parser_parse_alias_extent(p, base, FALSE, &bound));
    array_length = parser_parse_multi_array_suffix(p, array_length, bound);
    array_length = parser_parse_array_pointer_suffix(p, array_length, bound);
    if (type == TYPE_VOID && !shape_is_pointer(array_length) && !shape_is_pointer_array(array_length))
      error(p, "void is not allowed for variables");

    if (p->current.kind != TOK_IDENT)
      error(p, "Expected identifier");

    struct SourceSpan name_span = p->current.span;
    char* name = token_identifier(p, p->current);
    advance(p);

    // Keep declarations unambiguous: brackets belong to the type, not the name.
    if (p->current.kind == TOK_LBRACKET)
      error(p, "Array length must follow the type, e.g. i32[5] values");

    if (array_length != 0) {
      expect(p, TOK_EQUAL, "Expected '=' before array initializer");
      return parse_array_initializer(p, type, name, name_span, array_length, bound, NULL, FALSE);
    }

    expect(p, TOK_EQUAL, "Expected '='");

    b8 uninit = parser_take_uninitialized(p);
    struct Ast* value = uninit ? NULL : type_is_vector(type) && p->current.kind == TOK_LBRACE
      ? parser_parse_struct_literal(p) : parser_parse_expression(p);
    expect(p, TOK_SEMI, "Expected ';'");

    struct Ast* node = parser_node(p);
    node->kind = AST_VAR_DECL;
    node->span = name_span;
    node->var_decl.type = type;
    node->var_decl.name = name;
    node->var_decl.value = value;
    node->uninitialized_storage = uninit;

    return node;
  }

  // A void function uses return; while value-returning functions use return expr;.
  if (p->current.kind == TOK_RETURN) {
    advance(p);

    if (p->current.kind == TOK_RBRACE)
      error(p, "Expected ';' after return");
    struct Ast* value = p->current.kind == TOK_SEMI
      ? NULL : p->current.kind == TOK_LBRACE ? parser_parse_struct_literal(p) : parser_parse_expression(p);
    expect(p, TOK_SEMI, "Expected ';' after return");

    struct Ast* node = parser_node(p);
    node->kind = AST_RETURN;
    node->span = start_span;
    node->return_value = value;

    return node;
  }

  if (p->current.kind == TOK_STAR || p->current.kind == TOK_LPAREN) {
    b8 bare_deref = p->current.kind == TOK_STAR;
    struct Ast* target = parser_parse_unary(p);
    if (target->kind != AST_INDEX && target->kind != AST_FIELD && target->kind != AST_IDENT)
      error(p, "Expected addressable assignment destination");
    enum AssignOp op = parse_place_assign_operator(p, "Expected assignment after place");
    // Postfix updates are statements, not C-style value expressions. Require
    // parentheses to distinguish a pointee update from advancing the pointer.
    if (bare_deref && (op == ASSIGN_INC || op == ASSIGN_DEC))
      error(p, "Parenthesize dereference for postfix update: (*p)++");
    struct Ast* value = op == ASSIGN_INC || op == ASSIGN_DEC ? NULL : parser_parse_expression(p);
    expect(p, TOK_SEMI, "Expected ';' after assignment");
    struct Ast* node = parser_node(p);
    node->span = target->span;
    if (target->kind == AST_IDENT) {
      node->kind = AST_ASSIGN;
      node->assign.name = target->name;
      node->assign.value = value;
      node->assign.op = op;
    } else if (target->kind == AST_FIELD) {
      node->kind = AST_FIELD_ASSIGN;
      node->field_assign.base = target->field.base;
      node->field_assign.field = target->field.field;
      node->field_assign.value = value;
      node->field_assign.op = op;
    } else {
      node->kind = AST_INDEX_ASSIGN;
      node->index_assign.base = target->index.base;
      node->index_assign.offset = target->index.offset;
      node->index_assign.explicit_deref = target->index.explicit_deref;
      node->index_assign.value = value;
      node->index_assign.op = op;
    }
    return node;
  }

  // Assignment or function call, both beginning with an identifier.
  if (p->current.kind == TOK_IDENT) {
    struct SourceSpan name_span = p->current.span;
    char* name = token_identifier(p, p->current);
    advance(p);

    if (is_update_token(p->current.kind))
      return parse_update(p, name, name_span, TRUE);

    struct Ast* base;
    if (p->current.kind == TOK_LPAREN) {
      base = parser_parse_call(p, name, name_span);
    } else {
      base = parser_node(p);
      base->kind = AST_IDENT;
      base->span = name_span;
      base->name = name;
    }
    struct Ast* target = parser_parse_postfix(p, base);
    if (target->kind == AST_FIELD || target->kind == AST_INDEX) {
      enum AssignOp op = parse_place_assign_operator(p, target->kind == AST_FIELD
        ? "Expected '=' after struct field" : "Expected '=' after array index");
      struct Ast* value = op == ASSIGN_INC || op == ASSIGN_DEC ? NULL : parser_parse_expression(p);
      expect(p, TOK_SEMI, "Expected ';' after assignment");
      struct Ast* node = parser_node(p);
      node->span = name_span;
      if (target->kind == AST_FIELD) {
        node->kind = AST_FIELD_ASSIGN;
        node->field_assign.base = target->field.base;
        node->field_assign.field = target->field.field;
        node->field_assign.value = value;
        node->field_assign.op = op;
      } else {
        node->kind = AST_INDEX_ASSIGN;
        node->index_assign.base = target->index.base;
        node->index_assign.offset = target->index.offset;
        node->index_assign.explicit_deref = target->index.explicit_deref;
        node->index_assign.value = value;
        node->index_assign.op = op;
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
  if (parser_comptime_if_start(p)) return FALSE;
  // A braced result needs a semicolon to distinguish it from a nested block.
  if (p->current.kind == TOK_LBRACE) {
    struct Lexer look = p->lexer;
    unsigned depth = 1;
    while (depth) {
      enum TokenKind kind = next_token(&look).kind;
      if (kind == TOK_EOF) return FALSE;
      if (kind == TOK_LBRACE) depth++;
      if (kind == TOK_RBRACE) depth--;
    }
    return next_token(&look).kind == TOK_SEMI && next_token(&look).kind == TOK_RBRACE;
  }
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

struct Ast* parser_parse_function_block(struct Parser* p, b8 expression) {
  struct SourceSpan start_span = p->current.span;
  expect(p, TOK_LBRACE, "Expected '{'");

  struct CompilerArenaMark mark = compiler_arena_mark(&p->builders);
  struct Ast* local_statements[PARSER_INLINE_POINTERS];
  int capacity = PARSER_INLINE_POINTERS;
  struct Ast** statements = local_statements;
  int count = 0;
  b8 has_tail = FALSE;

  while (p->current.kind != TOK_RBRACE) {
    if (p->current.kind == TOK_EOF)
      error(p, "Expected '}' before end of file");

    if (count == INT32_MAX)
      error(p, "Too many statements in block");

    statements = parser_builder_grow(p, statements, count, &capacity, INT32_MAX, sizeof(*statements));
    if (expression && is_tail_expression(p)) {
      struct Ast* node = parser_node(p);
      node->kind = AST_RETURN;
      node->span = p->current.span;
      node->return_value = p->current.kind == TOK_LBRACE
        ? parser_parse_struct_literal(p) : parser_parse_expression(p);
      match(p, TOK_SEMI);
      if (p->current.kind != TOK_RBRACE)
        error(p, "Expected '}' after @expression result");
      statements[count++] = node;
      has_tail = TRUE;
      break;
    }
    statements[count++] = parser_parse_statement(p);
  }

  if (expression && !has_tail)
    error(p, "@expression requires a final expression");
  expect(p, TOK_RBRACE, "Expected '}'");

  struct Ast* block = parser_node(p);
  block->kind = AST_BLOCK;
  block->span = start_span;
  block->block.statements = parser_array_finish(p, statements, (size_t)count, sizeof(*statements));
  compiler_arena_rewind(&p->builders, mark);
  block->block.count = count;

  return block;
}

static struct Ast* parse_block(struct Parser* p) {
  return parser_parse_function_block(p, FALSE);
}

struct Ast* parser_parse_switch(struct Parser* p, struct SourceSpan start_span, b8 expression) {
  struct Ast* node = parser_node(p);
  node->kind = expression ? AST_SWITCH_EXPR : AST_SWITCH;
  node->span = start_span;
  expect(p, TOK_LPAREN, "Expected '(' after switch");
  node->switch_stmt.selector = parser_parse_expression(p);
  expect(p, TOK_RPAREN, "Expected ')' after switch selector");
  expect(p, TOK_LBRACE, "Expected '{' after switch selector");
  struct CompilerArenaMark mark = compiler_arena_mark(&p->builders);
  struct Ast* inline_cases[PARSER_INLINE_POINTERS];
  struct Ast** cases = inline_cases;
  int count = 0, capacity = PARSER_INLINE_POINTERS;
  b8 has_default = FALSE;
  int total_labels = 0;
  if (!expression) p->switch_depth++;
  while (p->current.kind != TOK_RBRACE) {
    struct Ast* arm = parser_node(p);
    arm->kind = AST_SWITCH_CASE;
    arm->span = p->current.span;
    if (match(p, TOK_CASE)) {
      struct CompilerArenaMark labels_mark = compiler_arena_mark(&p->builders);
      struct AstSwitchLabel inline_labels[PARSER_INLINE_POINTERS];
      struct AstSwitchLabel* labels = inline_labels;
      int nlabels = 0, labels_capacity = PARSER_INLINE_POINTERS;
      do {
        if (total_labels == INT32_MAX) error(p, "Too many switch case values");
        labels = parser_builder_grow(p, labels, nlabels, &labels_capacity, INT32_MAX, sizeof(*labels));
        struct AstSwitchLabel label = {0};
        label.expression = parser_parse_expression(p);
        if (match(p, TOK_RANGE)) label.upper = parser_parse_expression(p);
        labels[nlabels++] = label;
        total_labels++;
      } while (match(p, TOK_COMMA));
      arm->switch_case.label_count = nlabels;
      arm->switch_case.labels = parser_array_finish(p, labels, (size_t)nlabels, sizeof(*labels));
      compiler_arena_rewind(&p->builders, labels_mark);
    } else if (match(p, TOK_DEFAULT)) {
      if (has_default) error(p, "Duplicate default case");
      has_default = TRUE;
    } else error(p, "Expected case or default in switch");
    expect(p, TOK_COLON, "Expected ':' after switch label");
    if (expression) {
      arm->switch_case.body = p->current.kind == TOK_LBRACE
        ? parser_parse_struct_literal(p) : parser_parse_expression(p);
      expect(p, TOK_SEMI, "Expected ';' after switch expression value");
    } else {
      struct CompilerArenaMark body_mark = compiler_arena_mark(&p->builders);
      struct Ast* inline_body[PARSER_INLINE_POINTERS];
      struct Ast** statements = inline_body;
      int n = 0, cap = PARSER_INLINE_POINTERS;
      while (p->current.kind != TOK_CASE && p->current.kind != TOK_DEFAULT && p->current.kind != TOK_RBRACE) {
        if (p->current.kind == TOK_EOF) error(p, "Expected '}' after switch");
        if (token_is_name(p->current, "fallthrough")) {
          struct Lexer look = p->lexer;
          if (next_token(&look).kind == TOK_SEMI) {
            advance(p);
            expect(p, TOK_SEMI, "Expected ';' after fallthrough");
            if (p->current.kind != TOK_CASE && p->current.kind != TOK_DEFAULT)
              error(p, "fallthrough must be the final direct statement of a non-final switch case");
            arm->switch_case.fallthrough = TRUE;
            break;
          }
        }
        if (n == INT32_MAX) error(p, "Too many statements in switch case");
        statements = parser_builder_grow(p, statements, n, &cap, INT32_MAX, sizeof(*statements));
        statements[n++] = parser_parse_statement(p);
      }
      struct Ast* body = parser_node(p);
      body->kind = AST_BLOCK;
      body->span = arm->span;
      body->block.count = n;
      body->block.statements = parser_array_finish(p, statements, (size_t)n, sizeof(*statements));
      compiler_arena_rewind(&p->builders, body_mark);
      arm->switch_case.body = body;
    }
    if (count == INT32_MAX) error(p, "Too many switch cases");
    cases = parser_builder_grow(p, cases, count, &capacity, INT32_MAX, sizeof(*cases));
    cases[count++] = arm;
  }
  if (!expression) p->switch_depth--;
  expect(p, TOK_RBRACE, "Expected '}' after switch");
  struct Ast* list = parser_node(p);
  list->kind = AST_BLOCK;
  list->span = start_span;
  list->block.count = count;
  list->block.statements = parser_array_finish(p, cases, (size_t)count, sizeof(*cases));
  compiler_arena_rewind(&p->builders, mark);
  node->switch_stmt.cases = list;
  return node;
}

