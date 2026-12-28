#include "parser_internal.h"
#include "compiler_member_index.h"

// Contextual keyword: preserve ordinary identifiers named soa outside this
// declaration form. Only previously declared records can supply columns.
b8 parser_soa_start(struct Parser* p) {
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

struct Ast* parser_parse_soa_variable(struct Parser* p) {
  struct SourceSpan span = p->current.span;
  advance(p);
  b8 tagged;
  char* name;
  if (parser_parse_type_reference(p, &name, &tagged) != TYPE_STRUCT)
    error(p, "Expected SoA record type");
  struct StructDef* record = p->record_defs;
  for (; record; record = record->next) {
    const char* candidate = tagged ? record->name : record->alias;
    if (candidate && strcmp(candidate, name) == 0) break;
  }
  if (!record || record->is_union) error(p, "soa requires an earlier declared struct record");
  reject_aligned_split_record(p, record);
  if (p->current.kind != TOK_LBRACKET) error(p, "soa requires a positive literal count");
  i64 length = parser_parse_array_length(p, FALSE, NULL);
  if (length <= 0) error(p, "soa requires a positive literal count");
  if (p->current.kind != TOK_IDENT) error(p, "Expected SoA variable name");
  char* variable = token_identifier(p, p->current);
  advance(p);
  struct Ast* initializer = NULL;
  b8 uninit = FALSE;
  if (match(p, TOK_EQUAL)) {
    uninit = parser_take_uninitialized(p);
    if (!uninit) initializer = p->current.kind == TOK_LBRACE ? parser_parse_struct_literal(p) : parser_parse_expression(p);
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
b8 parser_view_start(struct Parser* p) {
  if (!token_is_name(p->current, "view")) return FALSE;
  struct Lexer look = p->lexer;
  struct Token next = next_token(&look);
  if (token_is_name(next, "soa")) {
    enum TokenKind kind = next_token(&look).kind;
    return kind == TOK_LBRACKET || kind == TOK_IDENT || kind == TOK_STRUCT ||
      kind == TOK_UNION || parser_is_type_token(kind);
  }
  if (token_is_name(next, "aosoa") || token_is_name(next, "aosoa_components")) {
    enum TokenKind kind = next_token(&look).kind;
    return kind == TOK_LPAREN || kind == TOK_LBRACKET;
  }
  if (parser_is_type_token(next.kind) || next.kind == TOK_STRUCT || next.kind == TOK_UNION)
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
struct StructDef* parser_parse_view_type(struct Parser* p) {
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
  enum TypeKind type = parser_parse_type_reference(p, &name, &tagged);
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

struct Ast* parser_parse_view_variable(struct Parser* p) {
  struct SourceSpan span = p->current.span;
  struct StructDef* def = parser_parse_view_type(p);
  if (p->current.kind != TOK_IDENT) error(p, "Expected view variable name");
  char* variable = token_identifier(p, p->current);
  advance(p);
  struct Ast* init = NULL;
  if (match(p, TOK_EQUAL)) {
    if (parser_take_uninitialized(p)) error(p, "uninitialized view descriptors are not supported");
    init = p->current.kind == TOK_LBRACE ? parser_parse_struct_literal(p) : parser_parse_expression(p);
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
    if (init->struct_literal.designators) error(p, "designated initializers require ordinary structures");
    node->struct_var.values = init->struct_literal.values;
    node->struct_var.value_count = init->struct_literal.count;
  } else node->struct_var.value = init;
  return node;
}

// Contextual declaration: ordinary calls named aosoa remain legal.
b8 parser_aosoa_start(struct Parser* p) {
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

struct Ast* parser_parse_aosoa_variable(struct Parser* p) {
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
  if (parser_parse_type_reference(p, &name, &tagged) != TYPE_STRUCT)
    error(p, "Expected AoSoA record type");
  struct StructDef* record = p->record_defs;
  for (; record; record = record->next) {
    const char* candidate = tagged ? record->name : record->alias;
    if (candidate && strcmp(candidate, name) == 0) break;
  }
  if (!record || record->is_union || !record->field_count)
    error(p, "aosoa requires an earlier declared nonempty struct record");
  if (p->current.kind != TOK_LBRACKET) error(p, "aosoa requires a positive literal count");
  i64 length = parser_parse_array_length(p, FALSE, NULL);
  if (length <= 0) error(p, "aosoa requires a positive literal count");
  if (p->current.kind != TOK_IDENT) error(p, "Expected AoSoA variable name");
  char* variable = token_identifier(p, p->current);
  advance(p);
  struct Ast* initializer = NULL;
  b8 uninit = FALSE;
  if (match(p, TOK_EQUAL)) {
    uninit = parser_take_uninitialized(p);
    if (!uninit) initializer = p->current.kind == TOK_LBRACE ? parser_parse_struct_literal(p) : parser_parse_expression(p);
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

// Attach generated storage definitions to the user declaration list.
struct StructDef* parser_storage_definitions(struct Parser* p,
    struct StructDef* user_defs) {
  // Copy private definitions for each prefix; never splice the parser-owned
  // list into the user list (a later conditional may add more definitions).
  for (struct StructDef* src = p->soa_defs; src; src = src->next) {
    struct StructDef* copy = parser_array_alloc(p, 1, sizeof(*copy));
    *copy = *src;
    copy->next = user_defs;
    user_defs = copy;
  }
  return user_defs;
}

