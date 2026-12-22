#include <assert.h>
#include <stdio.h>

#include "parser.h"
#include "semantic.h"

static void check_program(const char* source, b8 expected) {
  struct Parser parser;
  parser_init(&parser, source);
  struct CompilerArena storage = {0};
  struct Ast* program = parse_program(&parser);
  b8 actual = semantic_analyze(program, &storage);
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
  assert(actual == expected);
}

// Verify that persistent lowering survives disposal of temporary storage,
// and that a partially lowered, rejected program can also be reclaimed.
static void arena_lifetime(b8 reject) {
  struct Parser parser;
  parser_init(&parser, reject
    ? "const vector u32[4] V = {1,2,3,4}; i64 main() { print(missing); return 0; }"
    : "const vector u32[4] V = {1,2,3,4}; i64 main() { print(V[3]); return 0; }");
  struct Ast* program = parse_program(&parser);
  struct CompilerArenaStats stats = {0}, scratch_stats = {0};
  struct CompilerArena storage = {.stats = &stats};
  struct SemanticScratch scratch = {0};
  scratch.comptime.stats = &scratch_stats;
  b8 actual = semantic_analyze_unit_with_scratch(program, TRUE, NULL, NULL, 128, &scratch, &storage);
  assert(actual == !reject);
  semantic_scratch_dispose(&scratch);
  assert(scratch_stats.live_bytes == 0 && stats.live_bytes > 0);
  struct Ast* decl = program->function.program->globals;
  assert(decl && decl->kind == AST_CONST_DECL && decl->var_decl.constant_data);
  assert(decl->var_decl.constant_data[0] == 1 && decl->var_decl.constant_data[3] == 4);
  struct Ast* literal = decl->var_decl.value;
  assert(literal->kind == AST_STRUCT_LITERAL && literal->struct_literal.count == 4);
  assert(literal->struct_literal.values[3]->comptime.bits == 4);
  compiler_arena_dispose(&storage);
  assert(stats.live_bytes == 0 && !storage.block && !storage.spare);
  parser_dispose(&parser);
}

// Successful and failing calls must both unwind every frame before scratch
// disposal. The outer evaluator owns payloads, never the frame arena.
static void frame_lifetime(b8 reject) {
  struct Parser parser;
  parser_init(&parser, reject
    ? "i32 f(i32 n) { return f(n); } const V = f(1); i64 main() { return 0; }"
    : "vector u32[4] f(u32 n) { if (n == 0) return (vector u32[4])1; return f(n - 1) + (vector u32[4])1; } const V = f(12); i64 main() { return 0; }");
  struct Ast* program = parse_program(&parser);
  struct CompilerArenaStats frames = {0};
  struct SemanticScratch scratch = {0};
  struct CompilerArena storage = {0};
  scratch.frames.stats = &frames;
  b8 actual = semantic_analyze_unit_with_scratch(program, TRUE, NULL, NULL, 128, &scratch, &storage);
  assert(actual == !reject);
  assert(frames.allocations == (reject ? 64 : 13));
  assert(frames.rewinds == frames.allocations && !scratch.frames.block);
  semantic_scratch_dispose(&scratch);
  assert(!frames.live_bytes && !scratch.frames.spare && !scratch.frames.spare_bytes);
  if (!reject) {
    struct Ast* decl = program->function.program->globals;
    assert(decl->var_decl.constant_data[0] == 13 && decl->var_decl.constant_data[3] == 13);
  }
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
}

// Extra local chunks must be reclaimed even when recursion fails. The
// shared root table remains separate from all child lexical storage.
static void context_lifetime(b8 reject) {
  struct Parser parser;
  parser_init(&parser, reject
    ? "u32 f(u32 n) { u32 a=1; u32 b=2; u32 c=3; u32 d=4; u32 e=5; u32 g=6; u32 h=7; u32 i=8; u32 j=9; return f(n) + j; } const V=f(1); i64 main() { return 0; }"
    : "const u32 G=42; u32 f(u32 n) { u32 a=1; u32 b=2; u32 c=3; u32 d=4; u32 e=5; u32 g=6; u32 h=7; u32 i=8; u32 j=9; if (n==0) return G; return f(n-1)+j; } const V=f(12); i64 main() { return 0; }");
  struct Ast* program = parse_program(&parser);
  struct CompilerArenaStats frames = {0};
  struct SemanticScratch scratch = {0};
  struct CompilerArena storage = {0};
  scratch.frames.stats = &frames;
  b8 actual = semantic_analyze_unit_with_scratch(program, TRUE, NULL, NULL, 128, &scratch, &storage);
  assert(actual == !reject);
  assert(frames.rewinds == (reject ? 64 : 13));
  // Each frame owns its context, one overflow chunk and two index sizes
  // (16 slots at eight locals, then 32 slots at nine locals).
  assert(frames.allocations == frames.rewinds * 4 && !scratch.frames.block);
  assert(frames.requested_bytes < frames.allocations * 2048);
  semantic_scratch_dispose(&scratch);
  assert(!frames.live_bytes && !scratch.frames.spare && !scratch.frames.spare_bytes);
  if (!reject) {
    struct Ast* decl = program->function.program->globals->storage_next;
    assert(decl->var_decl.value->kind == AST_COMPTIME_VALUE);
    assert(decl->var_decl.value->comptime.bits == 150);
  }
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
}

