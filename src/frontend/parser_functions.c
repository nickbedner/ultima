#include "parser_internal.h"
#include "compiler_member_index.h"
#include "cpu_features.h"
#include "target_options.h"

void parser_parse_attributes(struct Parser* p, b8* nodiscard, b8* expression, char** cpu_features, b8* naked, b8* inline_policy, b8* optimize_policy, b8* symmetric) {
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
      char* features = parser_decode_quoted(p, p->current, FALSE, NULL, TRUE);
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

struct Ast* parser_parse_function(struct Parser* p, char* owner) {
  b8 nodiscard = FALSE;
  b8 expression = FALSE;
  char* cpu_features = NULL;
  b8 naked = FALSE;
  b8 inline_policy = 0, optimize_policy = 0, symmetric = FALSE;
  parser_parse_attributes(p, &nodiscard, &expression, &cpu_features, &naked, &inline_policy, &optimize_policy, &symmetric);
  b8 is_internal = match(p, TOK_INTERNAL);
  if (is_internal) parser_parse_attributes(p, &nodiscard, &expression, &cpu_features, &naked, &inline_policy, &optimize_policy, &symmetric);
  b8 is_external = match(p, TOK_EXTERN);
  if (is_internal && (is_external || owner))
    error(p, "internal requires a file-scope function definition");
  char* return_struct_name;
  b8 return_struct_tagged;
  enum TypeKind return_type;
  struct Ast* return_length_expr = NULL;
  i64 return_shape = 0;
  if (parser_view_start(p)) {
    if (is_external || owner)
      error(p, "view returns currently require a file-scope Ultima function");
    struct StructDef* view = parser_parse_view_type(p);
    return_type = TYPE_STRUCT;
    return_struct_name = view->name;
    return_struct_tagged = AGGREGATE_STRUCT;
  } else {
    i64 base;
    return_type = parser_parse_shaped_reference(p, &return_struct_name, &return_struct_tagged, &base);
    return_shape = parser_parse_alias_extent(p, base, FALSE, &return_length_expr);
    if (shape_is_multi_array(return_shape) || shape_is_pointer_array(return_shape))
      error(p, "This array shape is not supported in function returns");
    return_shape = parser_parse_array_pointer_suffix(p, return_shape, return_length_expr);
  }

  if (p->current.kind != TOK_IDENT)
    error(p, "Expected function name");
  if (parser_type_info_kind(p->current) != TYPE_INFO_NONE)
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
      if (parser_view_start(p)) {
        if (is_external) error(p, "view parameters require an Ultima function, not extern");
        struct StructDef* view = parser_parse_view_type(p);
        type = TYPE_STRUCT;
        parameter_struct_name = view->name;
        parameter_struct_tagged = AGGREGATE_STRUCT;
        if (match(p, TOK_STAR)) array_length = ARRAY_RAW_POINTER;
      } else {
        i64 base;
        type = parser_parse_shaped_reference(p, &parameter_struct_name, &parameter_struct_tagged, &base);
        array_length = parser_parse_alias_extent(p, base, TRUE, &length_expr);
        if (shape_is_multi_array(array_length) || shape_is_pointer_array(array_length))
          error(p, "This array shape is not supported in parameters");
        array_length = parser_parse_array_pointer_suffix(p, array_length, length_expr);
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
  parser_parse_attributes(p, &nodiscard, &expression, &cpu_features, &naked, &inline_policy, &optimize_policy, &symmetric);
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
    struct Ast* call = parser_parse_asm_block(p, asm_span);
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
    body = parser_parse_function_block(p, expression);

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

