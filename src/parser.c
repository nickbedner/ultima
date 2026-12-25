#include "parser.h"
#include "compiler_source.h"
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

// Integer tokens consist solely of decimal digits. Parse the bounded slice
// directly, including leading zeroes, without creating a temporary string.
static b8 token_integer(struct Token t, u64* result) {
  u64 value = 0;
  for (int i = 0; i < t.length; i++) {
    unsigned digit = (unsigned char)t.start[i] - '0';
    if (digit > 9 || value > (UINT64_MAX - digit) / 10) return FALSE;
    value = value * 10 + digit;
  }
  *result = value;
  return t.length > 0;
}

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

// The six matrix spellings remain contextual identifiers. A matrix is a
// distinct nominal aggregate of native SIMD columns, not a flattened vector.
internal int matrix_alias_index(const char* name, size_t length) {
  int family = 0;
  if (length == 5 && name[0] == 'd') { family = 3; name++; }
  else if (length != 4) return -1;
  if (name[0] != 'm' || name[1] != 'a' || name[2] != 't' ||
      name[3] < '2' || name[3] > '4') return -1;
  return family + name[3] - '2';
}

// Identifier token slices may originate in different included source buffers.
// Intern by contents, not the token's source address.
static char* token_identifier(struct Parser* p, struct Token t) {
  int matrix = matrix_alias_index(t.start, (size_t)t.length);
  if (matrix >= 0) p->matrix_names_seen |= 1u << matrix;
  char* name = compiler_string_intern(&p->strings, t.start, (size_t)t.length);
  if (!name) error(p, "Out of memory interning identifier");
  return name;
}

static char* parser_string_copy(struct Parser* p, const char* text) {
  char* copy = compiler_string_copy(&p->strings, text, strlen(text));
  if (!copy) error(p, "Out of memory storing string");
  return copy;
}

void parser_init(struct Parser* p, const char* source) {
  p->nodes = (struct CompilerArena){0};
  p->node_batch_next = NULL;
  p->node_batch_remaining = 0;
  p->strings = (struct CompilerStrings){0};
  p->sources = p->tokens = p->temporary = (struct CompilerArena){0};
  p->arrays = p->builders = (struct CompilerArena){0};
  diagnostic_set_default_source(source);
  init_lexer(&p->lexer, source);
  p->loop_depth = 0;
  p->switch_depth = 0;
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
  p->distinct_count = 0;
  p->builtin_enums = &order_type;
  p->type_names = NULL;
  p->type_aliases = NULL;
  p->type_name_count = p->type_name_capacity = 0;
  p->game_alias_shadowed = p->game_alias_used = 0;
  p->matrix_names_seen = 0;
  p->record_defs = p->soa_defs = NULL;
  p->input_path = NULL;
  p->allow_empty_unit = FALSE;
  p->condition = NULL;
  p->condition_context = NULL;
  p->dependency = NULL;
  p->dependency_context = NULL;
  p->snapshot = NULL;
  p->snapshot_context = NULL;
  p->uses_assembly = FALSE;
  p->header_cache = NULL;
  p->cache_stats = (struct TokenCacheStats){0};
  advance(p);
}

void parser_dispose(struct Parser* p) {
  compiler_arena_dispose(&p->nodes);
  p->node_batch_next = NULL;
  p->node_batch_remaining = 0;
  compiler_arena_dispose(&p->arrays);
  compiler_arena_dispose(&p->builders);
  compiler_strings_dispose(&p->strings);
  compiler_arena_dispose(&p->tokens);
  compiler_arena_dispose(&p->temporary);
  compiler_arena_dispose(&p->sources);
}

// Builders use stack-ordered marks. Nested parsing may grow its own lists
// without invalidating the caller's storage. Final arrays contain exactly the
// written items and stay alive until parser_dispose.
static void* parser_array_alloc(struct Parser* p, size_t count, size_t item_size) {
  if (!count) return NULL;
  if (count > SIZE_MAX / item_size) error(p, "Parser array too large");
  void* data = compiler_arena_alloc(&p->arrays, count * item_size, TRUE);
  if (!data) error(p, "Out of memory allocating parser array");
  return data;
}
static void* parser_array_finish(struct Parser* p, const void* source,
                                size_t count, size_t item_size) {
  if (!count) return NULL;
  if (count > SIZE_MAX / item_size) error(p, "Parser array too large");
  // Every byte is overwritten by the copy; clearing it first is redundant.
  void* data = compiler_arena_alloc(&p->arrays, count * item_size, FALSE);
  if (!data) error(p, "Out of memory allocating parser array");
  memcpy(data, source, count * item_size);
  return data;
}
static void* parser_builder_grow(struct Parser* p, void* source, int count,
                                int* capacity, int limit, size_t item_size) {
  if (count < *capacity) return source;
  if (count >= limit) error(p, "Parser array too large");
  int next = *capacity > limit / 2 ? limit : *capacity ? *capacity * 2 : 4;
  if (next > limit) next = limit;
  if ((size_t)next > SIZE_MAX / item_size) error(p, "Parser array too large");
  void* data = compiler_arena_alloc(&p->builders, (size_t)next * item_size, TRUE);
  if (!data) error(p, "Out of memory growing parser array");
  if (count) memcpy(data, source, (size_t)count * item_size);
  *capacity = next;
  return data;
}

// Nodes never rewind or move. Small zeroed batches amortize allocator calls
// without changing the AST layout or its default-zero fields. Keep batches
// small to bound tail slack and fit many batches in the arena's 64 KiB blocks.
#define PARSER_NODE_BATCH 16u
static void parser_refill_nodes(struct Parser* p) {
  size_t bytes = PARSER_NODE_BATCH * sizeof(struct Ast);
  p->node_batch_next = compiler_arena_alloc(&p->nodes, bytes, TRUE);
  if (!p->node_batch_next) error(p, "Out of memory allocating AST nodes");
  p->node_batch_remaining = PARSER_NODE_BATCH;
  // The public profile counts logical AST nodes and their requested bytes,
  // not slab reservations. Mapped/peak bytes still reflect actual storage.
  if (p->nodes.stats) {
    p->nodes.stats->allocations--;
    p->nodes.stats->requested_bytes -= bytes;
  }
}
static inline struct Ast* parser_node(struct Parser* p) {
  if (!p->node_batch_remaining) parser_refill_nodes(p);
  struct Ast* node = p->node_batch_next++;
  p->node_batch_remaining--;
  if (p->nodes.stats) {
    p->nodes.stats->allocations++;
    p->nodes.stats->requested_bytes += sizeof(*node);
  }
  return node;
}

// Small lists need no arena scratch allocation. Overflow still uses the
// existing geometrically growing builders and stack-ordered arena marks.
#define PARSER_INLINE_POINTERS 8
#define PARSER_INLINE_RECORDS 4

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

// Shared nominal namespace. Look up token slices without allocating strings
// or walking the declaration lists. Built-in enums are immutable and separate.
struct ParserTypeName {
  const char* name;
  size_t length;
  u64 hash;
  void* definition;
  enum { PARSER_ENUM, PARSER_CALLBACK, PARSER_ALIAS } kind;
};

internal u64 parser_type_hash(const char* name, size_t length) {
  u64 hash = UINT64_C(14695981039346656037);
  for (size_t i = 0; i < length; i++) {
    hash ^= (unsigned char)name[i];
    hash *= UINT64_C(1099511628211);
  }
  return hash;
}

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
  struct ParserTypeName* entry = parser_type_slot(p, name, length, parser_type_hash(name, length));
  return entry->name ? entry : NULL;
}

internal void parser_type_insert(struct Parser* p, const char* name, void* definition, int kind) {
  if (!p->type_name_capacity || p->type_name_count >= p->type_name_capacity / 2) {
    if (p->type_name_capacity > SIZE_MAX / 2) error(p, "Nominal type index too large");
    size_t capacity = p->type_name_capacity ? p->type_name_capacity * 2 : 16;
    struct ParserTypeName* old = p->type_names;
    size_t old_capacity = p->type_name_capacity;
    p->type_names = parser_array_alloc(p, capacity, sizeof(*p->type_names));
    p->type_name_capacity = capacity;
    for (size_t i = 0; i < old_capacity; i++)
      if (old[i].name) *parser_type_slot(p, old[i].name, old[i].length, old[i].hash) = old[i];
  }
  size_t length = strlen(name);
  u64 hash = parser_type_hash(name, length);
  struct ParserTypeName* entry = parser_type_slot(p, name, length, hash);
  if (entry->name) error(p, "Duplicate nominal type name");
  *entry = (struct ParserTypeName){name, length, hash, definition, kind};
  p->type_name_count++;
}

internal struct CallbackType* parser_callback(struct Parser* p, struct Token token) {
  if (token.kind != TOK_IDENT) return NULL;
  struct ParserTypeName* entry = parser_type_lookup(p, token.start, (size_t)token.length);
  return entry && entry->kind == PARSER_CALLBACK ? entry->definition : NULL;
}

internal struct TypeAlias* parser_alias(struct Parser* p, struct Token token) {
  if (token.kind != TOK_IDENT) return NULL;
  struct ParserTypeName* entry = parser_type_lookup(p, token.start, (size_t)token.length);
  return entry && entry->kind == PARSER_ALIAS ? entry->definition : NULL;
}

internal struct EnumDef* parser_enum_slice(struct Parser* p, const char* name, size_t length) {
  struct ParserTypeName* entry = parser_type_lookup(p, name, length);
  if (entry) return entry->kind == PARSER_ENUM ? entry->definition : NULL;
  for (struct EnumDef* def = p->builtin_enums; def; def = def->next)
    if (strlen(def->name) == length && memcmp(def->name, name, length) == 0) return def;
  return NULL;
}

internal struct EnumDef* parser_enum(struct Parser* p, struct Token token) {
  return token.kind == TOK_IDENT ? parser_enum_slice(p, token.start, (size_t)token.length) : NULL;
}