// A parsed compilation unit owns one list record, while ordinary calls and
// functions have no optional metadata until it is needed. Prefix lowering
// must not mutate or borrow the original program's list record.
static b8 compact_condition(void* context, struct Ast* prefix,
                            struct Ast* condition, b8* selected) {
  int* calls = context;
  (*calls)++;
  struct AstProgram* lists = prefix->function.program;
  struct Ast* globals = lists->globals;
  struct StructDef* defs = lists->struct_defs;
  struct CallbackType* callbacks = lists->callbacks;
  struct EnumDef* enums = lists->enums;
  assert(globals && defs && callbacks && enums);
  assert(globals->var_decl.value->kind == AST_INT);
  assert(semantic_select_file_condition(prefix, condition, NULL, NULL, selected));
  assert(prefix->function.program == lists && lists->globals == globals);
  assert(lists->struct_defs == defs && lists->callbacks == callbacks && lists->enums == enums);
  assert(globals->var_decl.value->kind == AST_INT);
  return TRUE;
}

static void compact_ast_lifetime(void) {
  if (sizeof(void*) == 8) {
    assert(sizeof(struct Ast) <= 192);
    assert(sizeof(struct AstAssembly) <= 40);
    assert(sizeof(struct AstProgram) == 32);
  }
  struct Parser parser;
  struct CompilerArena storage = {0};
  int calls = 0;
  parser_init(&parser,
    "enum E : u8 { A, B } struct item alias item { u32 value; } "
    "callback u32 cb(u32 x); const N = 42; "
    "u32 id(u32 x) { return x; } "
    "@comptime if (N == 42) { const M = N; } "
    "i64 main() { print(id((u32)M)); return 0; }");
  parser.condition = compact_condition;
  parser.condition_context = &calls;
  struct Ast* program = parse_program(&parser);
  assert(calls == 1 && program->function.program);
  assert(program->function.next && !program->function.next->function.program);
  struct Ast* call = program->function.next->function.body->block.statements[0];
  assert(call->kind == AST_CALL && !call->call.assembly);
  assert(semantic_analyze(program, &storage));
  assert(!call->call.assembly);
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);

  // Empty-unit sentinel still exposes valid, empty declaration lists.
  parser_init(&parser, "");
  parser.allow_empty_unit = TRUE;
  program = parse_program(&parser);
  assert(program->function.program && !program->function.program->globals);
  assert(semantic_analyze_unit(program, FALSE, &storage));
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
}

static void member_ordinals(void) {
  struct Parser parser;
  struct CompilerArena storage = {0};
  parser_init(&parser,
    "struct W alias W { u32 a,b,c,d,e,f,g,h,i,j; } "
    "struct P alias P { W w; } "
    "i64 main() { P p = {{0,1,2,3,4,5,6,7,8,9}}; "
    "p.w.j = p.w.i; print(p.w.j); return 0; }");
  struct Ast* program = parse_program(&parser);
  struct StructDef* def = program->function.program->struct_defs;
  assert(def->field_count == 10 && def->field_index.capacity == 32);
  assert(!def->next->field_index.capacity);
  // Content equality must work even when lookup strings are not interned.
  char name[] = "j";
  assert(compiler_member_find(def->field_index, def->fields, sizeof(*def->fields), 10, name) == 9);
  assert(compiler_member_find(def->field_index, def->fields, sizeof(*def->fields), 10, "missing") == -1);
  struct Ast* assignment = program->function.body->block.statements[1];
  struct Ast* read = program->function.body->block.statements[2]->call.args[0];
  assert(assignment->kind == AST_FIELD_ASSIGN && !assignment->field_assign.ordinal);
  assert(read->kind == AST_FIELD && !read->field.ordinal);
  assert(semantic_analyze(program, &storage));
  assert(assignment->field_assign.ordinal == 10);
  assert(assignment->field_assign.base->field.ordinal == 1);
  assert(assignment->field_assign.value->field.ordinal == 9);
  assert(read->field.ordinal == 10 && read->field.base->field.ordinal == 1);
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
}

