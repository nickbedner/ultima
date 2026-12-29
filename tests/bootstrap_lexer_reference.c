// Test-only oracle. The Ultima lexer never calls this from its scanning code.
#include "token.h"
#include <inttypes.h>

static const char* const cases[] = {
    "",
    " \t\r\n// comment\r\n\t// last comment",
    "i8 i16 i32 i64 u8 u16 u32 u64 f32 f64 r32 r64 bool void char str "
    "true false null if else while for break continue return struct union alias "
    "usize isize global internal persist thread_local extern comptime const enum simd mask switch case default",
    "ifx _name i32_value f32x thread_local2 typedef include defer asm foo Bar9",
    "0 123 1. 2.5 .25 4e5 6E-2 7e+3 1..4 1...5 . 123abc",
    "@ ( ) { } [ ] ; , : . .. -> = + - * / % ++ -- += -= *= /= %= == != ! & && || "
    "< <= > >= | ^ ~ << >> &= |= ^= <<= >>=",
    "\"hello\\nworld\" '\\'' '\\\\' '\\0' \"escaped \\\"quote\\\"\"",
    "asm { $ # { # } $ } asm\n{#} asm not_asm {}",
    "struct Node alias Node { i64 value; Node* next; }\r\n"
    "i64 main() { // comment\n Node node = {42, null}; return node.value; }",
    "last_identifier",
};

// The oracle also scans actual Ultima sources, including the port itself.
static const char* const files[] = {
    "bootstrap/arena.ult",
    "bootstrap/ast.ult",
    "bootstrap/bindings.ult",
    "bootstrap/check.ult",
    "bootstrap/collect.ult",
    "bootstrap/compile.ult",
    "bootstrap/compile_ir.ult",
    "bootstrap/constant_eval.ult",
    "bootstrap/constant_scalar.ult",
    "bootstrap/declaration.ult",
    "bootstrap/enum_callback.ult",
    "bootstrap/expression.ult",
    "bootstrap/expression_types.ult",
    "bootstrap/files.ult",
    "bootstrap/flow_types.ult",
    "bootstrap/function.ult",
    "bootstrap/globals.ult",
    "bootstrap/layout.ult",
    "bootstrap/lexer.ult",
    "bootstrap/llvm_backend.ult",
    "bootstrap/llvm_c.hult",
    "bootstrap/llvm_functions.ult",
    "bootstrap/llvm_globals.ult",
    "bootstrap/llvm_scalar.ult",
    "bootstrap/llvm_types.ult",
    "bootstrap/operator.ult",
    "bootstrap/overloads.ult",
    "bootstrap/parser_cursor.ult",
    "bootstrap/physical_layout.ult",
    "bootstrap/program.ult",
    "bootstrap/record.ult",
    "bootstrap/resolve_types.ult",
    "bootstrap/scalar_values.ult",
    "bootstrap/semantic_types.ult",
    "bootstrap/signatures.ult",
    "bootstrap/source.ult",
    "bootstrap/split_layout.ult",
    "bootstrap/statement.ult",
    "bootstrap/statement_types.ult",
    "bootstrap/symbols.ult",
    "bootstrap/token_stream.ult",
    "bootstrap/tokens.hult",
    "bootstrap/type.ult",
    "bootstrap/unit.ult",
    "examples/pointer_fields_list.ult",
    "lib/matrix_types.hult",
    "tests/bootstrap_access_types.ult",
    "tests/bootstrap_alignment.ult",
    "tests/bootstrap_assembly.ult",
    "tests/bootstrap_ast.ult",
    "tests/bootstrap_attributes.ult",
    "tests/bootstrap_bindings.ult",
    "tests/bootstrap_call_types.ult",
    "tests/bootstrap_cast_types.ult",
    "tests/bootstrap_collect.ult",
    "tests/bootstrap_compile_ir.ult",
    "tests/bootstrap_conditional.ult",
    "tests/bootstrap_constant_eval.ult",
    "tests/bootstrap_declaration.ult",
    "tests/bootstrap_enum_callback.ult",
    "tests/bootstrap_expression.ult",
    "tests/bootstrap_expression_types.ult",
    "tests/bootstrap_files.ult",
    "tests/bootstrap_flow_types.ult",
    "tests/bootstrap_global_types.ult",
    "tests/bootstrap_initializer_types.ult",
    "tests/bootstrap_iteration.ult",
    "tests/bootstrap_layout.ult",
    "tests/bootstrap_lexer.ult",
    "tests/bootstrap_llvm.ult",
    "tests/bootstrap_llvm_functions.ult",
    "tests/bootstrap_llvm_globals.ult",
    "tests/bootstrap_llvm_records.ult",
    "tests/bootstrap_llvm_scalar.ult",
    "tests/bootstrap_llvm_types.ult",
    "tests/bootstrap_loops.ult",
    "tests/bootstrap_memory.ult",
    "tests/bootstrap_method.ult",
    "tests/bootstrap_operator.ult",
    "tests/bootstrap_overloads.ult",
    "tests/bootstrap_physical_layout.ult",
    "tests/bootstrap_pointer_types.ult",
    "tests/bootstrap_program.ult",
    "tests/bootstrap_record.ult",
    "tests/bootstrap_resolve_types.ult",
    "tests/bootstrap_scope_exit.ult",
    "tests/bootstrap_semantic_types.ult",
    "tests/bootstrap_semantic_vectors.ult",
    "tests/bootstrap_semantic_views.ult",
    "tests/bootstrap_signatures.ult",
    "tests/bootstrap_simd.ult",
    "tests/bootstrap_split_layout.ult",
    "tests/bootstrap_statement.ult",
    "tests/bootstrap_statement_types.ult",
    "tests/bootstrap_switch.ult",
    "tests/bootstrap_switch_expression.ult",
    "tests/bootstrap_symbols.ult",
    "tests/bootstrap_tokens.ult",
    "tests/bootstrap_type.ult",
    "tests/bootstrap_type_queries.ult",
    "tests/bootstrap_unit.ult",
    "tests/bootstrap_views.ult",
};
// Deliberately bounded; reject rather than truncate a larger source.
static char file_bytes[262144];
static struct Lexer reference;
static const char* active_source;

