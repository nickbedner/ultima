#include "parser_internal.h"
#include "compiler_member_index.h"

#include <errno.h>
#include <math.h>

// strtod requires a terminated string. Common literals fit on the stack;
// unusually long literals use rewindable scratch storage.
static r64 token_float(struct Parser* p, struct Token t) {
  char local[128];
  struct CompilerArenaMark mark = compiler_arena_mark(&p->temporary);
  char* text = (size_t)t.length < sizeof(local) ? local :
      compiler_arena_alloc(&p->temporary, (size_t)t.length + 1, FALSE);
  if (!text) error(p, "Out of memory converting floating-point literal");
  memcpy(text, t.start, (size_t)t.length);
  text[t.length] = 0;
  char* end;
  errno = 0;
  r64 value = strtod(text, &end);
  if (*end != '\0' || !isfinite(value))
    error(p, "Floating-point literal is invalid or out of range");
  if (text != local) compiler_arena_rewind(&p->temporary, mark);
  return value;
}

// Called after consuming the function name. Supports zero or more arguments.
struct Ast* parser_parse_call(struct Parser* p, char* name, struct SourceSpan name_span) {
  expect(p, TOK_LPAREN, "Expected '(' after function name");

  enum TypeKind asm_type = TYPE_INVALID;
  if (name && strcmp(name, "asm") == 0) {
    char* struct_name;
    b8 tagged;
    asm_type = parser_parse_type_reference(p, &struct_name, &tagged);
    expect(p, TOK_COMMA, "Expected ',' after asm result type");
  }
  b8 asm_outputs = name && strcmp(name, "asm_outputs") == 0;
  if (asm_outputs) asm_type = TYPE_VOID;
  if (asm_type != TYPE_INVALID) p->uses_assembly = TRUE;

  // Assembly has a separate bounded operand protocol. Ordinary calls,
  // including functions that shadow intrinsic names, use dynamic arrays.
  int limit = (asm_type != TYPE_INVALID || asm_outputs) ? 32 : INT32_MAX;
  struct CompilerArenaMark mark = compiler_arena_mark(&p->builders);
  struct Ast* local_args[PARSER_INLINE_POINTERS];
  int capacity = PARSER_INLINE_POINTERS;
  struct Ast** args = local_args;
  int count = 0;

  if (p->current.kind != TOK_RPAREN) {
    do {
      if (count == limit)
        error(p, "Too many function arguments");
      args = parser_builder_grow(p, args, count, &capacity, limit, sizeof(*args));
      args[count++] = parser_parse_expression(p);
    } while (match(p, TOK_COMMA));
  }

  expect(p, TOK_RPAREN, "Expected ')' after arguments");
  struct Ast* node = parser_node(p);
  node->kind = AST_CALL;
  node->span = name_span;
  node->call.callee = name;
  node->call.asm_type = asm_type;
  node->call.asm_outputs = asm_outputs;
  node->call.args = parser_array_finish(p, args, (size_t)count, sizeof(*args));
  compiler_arena_rewind(&p->builders, mark);
  node->call.arg_count = count;
  node->call.receiver = NULL;
  node->call.indirect = NULL;
  node->call.signature = NULL;
  node->call.callback_type = TYPE_INVALID;
  return node;
}