int main(int argc, char** argv) {
  if (argc > 1 && strcmp(argv[1], "member_ordinals") == 0) {
    member_ordinals();
    return 0;
  }
  if (argc > 1 && strcmp(argv[1], "contexts") == 0) {
    context_lifetime(FALSE);
    context_lifetime(TRUE);
    return 0;
  }
  if (argc > 1 && strcmp(argv[1], "compact_ast") == 0) {
    compact_ast_lifetime();
    return 0;
  }
  if (argc > 1 && strcmp(argv[1], "frames") == 0) {
    frame_lifetime(FALSE);
    frame_lifetime(TRUE);
    return 0;
  }
  if (argc > 1 && strcmp(argv[1], "arena") == 0) {
    arena_lifetime(FALSE);
    arena_lifetime(TRUE);
    return 0;
  }
  // Forward calls, recursion, function parameters and lexical scopes.
  check_program(
    "i64 main() { i32 x = twice(5); print(x); return 0; }"
    "i32 twice(i32 value) { return value * 2; }", TRUE);
  check_program(
    "i32 factorial(i32 n) { if (n <= 1) return 1; "
    "return n * factorial(n - 1); }"
    "i64 main() { print(factorial(5)); return 0; }", TRUE);
  check_program(
    "i64 main() { i32 i = 0; while (i < 5) {"
    "i32 shadow = i; if (shadow > 3) break; i++; } "
    "return 0; }", TRUE);
  check_program(
    "i64 main() { i32 n = 2; { i64 n = 50; print(n); }"
    "print(n); return 0; }", TRUE);
  check_program(
    "bool positive(i64 n) { return n > 0; }"
    "i64 main() { bool value = positive(30);"
    "if (value) print(1); return 0; }", TRUE);
  // The analyzer checks unreachable statements, even if codegen skips them.
  check_program(
    "i64 main() { return 0; i32 unused = 7; unused++; }", TRUE);

  check_program("i32 helper() { return 1; }", FALSE); // missing main
  check_program("i64 main() { return 0; } i64 main() { return 0; }", FALSE);
  check_program("i32 main() { return 0; }", FALSE);
  check_program("i64 main() { i32 x = true; return 0; }", FALSE);
  check_program("i64 main() { bool x = 1; return 0; }", FALSE);
  check_program("i64 main() { print(missing); return 0; }", FALSE);
  check_program("i64 main() { i32 x = 1; i32 x = 2; return 0; }", FALSE);
  check_program("i64 main() { { i32 x = 1; } print(x); return 0; }", FALSE);
  check_program("i64 main() { return 0; print(missing); }", FALSE);
  check_program("i64 main() { return 0; i32 bad = true; }", FALSE);
  check_program("i64 main() { return 0; if (1) print(1); }", FALSE);
  check_program("i64 main() { return 0; bool flag = false; flag++; }", FALSE);
  check_program("i64 main() { nope(1); return 0; }", FALSE);
  check_program("i32 f(i32 x) { return x; }"
                "i64 main() { print(f()); return 0; }", FALSE);
  check_program("i32 f(i32 x) { return x; }"
                "i64 main() { print(f(true)); return 0; }", FALSE);
  check_program("i64 main() { bool x = true == 2; return 0; }", FALSE);
  check_program("i64 main() { while (1) print(1); return 0; }", FALSE);
  check_program("i64 main() { for (i32 i = 0; 5; i++) print(i); return 0; }", FALSE);
  check_program("i64 main() { i64 x = 5000000000; i32 y = x; return 0; }", FALSE);
  check_program("i64 main() { i32 x = 5000000000; return 0; }", FALSE);
  check_program("i32 f(bool b) { if (b) return 1; }"
                "i64 main() { return 0; }", FALSE);
  check_program("i32 f() { return true; } i64 main() { return 0; }", FALSE);
  check_program("i64 main() { for (i32 i = 0; i < 3; i++) print(i);"
                "print(i); return 0; }", FALSE);
  check_program("i64 main() { if (true) i32 inside = 1;"
                "print(inside); return 0; }", FALSE);

  puts("semantic analyzer: valid and invalid AST cases verified");
  return 0;
}