internal struct EnumDef* parser_enum_name(struct Parser* p, const char* name) {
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

// The four element IDs are small enough for a compact bitset of 3 widths.
internal u64 parser_game_alias_bit(enum TypeKind type) {
  return type == TYPE_INVALID ? 0 : UINT64_C(1) <<
    ((unsigned)type_vector_element(type) * 3 + type_vector_lanes(type) - 2);
}

internal enum TypeKind parser_game_alias(struct Parser* p, struct Token token) {
  if (token.kind != TOK_IDENT) return TYPE_INVALID;
  enum TypeKind type = type_game_vector_alias(token.start, (size_t)token.length);
  return p->game_alias_shadowed & parser_game_alias_bit(type) ? TYPE_INVALID : type;
}

internal void parser_shadow_game_alias(struct Parser* p, const char* name) {
  u64 bit = parser_game_alias_bit(type_game_vector_alias(name, strlen(name)));
  if (p->game_alias_used & bit)
    error(p, "Declare a game-vector alias shadow before its first built-in type use");
  p->game_alias_shadowed |= bit;
}

internal b8 named_call_start(struct Parser* p, const char* name) {
  if (!token_is_name(p->current, name)) return FALSE;
  struct Lexer look = p->lexer;
  return next_token(&look).kind == TOK_LPAREN;
}
internal b8 is_type_token(enum TokenKind kind);
internal enum TypeKind parse_type_reference(struct Parser* p, char** struct_name, b8* tagged);
internal enum TypeKind parse_shaped_reference(struct Parser* p, char** struct_name, b8* tagged, i64* shape);
internal i64 parse_alias_extent(struct Parser* p, i64 shape, b8 parameter, struct Ast** bound);
internal i64 parse_array_length(struct Parser* p, b8 parameter, struct Ast** bound);
internal i64 parse_multi_array_suffix(struct Parser* p, i64 shape, struct Ast* bound);
internal i64 parse_array_pointer_suffix(struct Parser* p, i64 shape, struct Ast* bound);
internal i64 parse_pointer_array_suffix(struct Parser* p, i64 pointer_shape);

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
internal enum TokenKind after_array_brackets(struct Lexer look) {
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
internal b8 is_cast_start(struct Parser* p) {
  if (p->current.kind != TOK_LPAREN) return FALSE;
  struct Lexer look = p->lexer;
  struct Token first = next_token(&look);
  if (is_type_token(first.kind) || (first.kind == TOK_STRUCT || first.kind == TOK_UNION)) return TRUE;
  if (first.kind != TOK_IDENT) return FALSE;
  struct Token next = next_token(&look);
  if (next.kind == TOK_RPAREN && parser_enum(p, first)) return TRUE;
  if (next.kind == TOK_RPAREN && (parser_alias(p, first) || parser_game_alias(p, first) != TYPE_INVALID)) {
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

internal struct Ast* parse_type_expr(struct Parser* p, enum ASTKind kind,
                                    struct SourceSpan span) {
  struct Ast* node = parser_node(p);
  node->kind = kind;
  node->span = span;
  expect(p, TOK_LPAREN, "Expected '(' before type");
  i64 base;
  node->type_expr.type = parse_shaped_reference(p, &node->type_expr.struct_name,
                                            &node->type_expr.tagged, &base);
  node->type_expr.shape = parse_alias_extent(p, base, FALSE, kind == AST_CAST ? NULL : &node->type_expr.length_expr);
  if (kind != AST_CAST)
    node->type_expr.shape = parse_multi_array_suffix(p, node->type_expr.shape, node->type_expr.length_expr);
  node->type_expr.shape = parse_array_pointer_suffix(p, node->type_expr.shape, node->type_expr.length_expr);
  expect(p, TOK_RPAREN, "Expected ')' after type");
  return node;
}

// Primitive/tagged types and alias pointer types are syntactically distinct.
// Bare names and name[expression] need semantic resolution in the current scope.
internal struct Ast* parse_layout_query(struct Parser* p, enum ASTKind kind,
                                       struct SourceSpan span) {
  struct Lexer look = p->lexer;
  struct Token first = next_token(&look);
  b8 bare_game_alias = (parser_alias(p, first) || parser_game_alias(p, first) != TYPE_INVALID) &&
    next_token(&look).kind == TOK_RPAREN;
  if (!bare_game_alias && is_cast_start(p)) return parse_type_expr(p, kind, span);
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
  node->type_expr.operand = parse_expression(p);
  expect(p, TOK_RPAREN, "Expected ')' after type or expression");
  return node;
}

// Called after consuming the function name. Supports zero or more arguments.
internal struct Ast* parse_call(struct Parser* p, char* name, struct SourceSpan name_span) {
  expect(p, TOK_LPAREN, "Expected '(' after function name");

  enum TypeKind asm_type = TYPE_INVALID;
  if (name && strcmp(name, "asm") == 0) {
    char* struct_name;
    b8 tagged;
    asm_type = parse_type_reference(p, &struct_name, &tagged);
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
      args[count++] = parse_expression(p);
    } while (match(p, TOK_COMMA));
  }

  expect(p, TOK_RPAREN, "Expected ')' after arguments");
  struct Ast* node = parser_node(p);
  node->kind = AST_CALL;
  node->span = name_span;
  node->call.callee = name;
  // Transform helpers infer their result precision from the argument.
  // Reserve both possible native matrix definitions for semantic resolution.
  if (strcmp(name, "translate") == 0 || strcmp(name, "scale") == 0 ||
      strcmp(name, "rotate_x") == 0 || strcmp(name, "rotate_y") == 0 ||
      strcmp(name, "rotate_z") == 0 || strcmp(name, "rotate") == 0 ||
      strcmp(name, "look_at_rh") == 0 || strcmp(name, "look_at_lh") == 0 ||
      strcmp(name, "perspective_rh_zo") == 0 ||
      strcmp(name, "perspective_lh_zo") == 0 ||
      strcmp(name, "perspective_rh_no") == 0 ||
      strcmp(name, "perspective_lh_no") == 0 ||
      strcmp(name, "perspective_rh_zo_reversed") == 0 ||
      strcmp(name, "perspective_lh_zo_reversed") == 0 ||
      strcmp(name, "perspective_rh_zo_reversed_infinite") == 0 ||
      strcmp(name, "perspective_lh_zo_reversed_infinite") == 0)
    p->matrix_names_seen |= (1u << 2) | (1u << 5);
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
internal char* decode_quoted(struct Parser* p, struct Token token,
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
internal struct Ast* parse_postfix(struct Parser* p, struct Ast* base) {
  for (;;) {
    if (p->current.kind == TOK_LPAREN) {
      struct Ast* call = parse_call(p, "$indirect", base->span);
      call->call.indirect = base;
      base = call;
    } else if (match(p, TOK_LBRACKET)) {
      struct Ast* offset = parse_expression(p);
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
        struct Ast* call = parse_call(p, field, base->span);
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
internal struct Ast* parse_struct_literal(struct Parser* p) {
  struct SourceSpan span = p->current.span;
  expect(p, TOK_LBRACE, "Expected '{' for struct initializer");
  struct Ast* node = parser_node(p);
  node->kind = AST_STRUCT_LITERAL;
  node->span = span;
  struct CompilerArenaMark mark = compiler_arena_mark(&p->builders);
  struct Ast* local_values[PARSER_INLINE_POINTERS];
  int capacity = PARSER_INLINE_POINTERS;
  struct Ast** values = local_values;
  while (p->current.kind != TOK_RBRACE) {
    values = parser_builder_grow(p, values, node->struct_literal.count, &capacity, INT32_MAX, sizeof(*values));
    values[node->struct_literal.count++] =
      p->current.kind == TOK_LBRACE ? parse_struct_literal(p) : parse_expression(p);
    if (!match(p, TOK_COMMA)) break;
  }
  expect(p, TOK_RBRACE, "Expected '}' after struct initializer");
  node->struct_literal.values = parser_array_finish(p, values, (size_t)node->struct_literal.count, sizeof(*values));
  compiler_arena_rewind(&p->builders, mark);
  return node;
}

static struct Ast* parse_switch(struct Parser* p, struct SourceSpan start_span, b8 expression) {
  struct Ast* node = parser_node(p);
  node->kind = expression ? AST_SWITCH_EXPR : AST_SWITCH;
  node->span = start_span;
  expect(p, TOK_LPAREN, "Expected '(' after switch");
  node->switch_stmt.selector = parse_expression(p);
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
        label.expression = parse_expression(p);
        if (match(p, TOK_RANGE)) label.upper = parse_expression(p);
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
        ? parse_struct_literal(p) : parse_expression(p);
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
        statements[n++] = parse_statement(p);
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

internal enum TypeInfoKind type_info_kind(struct Token token) {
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

internal void parse_type_info_operand(struct Parser* p, struct Ast* node) {
  i64 base;
  node->type_expr.type = parse_shaped_reference(p, &node->type_expr.struct_name,
      &node->type_expr.tagged, &base);
  i64 shape = parse_pointer_array_suffix(p, parse_alias_extent(p, base, FALSE, NULL));
  shape = parse_multi_array_suffix(p, shape, NULL);
  node->type_expr.shape = parse_array_pointer_suffix(p, shape, NULL);
  if (node->type_expr.type == TYPE_VOID && node->type_expr.shape > 0 &&
      !shape_is_pointer_array(node->type_expr.shape))
    error(p, "void cannot be an array element");
}

static struct Ast* parse_primary(struct Parser* p) {
  struct Ast* node;
  struct SourceSpan start_span = p->current.span;

  if (match(p, TOK_SWITCH)) return parse_postfix(p, parse_switch(p, start_span, TRUE));

  enum TypeInfoKind info = type_info_kind(p->current);
  if (info != TYPE_INFO_NONE) {
    struct Lexer look = p->lexer;
    if (next_token(&look).kind == TOK_LPAREN) {
      advance(p);
      expect(p, TOK_LPAREN, "Expected '(' before type query");
      node = parser_node(p);
      node->kind = AST_TYPE_INFO;
      node->span = start_span;
      node->type_expr.offset_index = info;
      parse_type_info_operand(p, node);
      if (info == TYPE_INFO_SAME) {
        expect(p, TOK_COMMA, "Expected ',' between types");
        struct Ast* rhs = parser_node(p);
        rhs->kind = AST_TYPE_INFO;
        rhs->span = p->current.span;
        parse_type_info_operand(p, rhs);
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
    node->type_expr.operand = parse_expression(p);
    if (node->kind == AST_LAYOUT_SIZE) {
      expect(p, TOK_COMMA, "Expected ',' before layout extent");
      node->type_expr.length_expr = parse_expression(p);
    }
    expect(p, TOK_RPAREN, "Expected ')' after layout query");
    return node;
  }

  if (named_call_start(p, "size") || named_call_start(p, "alignment")) {
    enum ASTKind kind = token_is_name(p->current, "size") ? AST_SIZE : AST_ALIGNMENT;
    advance(p);
    return parse_layout_query(p, kind, start_span);
  }

  if (named_call_start(p, "bitcast")) {
    advance(p);
    node = parser_node(p);
    node->kind = AST_CAST;
    node->span = start_span;
    node->type_expr.reinterpret_bits = TRUE;
    expect(p, TOK_LPAREN, "Expected '(' after bitcast");
    i64 base;
    node->type_expr.type = parse_shaped_reference(p, &node->type_expr.struct_name,
                                               &node->type_expr.tagged, &base);
    node->type_expr.shape = parse_alias_extent(p, base, FALSE, NULL);
    expect(p, TOK_COMMA, "Expected ',' before bitcast value");
    node->type_expr.operand = parse_expression(p);
    expect(p, TOK_RPAREN, "Expected ')' after bitcast value");
    return node;
  }

  if (named_call_start(p, "offset")) {
    advance(p);
    node = parser_node(p);
    node->kind = AST_OFFSET;
    node->span = start_span;
    expect(p, TOK_LPAREN, "Expected '(' after offset");
    node->type_expr.type = parse_type_reference(p, &node->type_expr.struct_name,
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
    node->string_value = decode_quoted(p, p->current, FALSE, NULL, TRUE);
    advance(p);
    return node;
  }

  if (p->current.kind == TOK_CHAR_LITERAL) {
    node = parser_node(p);
    node->kind = AST_CHAR;
    node->span = start_span;
    struct CompilerArenaMark mark = compiler_arena_mark(&p->temporary);
    decode_quoted(p, p->current, TRUE, &node->char_value, FALSE);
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
      return parse_postfix(p, parse_call(p, name, name_span));

    node = parser_node(p);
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
internal struct Ast* parse_asm_block(struct Parser* p, struct SourceSpan span) {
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
      struct Ast* value = parse_expression(p);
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
internal b8 pure_asm_start(struct Parser* p) {
  if (p->current.kind != TOK_AT) return FALSE;
  struct Lexer look = p->lexer;
  return token_is_name(next_token(&look), "pure");
}

internal struct Ast* parse_pure_asm(struct Parser* p) {
  expect(p, TOK_AT, "Expected '@'");
  advance(p); // contextual pure
  if (!token_is_name(p->current, "asm") && !token_is_name(p->current, "asm_outputs"))
    error(p, "@pure requires asm or asm_outputs");
  struct SourceSpan span = p->current.span;
  char* name = token_identifier(p, p->current);
  advance(p);
  struct Ast* call;
  if (!strcmp(name, "asm") && p->current.kind == TOK_LBRACE) {
    call = parse_asm_block(p, span);
  } else call = parse_call(p, name, span);
  call->call.asm_pure = TRUE;
  return call;
}

static struct Ast* parse_unary(struct Parser* p) {
  struct SourceSpan start_span = p->current.span;
  if (pure_asm_start(p)) return parse_postfix(p, parse_pure_asm(p));
  if (match(p, TOK_AT)) {
    expect(p, TOK_COMPTIME, "Expected 'comptime' after '@' in expression");
    struct Ast* node = parser_node(p);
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
    struct Ast* node = parser_node(p);
    struct Ast* zero = parser_node(p);
    zero->kind = AST_INT;
    zero->span = start_span;
    node->kind = AST_INDEX;
    node->span = start_span;
    node->index.base = parse_unary(p);
    node->index.offset = zero;
    node->index.explicit_deref = TRUE;
    return node;
  }
  if (match(p, TOK_AMPERSAND)) {
    struct Ast* node = parser_node(p);
    node->kind = AST_UNARY;
    node->span = start_span;
    node->unary.op = UN_ADDRESS_OF;
    node->unary.operand = parse_unary(p);
    return node;
  }
  if (match(p, TOK_TILDE)) {
    struct Ast* node = parser_node(p);
    node->kind = AST_UNARY;
    node->span = start_span;
    node->unary.op = UN_BIT_NOT;
    node->unary.operand = parse_unary(p);
    return node;
  }
  if (match(p, TOK_BANG)) {
    struct Ast* node = parser_node(p);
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
  struct Ast* left = parse_unary(p);

  while (p->current.kind == TOK_STAR || p->current.kind == TOK_SLASH ||
         p->current.kind == TOK_PERCENT) {
    enum BinaryOp op = p->current.kind == TOK_STAR ? BIN_MUL :
                       p->current.kind == TOK_SLASH ? BIN_DIV : BIN_MOD;
    advance(p);
    struct Ast* right = parse_unary(p);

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
    i64 lanes = parse_array_length(p, FALSE, NULL);
    if (!type_valid_vector_lanes((u64)lanes))
      error(p, "Mask lane count must be 3 or a power of two from 2 to 64");
    return type_mask((unsigned)lanes);
  }
  if (match(p, TOK_SIMD)) {
    if (p->current.kind == TOK_SIMD) error(p, "Vector element must be a numeric scalar type");
    enum TypeKind element = parse_type(p);
    if (!type_is_numeric(element)) error(p, "Vector element must be a numeric scalar type");
    i64 lanes = parse_array_length(p, FALSE, NULL);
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
internal enum TypeKind parse_shaped_reference(struct Parser* p,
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
    struct TypeAlias* named = parser_alias(p, p->current);
    if (named) {
      *struct_name = named->struct_name;
      *tagged = named->tagged;
      *shape = named->shape;
      advance(p);
      return named->type;
    }
    struct CallbackType* cb = parser_callback(p, p->current);
    if (cb) { advance(p); return cb->type; }
    struct EnumDef* en = parser_enum(p, p->current);
    if (en) { advance(p); return en->type; }
    enum TypeKind alias = parser_game_alias(p, p->current);
    if (alias != TYPE_INVALID) {
      p->game_alias_used |= parser_game_alias_bit(alias);
      advance(p);
      return alias;
    }
    *struct_name = token_identifier(p, p->current);
    advance(p);
    return TYPE_STRUCT;
  }
  return parse_type(p);
}

internal enum TypeKind parse_type_reference(struct Parser* p, char** name, b8* tagged) {
  i64 shape;
  enum TypeKind type = parse_shaped_reference(p, name, tagged, &shape);
  if (shape) error(p, "This type context requires an unshaped alias");
  return type;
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
    value = parse_expression(p);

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
  u64 length;
  if (!token_integer(p->current, &length) || !length || length > INT64_MAX || shape_is_pointer_array((i64)length) || shape_is_multi_array((i64)length))
    error(p, "Array length must be a positive representable integer");
  advance(p);
  expect(p, TOK_RBRACKET, "Expected ']' after array length");
  return (i64)length;
}

internal i64 parse_alias_extent(struct Parser* p, i64 shape, b8 parameter, struct Ast** bound) {
  if (!shape) return parse_array_length(p, parameter, bound);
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
internal i64 parse_multi_array_suffix(struct Parser* p, i64 shape, struct Ast* bound) {
  if (p->current.kind != TOK_LBRACKET || shape <= 0) return shape;
  if (bound || shape_is_pointer_array(shape) || shape > 65535)
    error(p, "Multidimensional arrays require literal dimensions from 1 to 65535");
  i64 b = parse_array_length(p, FALSE, NULL), c = 0;
  if (p->current.kind == TOK_LBRACKET) c = parse_array_length(p, FALSE, NULL);
  if (b <= 0 || b > 65535 || c < 0 || c > 65535 || p->current.kind == TOK_LBRACKET)
    error(p, "Multidimensional arrays require two or three literal dimensions from 1 to 65535");
  return shape_multi(shape, b, c);
}

// Array pointers use a postfix star after one positive literal extent.
internal i64 parse_array_pointer_suffix(struct Parser* p, i64 shape, struct Ast* bound) {
  if (shape <= 0 || !match(p, TOK_STAR)) return shape;
  if (bound || shape > INT32_MAX || p->current.kind == TOK_STAR || p->current.kind == TOK_LBRACKET)
    error(p, "Array pointers require one literal extent and one pointer level");
  return shape_array_pointer(shape);
}

// Pointer arrays are currently permitted in storage declarations, not signatures.
internal i64 parse_pointer_array_suffix(struct Parser* p, i64 pointer_shape) {
  if (!shape_is_pointer(pointer_shape) || p->current.kind != TOK_LBRACKET) return pointer_shape;
  if (pointer_shape != ARRAY_RAW_POINTER) error(p, "pointer arrays require a single-level pointer element");
  i64 count = parse_array_length(p, FALSE, NULL);
  if (count > INT32_MAX) error(p, "pointer array extent exceeds implementation limit");
  return ARRAY_POINTER_TAG + count;
}

internal void parse_alias_definition(struct Parser* p) {
  struct SourceSpan span = p->current.span;
  b8 distinct = token_is_name(p->current, "typedef");
  advance(p);
  char* record_name;
  b8 tagged;
  i64 base;
  enum TypeKind type = parse_shaped_reference(p, &record_name, &tagged, &base);
  i64 shape = parse_pointer_array_suffix(p, parse_alias_extent(p, base, FALSE, NULL));
  shape = parse_multi_array_suffix(p, shape, NULL);
  shape = parse_array_pointer_suffix(p, shape, NULL);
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
  if (parser_enum(p, p->current) || type_info_kind(p->current) != TYPE_INFO_NONE || token_is_name(p->current, "typedef") || token_is_name(p->current, "print") ||
      token_is_name(p->current, "size") || token_is_name(p->current, "alignment") ||
      token_is_name(p->current, "offset") || token_is_name(p->current, "align") ||
      token_is_name(p->current, "layout_size") || token_is_name(p->current, "layout_alignment") ||
      token_is_name(p->current, "bitcast") || token_is_name(p->current, "asm") ||
      token_is_name(p->current, "asm_outputs") || token_is_name(p->current, "include") ||
      token_is_name(p->current, "callback") || token_is_name(p->current, "view") ||
      token_is_name(p->current, "soa") || token_is_name(p->current, "aosoa") ||
      token_is_name(p->current, "aosoa_components")) error(p, "Duplicate or reserved type alias name");
  char* name = token_identifier(p, p->current);
  // A source declaration of the exact legacy SIMD type is compatible with
  // earlier uses. A different type must still precede any legacy type use.
  enum TypeKind legacy = type_game_vector_alias(name, strlen(name));
  if (!shape && legacy != TYPE_INVALID && type == legacy)
    p->game_alias_shadowed |= parser_game_alias_bit(legacy);
  else
    parser_shadow_game_alias(p, name);
  advance(p);
  expect(p, TOK_SEMI, "Expected ';' after alias declaration");
  struct TypeAlias* alias = parser_array_alloc(p, 1, sizeof(*alias));
  *alias = (struct TypeAlias){.name=name, .type=type, .struct_name=record_name,
    .tagged=tagged, .shape=shape, .span=span, .next=p->type_aliases};
  parser_type_insert(p, name, alias, PARSER_ALIAS);
  p->type_aliases = alias;
}

// Contextual marker only in a complete declaration initializer. Other uses
// of this spelling (e.g. a function call or parenthesized expression) remain legal.
internal b8 take_uninitialized(struct Parser* p) {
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
  if (take_uninitialized(p)) {
    node->uninitialized_storage = TRUE;
  } else if (shape_is_multi_array(length) && p->current.kind == TOK_LBRACE) {
    node->array_decl.initializer = parse_struct_literal(p);
    node->array_decl.initializer->kind = AST_ARRAY_LITERAL;
  } else if (length > 0 && match(p, TOK_LBRACE)) {
    // Allocate according to the number of written initializers, not the bound.
    struct CompilerArenaMark mark = compiler_arena_mark(&p->builders);
    struct Ast* local_values[PARSER_INLINE_POINTERS];
    int capacity = PARSER_INLINE_POINTERS;
    struct Ast** values = local_values;
    while (p->current.kind != TOK_RBRACE) {
      int count = node->array_decl.value_count;
      if (!bound && count == shape_array_count(length)) error(p, "Too many array initializer values");
      if (count == INT32_MAX) error(p, "Too many explicit initializers");
      values = parser_builder_grow(p, values, count, &capacity, INT32_MAX, sizeof(*values));
      values[count] = (type == TYPE_STRUCT || type_is_vector(type)) && p->current.kind == TOK_LBRACE
        ? parse_struct_literal(p) : parse_expression(p);
      node->array_decl.value_count++;
      if (!match(p, TOK_COMMA)) break;
    }
    expect(p, TOK_RBRACE, "Expected '}' after array initializer");
    node->array_decl.values = parser_array_finish(p, values, (size_t)node->array_decl.value_count, sizeof(*values));
    compiler_arena_rewind(&p->builders, mark);
    if (!bound && node->array_decl.value_count != shape_array_count(length))
      error(p, "Array initializer must have exactly the declared number of values");
  } else {
    node->array_decl.initializer = parse_expression(p);
  }
  expect(p, TOK_SEMI, "Expected ';' after array declaration");
  return node;
}

internal struct Ast* parse_struct_variable(struct Parser* p) {
  struct SourceSpan span = p->current.span;
  b8 tagged;
  char* struct_name;
  i64 base;
  if (parse_shaped_reference(p, &struct_name, &tagged, &base) != TYPE_STRUCT)
    error(p, "Expected aggregate type");
  struct Ast* bound = NULL;
  i64 length = parse_pointer_array_suffix(p, parse_alias_extent(p, base, FALSE, &bound));
  length = parse_multi_array_suffix(p, length, bound);
  length = parse_array_pointer_suffix(p, length, bound);
  if (p->current.kind != TOK_IDENT)
    error(p, "Expected variable name after struct type");
  char* name = token_identifier(p, p->current);
  advance(p);
  if (p->current.kind == TOK_LBRACKET)
    error(p, "Array length must follow the type, e.g. Player[5] players");
  expect(p, TOK_EQUAL, "Expected '=' before struct initializer");
  if (length)
    return parse_array_initializer(p, TYPE_STRUCT, name, span, length, bound, struct_name, tagged);
  b8 uninit = take_uninitialized(p);
  struct Ast* initializer = uninit ? NULL : p->current.kind == TOK_LBRACE
    ? parse_struct_literal(p) : parse_expression(p);
  expect(p, TOK_SEMI, "Expected ';' after struct declaration");
  struct Ast* node = parser_node(p);
  node->kind = AST_STRUCT_VAR_DECL;
  node->span = span;
  node->struct_var.struct_name = struct_name;
  node->struct_var.tagged = tagged;
  node->struct_var.name = name;
  node->uninitialized_storage = uninit;
  if (initializer && initializer->kind == AST_STRUCT_LITERAL) {
    node->struct_var.values = initializer->struct_literal.values;
    node->struct_var.value_count = initializer->struct_literal.count;
  } else {
    node->struct_var.value = initializer;
  }
  return node;
}

// Contextual keyword: preserve ordinary identifiers named soa outside this
// declaration form. Only previously declared records can supply columns.
internal b8 soa_start(struct Parser* p) {
  if (!token_is_name(p->current, "soa")) return FALSE;
  struct Lexer look = p->lexer;
  struct Token t = next_token(&look);
  if (t.kind == TOK_STRUCT) return TRUE;
  return t.kind == TOK_IDENT && next_token(&look).kind == TOK_LBRACKET;
}

internal void reject_aligned_split_record(struct Parser* p, struct StructDef* record) {
  if (record->explicit_alignment) error(p, "explicitly aligned records are not supported in split layouts yet");
  for (int i = 0; i < record->field_count; i++)
    if (record->fields[i].explicit_alignment)
      error(p, "explicitly aligned records are not supported in split layouts yet");
}

internal struct Ast* parse_soa_variable(struct Parser* p) {
  struct SourceSpan span = p->current.span;
  advance(p);
  b8 tagged;
  char* name;
  if (parse_type_reference(p, &name, &tagged) != TYPE_STRUCT)
    error(p, "Expected SoA record type");
  struct StructDef* record = p->record_defs;
  for (; record; record = record->next) {
    const char* candidate = tagged ? record->name : record->alias;
    if (candidate && strcmp(candidate, name) == 0) break;
  }
  if (!record || record->is_union) error(p, "soa requires an earlier declared struct record");
  reject_aligned_split_record(p, record);
  if (p->current.kind != TOK_LBRACKET) error(p, "soa requires a positive literal count");
  i64 length = parse_array_length(p, FALSE, NULL);
  if (length <= 0) error(p, "soa requires a positive literal count");
  if (p->current.kind != TOK_IDENT) error(p, "Expected SoA variable name");
  char* variable = token_identifier(p, p->current);
  advance(p);
  struct Ast* initializer = NULL;
  b8 uninit = FALSE;
  if (match(p, TOK_EQUAL)) {
    uninit = take_uninitialized(p);
    if (!uninit) initializer = p->current.kind == TOK_LBRACE ? parse_struct_literal(p) : parse_expression(p);
  }
  expect(p, TOK_SEMI, "Expected ';' after SoA declaration");

  // Nominal identity includes the original record tag and count. The separator
  // after the length makes the spelling unambiguous even for tags with digits.
  size_t tag_capacity = strlen(record->name) + 48;
  struct CompilerArenaMark tag_mark = compiler_arena_mark(&p->temporary);
  char* tag = compiler_arena_alloc(&p->temporary, tag_capacity, FALSE);
  if (!tag) error(p, "Out of memory naming SoA storage");
  snprintf(tag, tag_capacity, "$soa_%llu_%s", (unsigned long long)length, record->name);
  char* storage_name = compiler_string_intern(&p->strings, tag, strlen(tag));
  if (!storage_name) error(p, "Out of memory naming SoA storage");
  compiler_arena_rewind(&p->temporary, tag_mark);
  struct StructDef* def = p->soa_defs;
  for (; def; def = def->next) if (strcmp(def->name, storage_name) == 0) break;
  if (!def) {
    def = parser_array_alloc(p, 1, sizeof(*def));
    def->name = storage_name;
    def->span = span;
    def->field_count = record->field_count;
    def->fields = parser_array_alloc(p, (size_t)def->field_count, sizeof(*def->fields));
    for (int i = 0; i < def->field_count; i++) {
      struct StructField field = record->fields[i];
      if (field.is_pointer || field.array_length ||
          !(type_is_numeric(field.type) ||
            field.type == TYPE_BOOL || field.type == TYPE_CHAR ||
            (type_is_vector(field.type) && !type_is_mask(field.type))))
        error(p, "soa currently requires scalar numeric, bool, char or numeric SIMD fields");
      field.array_length = length;
      def->fields[i] = field;
    }
    def->field_index = record->field_index; // Identical names and ordinals.
    def->next = p->soa_defs;
    p->soa_defs = def;
  }
  struct Ast* node = parser_node(p);
  node->kind = AST_STRUCT_VAR_DECL;
  node->span = span;
  node->struct_var.name = variable;
  node->struct_var.struct_name = def->name;
  node->struct_var.tagged = AGGREGATE_STRUCT;
  node->struct_var.value = initializer;
  node->uninitialized_storage = uninit;
  return node;
}

// Contextual view declaration: the descriptor owns no backing storage.
internal b8 view_start(struct Parser* p) {
  if (!token_is_name(p->current, "view")) return FALSE;
  struct Lexer look = p->lexer;
  struct Token next = next_token(&look);
  if (token_is_name(next, "soa")) {
    enum TokenKind kind = next_token(&look).kind;
    return kind == TOK_LBRACKET || kind == TOK_IDENT || kind == TOK_STRUCT ||
      kind == TOK_UNION || is_type_token(kind);
  }
  if (token_is_name(next, "aosoa") || token_is_name(next, "aosoa_components")) {
    enum TokenKind kind = next_token(&look).kind;
    return kind == TOK_LPAREN || kind == TOK_LBRACKET;
  }
  if (is_type_token(next.kind) || next.kind == TOK_STRUCT || next.kind == TOK_UNION)
    return TRUE;
  return next.kind == TOK_IDENT && next_token(&look).kind == TOK_LBRACKET;
}

internal char* aosoa_tag(struct Parser* p, const char* prefix,
    u64 width, u64 length, const char* record);

internal struct StructDef* parser_component_columns(struct Parser* p,
    const struct StructField* field, u64 width, const char* record);

internal struct StructDef* parser_recursive_columns(struct Parser* p,
    struct StructDef* record, u64 width, unsigned depth);

// Shared flat block generator for fixed-size storage and runtime views.
internal struct StructDef* parser_view_block(struct Parser* p,
    struct StructDef* record, u64 width, struct SourceSpan span, b8 components) {
  reject_aligned_split_record(p, record);
  char* tag = aosoa_tag(p, components ? "$aocblock_" : "$aoblock_", width, 0, record->name);
  for (struct StructDef* block = p->soa_defs; block; block = block->next)
    if (strcmp(block->name, tag) == 0) return block;
  struct StructDef* block = parser_array_alloc(p, 1, sizeof(*block));
  block->name = tag;
  block->span = span;
  block->field_count = record->field_count;
  block->fields = parser_array_alloc(p, (size_t)block->field_count, sizeof(*block->fields));
  for (int i = 0; i < block->field_count; i++) {
    struct StructField field = record->fields[i];
    if (field.is_pointer || field.array_length ||
        !(type_is_numeric(field.type) || field.type == TYPE_BOOL || field.type == TYPE_CHAR ||
          (type_is_vector(field.type) && !type_is_mask(field.type))))
      error(p, "aosoa currently requires scalar numeric, bool, char or numeric SIMD fields");
    if (components && type_is_vector(field.type)) {
      struct StructDef* columns = parser_component_columns(p, &field, width, record->name);
      field.type = TYPE_STRUCT;
      field.struct_name = columns->name;
      field.struct_tagged = AGGREGATE_STRUCT;
      field.array_length = 0;
    } else field.array_length = (i64)width;
    block->fields[i] = field;
  }
  block->field_index = record->field_index;
  block->next = p->soa_defs;
  p->soa_defs = block;
  return block;
}

// Parse and intern a descriptor type independently of its use site.
internal struct StructDef* parse_view_type(struct Parser* p) {
  struct SourceSpan span = p->current.span;
  advance(p);
  struct Lexer look = p->lexer;
  b8 split = token_is_name(p->current, "soa") && next_token(&look).kind != TOK_LBRACKET;
  u64 width = 0;
  look = p->lexer;
  b8 components = token_is_name(p->current, "aosoa_components") &&
    next_token(&look).kind == TOK_LPAREN;
  look = p->lexer;
  if (components || (token_is_name(p->current, "aosoa") && next_token(&look).kind == TOK_LPAREN)) {
    split = TRUE;
    advance(p);
    expect(p, TOK_LPAREN, "Expected '(' after view aosoa");
    if (p->current.kind != TOK_INT || !token_integer(p->current, &width) ||
        !width || width > 64 || (width & (width - 1)))
      error(p, "aosoa view block width must be a power of two from 1 to 64");
    advance(p);
    expect(p, TOK_RPAREN, "Expected ')' after view aosoa block width");
  } else if (split) advance(p);
  char* name = NULL;
  b8 tagged = FALSE;
  enum TypeKind type = parse_type_reference(p, &name, &tagged);
  struct StructDef* physical = NULL;
  if (type == TYPE_STRUCT) {
    struct StructDef* record = p->record_defs;
    for (; record; record = record->next) {
      const char* candidate = tagged ? record->name : record->alias;
      if (candidate && strcmp(candidate, name) == 0) break;
    }
    if (!record || record->is_union || !record->field_count)
      error(p, "view requires an earlier declared nonempty value struct");
    if (split) reject_aligned_split_record(p, record);
    b8 recursive = FALSE;
    if (components) for (int i = 0; i < record->field_count; i++)
      if (record->fields[i].type == TYPE_STRUCT) recursive = TRUE;
    if (split && !recursive) for (int i = 0; i < record->field_count; i++) {
      struct StructField* field = &record->fields[i];
      if (field->is_pointer || field->array_length ||
          !(type_is_numeric(field->type) || field->type == TYPE_BOOL || field->type == TYPE_CHAR ||
            (type_is_vector(field->type) && !type_is_mask(field->type))))
        error(p, "split view requires scalar or numeric SIMD record fields");
    }
    if (recursive) physical = parser_recursive_columns(p, record, width, 0);
    else if (width) physical = parser_view_block(p, record, width, span, components);
    name = record->name;
  } else if (!(type_is_numeric(type) || type == TYPE_BOOL || type == TYPE_CHAR ||
               (type_is_vector(type) && !type_is_mask(type)))) {
    error(p, "view requires a numeric, bool, char, numeric SIMD or struct element");
  }
  if (split && type != TYPE_STRUCT) error(p, "split view requires a record type");
  expect(p, TOK_LBRACKET, "Expected '[]' after view element type");
  expect(p, TOK_RBRACKET, "view extent is runtime-sized; use empty brackets");
  size_t capacity = (name ? strlen(name) : 0) + 48;
  struct CompilerArenaMark mark = compiler_arena_mark(&p->temporary);
  char* tag = compiler_arena_alloc(&p->temporary, capacity, FALSE);
  if (!tag) error(p, "Out of memory naming view");
  if (width) snprintf(tag, capacity, components ? "$aocview_%llu_%s" : "$aoview_%llu_%s", (unsigned long long)width, name);
  else if (split) snprintf(tag, capacity, "$soaview_%s", name);
  else snprintf(tag, capacity, "$view_%u_%s", (unsigned)type, name ? name : "");
  char* storage = compiler_string_intern(&p->strings, tag, strlen(tag));
  if (!storage) error(p, "Out of memory naming view");
  compiler_arena_rewind(&p->temporary, mark);
  struct StructDef* def = p->soa_defs;
  for (; def; def = def->next) if (strcmp(def->name, storage) == 0) break;
  if (!def) {
    def = parser_array_alloc(p, 1, sizeof(*def));
    def->name = storage;
    def->span = span;
    def->view_block_width = (u8)width;
    def->view_block_tag = physical ? physical->name : NULL;
    def->field_count = split ? 3 : 2;
    def->fields = parser_array_alloc(p, def->field_count, sizeof(*def->fields));
    def->fields[0] = (struct StructField){.name = parser_string_copy(p, split ? "$data" : "data"),
      .type = split ? TYPE_VOID : type, .span = span, .struct_name = split ? NULL : name,
      .struct_tagged = AGGREGATE_STRUCT, .is_pointer = 1};
    def->fields[1] = (struct StructField){.name = parser_string_copy(p, "length"),
      .type = TYPE_USIZE, .span = span};
    if (split) def->fields[2] = (struct StructField){.name = parser_string_copy(p, "$extent"),
      .type = TYPE_USIZE, .span = span};
    if (!compiler_member_build(&p->arrays, &def->field_index, def->fields,
        sizeof(*def->fields), def->field_count)) error(p, "Out of memory indexing view fields");
    def->next = p->soa_defs;
    p->soa_defs = def;
  }
  return def;
}

internal struct Ast* parse_view_variable(struct Parser* p) {
  struct SourceSpan span = p->current.span;
  struct StructDef* def = parse_view_type(p);
  if (p->current.kind != TOK_IDENT) error(p, "Expected view variable name");
  char* variable = token_identifier(p, p->current);
  advance(p);
  struct Ast* init = NULL;
  if (match(p, TOK_EQUAL)) {
    if (take_uninitialized(p)) error(p, "uninitialized view descriptors are not supported");
    init = p->current.kind == TOK_LBRACE ? parse_struct_literal(p) : parse_expression(p);
  }
  expect(p, TOK_SEMI, "Expected ';' after view declaration");

  struct Ast* node = parser_node(p);
  node->kind = AST_STRUCT_VAR_DECL;
  node->span = span;
  node->struct_var.name = variable;
  node->struct_var.struct_name = def->name;
  node->struct_var.tagged = AGGREGATE_STRUCT;
  if (struct_is_split_view(def) && init && init->kind == AST_STRUCT_LITERAL)
    error(p, "split view requires layout_bind or an identical descriptor copy");
  if (!init) {
    node->struct_var.values = parser_array_alloc(p, def->field_count, sizeof(struct Ast*));
    node->struct_var.value_count = def->field_count;
    for (int i = 0; i < def->field_count; i++) {
      struct Ast* value = parser_node(p);
      value->kind = i ? AST_INT : AST_NULL;
      value->span = span;
      node->struct_var.values[i] = value;
    }
  } else if (init->kind == AST_STRUCT_LITERAL) {
    node->struct_var.values = init->struct_literal.values;
    node->struct_var.value_count = init->struct_literal.count;
  } else node->struct_var.value = init;
  return node;
}

// Contextual declaration: ordinary calls named aosoa remain legal.
internal b8 aosoa_start(struct Parser* p) {
  if (!token_is_name(p->current, "aosoa") &&
      !token_is_name(p->current, "aosoa_components")) return FALSE;
  struct Lexer look = p->lexer;
  if (next_token(&look).kind != TOK_LPAREN) return FALSE;
  struct Token t = next_token(&look);
  if (t.kind == TOK_MINUS) t = next_token(&look);
  if (next_token(&look).kind != TOK_RPAREN) return FALSE;
  t = next_token(&look);
  return t.kind == TOK_IDENT || t.kind == TOK_STRUCT;
}

internal char* aosoa_tag(struct Parser* p, const char* prefix,
    u64 width, u64 length, const char* record) {
  size_t capacity = strlen(record) + 64;
  struct CompilerArenaMark mark = compiler_arena_mark(&p->temporary);
  char* tag = compiler_arena_alloc(&p->temporary, capacity, FALSE);
  if (!tag) error(p, "Out of memory naming AoSoA storage");
  snprintf(tag, capacity, "%s%llu_%llu_%s", prefix,
    (unsigned long long)width, (unsigned long long)length, record);
  char* result = compiler_string_intern(&p->strings, tag, strlen(tag));
  if (!result) error(p, "Out of memory naming AoSoA storage");
  compiler_arena_rewind(&p->temporary, mark);
  return result;
}

// Build a private aggregate of scalar columns for one vector field.
// The tag includes vector type and width so equally shaped fields can share it.
internal struct StructDef* parser_component_columns(struct Parser* p,
    const struct StructField* field, u64 width, const char* record) {
  unsigned lanes = type_vector_lanes(field->type);
  if (lanes < 2 || lanes > 4)
    error(p, "aosoa_components currently requires vectors with two to four lanes");
  char* name = aosoa_tag(p, "$aocfield_", width, (u64)field->type, record);
  for (struct StructDef* def = p->soa_defs; def; def = def->next)
    if (strcmp(def->name, name) == 0) return def;
  struct StructDef* def = parser_array_alloc(p, 1, sizeof(*def));
  def->name = name;
  def->span = field->span;
  def->field_count = (int)lanes;
  def->fields = parser_array_alloc(p, lanes, sizeof(*def->fields));
  const char* names[] = {"x", "y", "z", "w"};
  for (unsigned i = 0; i < lanes; i++) {
    def->fields[i].name = parser_string_copy(p, names[i]);
    def->fields[i].span = field->span;
    def->fields[i].type = type_vector_element(field->type);
    def->fields[i].array_length = (i64)width;
  }
  if (!compiler_member_build(&p->arrays, &def->field_index, def->fields,
      sizeof(*def->fields), lanes)) error(p, "Out of memory indexing component columns");
  def->next = p->soa_defs;
  p->soa_defs = def;
  return def;
}

// Recursively transpose value structs into physical field groups. A group
// is shared by nominal record and width, never by structural coincidence.
// Only publish a group after its children have been successfully built.
internal struct StructDef* parser_recursive_columns(struct Parser* p,
    struct StructDef* record, u64 width, unsigned depth) {
  if (depth >= 64) error(p, "recursive component aggregate exceeds nesting limit");
  if (record->is_union || !record->field_count)
    error(p, "recursive component layout requires nonempty value structs");
  reject_aligned_split_record(p, record);
  char* name = aosoa_tag(p, "$aocnested_", width, 0, record->name);
  for (struct StructDef* def = p->soa_defs; def; def = def->next)
    if (strcmp(def->name, name) == 0) return def;
  struct StructDef* def = parser_array_alloc(p, 1, sizeof(*def));
  def->name = name;
  def->span = record->span;
  def->field_count = record->field_count;
  def->fields = parser_array_alloc(p, (size_t)def->field_count, sizeof(*def->fields));
  for (int i = 0; i < def->field_count; i++) {
    struct StructField field = record->fields[i];
    if (field.is_pointer || field.array_length)
      error(p, "recursive component layout does not support pointer or array fields");
    if (field.type == TYPE_STRUCT) {
      struct StructDef* nested = p->record_defs;
      for (; nested; nested = nested->next) {
        const char* candidate = field.struct_tagged ? nested->name : nested->alias;
        if (candidate && strcmp(candidate, field.struct_name) == 0) break;
      }
      if (!nested || nested->is_union || field.struct_tagged == AGGREGATE_UNION)
        error(p, "recursive component layout requires previously declared value structs");
      field.struct_name = parser_recursive_columns(p, nested, width, depth + 1)->name;
      field.struct_tagged = AGGREGATE_STRUCT;
    } else if (type_is_vector(field.type) && !type_is_mask(field.type)) {
      struct StructDef* columns = parser_component_columns(p, &field, width, record->name);
      field.type = TYPE_STRUCT;
      field.struct_name = columns->name;
      field.struct_tagged = AGGREGATE_STRUCT;
    } else if (type_is_numeric(field.type) || field.type == TYPE_BOOL || field.type == TYPE_CHAR) {
      field.array_length = (i64)width;
    } else error(p, "recursive component layout requires numeric, bool, char or numeric SIMD leaves");
    def->fields[i] = field;
  }
  def->field_index = record->field_index;
  def->next = p->soa_defs;
  p->soa_defs = def;
  return def;
}

internal struct Ast* parse_aosoa_variable(struct Parser* p) {
  struct SourceSpan span = p->current.span;
  b8 components = token_is_name(p->current, "aosoa_components");
  advance(p);
  expect(p, TOK_LPAREN, "Expected '(' after aosoa");
  u64 width;
  if (p->current.kind != TOK_INT || !token_integer(p->current, &width) ||
      !width || width > 64 || (width & (width - 1)))
    error(p, "aosoa block width must be a power of two from 1 to 64");
  advance(p);
  expect(p, TOK_RPAREN, "Expected ')' after aosoa block width");
  b8 tagged;
  char* name;
  if (parse_type_reference(p, &name, &tagged) != TYPE_STRUCT)
    error(p, "Expected AoSoA record type");
  struct StructDef* record = p->record_defs;
  for (; record; record = record->next) {
    const char* candidate = tagged ? record->name : record->alias;
    if (candidate && strcmp(candidate, name) == 0) break;
  }
  if (!record || record->is_union || !record->field_count)
    error(p, "aosoa requires an earlier declared nonempty struct record");
  if (p->current.kind != TOK_LBRACKET) error(p, "aosoa requires a positive literal count");
  i64 length = parse_array_length(p, FALSE, NULL);
  if (length <= 0) error(p, "aosoa requires a positive literal count");
  if (p->current.kind != TOK_IDENT) error(p, "Expected AoSoA variable name");
  char* variable = token_identifier(p, p->current);
  advance(p);
  struct Ast* initializer = NULL;
  b8 uninit = FALSE;
  if (match(p, TOK_EQUAL)) {
    uninit = take_uninitialized(p);
    if (!uninit) initializer = p->current.kind == TOK_LBRACE ? parse_struct_literal(p) : parse_expression(p);
  }
  expect(p, TOK_SEMI, "Expected ';' after AoSoA declaration");
  // Avoid overflow when rounding up. The last block has full physical width.
  u64 blocks = (u64)length / width + ((u64)length % width != 0);
  b8 recursive = FALSE;
  if (components) for (int i = 0; i < record->field_count; i++)
    if (record->fields[i].type == TYPE_STRUCT) recursive = TRUE;
  char* block_name = aosoa_tag(p, recursive ? "$aocnested_" :
    components ? "$aocblock_" : "$aoblock_", width, 0, record->name);
  char* storage_name = aosoa_tag(p, components ? "$aocstorage_" : "$aosoa_", width, (u64)length, record->name);
  struct StructDef* block = p->soa_defs;
  for (; block; block = block->next) if (strcmp(block->name, block_name) == 0) break;
  if (!block && recursive) block = parser_recursive_columns(p, record, width, 0);
  if (!block) block = parser_view_block(p, record, width, span, components);
  struct StructDef* def = p->soa_defs;
  for (; def; def = def->next) if (strcmp(def->name, storage_name) == 0) break;
  if (!def) {
    def = parser_array_alloc(p, 1, sizeof(*def));
    def->name = storage_name;
    def->span = span;
    def->field_count = 1;
    def->fields = parser_array_alloc(p, 1, sizeof(*def->fields));
    def->fields[0].name = parser_string_copy(p, "blocks");
    def->fields[0].span = span;
    def->fields[0].type = TYPE_STRUCT;
    def->fields[0].struct_name = block->name;
    def->fields[0].struct_tagged = AGGREGATE_STRUCT;
    def->fields[0].array_length = (i64)blocks;
    def->aosoa_count = length;
    def->next = p->soa_defs;
    p->soa_defs = def;
  }
  struct Ast* node = parser_node(p);
  node->kind = AST_STRUCT_VAR_DECL;
  node->span = span;
  node->struct_var.name = variable;
  node->struct_var.struct_name = def->name;
  node->struct_var.tagged = AGGREGATE_STRUCT;
  node->struct_var.value = initializer;
  node->uninitialized_storage = uninit;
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
      u64 amount;
      if (!token_integer(p->current, &amount) || !amount || amount > (1ULL << 29) || (amount & (amount - 1)))
        error(p, "align requires a positive power-of-two integer at most 536870912");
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
  node->for_stmt.body = parse_statement(p);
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
      node->escape_stmt.body = parse_statement(p);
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
      struct Ast* loop = parse_statement(p);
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
    if (is_type_token(p->current.kind) || (p->current.kind == TOK_STRUCT || p->current.kind == TOK_UNION) ||
        (p->current.kind == TOK_IDENT && next_token(&look).kind != TOK_EQUAL)) {
      i64 base;
      node->var_decl.type = parse_shaped_reference(p, &node->var_decl.struct_name, &node->var_decl.tagged, &base);
      node->var_decl.length = parse_alias_extent(p, base, FALSE, &node->var_decl.length_expr);
      if (shape_is_multi_array(node->var_decl.length) || shape_is_pointer_array(node->var_decl.length))
        error(p, "This constant array shape is not supported");
      if (node->var_decl.length < 0) error(p, "const cannot declare a pointer");
    }
    if (p->current.kind != TOK_IDENT) error(p, "Expected constant name");
    node->var_decl.name = token_identifier(p, p->current);
    advance(p);
    expect(p, TOK_EQUAL, "Expected '=' after constant name");
    if (take_uninitialized(p)) error(p, "uninitialized constants are not supported");
    if (node->var_decl.length > 0 && p->current.kind == TOK_LBRACE) {
      struct Ast* array = parse_array_initializer(p, node->var_decl.type, node->var_decl.name, start_span,
        node->var_decl.length, node->var_decl.length_expr, node->var_decl.struct_name, node->var_decl.tagged);
      struct Ast* literal = parser_node(p);
      literal->kind = AST_ARRAY_LITERAL;
      literal->span = start_span;
      literal->struct_literal.values = array->array_decl.values;
      literal->struct_literal.count = array->array_decl.value_count;
      node->var_decl.value = literal;
      // The temporary AST wrapper belongs to the parser arena.
      return node;
    }
    node->var_decl.value = p->current.kind == TOK_LBRACE ? parse_struct_literal(p) : parse_expression(p);
    expect(p, TOK_SEMI, "Expected ';' after constant declaration");
    return node;
  }
  if (comptime_if_start(p)) {
    struct Ast* node = parser_node(p);
    node->kind = AST_COMPTIME_IF;
    node->span = start_span;
    node->if_stmt.condition = parse_comptime_condition(p);
    node->if_stmt.then_branch = parse_block(p);
    if (match(p, TOK_ELSE)) node->if_stmt.else_branch = parse_block(p);
    return node;
  }
  if (pure_asm_start(p)) {
    struct Ast* call = parse_pure_asm(p);
    expect(p, TOK_SEMI, "Expected ';' after assembly");
    return call;
  }
  if (token_is_name(p->current, "asm")) {
    struct Lexer look = p->lexer;
    if (next_token(&look).kind == TOK_LBRACE) {
      advance(p);
      struct Ast* call = parse_asm_block(p, start_span);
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
    struct Ast* condition = parse_expression(p);
    expect(p, TOK_RPAREN, "Expected ')' after if condition");

    struct Ast* then_branch = parse_statement(p);
    struct Ast* else_branch = NULL;

    if (match(p, TOK_ELSE))
      else_branch = parse_statement(p);

    struct Ast* node = parser_node(p);
    node->kind = AST_IF;
    node->span = start_span;
    node->if_stmt.condition = condition;
    node->if_stmt.then_branch = then_branch;
    node->if_stmt.else_branch = else_branch;
    return node;
  }

  if (match(p, TOK_SWITCH)) return parse_switch(p, start_span, FALSE);

  // do { ... } while (condition); tests after the body scope has exited.
  if (do_loop_start(p)) {
    advance(p);
    p->loop_depth++;
    struct Ast* body = parse_statement(p);
    p->loop_depth--;
    expect(p, TOK_WHILE, "Expected while after do body");
    expect(p, TOK_LPAREN, "Expected '(' after do-while");
    struct Ast* condition = parse_expression(p);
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
    struct Ast* condition = parse_expression(p);
    expect(p, TOK_RPAREN, "Expected ')' after while condition");

    p->loop_depth++;
    struct Ast* body = parse_statement(p);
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
      char* name = token_identifier(p, p->current);
      advance(p);
      if (!is_update_token(p->current.kind))
        error(p, "Expected '=' in for increment");
      increment = parse_update(p, name, name_span, FALSE);
    }

    expect(p, TOK_RPAREN, "Expected ')' after for clauses");

    p->loop_depth++;
    struct Ast* body = parse_statement(p);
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

  if (view_start(p)) return parse_view_variable(p);
  if (aosoa_start(p)) return parse_aosoa_variable(p);
  if (soa_start(p)) return parse_soa_variable(p);

  // Tagged struct declarations require `struct`; aliases use their own type name.
  if ((p->current.kind == TOK_STRUCT || p->current.kind == TOK_UNION))
    return parse_struct_variable(p);
  struct CallbackType* cb = parser_callback(p, p->current);
  struct EnumDef* en = parser_enum(p, p->current);
  struct TypeAlias* named_alias = parser_alias(p, p->current);
  enum TypeKind named_type = named_alias ? (named_alias->type == TYPE_STRUCT ? TYPE_INVALID : named_alias->type)
    : cb ? cb->type : en ? en->type : parser_game_alias(p, p->current);
  if (named_type != TYPE_INVALID) {
    struct Lexer look = p->lexer;
    enum TokenKind next = next_token(&look).kind;
    if (next == TOK_LBRACKET) {
      if (after_array_brackets(look) != TOK_IDENT) named_type = TYPE_INVALID;
    } else if (next != TOK_IDENT && next != TOK_STAR) named_type = TYPE_INVALID;
  }
  if (p->current.kind == TOK_IDENT && named_type == TYPE_INVALID) {
    struct Lexer lookahead = p->lexer;
    struct Token following = next_token(&lookahead);
    if (following.kind == TOK_IDENT || following.kind == TOK_STAR)
      return parse_struct_variable(p);
    if (following.kind == TOK_LBRACKET) {
      if (after_array_brackets(lookahead) == TOK_IDENT)
        return parse_struct_variable(p);
    }
  }

  // Local declarations use a type-first syntax: i32 value or i32[5] values.
  if (is_type_token(p->current.kind) || named_type != TYPE_INVALID) {
    char* nominal;
    b8 tagged;
    i64 base;
    enum TypeKind type = parse_shaped_reference(p, &nominal, &tagged, &base);
    struct Ast* bound = NULL;
    i64 array_length = parse_pointer_array_suffix(p, parse_alias_extent(p, base, FALSE, &bound));
    array_length = parse_multi_array_suffix(p, array_length, bound);
    array_length = parse_array_pointer_suffix(p, array_length, bound);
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

    b8 uninit = take_uninitialized(p);
    struct Ast* value = uninit ? NULL : type_is_vector(type) && p->current.kind == TOK_LBRACE
      ? parse_struct_literal(p) : parse_expression(p);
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
      ? NULL : parse_expression(p);
    expect(p, TOK_SEMI, "Expected ';' after return");

    struct Ast* node = parser_node(p);
    node->kind = AST_RETURN;
    node->span = start_span;
    node->return_value = value;

    return node;
  }

  if (p->current.kind == TOK_STAR || p->current.kind == TOK_LPAREN) {
    b8 bare_deref = p->current.kind == TOK_STAR;
    struct Ast* target = parse_unary(p);
    if (target->kind != AST_INDEX && target->kind != AST_FIELD && target->kind != AST_IDENT)
      error(p, "Expected addressable assignment destination");
    enum AssignOp op = parse_place_assign_operator(p, "Expected assignment after place");
    // Postfix updates are statements, not C-style value expressions. Require
    // parentheses to distinguish a pointee update from advancing the pointer.
    if (bare_deref && (op == ASSIGN_INC || op == ASSIGN_DEC))
      error(p, "Parenthesize dereference for postfix update: (*p)++");
    struct Ast* value = op == ASSIGN_INC || op == ASSIGN_DEC ? NULL : parse_expression(p);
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
      base = parse_call(p, name, name_span);
    } else {
      base = parser_node(p);
      base->kind = AST_IDENT;
      base->span = name_span;
      base->name = name;
    }
    struct Ast* target = parse_postfix(p, base);
    if (target->kind == AST_FIELD || target->kind == AST_INDEX) {
      enum AssignOp op = parse_place_assign_operator(p, target->kind == AST_FIELD
        ? "Expected '=' after struct field" : "Expected '=' after array index");
      struct Ast* value = op == ASSIGN_INC || op == ASSIGN_DEC ? NULL : parse_expression(p);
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

  struct Ast* block = parser_node(p);
  block->kind = AST_BLOCK;
  block->span = start_span;
  block->block.statements = parser_array_finish(p, statements, (size_t)count, sizeof(*statements));
  compiler_arena_rewind(&p->builders, mark);
  block->block.count = count;

  return block;
}

internal struct Ast* parse_block(struct Parser* p) {
  return parse_function_block(p, FALSE);
}

internal void parse_attributes(struct Parser* p, b8* nodiscard, b8* expression, char** cpu_features, b8* naked, b8* inline_policy, b8* optimize_policy, b8* symmetric) {
  while (match(p, TOK_AT)) {
    if (token_is_name(p->current, "nodiscard")) {
      if (*nodiscard) error(p, "Duplicate @nodiscard attribute");
      *nodiscard = TRUE;
    } else if (token_is_name(p->current, "symmetric")) {
      if (!symmetric) error(p, "@symmetric requires a custom operator");
      if (*symmetric) error(p, "Duplicate @symmetric attribute");
      *symmetric = TRUE;
    } else if (token_is_name(p->current, "expression")) {
      if (*expression) error(p, "Duplicate @expression attribute");
      *expression = TRUE;
    } else if (token_is_name(p->current, "inline") || token_is_name(p->current, "noinline")) {
      if (!inline_policy) error(p, "Inlining attributes require a function definition");
      if (*inline_policy) error(p, "Duplicate or conflicting inlining attributes");
      *inline_policy = token_is_name(p->current, "inline") ? 1 : 2;
    } else if (token_is_name(p->current, "optimize")) {
      if (!optimize_policy) error(p, "@optimize requires a function definition");
      if (*optimize_policy) error(p, "Duplicate @optimize attribute");
      advance(p);
      expect(p, TOK_LPAREN, "Expected '(' after @optimize");
      if (p->current.kind != TOK_INT) error(p, "@optimize requires a literal level from 0 to 3");
      if (p->current.length != 1 || p->current.start[0] < '0' || p->current.start[0] > '3')
        error(p, "@optimize requires a literal level from 0 to 3");
      *optimize_policy = (b8)(p->current.start[0] - '0' + 1);
      advance(p);
      expect(p, TOK_RPAREN, "Expected ')' after @optimize level");
      continue;
    } else if (token_is_name(p->current, "naked")) {
      if (!naked) error(p, "@naked requires a function definition");
      if (*naked) error(p, "Duplicate @naked attribute");
      *naked = TRUE;
    } else if (token_is_name(p->current, "cpu")) {
      if (!cpu_features) error(p, "@cpu requires a function definition");
      if (*cpu_features) error(p, "Duplicate @cpu attribute");
      advance(p);
      expect(p, TOK_LPAREN, "Expected '(' after @cpu");
      if (p->current.kind != TOK_STRING_LITERAL) error(p, "@cpu requires a feature string literal");
      char* features = decode_quoted(p, p->current, FALSE, NULL, TRUE);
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
  b8 naked = FALSE;
  b8 inline_policy = 0, optimize_policy = 0, symmetric = FALSE;
  parse_attributes(p, &nodiscard, &expression, &cpu_features, &naked, &inline_policy, &optimize_policy, &symmetric);
  b8 is_internal = match(p, TOK_INTERNAL);
  if (is_internal) parse_attributes(p, &nodiscard, &expression, &cpu_features, &naked, &inline_policy, &optimize_policy, &symmetric);
  b8 is_external = match(p, TOK_EXTERN);
  if (is_internal && (is_external || owner))
    error(p, "internal requires a file-scope function definition");
  char* return_struct_name;
  b8 return_struct_tagged;
  enum TypeKind return_type;
  struct Ast* return_length_expr = NULL;
  i64 return_shape = 0;
  if (view_start(p)) {
    if (is_external || owner)
      error(p, "view returns currently require a file-scope Ultima function");
    struct StructDef* view = parse_view_type(p);
    return_type = TYPE_STRUCT;
    return_struct_name = view->name;
    return_struct_tagged = AGGREGATE_STRUCT;
  } else {
    i64 base;
    return_type = parse_shaped_reference(p, &return_struct_name, &return_struct_tagged, &base);
    return_shape = parse_alias_extent(p, base, FALSE, &return_length_expr);
    if (shape_is_multi_array(return_shape) || shape_is_pointer_array(return_shape))
      error(p, "This array shape is not supported in function returns");
    return_shape = parse_array_pointer_suffix(p, return_shape, return_length_expr);
  }

  if (p->current.kind != TOK_IDENT)
    error(p, "Expected function name");
  if (type_info_kind(p->current) != TYPE_INFO_NONE)
    error(p, "Reserved type information function name");
  if (token_is_name(p->current, "size") || token_is_name(p->current, "alignment") ||
      token_is_name(p->current, "offset") || token_is_name(p->current, "align"))
    error(p, "Reserved layout function name");
  if (token_is_name(p->current, "asm") || token_is_name(p->current, "asm_outputs")) error(p, "Reserved inline assembly function name");

  struct SourceSpan name_span = p->current.span;
  char* name = token_identifier(p, p->current);
  advance(p);
  b8 custom_operator = owner && strcmp(name, "operator") == 0 && p->current.kind != TOK_LPAREN;
  b8 index_setter = FALSE;
  if (custom_operator) {
    b8 comparison = FALSE;
    switch (p->current.kind) {
      case TOK_PLUS: name = "$operator_add"; break;
      case TOK_MINUS: name = "$operator_sub"; break;
      case TOK_STAR: name = "$operator_mul"; break;
      case TOK_SLASH: name = "$operator_div"; break;
      case TOK_LBRACKET:
        advance(p);
        if (p->current.kind != TOK_RBRACKET) error(p, "Expected ']' in custom indexing operator");
        name = "$operator_index"; break;
      case TOK_BANG: name = "$operator_not"; break;
      case TOK_TILDE: name = "$operator_bit_not"; break;
      case TOK_EQUAL_EQUAL: name = "$operator_eq"; comparison = TRUE; break;
      case TOK_BANG_EQUAL: name = "$operator_ne"; comparison = TRUE; break;
      case TOK_LESS: name = "$operator_lt"; comparison = TRUE; break;
      case TOK_LESS_EQUAL: name = "$operator_le"; comparison = TRUE; break;
      case TOK_GREATER: name = "$operator_gt"; comparison = TRUE; break;
      case TOK_GREATER_EQUAL: name = "$operator_ge"; comparison = TRUE; break;
      default: error(p, "unsupported custom operator");
    }
    advance(p);
    if (!strcmp(name, "$operator_index") && match(p, TOK_EQUAL)) {
      name = "$operator_index_set";
      index_setter = TRUE;
    }
    if (index_setter && (return_type != TYPE_VOID || return_shape))
      error(p, "custom indexing setter requires void return type");
    if (comparison && (return_shape || return_type != TYPE_BOOL))
      error(p, "custom comparison operator requires bool return type");
    if (strcmp(name, "$operator_not") == 0 && (return_shape || return_type != TYPE_BOOL))
      error(p, "custom logical not operator requires bool return type");
    // Only indexing may return a pointer, denoting a writable element.
    if ((return_shape && !(strcmp(name, "$operator_index") == 0 &&
          return_shape == ARRAY_RAW_POINTER && !type_is_callback(return_type))) ||
        (return_type == TYPE_VOID && !index_setter))
      error(p, "custom operator requires a value return type (indexing may return a non-void element pointer)");
  }

  if (!match(p, TOK_LPAREN))
    error(p, "Unexpected token after function");
  struct CompilerArenaMark mark = compiler_arena_mark(&p->builders);
  struct Parameter local_params[PARSER_INLINE_RECORDS] = {0};
  int capacity = PARSER_INLINE_RECORDS;
  struct Parameter* params = local_params;
  struct CompilerMemberIndex parameter_index = {0};
  int count = 0;
  if (owner) {
    if (is_external) error(p, "struct methods cannot be external");
    params = parser_builder_grow(p, params, count, &capacity, INT32_MAX, sizeof(*params));
    params[count++] = (struct Parameter){.name = "$self", .array_length = custom_operator && !return_shape && !index_setter ? 0 : ARRAY_RAW_POINTER,
      .type = TYPE_STRUCT, .span = name_span, .struct_name = owner, .struct_tagged = TRUE};
  }

  if (p->current.kind != TOK_RPAREN) {
    do {
      if (count == INT32_MAX)
        error(p, "Too many function parameters");

      char* parameter_struct_name;
      b8 parameter_struct_tagged;
      enum TypeKind type;
      struct Ast* length_expr = NULL;
      i64 array_length = 0;
      if (view_start(p)) {
        if (is_external) error(p, "view parameters require an Ultima function, not extern");
        struct StructDef* view = parse_view_type(p);
        type = TYPE_STRUCT;
        parameter_struct_name = view->name;
        parameter_struct_tagged = AGGREGATE_STRUCT;
        if (match(p, TOK_STAR)) array_length = ARRAY_RAW_POINTER;
      } else {
        i64 base;
        type = parse_shaped_reference(p, &parameter_struct_name, &parameter_struct_tagged, &base);
        array_length = parse_alias_extent(p, base, TRUE, &length_expr);
        if (shape_is_multi_array(array_length) || shape_is_pointer_array(array_length))
          error(p, "This array shape is not supported in parameters");
        array_length = parse_array_pointer_suffix(p, array_length, length_expr);
      }
      if (type == TYPE_VOID && !shape_is_pointer(array_length))
        error(p, "void is not allowed for parameters");
      if (p->current.kind != TOK_IDENT)
        error(p, "Expected parameter name");

      struct SourceSpan param_span = p->current.span;
      char* param_name = token_identifier(p, p->current);
      advance(p);

      // Parameter names are unique within the function's outermost scope.
      if (compiler_member_find(parameter_index, params, sizeof(*params), (unsigned)count, param_name) >= 0)
        error(p, "Duplicate parameter name");

      params = parser_builder_grow(p, params, count, &capacity, INT32_MAX, sizeof(*params));
      params[count].array_length = array_length;
      params[count].length_expr = length_expr;
      params[count].type = type;
      params[count].name = param_name;
      params[count].span = param_span;
      params[count].struct_name = parameter_struct_name;
      params[count].struct_tagged = parameter_struct_tagged;
      count++;
      if (!compiler_member_append(&p->builders, &parameter_index, params, sizeof(*params), (unsigned)count))
        error(p, "Out of memory indexing function parameters");
    } while (match(p, TOK_COMMA));
  }

  expect(p, TOK_RPAREN, "Expected ')' after parameters");
  if (custom_operator) {
    // Unary minus and binary subtraction have distinct qualified names.
    if (count == 1 && strcmp(name, "$operator_sub") == 0) name = "$operator_neg";
    b8 unary = strcmp(name, "$operator_neg") == 0 || strcmp(name, "$operator_not") == 0 ||
      strcmp(name, "$operator_bit_not") == 0;
    if (index_setter) {
      if (count != 3 || params[1].array_length || params[2].array_length ||
          !type_is_integer(params[1].type) || type_is_callback(params[2].type))
        error(p, "custom indexing setter requires an integer index and one value parameter");
    } else if (unary) {
      if (count != 1) error(p, "custom unary operator requires no explicit parameters");
    } else if (count != 2 || params[1].array_length || type_is_callback(params[1].type))
      error(p, "custom binary operator requires one value parameter");
    if (strcmp(name, "$operator_index") == 0 && !type_is_integer(params[1].type))
      error(p, "custom indexing operator requires an integer index parameter");
  }
  params = parser_array_finish(p, params, (size_t)count, sizeof(*params));
  compiler_arena_rewind(&p->builders, mark);
  parse_attributes(p, &nodiscard, &expression, &cpu_features, &naked, &inline_policy, &optimize_policy, &symmetric);
  if (symmetric && (!custom_operator || (strcmp(name, "$operator_add") && strcmp(name, "$operator_mul")) ||
      count != 2 || !type_is_numeric(params[1].type)))
    error(p, "@symmetric requires a custom + or * operator with a numeric scalar parameter");
  b8 declaration = p->current.kind == TOK_SEMI;
  if ((inline_policy || optimize_policy) && (is_external || declaration))
    error(p, "Optimization attributes require a function definition");
  if (naked && (inline_policy || optimize_policy))
    error(p, "Optimization attributes cannot annotate @naked functions");
  if (inline_policy == 1 && (cpu_features || optimize_policy))
    error(p, "@inline conflicts with @cpu or @optimize");
  if (naked) {
    if (is_external || declaration) error(p, "@naked requires a function definition");
    if (owner) error(p, "@naked requires a file-scope function");
    if (!strcmp(name, "main")) error(p, "@naked cannot annotate main");
    if (expression) error(p, "@naked cannot be combined with @expression");
  }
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
  else if (naked) {
    struct SourceSpan span = p->current.span;
    expect(p, TOK_LBRACE, "Expected '{' for @naked body");
    if (!token_is_name(p->current, "asm")) error(p, "@naked requires exactly one native assembly block");
    struct SourceSpan asm_span = p->current.span;
    advance(p);
    if (p->current.kind != TOK_LBRACE) error(p, "@naked requires exactly one native assembly block");
    struct Ast* call = parse_asm_block(p, asm_span);
    if (call->call.arg_count != 2 || *call->call.args[1]->string_value)
      error(p, "@naked assembly cannot declare operands or clobbers");
    expect(p, TOK_SEMI, "Expected ';' after assembly block");
    if (p->current.kind != TOK_RBRACE) error(p, "@naked requires exactly one native assembly block");
    advance(p);
    body = parser_node(p);
    body->kind = AST_BLOCK;
    body->span = span;
    body->block.count = 1;
    body->block.statements = parser_array_alloc(p, 1, sizeof(*body->block.statements));
    body->block.statements[0] = call;
  } else
    body = parse_function_block(p, expression);

  struct Ast* fn = parser_node(p);
  fn->kind = AST_FUNCTION;
  fn->span = name_span;
  fn->function.method_owner = owner;
  fn->function.method_name = owner ? name : NULL;
  if (owner) {
    size_t length = strlen(owner) + strlen(name) + 2;
    char* qualified = compiler_string_alloc(&p->strings, length);
    if (!qualified) error(p, "Out of memory storing qualified name");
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
  fn->function.is_internal = is_internal || custom_operator;
  fn->function.merged_declaration = FALSE;
  fn->function.nodiscard = nodiscard;
  fn->function.cpu_features = cpu_features;
  fn->function.naked = naked;
  fn->function.inline_policy = inline_policy;
  fn->function.optimize_policy = optimize_policy;
  fn->function.symmetric = symmetric;
  fn->function.next = NULL;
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

internal u32 parse_aggregate_alignment(struct Parser* p) {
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

internal struct StructDef* parse_struct_definition(struct Parser* p,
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
    parser_shadow_game_alias(p, alias);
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
      struct Ast* method = parse_function(p, name);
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
      struct Ast* value = parse_struct_literal(p);
      if (!constant_initializer(value)) error(p, "Struct constant requires literal values");
      expect(p, TOK_SEMI, "Expected ';' after struct constant");
      constants = parser_builder_grow(p, constants, constant_count, &constant_capacity, INT32_MAX, sizeof(*constants));
      constants[constant_count++] = (struct StructConstant){constant_name, value, constant_span};
      continue;
    }
    u32 field_alignment = parse_aggregate_alignment(p);
    if (is_union && field_alignment) error(p, "explicit union field alignment is not supported yet");
    struct Lexer saved_lexer = p->lexer;
    struct Token saved_token = p->current;
    if (!is_type_token(p->current.kind) &&
        p->current.kind != TOK_STRUCT && p->current.kind != TOK_UNION && p->current.kind != TOK_IDENT)
      error(p, "Expected struct field type");
    char* field_struct_name = NULL;
    b8 field_tagged = FALSE;
    i64 base;
    enum TypeKind type;
    if (view_start(p)) {
      if (is_union) error(p, "embedded views require an ordinary struct");
      struct StructDef* view = parse_view_type(p);
      type = TYPE_STRUCT;
      field_struct_name = view->name;
      field_tagged = AGGREGATE_STRUCT;
      base = 0;
      if (p->current.kind == TOK_STAR || p->current.kind == TOK_LBRACKET)
        error(p, "embedded view fields require a single descriptor");
    } else type = parse_shaped_reference(p, &field_struct_name, &field_tagged, &base);
    i64 is_pointer = 0;
    i64 array_length = 0;
    if (base) {
      base = parse_alias_extent(p, base, FALSE, NULL);
      if (shape_is_array_pointer(base)) error(p, "Array pointer fields are not supported");
      if (shape_is_pointer(base)) is_pointer = -base - 1;
      else array_length = base;
    }
    while (match(p, TOK_STAR)) is_pointer++;
    if (p->current.kind == TOK_LBRACKET) {
      if (is_pointer) {
        array_length = parse_pointer_array_suffix(p, shape_pointer(is_pointer));
        is_pointer = 0;
      } else array_length = parse_multi_array_suffix(p, parse_array_length(p, FALSE, NULL), NULL);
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
      struct Ast* method = parse_function(p, name);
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
  match(p, TOK_SEMI);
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

internal void parse_enum_definition(struct Parser* p) {
  struct SourceSpan span = p->current.span;
  expect(p, TOK_ENUM, "Expected enum");
  if (p->current.kind != TOK_IDENT) error(p, "Expected enum name");
  if (parser_enum(p, p->current) || parser_callback(p, p->current) ||
      type_info_kind(p->current) != TYPE_INFO_NONE || token_is_name(p->current, "print") || token_is_name(p->current, "target") ||
      token_is_name(p->current, "size") || token_is_name(p->current, "alignment") ||
      token_is_name(p->current, "offset") || token_is_name(p->current, "align") ||
      token_is_name(p->current, "callback") || token_is_name(p->current, "include"))
    error(p, "Duplicate or reserved enum name");
  if (p->enum_count >= TYPE_ENUM_CAPACITY - TYPE_ENUM_BUILTINS) error(p, "Enum type ID range exhausted");
  struct EnumDef* def = parser_array_alloc(p, 1, sizeof(*def));
  def->name = token_identifier(p, p->current);
  parser_shadow_game_alias(p, def->name);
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
      struct Ast* literal = parse_unary(p);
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
internal void parse_callback_type(struct Parser* p) {
  struct SourceSpan span = p->current.span;
  advance(p);
  struct Ast* sig = parser_node(p);
  sig->kind = AST_FUNCTION;
  sig->span = span;
  i64 base;
  sig->function.return_type = parse_shaped_reference(p, &sig->function.return_struct_name,
    &sig->function.return_struct_tagged, &base);
  i64 depth = 0;
  if (base) base = parse_alias_extent(p, base, FALSE, NULL);
  while (match(p, TOK_STAR)) depth++;
  if (base && (!shape_is_pointer(base) || shape_is_array_pointer(base))) error(p, "Unsupported callback alias shape");
  sig->function.return_shape = base ? base : shape_pointer(depth);
  if (p->current.kind != TOK_IDENT) error(p, "Expected callback type name");
  if (parser_callback(p, p->current) || parser_enum(p, p->current) ||
      type_info_kind(p->current) != TYPE_INFO_NONE || token_is_name(p->current, "print") ||
      token_is_name(p->current, "size") || token_is_name(p->current, "alignment") ||
      token_is_name(p->current, "offset") || token_is_name(p->current, "align") ||
      token_is_name(p->current, "callback")) error(p, "Duplicate or reserved callback type name");
  sig->function.name = token_identifier(p, p->current);
  parser_shadow_game_alias(p, sig->function.name);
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
    param->type = parse_shaped_reference(p, &param->struct_name, &param->struct_tagged, &base);
    depth = 0;
    if (base) base = parse_alias_extent(p, base, FALSE, NULL);
    while (match(p, TOK_STAR)) depth++;
    if (base && (!shape_is_pointer(base) || shape_is_array_pointer(base))) error(p, "Unsupported callback alias shape");
    param->array_length = base ? base : shape_pointer(depth);
    if (p->current.kind == TOK_IDENT) { param->name = token_identifier(p, p->current); advance(p); }
  } while (match(p, TOK_COMMA));
  expect(p, TOK_RPAREN, "Expected ')' after callback parameters");
  sig->function.parameters = parser_array_finish(p, params, (size_t)sig->function.parameter_count, sizeof(*params));
  compiler_arena_rewind(&p->builders, mark);
  b8 expression = FALSE;
  parse_attributes(p, &sig->function.nodiscard, &expression, NULL, NULL, NULL, NULL, NULL);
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

internal b8 include_seen(struct Parser* p, struct IncludeIdentity** seen, FILE* file, struct SourceSpan span) {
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
  struct IncludeIdentity* entry = compiler_arena_alloc(&p->sources, sizeof(*entry), FALSE);
  if (!entry) error(p, "Out of memory tracking included file");
  *entry = id;
  entry->next = *seen;
  *seen = entry;
  return FALSE;
}

internal char* include_path(struct Parser* p, const char* including, const char* name) {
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
  size_t length = strlen(name);
  if (prefix > SIZE_MAX - length - 1) error(p, "Include path too long");
  char* path = compiler_arena_alloc(&p->temporary, prefix + length + 1, FALSE);
  if (!path) error(p, "Out of memory storing include path");
  if (prefix) memcpy(path, including, prefix);
  strcpy(path + prefix, name);
  return path;
}

internal void include_file(struct Parser* p, struct IncludeIdentity** seen,
                           struct IncludeFrame** frames) {
  struct SourceSpan span = p->current.span;
  advance(p);
  if (p->current.kind != TOK_STRING_LITERAL) error(p, "Expected include filename");
  struct CompilerArenaMark mark = compiler_arena_mark(&p->temporary);
  char* name = decode_quoted(p, p->current, FALSE, NULL, FALSE);
  advance(p);
  expect(p, TOK_SEMI, "Expected ';' after include");
  char* path = include_path(p, p->lexer.file, name);
  FILE* file = fopen(path, "rb");
  if (!file) {
    diagnostic_error(span, "Cannot open included file: %s", path);
    exit(1);
  }
  if (p->dependency) p->dependency(p->dependency_context, path);
  if (include_seen(p, seen, file, span)) {
    if (p->snapshot) p->snapshot(p->snapshot_context, path, file, NULL, 0);
    fclose(file);
    compiler_arena_rewind(&p->temporary, mark);
    return;
  }
  char* saved_path = compiler_arena_alloc(&p->sources, strlen(path) + 1, FALSE);
  if (!saved_path) goto read_error;
  strcpy(saved_path, path);
  compiler_arena_rewind(&p->temporary, mark);
  path = saved_path;
  char* source = NULL;
  size_t length;
  enum CompilerSourceResult result = compiler_source_read(file, &p->sources, &source, &length);
  if (result == SOURCE_READ_TOO_LARGE || result == SOURCE_READ_NUL) {
    fclose(file);
    diagnostic_error(span, result == SOURCE_READ_TOO_LARGE
      ? "Included file exceeds maximum byte length for source coordinates: %s"
      : "Included file contains an embedded NUL byte: %s", path);
    exit(1);
  }
  if (result != SOURCE_READ_OK) goto read_error;
  if (p->snapshot) p->snapshot(p->snapshot_context, path, file, source, length);
  fclose(file);
  struct IncludeFrame* frame = compiler_arena_alloc(&p->sources, sizeof(*frame), FALSE);
  if (!frame) error(p, "Out of memory entering included file");
  *frame = (struct IncludeFrame){p->lexer, p->current, *frames};
  *frames = frame;
  diagnostic_set_source(path, source);
  init_lexer(&p->lexer, source);
  if (p->header_cache) token_cache_begin(&p->lexer, p->header_cache, (size_t)length, &p->cache_stats, &p->tokens);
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
  struct ConditionalFrame* frame = parser_array_alloc(p, 1, sizeof(*frame));
  *frame = (struct ConditionalFrame){p->lexer.source, then_branch, *frames};
  *frames = frame;
}

// Predeclare matrix aliases in the same aggregate namespace as user structs.
// Build a separate prefix list: conditional semantic analysis can inspect it
// without mutating the user's declaration list or leaking definitions into a
// later branch. Explicit user aliases, enums and callbacks take precedence.
internal struct StructDef* parser_matrix_definitions(struct Parser* p,
    struct StructDef* user_defs) {
  // Copy private definitions for each prefix; never splice the parser-owned
  // list into the user list (a later conditional may add more definitions).
  for (struct StructDef* src = p->soa_defs; src; src = src->next) {
    struct StructDef* copy = parser_array_alloc(p, 1, sizeof(*copy));
    *copy = *src;
    copy->next = user_defs;
    user_defs = copy;
  }
  if (!p->matrix_names_seen) return user_defs;
  const char* aliases[] = {"mat2", "mat3", "mat4", "dmat2", "dmat3", "dmat4"};
  // '$' cannot be part of an Ultima identifier, so these tags cannot collide
  // with a source-level struct tag (including an unaliased struct mat3).
  const char* tags[] = {"$mat2", "$mat3", "$mat4", "$dmat2", "$dmat3", "$dmat4"};
  const char* columns[] = {"c0", "c1", "c2", "c3"};
  struct StructDef* first = user_defs;
  for (int i = 5; i >= 0; i--) {
    if (!(p->matrix_names_seen & (1u << i))) continue;
    const char* alias = aliases[i];
    if (parser_type_lookup(p, alias, strlen(alias))) continue;
    b8 shadowed = FALSE;
    for (struct StructDef* def = user_defs; def; def = def->next)
      if (def->alias && strcmp(def->alias, alias) == 0) { shadowed = TRUE; break; }
    if (shadowed) continue;
    unsigned width = (unsigned)(i % 3 + 2);
    enum TypeKind column = type_vector(i < 3 ? TYPE_R32 : TYPE_R64, width);
    struct StructDef* def = parser_array_alloc(p, 1, sizeof(*def));
    def->name = parser_string_copy(p, tags[i]);
    def->alias = parser_string_copy(p, alias);
    def->span = p->current.span;
    def->fields = parser_array_alloc(p, width, sizeof(*def->fields));
    def->field_count = (int)width;
    for (unsigned c = 0; c < width; c++) {
      def->fields[c].name = parser_string_copy(p, columns[c]);
      def->fields[c].type = column;
      def->fields[c].span = def->span;
    }
    def->next = first;
    first = def;
  }
  return first;
}

// Return the first function, linked to later declarations via function.next.
// This also preserves compatibility with existing single-main parser tests.
struct Ast* parse_program(struct Parser* p) {
  struct Ast* first = NULL;
  struct Ast* last = NULL;
  struct StructDef* first_struct = NULL;
  struct StructDef* last_struct = NULL;
  struct Ast* first_global = NULL;
  struct Ast* last_global = NULL;

  struct IncludeIdentity* seen = NULL;
  struct IncludeFrame* frames = NULL;
  struct ConditionalFrame* conditions = NULL;
  if (p->input_path) {
    if (p->dependency) p->dependency(p->dependency_context, p->input_path);
    FILE* root = fopen(p->input_path, "rb");
    if (root) {
      include_seen(p, &seen, root, p->current.span);
      if (p->snapshot) p->snapshot(p->snapshot_context, p->input_path, root, NULL, 0);
      fclose(root);
    } else if (p->snapshot) {
      // A failed root identity reopen makes the snapshot ineligible for reuse.
      p->snapshot(p->snapshot_context, p->input_path, NULL, NULL, 0);
    }
    if (p->lexer.file && strcmp(p->lexer.file, p->input_path) != 0) {
      root = fopen(p->lexer.file, "rb");
      if (root) { include_seen(p, &seen, root, p->current.span); fclose(root); }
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
      diagnostic_set_source(p->lexer.file, p->lexer.source);
      continue;
    }
    if (p->current.kind == TOK_RBRACE && conditions && conditions->source == p->lexer.source) {
      struct ConditionalFrame* frame = conditions;
      conditions = frame->previous;
      advance(p);
      if (frame->then_branch && match(p, TOK_ELSE)) skip_conditional_block(p);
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
      struct AstProgram lists = {0};
      prefix.function.program = &lists;
      prefix.function.program->globals = first_global;
      prefix.function.program->struct_defs = parser_matrix_definitions(p, first_struct);
      prefix.function.program->callbacks = p->callbacks;
      prefix.function.program->enums = p->enums;
      prefix.function.program->type_aliases = p->type_aliases;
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
    if (p->current.kind == TOK_ALIAS || token_is_name(p->current, "typedef")) { parse_alias_definition(p); continue; }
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
    u32 aggregate_alignment = parse_aggregate_alignment(p);
    if (aggregate_alignment && p->current.kind != TOK_STRUCT && p->current.kind != TOK_UNION)
      error(p, "file-scope align requires a struct definition");
    if ((p->current.kind == TOK_STRUCT || p->current.kind == TOK_UNION)) {
      struct Lexer lookahead = p->lexer;
      next_token(&lookahead);
      struct Token after_name = next_token(&lookahead);
      if (after_name.kind == TOK_LBRACE || after_name.kind == TOK_ALIAS) {
        struct StructDef* def = parse_struct_definition(p, &first, &last, aggregate_alignment);
        if (last_struct) last_struct->next = def;
        else first_struct = def;
        last_struct = def;
        p->record_defs = first_struct;
        continue;
      }
    }
    if (aggregate_alignment) error(p, "file-scope align requires a struct definition");
    if (!is_type_token(p->current.kind) &&
        p->current.kind != TOK_STRUCT && p->current.kind != TOK_UNION && p->current.kind != TOK_IDENT &&
        p->current.kind != TOK_EXTERN && p->current.kind != TOK_AT &&
        p->current.kind != TOK_INTERNAL)
      error(p, "Unexpected token after function");

    struct Ast* fn = parse_function(p, NULL);
    if (last)
      last->function.next = fn;
    else
      first = fn;
    last = fn;
  }

  if (!first) {
    if (!p->allow_empty_unit) error(p, "Expected function");
    first = parser_node(p);
    first->kind = AST_FUNCTION;
    first->span = p->current.span;
    first->function.merged_declaration = TRUE;
  }

  first->function.program = parser_array_alloc(p, 1, sizeof(struct AstProgram));
  first->function.program->struct_defs = parser_matrix_definitions(p, first_struct);
  first->function.program->globals = first_global;
  first->function.program->callbacks = p->callbacks;
  first->function.program->enums = p->enums;
  first->function.program->type_aliases = p->type_aliases;
  return first;
}
