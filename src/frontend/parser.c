#include "parser_internal.h"
#include "parser_sources.h"
#include "cpu_features.h"
#include "ultima_base.h"

void parser_init(struct Parser* p, const char* source) {
  p->nodes = (struct CompilerArena){0};
  p->node_batch_next = NULL;
  p->node_batch_remaining = 0;
  p->strings = (struct CompilerStrings){0};
  p->sources = p->tokens = p->temporary = (struct CompilerArena){0};
  p->arrays = p->builders = p->metadata = (struct CompilerArena){0};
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

// These arenas contain only grammar workspaces, traversal metadata and cached tokens.
// AST arrays, decoded literals and source spans have independent owners.
internal void parser_release_scratch(struct Parser* p) {
  p->type_names = NULL;
  p->type_name_count = p->type_name_capacity = 0;
  compiler_arena_dispose(&p->metadata);
  compiler_arena_dispose(&p->builders);
  compiler_arena_dispose(&p->tokens);
  compiler_arena_dispose(&p->temporary);
}

void parser_dispose(struct Parser* p) {
  parser_release_scratch(p);
  compiler_arena_dispose(&p->nodes);
  p->node_batch_next = NULL;
  p->node_batch_remaining = 0;
  compiler_arena_dispose(&p->arrays);
  compiler_strings_dispose(&p->strings);
  compiler_arena_dispose(&p->sources);
}

b8 parser_comptime_if_start(struct Parser* p) {
  if (p->current.kind != TOK_AT) return FALSE;
  struct Lexer look = p->lexer;
  return next_token(&look).kind == TOK_COMPTIME && next_token(&look).kind == TOK_IF;
}

struct Ast* parser_parse_comptime_condition(struct Parser* p) {
  expect(p, TOK_AT, "Expected '@'");
  expect(p, TOK_COMPTIME, "Expected comptime");
  expect(p, TOK_IF, "Expected if");
  expect(p, TOK_LPAREN, "Expected '(' after @comptime if");
  struct Ast* condition = parser_parse_expression(p);
  expect(p, TOK_RPAREN, "Expected ')' after @comptime if condition");
  return condition;
}

// Include syntax belongs to the grammar; file identity and lexer frames do not.
internal void include_file(struct Parser* p, struct ParserSources* sources) {
  struct SourceSpan span = p->current.span;
  advance(p);
  if (p->current.kind != TOK_STRING_LITERAL) error(p, "Expected include filename");
  struct CompilerArenaMark mark = compiler_arena_mark(&p->temporary);
  char* name = parser_decode_quoted(p, p->current, FALSE, NULL, FALSE);
  advance(p);
  expect(p, TOK_SEMI, "Expected ';' after include");
  parser_sources_enter(p, sources, span, name, mark);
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
  struct ConditionalFrame* frame = compiler_arena_alloc(&p->metadata, sizeof(*frame), FALSE);
  if (!frame) error(p, "Out of memory entering conditional block");
  *frame = (struct ConditionalFrame){p->lexer.source, then_branch, *frames};
  *frames = frame;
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

  struct ParserSources sources = {0};
  struct ConditionalFrame* conditions = NULL;
  parser_sources_begin(p, &sources);
  for (;;) {
    if (p->current.kind == TOK_EOF) {
      if (conditions && conditions->source == p->lexer.source)
        error(p, "Expected '}' for @comptime if branch");
      if (!parser_sources_leave(p, &sources)) break;
      continue;
    }
    if (p->current.kind == TOK_RBRACE && conditions && conditions->source == p->lexer.source) {
      struct ConditionalFrame* frame = conditions;
      conditions = frame->previous;
      advance(p);
      if (frame->then_branch && match(p, TOK_ELSE)) skip_conditional_block(p);
      continue;
    }
    if (parser_comptime_if_start(p)) {
      struct Ast* condition = parser_parse_comptime_condition(p);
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
      prefix.function.program->struct_defs = parser_storage_definitions(p, first_struct);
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
    if (token_is_name(p->current, "include")) { include_file(p, &sources); continue; }
    if (p->current.kind == TOK_ALIAS || token_is_name(p->current, "typedef")) { parser_parse_alias_definition(p); continue; }
    if (token_is_name(p->current, "callback")) { parser_parse_callback_type(p); continue; }
    if (p->current.kind == TOK_ENUM) { parser_parse_enum_definition(p); continue; }
    if (p->current.kind == TOK_CONST) {
      struct Ast* decl = parser_parse_statement(p);
      if (last_global) last_global->storage_next = decl;
      else first_global = decl;
      last_global = decl;
      continue;
    }
    if (p->current.kind == TOK_GLOBAL || p->current.kind == TOK_PERSIST || p->current.kind == TOK_THREAD_LOCAL) {
      b8 tls = p->current.kind == TOK_THREAD_LOCAL;
      advance(p);
      struct Ast* decl = parser_parse_statement(p);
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
    u32 aggregate_alignment = parser_parse_aggregate_alignment(p);
    if (aggregate_alignment && p->current.kind != TOK_STRUCT && p->current.kind != TOK_UNION)
      error(p, "file-scope align requires a struct definition");
    if ((p->current.kind == TOK_STRUCT || p->current.kind == TOK_UNION)) {
      struct Lexer lookahead = p->lexer;
      next_token(&lookahead);
      struct Token after_name = next_token(&lookahead);
      if (after_name.kind == TOK_LBRACE || after_name.kind == TOK_ALIAS) {
        struct StructDef* def = parser_parse_struct_definition(p, &first, &last, aggregate_alignment);
        if (last_struct) last_struct->next = def;
        else first_struct = def;
        last_struct = def;
        p->record_defs = first_struct;
        continue;
      }
    }
    if (aggregate_alignment) error(p, "file-scope align requires a struct definition");
    if (!parser_is_type_token(p->current.kind) &&
        p->current.kind != TOK_STRUCT && p->current.kind != TOK_UNION && p->current.kind != TOK_IDENT &&
        p->current.kind != TOK_EXTERN && p->current.kind != TOK_AT &&
        p->current.kind != TOK_INTERNAL)
      error(p, "Unexpected token after function");

    struct Ast* fn = parser_parse_function(p, NULL);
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
  first->function.program->struct_defs = parser_storage_definitions(p, first_struct);
  first->function.program->globals = first_global;
  first->function.program->callbacks = p->callbacks;
  first->function.program->enums = p->enums;
  first->function.program->type_aliases = p->type_aliases;
  // Header caches have been finalized as their frames were popped. Finish
  // a root cache too if a caller attached one, before releasing its arena.
  token_cache_end(&p->lexer);
  parser_release_scratch(p);
  return first;
}
