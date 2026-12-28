#pragma once

#include "parser.h"

// Private parser implementation contract. Not part of the public parser API.
static inline void error(struct Parser* p, const char* msg) {
  diagnostic_error(p->current.span, "Parse error: %s", msg);
  exit(1);
}

static inline void advance(struct Parser* p) {
  p->current = next_token(&p->lexer);
}

static inline b8 match(struct Parser* p, enum TokenKind kind) {
  if (p->current.kind == kind) {
    advance(p);
    return TRUE;
  }

  return FALSE;
}

static inline void expect(struct Parser* p, enum TokenKind kind, const char* msg) {
  if (!match(p, kind)) error(p, msg);
}

// Integer tokens consist solely of decimal digits. Parse the bounded slice
// directly, including leading zeroes, without creating a temporary string.
static inline b8 token_integer(struct Token t, u64* result) {
  u64 value = 0;
  for (int i = 0; i < t.length; i++) {
    unsigned digit = (unsigned char)t.start[i] - '0';
    if (digit > 9 || value > (UINT64_MAX - digit) / 10) return FALSE;
    value = value * 10 + digit;
  }
  *result = value;
  return t.length > 0;
}

// Identifier token slices may originate in different included source buffers.
// Intern by contents, not the token's source address.
static inline char* token_identifier(struct Parser* p, struct Token t) {
  char* name = compiler_string_intern(&p->strings, t.start, (size_t)t.length);
  if (!name) error(p, "Out of memory interning identifier");
  return name;
}

static inline char* parser_string_copy(struct Parser* p, const char* text) {
  char* copy = compiler_string_copy(&p->strings, text, strlen(text));
  if (!copy) error(p, "Out of memory storing string");
  return copy;
}

// Builders use stack-ordered marks. Nested parsing may grow its own lists
// without invalidating the caller's storage. Final arrays contain exactly the
// written items and stay alive until parser_dispose.
static inline void* parser_array_alloc(struct Parser* p, size_t count, size_t item_size) {
  if (!count) return NULL;
  if (count > SIZE_MAX / item_size) error(p, "Parser array too large");
  void* data = compiler_arena_alloc(&p->arrays, count * item_size, TRUE);
  if (!data) error(p, "Out of memory allocating parser array");
  return data;
}
static inline void* parser_array_finish(struct Parser* p, const void* source,
                                size_t count, size_t item_size) {
  if (!count) return NULL;
  if (count > SIZE_MAX / item_size) error(p, "Parser array too large");
  // Every byte is overwritten by the copy; clearing it first is redundant.
  void* data = compiler_arena_alloc(&p->arrays, count * item_size, FALSE);
  if (!data) error(p, "Out of memory allocating parser array");
  memcpy(data, source, count * item_size);
  return data;
}
static inline void* parser_builder_grow(struct Parser* p, void* source, int count,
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
static inline void parser_refill_nodes(struct Parser* p) {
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

static inline b8 token_is_name(struct Token token, const char* name) {
  return token.kind == TOK_IDENT && (size_t)token.length == strlen(name) &&
    memcmp(token.start, name, token.length) == 0;
}


// Grammar, type declarations and storage synthesis share the same Parser.
enum TypeKind parser_named_value_type(struct Parser* p, struct Token token);
struct CallbackType* parser_callback(struct Parser* p, struct Token token);
struct TypeAlias* parser_alias(struct Parser* p, struct Token token);
struct EnumDef* parser_enum(struct Parser* p, struct Token token);
struct EnumDef* parser_enum_name(struct Parser* p, const char* name);
b8 parser_is_type_token(enum TokenKind kind);
enum TypeKind parser_parse_type_reference(struct Parser* p, char** name, b8* tagged);
enum TypeKind parser_parse_shaped_reference(struct Parser* p,
    char** struct_name, b8* tagged, i64* shape);
i64 parser_parse_alias_extent(struct Parser* p, i64 shape, b8 parameter, struct Ast** bound);
i64 parser_parse_array_length(struct Parser* p, b8 parameter, struct Ast** bound);
i64 parser_parse_multi_array_suffix(struct Parser* p, i64 shape, struct Ast* bound);
i64 parser_parse_array_pointer_suffix(struct Parser* p, i64 shape, struct Ast* bound);
i64 parser_parse_pointer_array_suffix(struct Parser* p, i64 pointer_shape);
enum TokenKind parser_after_array_brackets(struct Lexer look);
b8 parser_is_cast_start(struct Parser* p);
struct Ast* parser_parse_type_expr(struct Parser* p, enum ASTKind kind,
                                    struct SourceSpan span);
struct Ast* parser_parse_layout_query(struct Parser* p, enum ASTKind kind,
                                       struct SourceSpan span);
enum TypeInfoKind parser_type_info_kind(struct Token token);
void parser_parse_type_info_operand(struct Parser* p, struct Ast* node);
void parser_parse_alias_definition(struct Parser* p);
void parser_parse_enum_definition(struct Parser* p);
void parser_parse_callback_type(struct Parser* p);
u32 parser_parse_aggregate_alignment(struct Parser* p);
struct StructDef* parser_parse_struct_definition(struct Parser* p,
    struct Ast** first_method, struct Ast** last_method, u32 alignment);
b8 parser_soa_start(struct Parser* p);
b8 parser_view_start(struct Parser* p);
b8 parser_aosoa_start(struct Parser* p);
struct Ast* parser_parse_soa_variable(struct Parser* p);
struct StructDef* parser_parse_view_type(struct Parser* p);
struct Ast* parser_parse_view_variable(struct Parser* p);
struct Ast* parser_parse_aosoa_variable(struct Parser* p);
struct StructDef* parser_storage_definitions(struct Parser* p,
    struct StructDef* user_defs);
struct Ast* parser_parse_expression(struct Parser* p);
struct Ast* parser_parse_unary(struct Parser* p);
struct Ast* parser_parse_struct_literal(struct Parser* p);
b8 parser_take_uninitialized(struct Parser* p);
void parser_parse_attributes(struct Parser* p, b8* nodiscard, b8* expression, char** cpu_features, b8* naked, b8* inline_policy, b8* optimize_policy, b8* symmetric);
struct Ast* parser_parse_function(struct Parser* p, char* owner);

static inline b8 named_call_start(struct Parser* p, const char* name) {
  if (!token_is_name(p->current, name)) return FALSE;
  struct Lexer look = p->lexer;
  return next_token(&look).kind == TOK_LPAREN;
}


// Shared grammar entry points (expressions, statements and functions).
b8 parser_comptime_if_start(struct Parser* p);
struct Ast* parser_parse_comptime_condition(struct Parser* p);
struct Ast* parser_parse_call(struct Parser* p, char* name, struct SourceSpan name_span);
char* parser_decode_quoted(struct Parser* p, struct Token token,
                             b8 character, u8* char_value, b8 persistent);
struct Ast* parser_parse_postfix(struct Parser* p, struct Ast* base);
struct Ast* parser_parse_switch(struct Parser* p, struct SourceSpan start_span, b8 expression);
struct Ast* parser_parse_statement(struct Parser* p);
struct Ast* parser_parse_function_block(struct Parser* p, b8 expression);
struct Ast* parser_parse_asm_block(struct Parser* p, struct SourceSpan span);
b8 parser_pure_asm_start(struct Parser* p);
struct Ast* parser_parse_pure_asm(struct Parser* p);