uint32_t boot_reference_count(void) {
  return (uint32_t)(sizeof(cases) / sizeof(cases[0]) + sizeof(files) / sizeof(files[0]));
}

const uint8_t* boot_reference_begin(uint32_t index) {
  if (index >= boot_reference_count()) return NULL;
  const uint32_t literal_count = (uint32_t)(sizeof(cases) / sizeof(cases[0]));
  if (index < literal_count) {
    active_source = cases[index];
  } else {
    char path[4096];
    int n = snprintf(path, sizeof(path), "%s/%s", ULTIMA_BOOTSTRAP_ROOT, files[index - literal_count]);
    if (n < 0 || (size_t)n >= sizeof(path)) return NULL;
    FILE* input = fopen(path, "rb");
    if (!input) return NULL;
    size_t bytes = fread(file_bytes, 1, sizeof(file_bytes), input);
    int failed = ferror(input);
    fclose(input);
    if (failed || bytes == sizeof(file_bytes) || memchr(file_bytes, 0, bytes)) return NULL;
    file_bytes[bytes] = 0;
    active_source = file_bytes;
  }
  init_lexer(&reference, active_source);
  return (const uint8_t*)active_source;
}

size_t boot_reference_length(void) {
  return strlen(active_source);
}

int32_t boot_reference_matches(uint32_t kind, size_t start, size_t length,
                               size_t line, size_t column) {
  struct Token expected = next_token(&reference);
  size_t expected_start = (size_t)(expected.start - active_source);
  if (kind == (uint32_t)expected.kind && start == expected_start &&
      length == (size_t)expected.length && line == (size_t)expected.span.line &&
      column == (size_t)expected.span.column) return 1;
  fprintf(stderr, "lexer mismatch: actual (%" PRIu32 ",%zu,%zu,%zu,%zu), expected (%u,%zu,%d,%d,%d)\n",
          kind, start, length, line, column, (unsigned)expected.kind,
          expected_start, expected.length, expected.span.line, expected.span.column);
  return 0;
}
