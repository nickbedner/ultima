#include "parser_internal.h"
#include "compiler_member_index.h"
#include "compiler_hash.h"

// Shared nominal namespace. Look up token slices without allocating strings
// or walking the declaration lists. Built-in enums are immutable and separate.
struct ParserTypeName {
  const char* name;
  size_t length;
  u64 hash;
  void* definition;
  enum { PARSER_ENUM, PARSER_CALLBACK, PARSER_ALIAS } kind;
};

internal struct ParserTypeName* parser_type_slot(struct Parser* p, const char* name,
                                                  size_t length, u64 hash) {
  size_t i = (size_t)hash & (p->type_name_capacity - 1);
  for (;;) {
    struct ParserTypeName* entry = &p->type_names[i];
    if (!entry->name || (entry->hash == hash && entry->length == length &&
        memcmp(entry->name, name, length) == 0)) return entry;
    i = (i + 1) & (p->type_name_capacity - 1);
  }
}

internal struct ParserTypeName* parser_type_lookup(struct Parser* p, const char* name, size_t length) {
  if (!p->type_name_capacity) return NULL;
  struct ParserTypeName* entry = parser_type_slot(p, name, length, compiler_hash_bytes(name, length));
  return entry->name ? entry : NULL;
}

internal void parser_type_insert(struct Parser* p, const char* name, void* definition, int kind) {
  if (!p->type_name_capacity || p->type_name_count >= p->type_name_capacity / 2) {
    if (p->type_name_capacity > SIZE_MAX / 2) error(p, "Nominal type index too large");
    size_t capacity = p->type_name_capacity ? p->type_name_capacity * 2 : 16;
    struct ParserTypeName* old = p->type_names;
    size_t old_capacity = p->type_name_capacity;
    if (capacity > SIZE_MAX / sizeof(*p->type_names)) error(p, "Parser array too large");
    p->type_names = compiler_arena_alloc(&p->metadata, capacity * sizeof(*p->type_names), TRUE);
    if (!p->type_names) error(p, "Out of memory allocating parser array");
    p->type_name_capacity = capacity;
    for (size_t i = 0; i < old_capacity; i++)
      if (old[i].name) *parser_type_slot(p, old[i].name, old[i].length, old[i].hash) = old[i];
  }
  size_t length = strlen(name);
  u64 hash = compiler_hash_bytes(name, length);
  struct ParserTypeName* entry = parser_type_slot(p, name, length, hash);
  if (entry->name) error(p, "Duplicate nominal type name");
  *entry = (struct ParserTypeName){name, length, hash, definition, kind};
  p->type_name_count++;
}

struct CallbackType* parser_callback(struct Parser* p, struct Token token) {
  if (token.kind != TOK_IDENT) return NULL;
  struct ParserTypeName* entry = parser_type_lookup(p, token.start, (size_t)token.length);
  return entry && entry->kind == PARSER_CALLBACK ? entry->definition : NULL;
}

struct TypeAlias* parser_alias(struct Parser* p, struct Token token) {
  if (token.kind != TOK_IDENT) return NULL;
  struct ParserTypeName* entry = parser_type_lookup(p, token.start, (size_t)token.length);
  return entry && entry->kind == PARSER_ALIAS ? entry->definition : NULL;
}

// Built-in enums are outside the nominal index, but only on an index miss.
internal struct EnumDef* parser_builtin_enum(struct Parser* p, const char* name, size_t length) {
  for (struct EnumDef* def = p->builtin_enums; def; def = def->next)
    if (strlen(def->name) == length && memcmp(def->name, name, length) == 0) return def;
  return NULL;
}

// A declaration probe needs only the resolved non-record type, not three
// independent namespace lookups. A record alias uses the record grammar.
enum TypeKind parser_named_value_type(struct Parser* p, struct Token token) {
  if (token.kind != TOK_IDENT) return TYPE_INVALID;
  struct ParserTypeName* entry = parser_type_lookup(p, token.start, (size_t)token.length);
  if (entry) {
    switch (entry->kind) {
      case PARSER_ALIAS: {
        struct TypeAlias* alias = entry->definition;
        return alias->type == TYPE_STRUCT ? TYPE_INVALID : alias->type;
      }
      case PARSER_CALLBACK: return ((struct CallbackType*)entry->definition)->type;
      case PARSER_ENUM: return ((struct EnumDef*)entry->definition)->type;
    }
  }
  struct EnumDef* en = parser_builtin_enum(p, token.start, (size_t)token.length);
  return en ? en->type : TYPE_INVALID;
}

internal struct EnumDef* parser_enum_slice(struct Parser* p, const char* name, size_t length) {
  struct ParserTypeName* entry = parser_type_lookup(p, name, length);
  if (entry) return entry->kind == PARSER_ENUM ? entry->definition : NULL;
  return parser_builtin_enum(p, name, length);
}