// Decode backslash escapes; string literals cannot contain embedded NULs.
// Character literals require exactly one ASCII byte after decoding.
char* parser_decode_quoted(struct Parser* p, struct Token token,
                             b8 character, u8* char_value, b8 persistent) {
  char* text = persistent ? compiler_string_alloc(&p->strings, (size_t)token.length)
                          : compiler_arena_alloc(&p->temporary, (size_t)token.length, FALSE);
  if (!text) error(p, "Out of memory decoding string");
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
struct Ast* parser_parse_postfix(struct Parser* p, struct Ast* base) {
  for (;;) {
    if (p->current.kind == TOK_LPAREN) {
      struct Ast* call = parser_parse_call(p, "$indirect", base->span);
      call->call.indirect = base;
      base = call;
    } else if (match(p, TOK_LBRACKET)) {
      struct Ast* offset = parser_parse_expression(p);
      expect(p, TOK_RBRACKET, "Expected ']' after array index");
      struct Ast* node = parser_node(p);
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
        struct Ast* zero = parser_node(p);
        zero->kind = AST_INT;
        zero->span = base->span;
        struct Ast* deref = parser_node(p);
        deref->kind = AST_INDEX;
        deref->span = base->span;
        deref->index.base = base;
        deref->index.offset = zero;
        deref->index.arrow_deref = TRUE;
        base = deref;
      }
      if (p->current.kind != TOK_IDENT)
        error(p, "Expected field name after '.'");
      char* field = token_identifier(p, p->current);
      advance(p);
      struct EnumDef* def = !arrow && base->kind == AST_IDENT ? parser_enum_name(p, base->name) : NULL;
      if (def) {
        int i = compiler_member_find(def->member_index, def->members,
          sizeof(*def->members), (unsigned)def->member_count, field);
        if (i >= 0) {
          base->kind = AST_COMPTIME_VALUE;
          base->comptime.type = def->type;
          base->comptime.bits = def->members[i].bits;
          continue;
        }
      }
      if (p->current.kind == TOK_LPAREN) {
        struct Ast* call = parser_parse_call(p, field, base->span);
        call->call.receiver = base;
        base = call;
        continue;
      }
      struct Ast* node = parser_node(p);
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
struct Ast* parser_parse_struct_literal(struct Parser* p) {
  struct SourceSpan span = p->current.span;
  expect(p, TOK_LBRACE, "Expected '{' for struct initializer");
  struct Ast* node = parser_node(p);
  node->kind = AST_STRUCT_LITERAL;
  node->span = span;
  struct CompilerArenaMark mark = compiler_arena_mark(&p->builders);
  struct Ast* local_values[PARSER_INLINE_POINTERS];
  int capacity = PARSER_INLINE_POINTERS;
  struct Ast** values = local_values;
  struct AstDesignator local_designators[PARSER_INLINE_POINTERS];
  struct AstDesignator* designators = local_designators;
  int designator_capacity = PARSER_INLINE_POINTERS;
  b8 designated = FALSE;
  while (p->current.kind != TOK_RBRACE) {
    int i = node->struct_literal.count;
    b8 fields = p->current.kind == TOK_DOT;
    b8 explicit = fields || p->current.kind == TOK_LBRACKET;
    if (explicit && !designated) {
      // Prior positional entries become empty selectors. Allocate only for
      // lists that actually contain a designator.
      if (i == INT32_MAX) error(p, "Too many explicit initializers");
      if (i >= designator_capacity) {
        designator_capacity = i + 1;
        if ((size_t)designator_capacity > SIZE_MAX / sizeof(*designators))
          error(p, "Parser array too large");
        designators = compiler_arena_alloc(&p->builders,
          (size_t)designator_capacity * sizeof(*designators), TRUE);
        if (!designators) error(p, "Out of memory growing parser array");
      }
      memset(designators, 0, (size_t)i * sizeof(*designators));
      designated = TRUE;
    }
    if (designated) {
      designators = parser_builder_grow(p, designators, i, &designator_capacity, INT32_MAX, sizeof(*designators));
      designators[i] = (struct AstDesignator){0};
    }
    if (explicit) {
      if (fields) {
        expect(p, TOK_DOT, "Expected '.field' in designated initializer");
        if (p->current.kind != TOK_IDENT) error(p, "Expected designated field name");
        designators[i].name = token_identifier(p, p->current);
        advance(p);
      } else {
        expect(p, TOK_LBRACKET, "Expected '[index]' in designated initializer");
        designators[i].index = parser_parse_expression(p);
        expect(p, TOK_RBRACKET, "Expected ']' after designated index");
      }
      struct AstDesignator* tail = &designators[i];
      unsigned depth = 1;
      while (p->current.kind == TOK_DOT || p->current.kind == TOK_LBRACKET) {
        if (++depth > 64) error(p, "Designator path exceeds 64 selectors");
        tail->next = parser_array_alloc(p, 1, sizeof(*tail));
        tail = tail->next;
        if (match(p, TOK_DOT)) {
          if (p->current.kind != TOK_IDENT) error(p, "Expected designated field name");
          tail->name = token_identifier(p, p->current);
          advance(p);
        } else {
          advance(p);
          tail->index = parser_parse_expression(p);
          expect(p, TOK_RBRACKET, "Expected ']' after designated index");
        }
      }
      expect(p, TOK_EQUAL, "Expected '=' after designator");
    }
    values = parser_builder_grow(p, values, i, &capacity, INT32_MAX, sizeof(*values));
    values[node->struct_literal.count++] =
      p->current.kind == TOK_LBRACE ? parser_parse_struct_literal(p) : parser_parse_expression(p);
    if (!match(p, TOK_COMMA)) break;
  }
  expect(p, TOK_RBRACE, "Expected '}' after struct initializer");
  node->struct_literal.values = parser_array_finish(p, values, (size_t)node->struct_literal.count, sizeof(*values));
  if (designated)
    node->struct_literal.designators = parser_array_finish(p, designators, (size_t)node->struct_literal.count, sizeof(*designators));
  compiler_arena_rewind(&p->builders, mark);
  return node;
}

static struct Ast* parse_primary(struct Parser* p) {
  struct Ast* node;
  struct SourceSpan start_span = p->current.span;

  if (match(p, TOK_SWITCH)) return parser_parse_postfix(p, parser_parse_switch(p, start_span, TRUE));

  enum TypeInfoKind info = parser_type_info_kind(p->current);
  if (info != TYPE_INFO_NONE) {
    struct Lexer look = p->lexer;
    if (next_token(&look).kind == TOK_LPAREN) {
      advance(p);
      expect(p, TOK_LPAREN, "Expected '(' before type query");
      node = parser_node(p);
      node->kind = AST_TYPE_INFO;
      node->span = start_span;
      node->type_expr.offset_index = info;
      parser_parse_type_info_operand(p, node);
      if (info == TYPE_INFO_SAME) {
        expect(p, TOK_COMMA, "Expected ',' between types");
        struct Ast* rhs = parser_node(p);
        rhs->kind = AST_TYPE_INFO;
        rhs->span = p->current.span;
        parser_parse_type_info_operand(p, rhs);
        node->type_expr.operand = rhs;
      }
      expect(p, TOK_RPAREN, "Expected ')' after type query");
      return node;
    }
  }

  if (named_call_start(p, "layout_size") || named_call_start(p, "layout_alignment")) {
    node = parser_node(p);
    node->kind = token_is_name(p->current, "layout_size") ? AST_LAYOUT_SIZE : AST_LAYOUT_ALIGNMENT;
    node->span = start_span;
    advance(p);
    expect(p, TOK_LPAREN, "Expected '(' after layout query");
    node->type_expr.operand = parser_parse_expression(p);
    if (node->kind == AST_LAYOUT_SIZE) {
      expect(p, TOK_COMMA, "Expected ',' before layout extent");
      node->type_expr.length_expr = parser_parse_expression(p);
    }
    expect(p, TOK_RPAREN, "Expected ')' after layout query");
    return node;
  }

  if (named_call_start(p, "size") || named_call_start(p, "alignment")) {
    enum ASTKind kind = token_is_name(p->current, "size") ? AST_SIZE : AST_ALIGNMENT;
    advance(p);
    return parser_parse_layout_query(p, kind, start_span);
  }

  if (named_call_start(p, "bitcast")) {
    advance(p);
    node = parser_node(p);
    node->kind = AST_CAST;
    node->span = start_span;
    node->type_expr.reinterpret_bits = TRUE;
    expect(p, TOK_LPAREN, "Expected '(' after bitcast");
    i64 base;
    node->type_expr.type = parser_parse_shaped_reference(p, &node->type_expr.struct_name,
                                               &node->type_expr.tagged, &base);
    node->type_expr.shape = parser_parse_alias_extent(p, base, FALSE, NULL);
    expect(p, TOK_COMMA, "Expected ',' before bitcast value");
    node->type_expr.operand = parser_parse_expression(p);
    expect(p, TOK_RPAREN, "Expected ')' after bitcast value");
    return node;
  }

  if (named_call_start(p, "offset")) {
    advance(p);
    node = parser_node(p);
    node->kind = AST_OFFSET;
    node->span = start_span;
    expect(p, TOK_LPAREN, "Expected '(' after offset");
    node->type_expr.type = parser_parse_type_reference(p, &node->type_expr.struct_name,
                                              &node->type_expr.tagged);
    expect(p, TOK_COMMA, "Expected ',' before offset field");
    if (p->current.kind != TOK_IDENT) error(p, "Expected field name in offset");
    node->type_expr.offset_field = token_identifier(p, p->current);
    advance(p);
    expect(p, TOK_RPAREN, "Expected ')' after offset field");
    return node;
  }

  if (p->current.kind == TOK_STRING_LITERAL) {
    node = parser_node(p);
    node->kind = AST_STRING;
    node->span = start_span;
    node->string_value = parser_decode_quoted(p, p->current, FALSE, NULL, TRUE);
    advance(p);
    return node;
  }

  if (p->current.kind == TOK_CHAR_LITERAL) {
    node = parser_node(p);
    node->kind = AST_CHAR;
    node->span = start_span;
    struct CompilerArenaMark mark = compiler_arena_mark(&p->temporary);
    parser_decode_quoted(p, p->current, TRUE, &node->char_value, FALSE);
    compiler_arena_rewind(&p->temporary, mark);
    advance(p);
    return node;
  }

  if (match(p, TOK_NULL)) {
    node = parser_node(p);
    node->kind = AST_NULL;
    node->span = start_span;
    return node;
  }

  if (p->current.kind == TOK_TRUE || p->current.kind == TOK_FALSE) {
    node = parser_node(p);
    node->kind = AST_BOOL;
    node->span = start_span;
    node->bool_value = p->current.kind == TOK_TRUE;
    advance(p);
    return node;
  }

  if (p->current.kind == TOK_FLOAT) {
    node = parser_node(p);
    node->kind = AST_FLOAT;
    node->span = start_span;
    node->float_value = token_float(p, p->current);
    advance(p);
    return node;
  }

  if (p->current.kind == TOK_INT) {
    node = parser_node(p);
    node->kind = AST_INT;
    node->span = start_span;

    node->integer_negative = FALSE;
    if (!token_integer(p->current, &node->integer_magnitude))
      error(p, "Integer literal exceeds u64 range");
    node->int_value = node->integer_magnitude <= INT64_MAX
      ? (i64)node->integer_magnitude : 0;

    advance(p);
    return node;
  }

  if (p->current.kind == TOK_IDENT) {
    struct SourceSpan name_span = p->current.span;
    char* name = token_identifier(p, p->current);
    advance(p);

    if (p->current.kind == TOK_LPAREN)
      return parser_parse_postfix(p, parser_parse_call(p, name, name_span));

    node = parser_node(p);
    node->kind = AST_IDENT;
    node->span = name_span;
    node->name = name;
    return parser_parse_postfix(p, node);
  }

  if (match(p, TOK_LPAREN)) {
    node = parser_parse_expression(p);
    expect(p, TOK_RPAREN, "Expected ')'");
    return parser_parse_postfix(p, node);
  }

  error(p, "Expected expression");
  return NULL;
}

// Native statement blocks lower to the existing checked asm/asm_outputs
// AST representation. Keep the token stream (including header caches and
// inactive compile-time branches) authoritative; never bypass the lexer.
struct AsmBlockText {
  char* data;
  size_t length, capacity;
};
internal void asm_block_append(struct Parser* p, struct AsmBlockText* t,
                               const char* data, size_t length) {
  if (length > SIZE_MAX - t->length - 1) error(p, "Assembly block too large");
  size_t need = t->length + length + 1;
  if (need > t->capacity) {
    size_t capacity = t->capacity ? t->capacity : 128;
    while (capacity < need) {
      if (capacity > SIZE_MAX / 2) error(p, "Assembly block too large");
      capacity *= 2;
    }
    char* next = compiler_arena_alloc(&p->builders, capacity, FALSE);
    if (!next) error(p, "Out of memory parsing assembly block");
    if (t->length) memcpy(next, t->data, t->length);
    t->data = next; t->capacity = capacity;
  }
  memcpy(t->data + t->length, data, length);
  t->length += length; t->data[t->length] = 0;
}
internal void asm_block_string(struct Parser* p, struct AsmBlockText* t, const char* text) {
  asm_block_append(p, t, text, strlen(text));
}
internal void asm_block_constraint(struct Parser* p, struct AsmBlockText* t,
                                   const char* prefix, const char* reg, b8 fixed) {
  if (t->length) asm_block_string(p, t, ",");
  asm_block_string(p, t, prefix);
  if (fixed) asm_block_string(p, t, "{");
  asm_block_string(p, t, reg);
  if (fixed) asm_block_string(p, t, "}");
}
struct AsmBlockBinding {
  char* name;
  b8 memory;
  b8 tied;
};
internal int asm_block_find(struct AsmBlockBinding* bindings, int count, const char* name, size_t length) {
  for (int i = 0; i < count; i++)
    if (bindings[i].name && strlen(bindings[i].name) == length &&
        !memcmp(bindings[i].name, name, length)) return i;
  return -1;
}
internal char* asm_block_name(struct Parser* p) {
  if (p->current.kind != TOK_IDENT) error(p, "Expected assembly binding name or register");
  char* name = token_identifier(p, p->current);
  advance(p);
  return name;
}
internal b8 asm_block_class(const char* name) {
  return strlen(name) == 1 && strchr("rxkimw", name[0]) != NULL;
}
internal struct Ast* asm_block_literal(struct Parser* p, char* value, struct SourceSpan span) {
  struct Ast* node = parser_node(p);
  node->kind = AST_STRING; node->span = span; node->string_value = value;
  return node;
}
struct Ast* parser_parse_asm_block(struct Parser* p, struct SourceSpan span) {
  p->uses_assembly = TRUE;
  expect(p, TOK_LBRACE, "Expected '{' after asm");
  struct CompilerArenaMark mark = compiler_arena_mark(&p->builders);
  struct AsmBlockText raw = {0}, constraints = {0}, text = {0};
  // Retain adjacency (e.g. 0xFF, labels, $name and EVEX decorators),
  // preserve line boundaries, and discard skipped // comments. A semicolon
  // is an instruction separator, not the assembler's comment delimiter.
  int depth = 1;
  const char* previous = p->current.start;
  while (depth) {
    struct Token token = p->current;
    if (token.kind == TOK_EOF) error(p, "Unterminated assembly block");
    if (token.kind == TOK_RBRACE && --depth == 0) break;
    if (token.kind == TOK_LBRACE) depth++;
    if (token.start > previous)
      asm_block_string(p, &raw, memchr(previous, '\n', (size_t)(token.start - previous)) ? "\n" : " ");
    if (token.kind == TOK_SEMI) asm_block_string(p, &raw, "\n");
    else asm_block_append(p, &raw, token.start, (size_t)token.length);
    previous = token.start + token.length;
    advance(p);
  }
  expect(p, TOK_RBRACE, "Expected '}' after assembly instructions");
  if (!raw.length) error(p, "Empty assembly block");
  struct AsmBlockBinding bindings[30] = {0};
  struct Ast* args[32] = {0};
  int count = 0, outputs = 0;
  for (int group = 0; group < 2; group++) {
    if (!token_is_name(p->current, group ? "inputs" : "outputs")) continue;
    advance(p);
    expect(p, TOK_LPAREN, "Expected '(' after assembly operand clause");
    if (p->current.kind == TOK_RPAREN) error(p, "Empty assembly operand clause");
    do {
      if (count == 30) error(p, "Too many assembly block operands");
      if (!group && outputs == 8) error(p, "Assembly block supports at most eight outputs");
      b8 readwrite = match(p, TOK_PLUS);
      char* reg = asm_block_name(p);
      b8 generic = asm_block_class(reg) && p->current.kind != TOK_COLON;
      char* name = generic ? asm_block_name(p) : reg;
      if (readwrite && (group || strcmp(reg, "m"))) error(p, "Assembly +m requires a memory output");
      if (!group && !strcmp(reg, "i")) error(p, "Assembly immediate cannot be an output");
      int prior = asm_block_find(bindings, count, name, strlen(name));
      expect(p, TOK_COLON, "Expected ':' after assembly binding");
      struct Ast* value = parser_parse_expression(p);
      if (prior >= 0) {
        if (!group || generic || prior >= outputs || bindings[prior].memory || bindings[prior].tied)
          error(p, "Duplicate or invalid tied assembly binding");
        char digit[2] = {(char)('0' + prior), 0};
        asm_block_constraint(p, &constraints, "", digit, FALSE);
        bindings[prior].tied = TRUE;
      } else {
        b8 memory = generic && !strcmp(reg, "m");
        // Early-clobber is conservative for multi-instruction templates:
        // an output may be written before all independent inputs are read.
        const char* prefix = group ? "" : memory ? (readwrite ? "+" : "=") : "=&";
        asm_block_constraint(p, &constraints, prefix, reg, !generic);
        bindings[count].name = name;
        bindings[count].memory = memory;
      }
      if (!group) {
        struct Ast* address = parser_node(p);
        address->kind = AST_UNARY; address->span = value->span;
        address->unary.op = UN_ADDRESS_OF; address->unary.operand = value;
        value = address; outputs++;
      }
      args[2+count++] = value;
    } while (match(p, TOK_COMMA));
    expect(p, TOK_RPAREN, "Expected ')' after assembly operand clause");
  }
  if (token_is_name(p->current, "clobbers")) {
    advance(p);
    expect(p, TOK_LPAREN, "Expected '(' after clobbers");
    int count = 0;
    do {
      if (++count > 64) error(p, "Too many assembly clobbers");
      char* reg = asm_block_name(p);
      asm_block_constraint(p, &constraints, "~", reg, TRUE);
    } while (match(p, TOK_COMMA));
    expect(p, TOK_RPAREN, "Expected ')' after clobbers");
  }
  if (token_is_name(p->current, "outputs") || token_is_name(p->current, "inputs") || token_is_name(p->current, "clobbers"))
    error(p, "Assembly clauses must appear once in outputs, inputs, clobbers order");
  // Translate symbolic placeholders to LLVM's positional operands. The
  // output name denotes the output even when a later input is tied to it.
  for (const char* at = raw.data; *at;) {
    if (*at != '$') { asm_block_append(p, &text, at++, 1); continue; }
    const char* name = ++at;
    if (!isalpha((unsigned char)*at) && *at != '_') error(p, "Expected named assembly operand after '$'");
    do { at++; } while (isalnum((unsigned char)*at) || *at == '_');
    int index = asm_block_find(bindings, count, name, (size_t)(at - name));
    if (index < 0) error(p, "Unknown named assembly operand");
    char operand[24];
    // Explicit register spelling modifiers, e.g. $value:w or $value:s.
    // AArch64 LLVM defaults to X and V spellings for r and w operands.
    if (*at == ':' && at[1] && strchr("wxsdqbh", at[1]) &&
        !isalnum((unsigned char)at[2]) && at[2] != '_') {
      snprintf(operand, sizeof(operand), "${%d:%c}", index, at[1]);
      at += 2;
    } else snprintf(operand, sizeof(operand), "$%d", index);
    asm_block_string(p, &text, operand);
  }
  if (!constraints.data) asm_block_string(p, &constraints, "");
  args[0] = asm_block_literal(p, parser_string_copy(p, text.data), span);
  args[1] = asm_block_literal(p, parser_string_copy(p, constraints.data), span);
  struct Ast* call = parser_node(p);
  call->kind = AST_CALL; call->span = span;
  call->call.callee = outputs ? "asm_outputs" : "asm";
  call->call.asm_type = TYPE_VOID; call->call.asm_outputs = outputs != 0;
  call->call.args = parser_array_finish(p, args, (size_t)count + 2, sizeof(*args));
  compiler_arena_rewind(&p->builders, mark);
  call->call.arg_count = count + 2;
  return call;
}

// @pure is contextual, not a reserved identifier. It applies only to an
// immediately following inline assembly call, never to ordinary functions.
b8 parser_pure_asm_start(struct Parser* p) {
  if (p->current.kind != TOK_AT) return FALSE;
  struct Lexer look = p->lexer;
  return token_is_name(next_token(&look), "pure");
}

struct Ast* parser_parse_pure_asm(struct Parser* p) {
  expect(p, TOK_AT, "Expected '@'");
  advance(p); // contextual pure
  if (!token_is_name(p->current, "asm") && !token_is_name(p->current, "asm_outputs"))
    error(p, "@pure requires asm or asm_outputs");
  struct SourceSpan span = p->current.span;
  char* name = token_identifier(p, p->current);
  advance(p);
  struct Ast* call;
  if (!strcmp(name, "asm") && p->current.kind == TOK_LBRACE) {
    call = parser_parse_asm_block(p, span);
  } else call = parser_parse_call(p, name, span);
  call->call.asm_pure = TRUE;
  return call;
}

struct Ast* parser_parse_unary(struct Parser* p) {
  struct SourceSpan start_span = p->current.span;
  if (parser_pure_asm_start(p)) return parser_parse_postfix(p, parser_parse_pure_asm(p));
  if (match(p, TOK_AT)) {
    expect(p, TOK_COMPTIME, "Expected 'comptime' after '@' in expression");
    struct Ast* node = parser_node(p);
    node->kind = AST_COMPTIME;
    node->span = start_span;
    node->comptime.operand = parser_parse_unary(p);
    return node;
  }
  if (p->current.kind == TOK_COMPTIME)
    error(p, "Use @comptime to evaluate an expression at compile time");
  if (parser_is_cast_start(p)) {
    struct Ast* node = parser_parse_type_expr(p, AST_CAST, start_span);
    node->type_expr.operand = parser_parse_unary(p);
    return node;
  }
  if (match(p, TOK_STAR)) {
    struct Ast* node = parser_node(p);
    struct Ast* zero = parser_node(p);
    zero->kind = AST_INT;
    zero->span = start_span;
    node->kind = AST_INDEX;
    node->span = start_span;
    node->index.base = parser_parse_unary(p);
    node->index.offset = zero;
    node->index.explicit_deref = TRUE;
    return node;
  }
  if (match(p, TOK_AMPERSAND)) {
    struct Ast* node = parser_node(p);
    node->kind = AST_UNARY;
    node->span = start_span;
    node->unary.op = UN_ADDRESS_OF;
    node->unary.operand = parser_parse_unary(p);
    return node;
  }
  if (match(p, TOK_TILDE)) {
    struct Ast* node = parser_node(p);
    node->kind = AST_UNARY;
    node->span = start_span;
    node->unary.op = UN_BIT_NOT;
    node->unary.operand = parser_parse_unary(p);
    return node;
  }
  if (match(p, TOK_BANG)) {
    struct Ast* node = parser_node(p);
    node->kind = AST_UNARY;
    node->span = start_span;
    node->unary.op = UN_LOGICAL_NOT;
    node->unary.operand = parser_parse_unary(p);
    return node;
  }

  if (match(p, TOK_MINUS)) {
    struct Ast* operand = parser_parse_unary(p);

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

    struct Ast* node = parser_node(p);
    node->kind = AST_UNARY;
    node->span = start_span;
    node->unary.op = UN_NEGATE;
    node->unary.operand = operand;
    return node;
  }

  return parse_primary(p);
}

static struct Ast* parse_multiplication(struct Parser* p) {
  struct Ast* left = parser_parse_unary(p);

  while (p->current.kind == TOK_STAR || p->current.kind == TOK_SLASH ||
         p->current.kind == TOK_PERCENT) {
    enum BinaryOp op = p->current.kind == TOK_STAR ? BIN_MUL :
                       p->current.kind == TOK_SLASH ? BIN_DIV : BIN_MOD;
    advance(p);
    struct Ast* right = parser_parse_unary(p);

    struct Ast* node = parser_node(p);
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

    struct Ast* node = parser_node(p);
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
    struct Ast* node = parser_node(p);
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
    struct Ast* node = parser_node(p);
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
    struct Ast* node = parser_node(p);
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
    struct Ast* node = parser_node(p);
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
    struct Ast* node = parser_node(p);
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
    struct Ast* node = parser_node(p);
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
    struct Ast* node = parser_node(p);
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
    struct Ast* node = parser_node(p);
    node->kind = AST_BINARY;
    node->span = left->span;
    node->binary.op = BIN_LOGICAL_OR;
    node->binary.left = left;
    node->binary.right = right;
    left = node;
  }
  return left;
}

struct Ast* parser_parse_expression(struct Parser* p) {
  return parse_logical_or(p);
}