struct EnumDef* parser_enum(struct Parser* p, struct Token token) {
  return token.kind == TOK_IDENT ? parser_enum_slice(p, token.start, (size_t)token.length) : NULL;
}

struct EnumDef* parser_enum_name(struct Parser* p, const char* name) {
  struct ParserTypeName* entry = parser_type_lookup(p, name, strlen(name));
  if (entry && entry->kind == PARSER_ALIAS) {
    struct TypeAlias* alias = entry->definition;
    if (!alias->shape && type_is_enum(alias->type))
      for (struct EnumDef* def = p->enums; def; def = def->next)
        if (def->type == alias->type) return def;
    return NULL;
  }
  return parser_enum_slice(p, name, strlen(name));
}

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

// Declaration lookahead may contain several consecutive dimensions.
enum TokenKind parser_after_array_brackets(struct Lexer look) {
  for (;;) {
    int depth = 1;
    while (depth) {
      enum TokenKind kind = next_token(&look).kind;
      if (kind == TOK_EOF || kind == TOK_SEMI || kind == TOK_RBRACE) return TOK_EOF;
      if (kind == TOK_LBRACKET) depth++;
      if (kind == TOK_RBRACKET) depth--;
    }
    enum TokenKind next = next_token(&look).kind;
    if (next == TOK_STAR) return next_token(&look).kind;
    if (next != TOK_LBRACKET) return next;
  }
}

// A cast begins with a primitive type or an explicit struct tag. An alias
// pointer cast has an unambiguous identifier followed by stars and ')'.
b8 parser_is_cast_start(struct Parser* p) {
  if (p->current.kind != TOK_LPAREN) return FALSE;
  struct Lexer look = p->lexer;
  struct Token first = next_token(&look);
  if (parser_is_type_token(first.kind) || (first.kind == TOK_STRUCT || first.kind == TOK_UNION)) return TRUE;
  if (first.kind != TOK_IDENT) return FALSE;
  struct Token next = next_token(&look);
  if (next.kind == TOK_RPAREN && parser_enum(p, first)) return TRUE;
  if (next.kind == TOK_RPAREN && parser_alias(p, first)) {
    // Unlike reserved scalar names, these aliases may also be value names.
    // A delimiter or postfix token following ')' cannot start a cast operand.
    switch (next_token(&look).kind) {
      case TOK_IDENT: case TOK_INT: case TOK_FLOAT: case TOK_CHAR_LITERAL:
      case TOK_STRING_LITERAL: case TOK_TRUE: case TOK_FALSE: case TOK_NULL:
      case TOK_LPAREN: case TOK_AT: case TOK_MINUS: case TOK_STAR:
      case TOK_AMPERSAND: case TOK_TILDE: case TOK_BANG: return TRUE;
      default: return FALSE;
    }
  }
  if (next.kind != TOK_STAR) return FALSE;
  do { next = next_token(&look); } while (next.kind == TOK_STAR);
  return next.kind == TOK_RPAREN;
}

struct Ast* parser_parse_type_expr(struct Parser* p, enum ASTKind kind,
                                    struct SourceSpan span) {
  struct Ast* node = parser_node(p);
  node->kind = kind;
  node->span = span;
  expect(p, TOK_LPAREN, "Expected '(' before type");
  i64 base;
  node->type_expr.type = parser_parse_shaped_reference(p, &node->type_expr.struct_name,
                                            &node->type_expr.tagged, &base);
  node->type_expr.shape = parser_parse_alias_extent(p, base, FALSE, kind == AST_CAST ? NULL : &node->type_expr.length_expr);
  if (kind != AST_CAST)
    node->type_expr.shape = parser_parse_multi_array_suffix(p, node->type_expr.shape, node->type_expr.length_expr);
  node->type_expr.shape = parser_parse_array_pointer_suffix(p, node->type_expr.shape, node->type_expr.length_expr);
  expect(p, TOK_RPAREN, "Expected ')' after type");
  return node;
}

// Primitive/tagged types and alias pointer types are syntactically distinct.
// Bare names and name[expression] need semantic resolution in the current scope.
struct Ast* parser_parse_layout_query(struct Parser* p, enum ASTKind kind,
                                       struct SourceSpan span) {
  struct Lexer look = p->lexer;
  struct Token first = next_token(&look);
  b8 bare_alias = parser_alias(p, first) &&
    next_token(&look).kind == TOK_RPAREN;
  if (!bare_alias && parser_is_cast_start(p)) return parser_parse_type_expr(p, kind, span);
  struct Ast* node = parser_node(p);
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
  node->type_expr.operand = parser_parse_expression(p);
  expect(p, TOK_RPAREN, "Expected ')' after type or expression");
  return node;
}

enum TypeInfoKind parser_type_info_kind(struct Token token) {
  if (token_is_name(token, "is_integer")) return TYPE_INFO_INTEGER;
  if (token_is_name(token, "is_float")) return TYPE_INFO_FLOAT;
  if (token_is_name(token, "is_bool")) return TYPE_INFO_BOOL;
  if (token_is_name(token, "is_simd")) return TYPE_INFO_SIMD;
  if (token_is_name(token, "is_mask")) return TYPE_INFO_MASK;
  if (token_is_name(token, "is_pointer")) return TYPE_INFO_POINTER;
  if (token_is_name(token, "is_array")) return TYPE_INFO_ARRAY;
  if (token_is_name(token, "is_struct")) return TYPE_INFO_STRUCT;
  if (token_is_name(token, "is_union")) return TYPE_INFO_UNION;
  if (token_is_name(token, "is_enum")) return TYPE_INFO_ENUM;
  if (token_is_name(token, "is_distinct")) return TYPE_INFO_DISTINCT;
  if (token_is_name(token, "lane_count")) return TYPE_INFO_LANES;
  if (token_is_name(token, "field_count")) return TYPE_INFO_FIELDS;
  if (token_is_name(token, "same_type")) return TYPE_INFO_SAME;
  return TYPE_INFO_NONE;
}

void parser_parse_type_info_operand(struct Parser* p, struct Ast* node) {
  i64 base;
  node->type_expr.type = parser_parse_shaped_reference(p, &node->type_expr.struct_name,
      &node->type_expr.tagged, &base);
  i64 shape = parser_parse_pointer_array_suffix(p, parser_parse_alias_extent(p, base, FALSE, NULL));
  shape = parser_parse_multi_array_suffix(p, shape, NULL);
  node->type_expr.shape = parser_parse_array_pointer_suffix(p, shape, NULL);
  if (node->type_expr.type == TYPE_VOID && node->type_expr.shape > 0 &&
      !shape_is_pointer_array(node->type_expr.shape))
    error(p, "void cannot be an array element");
}

b8 parser_is_type_token(enum TokenKind kind) {
  switch (kind) {
    case TOK_I8: case TOK_I16: case TOK_I32: case TOK_I64:
    case TOK_U8: case TOK_U16: case TOK_U32: case TOK_U64:
    case TOK_USIZE: case TOK_ISIZE:
    case TOK_R32: case TOK_R64:
    case TOK_BOOL: case TOK_VOID:
    case TOK_CHAR: case TOK_STR: case TOK_SIMD: case TOK_MASK: return TRUE;
    default: return FALSE;
  }
}

internal enum TypeKind parse_type(struct Parser* p) {
  enum TypeKind type;
  struct TypeAlias* alias = parser_alias(p, p->current);
  if (alias) {
    if (alias->shape || alias->type == TYPE_STRUCT) error(p, "Expected an unshaped scalar type");
    advance(p);
    return alias->type;
  }
  if (match(p, TOK_MASK)) {
    i64 lanes = parser_parse_array_length(p, FALSE, NULL);
    if (!type_valid_vector_lanes((u64)lanes))
      error(p, "Mask lane count must be 3 or a power of two from 2 to 64");
    return type_mask((unsigned)lanes);
  }
  if (match(p, TOK_SIMD)) {
    if (p->current.kind == TOK_SIMD) error(p, "Vector element must be a numeric scalar type");
    enum TypeKind element = parse_type(p);
    if (!type_is_numeric(element)) error(p, "Vector element must be a numeric scalar type");
    i64 lanes = parser_parse_array_length(p, FALSE, NULL);
    unsigned width = type_is_float(element) ? (element == TYPE_R32 ? 32 : 64) : (unsigned)type_width(element);
    if (!type_valid_vector_lanes((u64)lanes) || (u64)lanes * width > 512)
      error(p, "Vector lane count must be 3 or a power of two from 2 to 64, with total width at most 512 bits");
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
enum TypeKind parser_parse_shaped_reference(struct Parser* p,
    char** struct_name, b8* tagged, i64* shape) {
  *shape = 0;
  *struct_name = NULL;
  *tagged = FALSE;
  if (p->current.kind == TOK_STRUCT || p->current.kind == TOK_UNION) {
    *tagged = p->current.kind == TOK_UNION ? AGGREGATE_UNION : AGGREGATE_STRUCT;
    advance(p);
    if (p->current.kind != TOK_IDENT)
      error(p, "Expected struct type name");
    *struct_name = token_identifier(p, p->current);
    advance(p);
    return TYPE_STRUCT;
  }
  if (p->current.kind == TOK_IDENT) {
    struct Token token = p->current;
    struct ParserTypeName* entry = parser_type_lookup(p, token.start, (size_t)token.length);
    if (entry) {
      switch (entry->kind) {
        case PARSER_ALIAS: {
          struct TypeAlias* named = entry->definition;
          *struct_name = named->struct_name;
          *tagged = named->tagged;
          *shape = named->shape;
          advance(p);
          return named->type;
        }
        case PARSER_CALLBACK: {
          struct CallbackType* cb = entry->definition;
          advance(p);
          return cb->type;
        }
        case PARSER_ENUM: {
          struct EnumDef* en = entry->definition;
          advance(p);
          return en->type;
        }
      }
    } else {
      struct EnumDef* en = parser_builtin_enum(p, token.start, (size_t)token.length);
      if (en) { advance(p); return en->type; }
    }
    *struct_name = token_identifier(p, p->current);
    advance(p);
    return TYPE_STRUCT;
  }
  return parse_type(p);
}

enum TypeKind parser_parse_type_reference(struct Parser* p, char** name, b8* tagged) {
  i64 shape;
  enum TypeKind type = parser_parse_shaped_reference(p, name, tagged, &shape);
  if (shape) error(p, "This type context requires an unshaped alias");
  return type;
}

i64 parser_parse_array_length(struct Parser* p, b8 parameter, struct Ast** bound) {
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
    *bound = parser_parse_expression(p);
    expect(p, TOK_RBRACKET, "Expected ']' after array length");
    return 1; // Positive array shape until semantic resolution.
  }
  u64 length;
  if (!token_integer(p->current, &length) || !length || length > INT64_MAX || shape_is_pointer_array((i64)length) || shape_is_multi_array((i64)length))
    error(p, "Array length must be a positive representable integer");
  advance(p);
  expect(p, TOK_RBRACKET, "Expected ']' after array length");
  return (i64)length;
}

i64 parser_parse_alias_extent(struct Parser* p, i64 shape, b8 parameter, struct Ast** bound) {
  if (!shape) return parser_parse_array_length(p, parameter, bound);
  if (bound) *bound = NULL;
  if (match(p, TOK_STAR)) {
    if (shape_is_pointer(shape) && !shape_is_array_pointer(shape)) {
      shape--;
      while (match(p, TOK_STAR)) shape--;
    } else if (shape > 0 && shape <= INT32_MAX) {
      shape = shape_array_pointer(shape);
    } else error(p, "Unsupported pointer to shaped alias");
  }
  if (p->current.kind == TOK_STAR || p->current.kind == TOK_LBRACKET)
    error(p, "Additional suffixes on shaped aliases are not supported yet");
  return shape;
}

// Multidimensional shapes are currently limited to storage and layout queries.
i64 parser_parse_multi_array_suffix(struct Parser* p, i64 shape, struct Ast* bound) {
  if (p->current.kind != TOK_LBRACKET || shape <= 0) return shape;
  if (bound || shape_is_pointer_array(shape) || shape > 65535)
    error(p, "Multidimensional arrays require literal dimensions from 1 to 65535");
  i64 b = parser_parse_array_length(p, FALSE, NULL), c = 0;
  if (p->current.kind == TOK_LBRACKET) c = parser_parse_array_length(p, FALSE, NULL);
  if (b <= 0 || b > 65535 || c < 0 || c > 65535 || p->current.kind == TOK_LBRACKET)
    error(p, "Multidimensional arrays require two or three literal dimensions from 1 to 65535");
  return shape_multi(shape, b, c);
}

// Array pointers use a postfix star after one positive literal extent.
i64 parser_parse_array_pointer_suffix(struct Parser* p, i64 shape, struct Ast* bound) {
  if (shape <= 0 || !match(p, TOK_STAR)) return shape;
  if (bound || shape > INT32_MAX || p->current.kind == TOK_STAR || p->current.kind == TOK_LBRACKET)
    error(p, "Array pointers require one literal extent and one pointer level");
  return shape_array_pointer(shape);
}

// Pointer arrays are currently permitted in storage declarations, not signatures.
i64 parser_parse_pointer_array_suffix(struct Parser* p, i64 pointer_shape) {
  if (!shape_is_pointer(pointer_shape) || p->current.kind != TOK_LBRACKET) return pointer_shape;
  if (pointer_shape != ARRAY_RAW_POINTER) error(p, "pointer arrays require a single-level pointer element");
  i64 count = parser_parse_array_length(p, FALSE, NULL);
  if (count > INT32_MAX) error(p, "pointer array extent exceeds implementation limit");
  return ARRAY_POINTER_TAG + count;
}

void parser_parse_alias_definition(struct Parser* p) {
  struct SourceSpan span = p->current.span;
  b8 distinct = token_is_name(p->current, "typedef");
  advance(p);
  char* record_name;
  b8 tagged;
  i64 base;
  enum TypeKind type = parser_parse_shaped_reference(p, &record_name, &tagged, &base);
  i64 shape = parser_parse_pointer_array_suffix(p, parser_parse_alias_extent(p, base, FALSE, NULL));
  shape = parser_parse_multi_array_suffix(p, shape, NULL);
  shape = parser_parse_array_pointer_suffix(p, shape, NULL);
  if (distinct) {
    if (shape || !type_is_integer(type))
      error(p, "typedef requires an unshaped integer representation");
    if (p->distinct_count >= TYPE_DISTINCT_CAPACITY)
      error(p, "Distinct type ID range exhausted");
    type = type_distinct(p->distinct_count++, type);
  }
  if (type == TYPE_VOID && shape > 0 && !shape_is_pointer_array(shape))
    error(p, "void cannot be an array element");
  if (type == TYPE_STRUCT) {
    struct StructDef* def = p->record_defs;
    for (; def; def = def->next) {
      const char* candidate = tagged ? def->name : def->alias;
      if (candidate && strcmp(candidate, record_name) == 0) break;
    }
    if (!def || (tagged == AGGREGATE_UNION && !def->is_union) ||
        (tagged == AGGREGATE_STRUCT && def->is_union))
      error(p, "Alias requires an earlier declared type");
    record_name = def->name;
    tagged = def->is_union ? AGGREGATE_UNION : AGGREGATE_STRUCT;
  }
  if (p->current.kind != TOK_IDENT) error(p, "Expected alias name");
  if (parser_enum(p, p->current) || parser_type_info_kind(p->current) != TYPE_INFO_NONE || token_is_name(p->current, "typedef") || token_is_name(p->current, "print") ||
      token_is_name(p->current, "size") || token_is_name(p->current, "alignment") ||
      token_is_name(p->current, "offset") || token_is_name(p->current, "align") ||
      token_is_name(p->current, "layout_size") || token_is_name(p->current, "layout_alignment") ||
      token_is_name(p->current, "bitcast") || token_is_name(p->current, "asm") ||
      token_is_name(p->current, "asm_outputs") || token_is_name(p->current, "include") ||
      token_is_name(p->current, "callback") || token_is_name(p->current, "view") ||
      token_is_name(p->current, "soa") || token_is_name(p->current, "aosoa") ||
      token_is_name(p->current, "aosoa_components")) error(p, "Duplicate or reserved type alias name");
  char* name = token_identifier(p, p->current);
  advance(p);
  expect(p, TOK_SEMI, "Expected ';' after alias declaration");
  struct TypeAlias* alias = parser_array_alloc(p, 1, sizeof(*alias));
  *alias = (struct TypeAlias){.name=name, .type=type, .struct_name=record_name,
    .tagged=tagged, .shape=shape, .span=span, .next=p->type_aliases};
  parser_type_insert(p, name, alias, PARSER_ALIAS);
  p->type_aliases = alias;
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

u32 parser_parse_aggregate_alignment(struct Parser* p) {
  if (!named_call_start(p, "align")) return 0;
  advance(p);
  expect(p, TOK_LPAREN, "Expected '(' after align");
  u64 amount;
  if (p->current.kind != TOK_INT || !token_integer(p->current, &amount) ||
      !amount || amount > 4096 || (amount & (amount - 1)))
    error(p, "aggregate alignment requires a literal power of two from 1 to 4096");
  advance(p);
  expect(p, TOK_RPAREN, "Expected ')' after aggregate alignment");
  return (u32)amount;
}

struct StructDef* parser_parse_struct_definition(struct Parser* p,
    struct Ast** first_method, struct Ast** last_method, u32 alignment) {
  struct SourceSpan span = p->current.span;
  b8 is_union = match(p, TOK_UNION);
  if (!is_union) expect(p, TOK_STRUCT, "Expected 'struct'");
  if (is_union && alignment) error(p, "explicit union alignment is not supported yet");
  if (p->current.kind != TOK_IDENT)
    error(p, "Expected struct name");
  char* name = token_identifier(p, p->current);
  advance(p);
  char* alias = NULL;
  if (match(p, TOK_ALIAS)) {
    if (p->current.kind != TOK_IDENT)
      error(p, "Expected alias name after 'alias'");
    alias = token_identifier(p, p->current);
    advance(p);
  }
  expect(p, TOK_LBRACE, "Expected '{' after struct name or alias");
  struct CompilerArenaMark mark = compiler_arena_mark(&p->builders);
  struct StructField local_fields[PARSER_INLINE_RECORDS];
  struct StructConstant local_constants[PARSER_INLINE_RECORDS];
  int field_capacity = PARSER_INLINE_RECORDS, constant_capacity = PARSER_INLINE_RECORDS;
  struct CompilerMemberIndex field_index = {0};
  struct StructField* fields = local_fields;
  int count = 0;
  u32 alignment_prefix = 0;
  struct StructConstant* constants = local_constants;
  int constant_count = 0;
  unsigned index_field = 0;
  while (p->current.kind != TOK_RBRACE) {
    b8 designated = FALSE;
    if (p->current.kind == TOK_AT) {
      struct Lexer look = p->lexer;
      if (token_is_name(next_token(&look), "index")) {
        if (is_union) error(p, "@index requires an ordinary struct");
        if (index_field) error(p, "struct may designate only one @index field");
        advance(p);
        advance(p);
        designated = TRUE;
      }
    }
    if (!designated && p->current.kind == TOK_AT) {
      if (is_union) error(p, "Union methods are not supported yet");
      struct Ast* method = parser_parse_function(p, name);
      if (*last_method) (*last_method)->function.next = method;
      else *first_method = method;
      *last_method = method;
      continue;
    }
    if (p->current.kind == TOK_CONST) {
      if (designated) error(p, "@index requires an inline array field");
      if (is_union) error(p, "Union member constants are not supported yet");
      advance(p);
      if (p->current.kind != TOK_IDENT) error(p, "Expected struct constant name");
      struct SourceSpan constant_span = p->current.span;
      char* constant_name = token_identifier(p, p->current);
      advance(p);
      expect(p, TOK_EQUAL, "Expected '=' after struct constant name");
      struct Ast* value = parser_parse_struct_literal(p);
      if (!constant_initializer(value)) error(p, "Struct constant requires literal values");
      expect(p, TOK_SEMI, "Expected ';' after struct constant");
      constants = parser_builder_grow(p, constants, constant_count, &constant_capacity, INT32_MAX, sizeof(*constants));
      constants[constant_count++] = (struct StructConstant){constant_name, value, constant_span};
      continue;
    }
    u32 field_alignment = parser_parse_aggregate_alignment(p);
    if (is_union && field_alignment) error(p, "explicit union field alignment is not supported yet");
    struct Lexer saved_lexer = p->lexer;
    struct Token saved_token = p->current;
    if (!parser_is_type_token(p->current.kind) &&
        p->current.kind != TOK_STRUCT && p->current.kind != TOK_UNION && p->current.kind != TOK_IDENT)
      error(p, "Expected struct field type");
    char* field_struct_name = NULL;
    b8 field_tagged = FALSE;
    i64 base;
    enum TypeKind type;
    if (parser_view_start(p)) {
      if (is_union) error(p, "embedded views require an ordinary struct");
      struct StructDef* view = parser_parse_view_type(p);
      type = TYPE_STRUCT;
      field_struct_name = view->name;
      field_tagged = AGGREGATE_STRUCT;
      base = 0;
      if (p->current.kind == TOK_STAR || p->current.kind == TOK_LBRACKET)
        error(p, "embedded view fields require a single descriptor");
    } else type = parser_parse_shaped_reference(p, &field_struct_name, &field_tagged, &base);
    i64 is_pointer = 0;
    i64 array_length = 0;
    if (base) {
      base = parser_parse_alias_extent(p, base, FALSE, NULL);
      if (shape_is_array_pointer(base)) error(p, "Array pointer fields are not supported");
      if (shape_is_pointer(base)) is_pointer = -base - 1;
      else array_length = base;
    }
    while (match(p, TOK_STAR)) is_pointer++;
    if (p->current.kind == TOK_LBRACKET) {
      if (is_pointer) {
        array_length = parser_parse_pointer_array_suffix(p, shape_pointer(is_pointer));
        is_pointer = 0;
      } else array_length = parser_parse_multi_array_suffix(p, parser_parse_array_length(p, FALSE, NULL), NULL);
    }
    if (p->current.kind != TOK_IDENT)
      error(p, "Expected struct field name");
    struct Lexer look = p->lexer;
    enum TokenKind following = next_token(&look).kind;
    if (following == TOK_LPAREN || (token_is_name(p->current, "operator") && following != TOK_SEMI && following != TOK_COMMA)) {
      if (designated) error(p, "@index requires an inline array field");
      if (field_alignment) error(p, "alignment applies to fields, not methods");
      if (is_union) error(p, "Union methods are not supported yet");
      // Rewind the token cursor, not the arena ownership.
      p->lexer = saved_lexer;
      p->current = saved_token;
      struct Ast* method = parser_parse_function(p, name);
      if (*last_method) (*last_method)->function.next = method;
      else *first_method = method;
      *last_method = method;
      continue;
    }
    if (type == TYPE_VOID && !is_pointer && !shape_is_pointer_array(array_length))
      error(p, "struct field cannot be void");
    if (designated) {
      if (array_length <= 0 || is_pointer) error(p, "@index requires an inline array field");
      if (following == TOK_COMMA) error(p, "@index must designate a single named field");
      index_field = (unsigned)count + 1;
    }
    do {
      if (p->current.kind != TOK_IDENT) error(p, "Expected struct field name");
      struct SourceSpan field_span = p->current.span;
      char* field_name = token_identifier(p, p->current);
      advance(p);
      if (compiler_member_find(field_index, fields, sizeof(*fields), (unsigned)count, field_name) >= 0)
        error(p, "Duplicate struct field name");
      fields = parser_builder_grow(p, fields, count, &field_capacity, INT32_MAX, sizeof(*fields));
      if (field_alignment) alignment_prefix++;
      fields[count++] = (struct StructField){field_name, type, field_span,
        field_struct_name, field_tagged, is_pointer, array_length, field_alignment, alignment_prefix};
      if (!compiler_member_append(&p->builders, &field_index, fields, sizeof(*fields), (unsigned)count))
        error(p, "Out of memory indexing struct fields");
    } while (match(p, TOK_COMMA));
    expect(p, TOK_SEMI, "Expected ';' after struct field");
  }
  expect(p, TOK_RBRACE, "Expected '}' after struct fields");
  expect(p, TOK_SEMI, is_union ? "Expected ';' after union definition" : "Expected ';' after struct definition");
  if (count == 0)
    error(p, "Struct must declare at least one field");
  fields = parser_array_finish(p, fields, (size_t)count, sizeof(*fields));
  constants = parser_array_finish(p, constants, (size_t)constant_count, sizeof(*constants));
  compiler_arena_rewind(&p->builders, mark);
  struct StructDef* def = parser_array_alloc(p, 1, sizeof(*def));
  *def = (struct StructDef){.name = name, .alias = alias, .fields = fields,
    .field_count = count, .span = span, .constants = constants,
    .constant_count = constant_count, .is_union = is_union, .explicit_alignment = alignment,
    .index_field = index_field};
  if (!compiler_member_build(&p->arrays, &def->field_index, fields, sizeof(*fields), (unsigned)count) ||
      !compiler_member_build(&p->arrays, &def->constant_index, constants, sizeof(*constants), (unsigned)constant_count))
    error(p, "Out of memory indexing struct members");
  return def;
}

void parser_parse_enum_definition(struct Parser* p) {
  struct SourceSpan span = p->current.span;
  expect(p, TOK_ENUM, "Expected enum");
  if (p->current.kind != TOK_IDENT) error(p, "Expected enum name");
  if (parser_enum(p, p->current) || parser_callback(p, p->current) ||
      parser_type_info_kind(p->current) != TYPE_INFO_NONE || token_is_name(p->current, "print") || token_is_name(p->current, "target") ||
      token_is_name(p->current, "size") || token_is_name(p->current, "alignment") ||
      token_is_name(p->current, "offset") || token_is_name(p->current, "align") ||
      token_is_name(p->current, "callback") || token_is_name(p->current, "include"))
    error(p, "Duplicate or reserved enum name");
  if (p->enum_count >= TYPE_ENUM_CAPACITY - TYPE_ENUM_BUILTINS) error(p, "Enum type ID range exhausted");
  struct EnumDef* def = parser_array_alloc(p, 1, sizeof(*def));
  def->name = token_identifier(p, p->current);
  def->span = span;
  advance(p);
  expect(p, TOK_COLON, "Expected ':' before enum underlying integer type");
  enum TypeKind underlying = parse_type(p);
  if (!type_is_integer(underlying)) error(p, "Enum underlying type must be an integer");
  def->type = type_enum((unsigned)p->enum_count++ + TYPE_ENUM_BUILTINS, underlying);
  expect(p, TOK_LBRACE, "Expected '{' after enum underlying type");
  struct CompilerArenaMark mark = compiler_arena_mark(&p->builders);
  struct EnumMember local_members[PARSER_INLINE_RECORDS];
  int capacity = PARSER_INLINE_RECORDS;
  struct CompilerMemberIndex member_index = {0};
  struct EnumMember* members = local_members;
  int width = type_width(underlying);
  u64 mask = width == 64 ? UINT64_MAX : (1ULL << width) - 1;
  u64 maximum = type_is_signed(underlying) ? mask >> 1 : mask;
  u64 previous = 0;
  while (p->current.kind != TOK_RBRACE) {
    if (p->current.kind != TOK_IDENT) error(p, "Expected enum member name");
    char* name = token_identifier(p, p->current);
    if (compiler_member_find(member_index, members, sizeof(*members),
        (unsigned)def->member_count, name) >= 0) error(p, "Duplicate enum member");
    advance(p);
    u64 bits = 0;
    if (match(p, TOK_EQUAL)) {
      struct Ast* literal = parser_parse_unary(p);
      if (literal->kind != AST_INT) error(p, "Enum member value must be an integer literal");
      if (!type_literal_fits(underlying, literal->integer_magnitude, literal->integer_negative))
        error(p, "Enum member value does not fit underlying type");
      bits = (literal->integer_negative ? 0ULL - literal->integer_magnitude : literal->integer_magnitude) & mask;
      // The literal is reclaimed with the parser arena.
    } else if (def->member_count) {
      if (previous == maximum) error(p, "Implicit enum member value exceeds underlying type");
      bits = (previous + 1) & mask;
    }
    previous = bits;
    members = parser_builder_grow(p, members, def->member_count, &capacity, INT32_MAX, sizeof(*members));
    members[def->member_count++] = (struct EnumMember){name, bits};
    if (!compiler_member_append(&p->builders, &member_index, members, sizeof(*members),
        (unsigned)def->member_count)) error(p, "Out of memory indexing enum members");
    if (!match(p, TOK_COMMA)) break;
  }
  expect(p, TOK_RBRACE, "Expected '}' after enum members");
  match(p, TOK_SEMI);
  if (!def->member_count) error(p, "Enum must declare at least one member");
  def->members = parser_array_finish(p, members, (size_t)def->member_count, sizeof(*members));
  if (!compiler_member_build(&p->arrays, &def->member_index, def->members,
      sizeof(*members), (unsigned)def->member_count)) error(p, "Out of memory indexing enum members");
  compiler_arena_rewind(&p->builders, mark);
  def->next = p->enums;
  p->enums = def;
  parser_type_insert(p, def->name, def, PARSER_ENUM);
}

// A callback declaration introduces a named native function-pointer type.
void parser_parse_callback_type(struct Parser* p) {
  struct SourceSpan span = p->current.span;
  advance(p);
  struct Ast* sig = parser_node(p);
  sig->kind = AST_FUNCTION;
  sig->span = span;
  i64 base;
  sig->function.return_type = parser_parse_shaped_reference(p, &sig->function.return_struct_name,
    &sig->function.return_struct_tagged, &base);
  i64 depth = 0;
  if (base) base = parser_parse_alias_extent(p, base, FALSE, NULL);
  while (match(p, TOK_STAR)) depth++;
  if (base && (!shape_is_pointer(base) || shape_is_array_pointer(base))) error(p, "Unsupported callback alias shape");
  sig->function.return_shape = base ? base : shape_pointer(depth);
  if (p->current.kind != TOK_IDENT) error(p, "Expected callback type name");
  if (parser_callback(p, p->current) || parser_enum(p, p->current) ||
      parser_type_info_kind(p->current) != TYPE_INFO_NONE || token_is_name(p->current, "print") ||
      token_is_name(p->current, "size") || token_is_name(p->current, "alignment") ||
      token_is_name(p->current, "offset") || token_is_name(p->current, "align") ||
      token_is_name(p->current, "callback")) error(p, "Duplicate or reserved callback type name");
  sig->function.name = token_identifier(p, p->current);
  advance(p);
  expect(p, TOK_LPAREN, "Expected '(' after callback type name");
  struct CompilerArenaMark mark = compiler_arena_mark(&p->builders);
  struct Parameter local_params[PARSER_INLINE_RECORDS] = {0};
  int capacity = PARSER_INLINE_RECORDS;
  struct Parameter* params = local_params;
  if (p->current.kind != TOK_RPAREN) do {
    if (sig->function.parameter_count == INT32_MAX) error(p, "Too many callback parameters");
    params = parser_builder_grow(p, params, sig->function.parameter_count, &capacity, INT32_MAX, sizeof(*params));
    struct Parameter* param = &params[sig->function.parameter_count++];
    param->span = p->current.span;
    param->type = parser_parse_shaped_reference(p, &param->struct_name, &param->struct_tagged, &base);
    depth = 0;
    if (base) base = parser_parse_alias_extent(p, base, FALSE, NULL);
    while (match(p, TOK_STAR)) depth++;
    if (base && (!shape_is_pointer(base) || shape_is_array_pointer(base))) error(p, "Unsupported callback alias shape");
    param->array_length = base ? base : shape_pointer(depth);
    if (p->current.kind == TOK_IDENT) { param->name = token_identifier(p, p->current); advance(p); }
  } while (match(p, TOK_COMMA));
  expect(p, TOK_RPAREN, "Expected ')' after callback parameters");
  sig->function.parameters = parser_array_finish(p, params, (size_t)sig->function.parameter_count, sizeof(*params));
  compiler_arena_rewind(&p->builders, mark);
  b8 expression = FALSE;
  parser_parse_attributes(p, &sig->function.nodiscard, &expression, NULL, NULL, NULL, NULL, NULL);
  if (expression) error(p, "@expression requires a function body");
  expect(p, TOK_SEMI, "Expected ';' after callback declaration");
  if (p->callback_count >= TYPE_CALLBACK_CAPACITY) error(p, "Callback type ID range exhausted");
  struct CallbackType* cb = parser_array_alloc(p, 1, sizeof(*cb));
  cb->name = sig->function.name;
  cb->signature = sig;
  cb->type = type_callback((unsigned)p->callback_count++);
  cb->next = p->callbacks;
  p->callbacks = cb;
  parser_type_insert(p, cb->name, cb, PARSER_CALLBACK);
}

