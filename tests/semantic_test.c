#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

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
    ? "const simd u32[4] V = {1,2,3,4}; i64 main() { print(missing); return 0; }"
    : "const simd u32[4] V = {1,2,3,4}; i64 main() { print(V[3]); return 0; }");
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
    : "simd u32[4] f(u32 n) { if (n == 0) return (simd u32[4])1; return f(n - 1) + (simd u32[4])1; } const V = f(12); i64 main() { return 0; }");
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
    assert(sizeof(struct AstProgram) == 40);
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

// Exercise cache hits across shadowing, scope removal, slot reuse, global
// collection, and isolated compile-time calls. Check actual folded values.
static void binding_cache(void) {
  const char* source =
    "const BASE = (u32)10; "
    "u32 read() { return BASE; } "
    "u32 run(u32 BASE) { "
      "u32 a=0; u32 b=0; u32 c=0; u32 d=0; u32 e=0; u32 f=0; u32 g=0; u32 h=0; "
      "u32 sum=BASE+BASE; "
      "{ u32 BASE=3; sum += BASE+BASE; BASE+=1; sum+=BASE; } "
      "{ u32 BASE=5; sum += BASE+BASE; } "
      "return sum+BASE+read(); } "
    "const VALUE=run(7); "
    "const BEFORE=OS_LINUX; const OS_LINUX=(u32)31; const AFTER=OS_LINUX; "
    "i64 main() { u32 value=VALUE; { bool value=true; if(value) print(1); } "
      "value+=1; print(value); return 0; }";
  struct Parser parser;
  parser_init(&parser, source);
  struct Ast* program = parse_program(&parser);
  struct CompilerArena storage = {0};
  assert(semantic_analyze(program, &storage));
  struct Ast* decl = program->function.program->globals;
  assert(decl->var_decl.value->comptime.bits == 10);
  decl=decl->storage_next;
  assert(decl->var_decl.value->kind == AST_COMPTIME_VALUE);
  assert(decl->var_decl.value->comptime.bits == 51);
  decl=decl->storage_next;
  assert(decl->var_decl.value->comptime.bits == 2);
  decl=decl->storage_next->storage_next;
  assert(decl->var_decl.value->comptime.bits == 31);
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
  check_program("i64 main() { u32 a=1; print(a); { bool a=true; print(a); } a+=1; return 0; }", TRUE);
  check_program("i64 main() { { u32 gone=1; print(gone); } print(gone); return 0; }", FALSE);
  check_program("i64 main() { u32 a=1; print(a); { bool a=true; a+=1; } return 0; }", FALSE);
  check_program("u32 child() { return caller; } u32 parent() { u32 caller=1; return child(); } const V=parent(); i64 main(){return 0;}", FALSE);
  check_program("i64 main() { bool OS_LINUX=true; if(OS_LINUX) print(1); return 0; }", TRUE);
  check_program("i64 main() { bool ARCH_X64=true; if(ARCH_X64) print(1); return 0; }", TRUE);
}

// Reparse before each timed sample: semantic analysis lowers the AST in place.
// Time only semantic analysis, not lexer/parser or arena disposal.
static void binding_benchmark(unsigned rounds, b8 wide) {
  const unsigned statements=12000;
  const char* narrow="i64 main() { u32 a=1; u32 b=2; u32 sum=0; ";
  const char* line="sum += a*b + a+b; ";
  const char* suffix="return 0; }";
  size_t capacity=4096 + statements*strlen(line);
  char* source=malloc(capacity);
  if (!source) exit(1);
  size_t used=(size_t)snprintf(source, capacity, "%s", narrow);
  if(wide) for(unsigned i=0;i<96;i++)
    used+=(size_t)snprintf(source+used, capacity-used, "u32 local%u=%u; ",i,i);
  for(unsigned i=0;i<statements;i++) {
    memcpy(source+used,line,strlen(line)); used+=strlen(line);
  }
  memcpy(source+used,suffix,strlen(suffix)+1); used+=strlen(suffix);
  double elapsed=0;
  for(unsigned i=0;i<rounds;i++) {
    struct Parser parser;
    parser_init(&parser,source);
    struct Ast* program=parse_program(&parser);
    struct CompilerArena storage={0};
    clock_t start=clock();
    b8 valid=semantic_analyze(program,&storage);
    elapsed+=(double)(clock()-start)/CLOCKS_PER_SEC;
    if(!valid) exit(1);
    compiler_arena_dispose(&storage); parser_dispose(&parser);
  }
  printf("semantic %s: %.3f MiB/s (%.6f s, %u rounds)\n",wide?"wide":"narrow",(double)used*rounds/(1024.0*1024.0*elapsed),elapsed,rounds);
  free(source);
}

static void switch_cases(void) {
  check_program("i32 f(i8 n) { switch(n) { case -128: return 1; default: return 2; } } i64 main() { return 0; }", TRUE);
  check_program("enum E:u8 { A, B } i32 f(E n) { switch(n) { case E.A: return 1; case E.B: return 2; default: return 3; } } i64 main(){return 0;}", TRUE);
  check_program("i64 main(){ i32 x=1; switch(x){case 1:i32 n=2; break; default:i32 n=3; print(n);} switch(x){} return 0;}", TRUE);
  check_program("i64 main(){ i32 x=1; while(x<4){switch(x){case 1:x++;continue; case 2:break; default:while(x<4){break;}} x++;}return 0;}", TRUE);
  check_program("i64 main(){ u64 x=18446744073709551615; switch(x){case 18446744073709551615:break; case 0:break;}return 0;}", TRUE);
  check_program("i64 main(){i32 x=1; const i32 K=1; switch(x){case K:break; case 1:break;}return 0;}", FALSE);
  check_program("i64 main(){i8 x=1; switch(x){case 128:break;}return 0;}", FALSE);
  check_program("i64 main(){i32 x=1; switch(x){case x:break;}return 0;}", FALSE);
  check_program("i64 main(){switch(true){case 1:break;}return 0;}", FALSE);
  check_program("i64 main(){switch(1){case 1:i32 x=1; default:print(x);}return 0;}", FALSE);
  check_program("i32 f(i32 x){switch(x){case 1:return 1;}} i64 main(){return 0;}", FALSE);
  check_program("i32 f(i32 x){switch(x){case 1:break;return 1;default:return 2;}} i64 main(){return 0;}", FALSE);
  check_program("enum E:u8 { A, B } enum F:u8 { A } i64 main(){E x=E.A;switch(x){case F.A:break;}return 0;}", FALSE);
  struct Parser parser;
  parser_init(&parser, "i32 f(i32 n){i32 r=0; for(i32 i=0;i<4;i++){switch(i){case 0:continue;case 1:r+=n;break;default:r+=i;}}return r;} const V=f(10); i64 main(){return 0;}");
  struct CompilerArena storage = {0};
  struct Ast* program = parse_program(&parser);
  assert(semantic_analyze(program, &storage));
  assert(program->function.program->globals->var_decl.value->comptime.bits == 15);
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
}

static void simd_keyword(void) {
  check_program(
    "simd f32[4] add(simd f32[4] a, simd f32[4] b) { return a+b; } "
    "const simd f32[4] V = {1.0,2.0,3.0,4.0}; "
    "const W = add(V,V); "
    "i64 main() { simd f32[4] v=add(V,W); print(v[2]); return 0; }", TRUE);
  check_program(
    "struct vec3 alias vec3 { f32 x,y,z; } "
    "i64 main() { vec3 p={1.0,2.0,3.0}; i32 vector=1; print(p.x); print(vector); return 0; }", TRUE);
}

static void simd_three(void) {
  struct Parser parser;
  parser_init(&parser,
    "bool verify() { "
    "simd i32[3] a={2,4,9}; simd i32[3] b={1,2,3}; "
    "simd i32[3] c=a+b; mask[3] m=a>b; "
    "simd i32[3] r=shuffle(c,2,0,1); "
    "mask[3] tail={false,false,true}; mask[3] not_tail=!tail; "
    "simd f32[3] f={1.0,2.0,4.0}; simd f32[3] z={0.0,0.0,0.0}; "
    "simd f32[3] neg={1.0,1.0,-1.0}; simd f32[3] signed_z=z/neg; "
    "simd f32[3] nan=z/z; simd f32[3] last_nan={1.0,2.0,nan[2]}; "
    "return c[2]==12 && r[0]==12 && r[2]==6 && all(m) && any(tail) && !all(not_tail) "
    "&& reduce_add(a)==15 && dot(a,b)==37 && reduce_min(a)==2 && reduce_max(a)==9 "
    "&& reduce_add(f)==7.0 && dot(f,f)==21.0 && 1.0/reduce_min(signed_z)<0.0 "
    "&& reduce_max(last_nan)!=reduce_max(last_nan); } "
    "const VERIFIED=verify(); i64 main(){return 0;}");
  struct CompilerArena storage = {0};
  struct Ast* program = parse_program(&parser);
  assert(semantic_analyze(program, &storage));
  assert(program->function.program->globals->var_decl.value->comptime.bits == 1);
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
  check_program("i64 main(){simd i32[3] v={1,2,3}; print(v[3]);return 0;}", FALSE);
  check_program("i64 main(){i32[2] a={1,2}; simd i32[3] v=vector_load_unaligned(a,3);return 0;}", FALSE);
  check_program("i64 main(){simd i32[3] v={1,2,3}; i32[2] a={0,0}; vector_store_unaligned(a,v);return 0;}", FALSE);
  check_program("i64 main(){simd f64[3] v={1.0,2.0,3.0}; simd f64[3] w=shuffle(v,2,1,0); print(w[0]);return 0;}", TRUE);
  check_program("i64 main(){simd i32[3] v={1,2,3}; simd i32[4] w={1,2,3,4}; v=v+w;return 0;}", FALSE);
}

static void game_aliases(void) {
  const char* names[] = {"vec", "dvec", "ivec", "uvec"};
  enum TypeKind elements[] = {TYPE_R32, TYPE_R64, TYPE_I32, TYPE_U32};
  for (unsigned family = 0; family < 4; family++) {
    for (unsigned lanes = 2; lanes <= 4; lanes++) {
      char name[8], source[256];
      snprintf(name, sizeof(name), "%s%u", names[family], lanes);
      snprintf(source, sizeof(source), "%s identity(%s a){return a;} i64 main(){return 0;}", name, name);
      struct Parser p;
      parser_init(&p, source);
      struct Ast* program = parse_program(&p);
      enum TypeKind expected = type_vector(elements[family], lanes);
      assert(program->function.return_type == expected);
      assert(program->function.parameters[0].type == expected);
      struct CompilerArena storage = {0};
      assert(semantic_analyze(program, &storage));
      compiler_arena_dispose(&storage);
      parser_dispose(&p);
    }
  }
  check_program("vec3 sum(vec3 a,simd f32[3] b){return a+b;} "
    "const vec3 A={1.0,2.0,3.0}; const vec3 B=sum(A,A); "
    "struct Holder alias Holder { vec3 p; } "
    "i64 main(){vec3 a=B; simd f32[3] b=a; vec3 c=sum(a,b); "
    "vec3[2] array={{1.0,2.0,3.0},{4.0,5.0,6.0}}; "
    "vec3* ptr=&array[0]; Holder h={c}; vec3 d=(vec3)2.0; "
    "print(h.p[2]); print(ptr[1][2]); print(d[0]); "
    "print(size(vec3)); print(alignment(vec3)); print(size(vec3[2])); "
    "print(size(vec3*)); return 0;}", TRUE);
  check_program("struct vec3 alias vec3 { i32 x; } "
    "vec3 copy(vec3 a){return a;} i64 main(){vec3 p={1}; vec3 q=copy(p); "
    "print(q.x); print(size(vec3)); return 0;}", TRUE);
  check_program("struct vec3 { i32 x; } i64 main(){struct vec3 s={1}; "
    "vec3 v={1.0,2.0,3.0}; print(s.x); print(v[2]);return 0;}", TRUE);
  check_program("enum ivec2 : u8 { A } i64 main(){ivec2 a=ivec2.A; return 0;}", TRUE);
  check_program("i64 main(){i32 vec3=7; print((vec3)); print(size(vec3)-1); return 0;}", TRUE);
  check_program("i64 main(){vec3 a={1.0,2.0}; return 0;}", FALSE);
  check_program("i64 main(){vec3 a={1.0,2.0,3.0}; vec4 b={1.0,2.0,3.0,4.0}; a=b; return 0;}", FALSE);
  check_program("i64 main(){vec3 a={1.0,2.0,3.0}; ivec3 b={1,2,3}; a=b; return 0;}", FALSE);
  // A matching source alias may follow a use of the legacy type spelling.
  check_program("vec3 before(vec3 a){return a;} alias simd f32[3] vec3; i64 main(){vec3 a=before(vec3(1));return 0;}", TRUE);
  assert(type_game_vector_alias("vec30",5) == TYPE_INVALID);
  assert(type_game_vector_alias("vec5",4) == TYPE_INVALID);
}

static void scalar_broadcast(void) {
  struct Parser parser;
  parser_init(&parser,
    "bool verify(){vec3 v={2.0,4.0,8.0}; f32 dt=0.5; vec3 a=v*dt; "
    "vec3 b=16.0/v; vec3 c=10-v; mask[3] m=3.0<v; "
    "ivec3 i={1,2,3}; ivec3 j=7^(i+1); uvec3 u={1,2,3}; uvec3 sh=u<<1; "
    "i16 n=2; dvec2 wide={1.0,2.0}; dvec2 w=wide+dt; "
    "simd u8[32] bytes=(simd u8[32])255; simd u8[32] wrapped=bytes+1; "
    "return a[2]==4.0 && b[0]==8.0 && b[2]==2.0 && c[2]==2.0 "
    "&& !m[0] && m[1] && m[2] && all(v>=2.0) && any(v==4.0) "
    "&& j[0]==5 && j[2]==3 && all(i<4) && sh[2]==6 "
    "&& all(v*n==v+v) && w[1]==2.5 && wrapped[31]==0; } "
    "const VERIFIED=verify(); i64 main(){return 0;}");
  struct CompilerArena storage = {0};
  struct Ast* program = parse_program(&parser);
  assert(semantic_analyze(program, &storage));
  assert(program->function.program->globals->var_decl.value->comptime.bits == 1);
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
  check_program("vec3 f(vec3 v,f32 dt){return v*dt;} i64 main(){vec3 v={1.0,2.0,3.0}; vec3 a=f(v,0.5); return 0;}", TRUE);
  check_program("i64 main(){vec3 v={1.0,2.0,3.0}; f64 s=2.0; v=v*s;return 0;}", FALSE);
  check_program("i64 main(){vec3 v={1.0,2.0,3.0}; i32 s=2; v=v*s;return 0;}", FALSE);
  check_program("i64 main(){uvec3 v={1,2,3}; v=v+-1;return 0;}", FALSE);
  check_program("i64 main(){simd u8[3] v={1,2,3}; v=v+256;return 0;}", FALSE);
  check_program("i64 main(){vec3 v={1.0,2.0,3.0}; v=v+true;return 0;}", FALSE);
  check_program("i64 main(){mask[3] m={true,false,true}; m=m&true;return 0;}", FALSE);
  check_program("i64 main(){ivec3 v={1,2,3}; v=v/2;return 0;}", FALSE);
  check_program("i64 main(){ivec3 v={1,2,3}; v=1<<v;return 0;}", FALSE);
  check_program("i64 main(){vec3 v={1.0,2.0,3.0}; dvec3 d={1.0,2.0,3.0}; v=v+d;return 0;}", FALSE);
  check_program("i64 main(){vec3 v={1.0,2.0,3.0}; vec4 d={1.0,2.0,3.0,4.0}; v=v+d;return 0;}", FALSE);
  check_program("i64 main(){vec3 v=2.0;return 0;}", FALSE);
  check_program("vec3 f(vec3 v){return v;} i64 main(){vec3 v=f(2.0);return 0;}", FALSE);
}

static void vector_compound(void) {
  struct Parser parser;
  parser_init(&parser,
    "struct Particle alias Particle { vec3 position; }\n"
    "bool verify() {\n"
    "  vec3 p = {1.0,2.0,3.0};\n"
    "  vec3 v = {2.0,4.0,6.0};\n"
    "  p += v * 0.5;\n"
    "  p *= 2.0;\n"
    "  p -= v;\n"
    "  p /= 2.0;\n"
    "  p += p;\n"
    "  vec3[2] a = { {1.0,2.0,3.0}, {4.0,5.0,6.0} };\n"
    "  a[1] += p;\n"
    "  Particle q = {p};\n"
    "  q.position *= 3.0;\n"
    "  uvec3 bits = {1,2,3};\n"
    "  bits <<= 1;\n"
    "  ivec3 counts = {1,2,1};\n"
    "  bits >>= counts;\n"
    "  bits |= 4;\n"
    "  bits ^= 1;\n"
    "  bits &= 7;\n"
    "  simd u8[3] bytes = {255,1,2};\n"
    "  bytes += 1;\n"
    "  mask[3] m = {true,false,true};\n"
    "  mask[3] n = {false,true,true};\n"
    "  m ^= n;\n"
    "  return all(p == v) && a[1][2] == 12.0 && q.position[2] == 18.0\n"
    "    && bits[0] == 4 && bits[1] == 4 && bits[2] == 6\n"
    "    && bytes[0] == 0 && m[0] && m[1] && !m[2];\n"
    "}\n"
    "const VERIFIED = verify();\n"
    "i64 main(){return 0;}\n");
  struct CompilerArena storage = {0};
  struct Ast* program = parse_program(&parser);
  assert(semantic_analyze(program, &storage));
  assert(program->function.program->globals->var_decl.value->comptime.bits == 1);
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
  check_program("void f(vec3* v){*v *= 2.0;} i64 main(){vec3 v={1.0,2.0,3.0}; f(&v);return 0;}", TRUE);
  check_program("struct P alias P { vec3 pos; void step(f32 dt){pos *= dt;} } i64 main(){P p={{1.0,2.0,3.0}}; p.step(2.0);return 0;}", TRUE);
  check_program("i64 main(){vec3 a={1.0,2.0,3.0}; for(i32 i=0;i<2;a+=1.0){i++;} return 0;}", TRUE);
  check_program("i64 main(){vec3 a={1.0,2.0,3.0}; f64 x=1.0; a*=x;return 0;}", FALSE);
  check_program("i64 main(){vec3 a={1.0,2.0,3.0}; vec4 b={1.0,2.0,3.0,4.0}; a+=b;return 0;}", FALSE);
  check_program("i64 main(){ivec3 a={1,2,3}; a/=2;return 0;}", FALSE);
  check_program("i64 main(){vec3 a={1.0,2.0,3.0}; a%=2.0;return 0;}", FALSE);
  check_program("i64 main(){vec3 a={1.0,2.0,3.0}; a++;return 0;}", FALSE);
  check_program("i64 main(){mask[3] a={true,false,true}; a&=true;return 0;}", FALSE);
  check_program("i64 main(){uvec3 a={1,2,3}; a<<=32;return 0;}", FALSE);
  check_program("i64 main(){uvec3 a={1,2,3}; ivec2 b={1,2}; a<<=b;return 0;}", FALSE);
  check_program("const vec3 A={1.0,2.0,3.0}; i64 main(){A+=1.0;return 0;}", FALSE);
  check_program("i64 main(){vec3[1] a={{1.0,2.0,3.0}}; a[1]+=1.0;return 0;}", FALSE);
  check_program("i64 main(){vec3 a={1.0,2.0,3.0}; a[0]+=1.0;return 0;}", TRUE);
  check_program("struct P alias P {i32 n;} i64 main(){P p={1};p.n+=1;return 0;}", TRUE);
  check_program("bool f(){uvec3 a={1,2,3}; ivec3 n={0,1,32}; a<<=n;return true;} const BAD=f(); i64 main(){return 0;}", FALSE);
}

static void named_components(void) {
  struct Parser parser;
  parser_init(&parser,
    "struct Particle alias Particle { vec3 position; }\n"
    "bool verify(){\n"
    "  vec3 p={1.0,2.0,3.0}; p.x=7.0; p.g+=4.0; p.z*=2.0;\n"
    "  vec4 c={1.0,2.0,3.0,4.0}; c.a/=2.0; c.r=c.b;\n"
    "  Particle[2] a={{{1.0,2.0,3.0}},{{4.0,5.0,6.0}}};\n"
    "  a[1].position.y-=2.0; a[0].position.z=p.x;\n"
    "  uvec3 u={1,2,3}; u.x<<=3; u.y|=4; u.z%=2; u.x/=2;\n"
    "  simd u8[3] bytes={255,2,3}; bytes.r+=1;\n"
    "  dvec2 d={1.0,2.0}; d.y*=2.0;\n"
    "  return p.r==7.0 && p.y==6.0 && p.b==6.0 && p[2]==6.0\n"
    "    && c.x==3.0 && c.w==2.0 && a[1].position.g==3.0 && a[0].position.z==7.0\n"
    "    && u.x==4 && u.y==6 && u.z==1 && bytes.x==0 && d.g==4.0;\n"
    "}\nconst VERIFIED=verify(); i64 main(){return 0;}");
  struct CompilerArena storage = {0};
  struct Ast* program = parse_program(&parser);
  assert(semantic_analyze(program, &storage));
  assert(program->function.program->globals->var_decl.value->comptime.bits == 1);
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
  check_program("i64 main(){vec3 v={1.0,2.0,3.0}; vec3* p=&v; p->z=4.0; f32* q=&p->y; *q=5.0; return 0;}", TRUE);
  check_program("struct P alias P {vec3 pos; void step(){pos.x+=1.0;} } i64 main(){P p={{1.0,2.0,3.0}}; p.step(); return 0;}", TRUE);
  check_program("struct vec3 alias vec3 {i32 x;} i64 main(){vec3 v={1}; v.x=2; return 0;}", TRUE);
  check_program("const vec3 V={1.0,2.0,3.0}; const X=V.z; i64 main(){return 0;}", TRUE);
  check_program("const vec3 V={1.0,2.0,3.0}; i64 main(){V.x=2.0;return 0;}", FALSE);
  check_program("const vec3 V={1.0,2.0,3.0}; i64 main(){f32* p=&V.x;return 0;}", FALSE);
  check_program("i64 main(){vec2 v={1.0,2.0}; f32 x=v.z;return 0;}", FALSE);
  check_program("i64 main(){vec3 v={1.0,2.0,3.0}; v.a=2.0;return 0;}", FALSE);
  check_program("i64 main(){vec3 v={1.0,2.0,3.0}; v.q=2.0;return 0;}", FALSE);
  check_program("i64 main(){vec3 v={1.0,2.0,3.0}; vec2 q=v.xy;return 0;}", TRUE);
  check_program("i64 main(){simd f32[8] v=(simd f32[8])1.0; f32 x=v.x;return 0;}", FALSE);
  check_program("i64 main(){mask[3] m={true,false,true}; bool x=m.x;return 0;}", FALSE);
  check_program("i64 main(){vec3[1] v={{1.0,2.0,3.0}}; f32 x=v.x;return 0;}", FALSE);
  check_program("i64 main(){vec3 v={1.0,2.0,3.0}; f64 x=2.0; v.x+=x;return 0;}", FALSE);
  check_program("i64 main(){vec3 v={1.0,2.0,3.0}; v.x|=1;return 0;}", FALSE);
  check_program("i64 main(){ivec3 v={1,2,3}; v.x<<=32;return 0;}", FALSE);
  check_program("i64 main(){ivec3 v={1,2,3}; v.x/=0;return 0;}", FALSE);
}

static void vector_swizzles(void) {
  struct Parser parser;
  parser_init(&parser,
    "struct P alias P { vec3 position; }\n"
    "bool verify(){\n"
    "  vec3 v={1.0,2.0,3.0}; vec2 xz=v.xz; vec4 repeat=v.zzxx;\n"
    "  vec3 rev=v.zyx; v.xy=v.yx; v.yz+=v.zy; v.xz*=2.0;\n"
    "  P[2] a={{{1.0,2.0,3.0}},{{4.0,5.0,6.0}}}; a[1].position.rb=a[0].position.br;\n"
    "  uvec3 u={1,2,3}; u.zx<<=1; u.xy|=4;\n"
    "  dvec2 d={1.0,2.0}; dvec4 q=d.ggrr;\n"
    "  return xz.x==1.0 && xz.y==3.0 && repeat.w==1.0 && repeat.y==3.0\n"
    "    && rev.x==3.0 && rev.z==1.0 && v.x==4.0 && v.y==4.0 && v.z==8.0\n"
    "    && a[1].position.x==3.0 && a[1].position.y==5.0 && a[1].position.z==1.0\n"
    "    && u.x==6 && u.y==6 && u.z==6 && q.x==2.0 && q.w==1.0;\n"
    "}\nconst VERIFIED=verify(); i64 main(){return 0;}");
  struct CompilerArena storage = {0};
  struct Ast* program = parse_program(&parser);
  assert(semantic_analyze(program, &storage));
  assert(program->function.program->globals->var_decl.value->comptime.bits == 1);
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
  check_program("const vec3 V={1.0,2.0,3.0}; const vec2 Q=V.zy; i64 main(){return 0;}", TRUE);
  check_program("vec2 pick(vec3 v){return v.yx;} i64 main(){vec3 v={1.0,2.0,3.0}; vec3* p=&v; p->xz=pick(v); return 0;}", TRUE);
  check_program("struct P alias P {vec3 p; void step(){p.xy=p.yx;} } i64 main(){P a={{1.0,2.0,3.0}}; a.step(); return 0;}", TRUE);
  check_program("struct Q alias Q {vec2 xy;} i64 main(){Q q={{1.0,2.0}}; q.xy*=2.0; return 0;}", TRUE);
  check_program("i64 main(){vec3 v={1.0,2.0,3.0}; v.xx=v.xy;return 0;}", FALSE);
  check_program("i64 main(){vec3 v={1.0,2.0,3.0}; v.rr+=1.0;return 0;}", FALSE);
  check_program("i64 main(){vec3 v={1.0,2.0,3.0}; vec2 q=v.xg;return 0;}", FALSE);
  check_program("i64 main(){vec3 v={1.0,2.0,3.0}; vec2 q=v.xw;return 0;}", FALSE);
  check_program("i64 main(){vec3 v={1.0,2.0,3.0}; vec2 q=v.xyzzz;return 0;}", FALSE);
  check_program("i64 main(){vec3 v={1.0,2.0,3.0}; vec2* p=&v.xy;return 0;}", FALSE);
  check_program("i64 main(){vec3 v={1.0,2.0,3.0}; f32* p=&v.xy.x;return 0;}", FALSE);
  check_program("i64 main(){vec3 v={1.0,2.0,3.0}; v.xy[0]=1.0;return 0;}", FALSE);
  check_program("const vec3 V={1.0,2.0,3.0}; i64 main(){V.xy=V.yx;return 0;}", FALSE);
  check_program("i64 main(){vec3 v={1.0,2.0,3.0}; v.xy=v.xyz;return 0;}", FALSE);
  check_program("i64 main(){mask[3] m={true,false,true}; mask[2] q=m.xy;return 0;}", FALSE);
  check_program("i64 main(){simd f32[8] v=(simd f32[8])1.0; vec2 q=v.xy;return 0;}", FALSE);
}

static void vector_temporaries(void) {
  struct Parser parser;
  parser_init(&parser,
    "global i32 calls = 0;\n"
    "vec3 make(f32 x) { vec3 v = {x, x+1.0, x+2.0}; return v; }\n"
    "vec3 make_once() @noinline { calls += 1; return make(1.0); }\n"
    "i32 index_once() @noinline { calls += 10; return 1; }\n"
    "bool verify() {\n"
    "  vec3 v = {1.0,2.0,3.0};\n"
    "  vec2 a = (v + 1.0).xz;\n"
    "  vec2 b = make(1.0).zyx.xy;\n"
    "  f32 c = make(4.0).y;\n"
    "  f32 d = (v * 2.0)[2];\n"
    "  i32 n = 1;\n"
    "  f32 e = v.zy[n];\n"
    "  f64 f = (f64)make(4.0).z;\n"
    "  mask[3] m = v > 1.0;\n"
    "  bool g = (v > 1.0)[2];\n"
    "  return a.x == 2.0 && a.y == 4.0 && b.x == 3.0 && b.y == 2.0\n"
    "    && c == 5.0 && d == 6.0 && e == 2.0 && f == 6.0 && g && m[1];\n"
    "}\n"
    "const VERIFIED = verify();\n"
    "const vec2 PAIR = make(2.0).xz;\n"
    "const FIRST = make(1.0).zy.x;\n"
    "const vec3 V = {1.0, 2.0, 3.0};\n"
    "const NESTED = V.zy.x;\n"
    "i64 main(){vec2 p=@comptime make(1.0).xz; return 0;}\n");
  struct CompilerArena storage = {0};
  struct Ast* program = parse_program(&parser);
  assert(semantic_analyze(program, &storage));
  for (struct Ast* g = program->function.program->globals; g; g = g->storage_next) {
    if (strcmp(g->var_decl.name, "VERIFIED") == 0)
      assert(g->var_decl.value->comptime.bits == 1);
    if (strcmp(g->var_decl.name, "PAIR") == 0) {
      assert(g->var_decl.constant_data[0] == 0x40000000u);
      assert(g->var_decl.constant_data[1] == 0x40800000u);
    }
    if (strcmp(g->var_decl.name, "FIRST") == 0 || strcmp(g->var_decl.name, "NESTED") == 0)
      assert(g->var_decl.value->comptime.bits == 0x40400000u);
  }
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
  check_program("i64 main(){vec3 v={1.0,2.0,3.0}; print((v+1.0).x); return 0;}", TRUE);
  check_program("i64 main(){vec3 v={1.0,2.0,3.0}; f32* p=&v.x; print(*p); return 0;}", TRUE);
  check_program("i32* ptr(i32* p){return p;} i64 main(){i32[2] a={1,2}; print(ptr(&a[0])[1]);return 0;}", TRUE);
  check_program("i64 main(){vec3 v={1.0,2.0,3.0}; f32 x=(v+1.0)[3];return 0;}", FALSE);
  check_program("i64 main(){vec3 v={1.0,2.0,3.0}; f32 x=v.zy[-1];return 0;}", FALSE);
  check_program("i64 main(){vec3 v={1.0,2.0,3.0}; f32 x=(v+1.0).w;return 0;}", FALSE);
  check_program("i64 main(){vec3 v={1.0,2.0,3.0}; f32* p=&(v+1.0).x;return 0;}", FALSE);
  check_program("i64 main(){vec3 v={1.0,2.0,3.0}; f32* p=&v.xy[0];return 0;}", FALSE);
  check_program("i64 main(){vec3 v={1.0,2.0,3.0}; v.xy.x=1.0;return 0;}", FALSE);
  check_program("i64 main(){vec3 v={1.0,2.0,3.0}; f32 x=*(v+1.0);return 0;}", FALSE);
  check_program("f32 f(i32 i){vec3 v={1.0,2.0,3.0};return (v+1.0)[i];} const X=f(3); i64 main(){return 0;}", FALSE);
  check_program("i64 main(){vec3 v={1.0,2.0,3.0}; f32 x=@comptime (v+1.0).x;return 0;}", FALSE);
}

static void vector_constructors(void) {
  struct Parser parser;
  parser_init(&parser,
    "global i32 calls = 0;\n"
    "f32 scalar_once() @noinline { calls = calls * 10 + 1; return 2.0; }\n"
    "vec2 pair_once() @noinline { calls = calls * 10 + 2; return vec2(3.0, 4.0); }\n"
    "bool verify() {\n"
    "  vec3 splat = vec3(2.0);\n"
    "  vec2 uv = vec2(1.0, 2.0);\n"
    "  vec3 p = vec3(uv, 3.0);\n"
    "  vec4 h = vec4(p, 1.0);\n"
    "  vec3 xyz = vec3(h);\n"
    "  ivec3 i = ivec3(vec3(-1.75, 2.9, 3.0));\n"
    "  uvec2 u = uvec2(ivec2(-1, 2));\n"
    "  dvec3 d = dvec3(p);\n"
    "  vec4 a = vec4(uv, uv);\n"
    "  vec3 b = vec3(1.0, uv);\n"
    "  simd f32[8] wide = {1.0,2.0,3.0,4.0,5.0,6.0,7.0,8.0};\n"
    "  vec3 narrow = vec3(wide);\n"
    "  ivec2 trimmed = ivec2(vec3(1.0,2.0,1.0e30));\n"
    "  return all(splat == 2.0) && all(xyz == p) && h.w == 1.0\n"
    "    && i.x == -1 && i.y == 2 && u.x == 4294967295 && d.z == 3.0\n"
    "    && a.z == 1.0 && b.z == 2.0 && narrow.z == 3.0 && trimmed.y == 2\n"
    "    && vec3(uv, 3.0).zy.x == 3.0;\n"
    "}\n"
    "const VERIFIED = verify();\n"
    "const vec3 SPLAT = vec3(2.0);\n"
    "const ivec3 INTEGERS = ivec3(vec3(-1.75, 2.9, 3.0));\n"
    "i64 main() {\n"
    "  if (!VERIFIED || !verify() || SPLAT.z != 2.0 || INTEGERS.x != -1) return 1;\n"
    "  vec3 a = vec3(scalar_once());\n"
    "  if (calls != 1 || !all(a == 2.0)) return 2;\n"
    "  calls = 0;\n"
    "  vec3 b = vec3(scalar_once(), pair_once());\n"
    "  if (calls != 12 || b.x != 2.0 || b.y != 3.0 || b.z != 4.0) return 3;\n"
    "  print(42);\n"
    "  return 0;\n"
    "}\n");
  struct CompilerArena storage = {0};
  struct Ast* program = parse_program(&parser);
  assert(semantic_analyze(program, &storage));
  unsigned checked = 0;
  for (struct Ast* g = program->function.program->globals; g; g = g->storage_next) {
    if (!strcmp(g->var_decl.name, "VERIFIED")) {
      assert(g->var_decl.value->comptime.bits == 1); checked++;
    } else if (!strcmp(g->var_decl.name, "SPLAT")) {
      for (unsigned i = 0; i < 3; i++) assert(g->var_decl.constant_data[i] == 0x40000000u);
      checked++;
    } else if (!strcmp(g->var_decl.name, "INTEGERS")) {
      assert(g->var_decl.constant_data[0] == 0xffffffffu);
      assert(g->var_decl.constant_data[1] == 2 && g->var_decl.constant_data[2] == 3);
      checked++;
    }
  }
  assert(checked == 3);
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
  // All aliases, direct call use, explicit conversion, and ordinary function shadowing.
  check_program("i64 main(){vec2 a=vec2(1);vec3 b=vec3(1);vec4 c=vec4(1);"
                "dvec2 d=dvec2(1);dvec3 e=dvec3(1);dvec4 f=dvec4(1);"
                "ivec2 g=ivec2(1);ivec3 h=ivec3(1);ivec4 i=ivec4(1);"
                "uvec2 j=uvec2(1);uvec3 k=uvec3(1);uvec4 l=uvec4(1);return 0;}", TRUE);
  check_program("i32 vec3(i32 x){return x+1;} const V=vec3(2); i64 main(){print(vec3(1));return 0;}", TRUE);
  check_program("struct vec3 alias vec3 {f32 x;} i64 main(){vec3 x={1.0};print(x.x);return 0;}", TRUE);
  check_program("struct vec3 alias vec3 {f32 x;} i64 main(){print(vec3(1).x);return 0;}", FALSE);
  check_program("i64 main(){vec3 a=vec3();return 0;}", FALSE);
  check_program("i64 main(){vec3 a=vec3(1,2);return 0;}", FALSE);
  check_program("i64 main(){vec3 a=vec3(1,2,3,4);return 0;}", FALSE);
  check_program("i64 main(){vec3 a=vec3(vec2(1));return 0;}", FALSE);
  check_program("i64 main(){vec3 a=vec3(vec2(1),vec2(2));return 0;}", FALSE);
  check_program("i64 main(){vec3 a=vec3(true);return 0;}", FALSE);
  check_program("i64 main(){mask[3] m={true,false,true};vec3 a=vec3(m);return 0;}", FALSE);
  check_program("i64 main(){i32 n=1;vec3 a=vec3(&n);return 0;}", FALSE);
  check_program("i64 main(){i32[3] n={1,2,3};vec3 a=vec3(n);return 0;}", FALSE);
  check_program("i64 main(){vec3(1);return 0;}", FALSE);
  check_program("const V=ivec3(1.0e30);i64 main(){return 0;}", FALSE);
  check_program("const V=uvec3(-2.0);i64 main(){return 0;}", FALSE);
  check_program("i64 main(){vec3 a=ivec3(1);return 0;}", FALSE);
}

static void vector_geometry(void) {
  struct Parser parser;
  parser_init(&parser,
    "global i32 calls = 0;\n"
    "vec3 first() @noinline { calls = calls * 10 + 1; return vec3(1, 0, 0); }\n"
    "vec3 second() @noinline { calls = calls * 10 + 2; return vec3(0, 1, 0); }\n"
    "bool verify_geometry() {\n"
    "  vec3 a = vec3(3, 0, 4);\n"
    "  vec3 n = normalize(a);\n"
    "  vec3 c = cross(vec3(1, 2, 3), vec3(4, 5, 6));\n"
    "  dvec3 d = cross(dvec3(1, 0, 0), dvec3(0, 0, 1));\n"
    "  simd f32[8] wide = {0.0,0.0,0.0,0.0,0.0,0.0,0.0,5.0};\n"
    "  vec3 z = normalize(vec3(0));\n"
    "  return length_squared(a) == 25.0 && length(a) == 5.0\n"
    "    && distance(a, vec3(3, 0, 0)) == 4.0 && abs(n.x - (f32)0.6) < 0.000001\n"
    "    && abs(n.z - (f32)0.8) < 0.000001 && n.y == 0.0\n"
    "    && all(c == vec3(-3, 6, -3)) && all(d == dvec3(0, -1, 0))\n"
    "    && length(wide) == 5.0 && length(dvec2(3, 4)) == 5.0\n"
    "    && all(z != z);\n"
    "}\n"
    "const VERIFIED = verify_geometry();\n"
    "const vec3 CROSS = cross(vec3(1, 0, 0), vec3(0, 1, 0));\n"
    "const f32 MAGNITUDE = length(vec3(3, 4, 0));\n"
    "const dvec3 UNIT = normalize(dvec3(0, 0, 2));\n"
    "i64 main() {\n"
    "  if (!VERIFIED || !verify_geometry() || CROSS.z != 1.0 || MAGNITUDE != 5.0 || UNIT.z != 1.0) return 1;\n"
    "  vec3 a = cross(first(), second());\n"
    "  if (calls != 12 || a.z != 1.0) return 2;\n"
    "  calls = 0;\n"
    "  vec3 b = normalize(first());\n"
    "  if (calls != 1 || b.x != 1.0) return 3;\n"
    "  calls = 0;\n"
    "  f32 c = distance(first(), second());\n"
    "  if (calls != 12 || c != sqrt((f32)2.0)) return 4;\n"
    "  print(42);\n"
    "  return 0;\n"
    "}\n");
  struct CompilerArena storage = {0};
  struct Ast* program = parse_program(&parser);
  assert(semantic_analyze(program, &storage));
  unsigned checked = 0;
  for (struct Ast* g = program->function.program->globals; g; g = g->storage_next) {
    if (!strcmp(g->var_decl.name, "VERIFIED")) {
      assert(g->var_decl.value->comptime.bits == 1); checked++;
    } else if (!strcmp(g->var_decl.name, "CROSS")) {
      assert(g->var_decl.constant_data[0] == 0 && g->var_decl.constant_data[1] == 0 &&
             g->var_decl.constant_data[2] == 0x3f800000u); checked++;
    } else if (!strcmp(g->var_decl.name, "MAGNITUDE")) {
      assert(g->var_decl.value->comptime.bits == 0x40a00000u); checked++;
    } else if (!strcmp(g->var_decl.name, "UNIT")) {
      assert(g->var_decl.constant_data[2] == 0x3ff0000000000000ULL); checked++;
    }
  }
  assert(checked == 4);
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
  check_program("i32 length(i32 x){return x+1;} const V=length(2);i64 main(){print(length(1));return 0;}", TRUE);
  check_program("i64 main(){f32 x=length(1.0);return 0;}", FALSE);
  check_program("i64 main(){i32 x=length(ivec3(1));return 0;}", FALSE);
  check_program("i64 main(){mask[3] m={true,false,true};f32 x=length(m);return 0;}", FALSE);
  check_program("i64 main(){vec2 x=cross(vec2(1),vec2(2));return 0;}", FALSE);
  check_program("i64 main(){vec3 x=cross(vec3(1),dvec3(2));return 0;}", FALSE);
  check_program("i64 main(){f32 x=distance(vec3(1),vec4(2));return 0;}", FALSE);
  check_program("i64 main(){vec3 x=normalize();return 0;}", FALSE);
  check_program("i64 main(){length(vec3(1));return 0;}", FALSE);
}

static void vector_surface_math(void) {
  struct Parser parser;
  parser_init(&parser,
    "global i32 calls = 0;\n"
    "vec3 first() @noinline { calls = calls * 10 + 1; return vec3(1, -1, 0); }\n"
    "vec3 second() @noinline { calls = calls * 10 + 2; return vec3(0, 1, 0); }\n"
    "f32 factor() @noinline { calls = calls * 10 + 3; return 0.5; }\n"
    "bool verify_surface() {\n"
    "  vec3 a = vec3(1, -1, 3);\n"
    "  vec3 normal = vec3(0, 1, 0);\n"
    "  vec3 reflected = reflect(a, normal);\n"
    "  vec3 transmitted = refract(vec3(0, -1, 0), normal, 0.5);\n"
    "  vec3 tir = refract(vec3(1, 0, 0), normal, 2.0);\n"
    "  vec3 grazing = refract(vec3(1, 0, 0), normal, 1.0);\n"
    "  vec3 blend = lerp(vec3(0), vec3(8), vec3(0, 0.5, 1));\n"
    "  vec3 nan = normalize(vec3(0));\n"
    "  vec3 invalid = refract(nan, normal, 1.0);\n"
    "  simd f32[8] wide = {0,0,0,0,0,0,0,1};\n"
    "  simd f32[8] wr = reflect(wide, wide);\n"
    "  f32 t = 0.5;\n"
    "  return all(reflected == vec3(1, 1, 3)) && all(transmitted == vec3(0, -1, 0))\n"
    "    && all(tir == vec3(0)) && all(grazing == vec3(1, 0, 0))\n"
    "    && all(blend == vec3(0, 4, 8)) && all(invalid != invalid)\n"
    "    && all(lerp(vec3(2), vec3(4), 2.0) == vec3(6))\n"
    "    && all(lerp(dvec3(0), dvec3(8), t) == dvec3(4))\n"
    "    && all(refract(dvec2(0, -1), dvec2(0, 1), 0.5) == dvec2(0, -1))\n"
    "    && wr[7] == -1.0 && wr[0] == 0.0;\n"
    "}\n"
    "const VERIFIED = verify_surface();\n"
    "const vec3 REFLECTED = reflect(vec3(1, -2, 3), vec3(0, 1, 0));\n"
    "const vec3 TIR = refract(vec3(1, 0, 0), vec3(0, 1, 0), 2.0);\n"
    "const dvec3 BLEND = lerp(dvec3(0), dvec3(8), 0.5);\n"
    "i64 main() {\n"
    "  if (!VERIFIED || !verify_surface()) return 1;\n"
    "  if (REFLECTED.y != 2.0 || TIR.x != 0.0 || BLEND.z != 4.0) return 2;\n"
    "  vec3 r = reflect(first(), second());\n"
    "  if (calls != 12 || r.y != 1.0) return 3;\n"
    "  calls = 0;\n"
    "  vec3 v = lerp(first(), second(), factor());\n"
    "  if (calls != 123 || v.x != 0.5 || v.y != 0.0) return 4;\n"
    "  calls = 0;\n"
    "  vec3 q = refract(first(), second(), factor());\n"
    "  if (calls != 123 || q.x != 0.5 || q.y != -1.0) return 5;\n"
    "  print(42);\n"
    "  return 0;\n"
    "}\n");
  struct CompilerArena storage = {0};
  struct Ast* program = parse_program(&parser);
  assert(semantic_analyze(program, &storage));
  unsigned checked = 0;
  for (struct Ast* g = program->function.program->globals; g; g = g->storage_next) {
    if (!strcmp(g->var_decl.name, "VERIFIED")) {
      assert(g->var_decl.value->comptime.bits == 1); checked++;
    } else if (!strcmp(g->var_decl.name, "REFLECTED")) {
      assert(g->var_decl.constant_data[0] == 0x3f800000u && g->var_decl.constant_data[1] == 0x40000000u &&
             g->var_decl.constant_data[2] == 0x40400000u); checked++;
    } else if (!strcmp(g->var_decl.name, "TIR")) {
      assert(g->var_decl.constant_data[0] == 0 && g->var_decl.constant_data[1] == 0 &&
             g->var_decl.constant_data[2] == 0); checked++;
    } else if (!strcmp(g->var_decl.name, "BLEND")) {
      for (int i = 0; i < 3; i++) assert(g->var_decl.constant_data[i] == 0x4010000000000000ULL);
      checked++;
    }
  }
  assert(checked == 4);
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
  check_program("i32 lerp(i32 x){return x+1;} const V=lerp(2);i64 main(){print(lerp(1));return 0;}", TRUE);
  check_program("i64 main(){vec3 x=reflect(vec3(1),vec2(2));return 0;}", FALSE);
  check_program("i64 main(){ivec3 x=reflect(ivec3(1),ivec3(2));return 0;}", FALSE);
  check_program("i64 main(){vec3 x=refract(vec3(1),vec3(2),vec3(1));return 0;}", FALSE);
  check_program("i64 main(){vec3 x=refract(vec3(1),vec3(2));return 0;}", FALSE);
  check_program("i64 main(){vec3 x=lerp(vec3(1),vec3(2),vec2(1));return 0;}", FALSE);
  check_program("i64 main(){vec3 x=lerp(vec3(1),vec3(2),true);return 0;}", FALSE);
  check_program("i64 main(){f64 t=0.5;vec3 x=lerp(vec3(1),vec3(2),t);return 0;}", FALSE);
  check_program("i64 main(){reflect(vec3(1),vec3(2));return 0;}", FALSE);
}

static void vector_limits(void) {
  struct Parser parser;
  parser_init(&parser,
    "global i32 calls = 0;\n"
    "vec3 first() @noinline { calls = calls * 10 + 1; return vec3(-1, 0.5, 2); }\n"
    "f32 lower() @noinline { calls = calls * 10 + 2; return 0.0; }\n"
    "f32 upper() @noinline { calls = calls * 10 + 3; return 1.0; }\n"
    "bool verify_limits() {\n"
    "  vec3 a = vec3(-2, 2, 4);\n"
    "  vec3 b = vec3(1, 3, -1);\n"
    "  vec3 nan = normalize(vec3(0));\n"
    "  f32 nz = -0.0;\n"
    "  f32 pz = 0.0;\n"
    "  f32 lo = min(nz, pz);\n"
    "  f32 hi = max(pz, nz);\n"
    "  vec3 zeros = min(vec3(pz, nz, pz), vec3(nz, pz, pz));\n"
    "  f32 t = 0.5;\n"
    "  u32 large = 4294967295;\n"
    "  uvec3 u = uvec3(large, 2, 4);\n"
    "  simd f64[8] wide = {-2.0,0.0,0.5,1.0,2.0,3.0,4.0,5.0};\n"
    "  simd f64[8] limited = saturate(wide);\n"
    "  return all(min(a,b) == vec3(-2,2,-1)) && all(max(a,b) == vec3(1,3,4))\n"
    "    && all(min(0.0,a) == vec3(-2,0,0)) && all(max(a,0.0) == vec3(0,2,4))\n"
    "    && all(clamp(a,vec3(-1,0,1),vec3(0,1,3)) == vec3(-1,1,3))\n"
    "    && all(clamp(a,0.0,1.0) == vec3(0,1,1))\n"
    "    && all(clamp(t,vec3(0),vec3(1)) == vec3(0.5))\n"
    "    && all(saturate(a) == vec3(0,1,1)) && all(clamp(a,2.0,1.0) == vec3(1))\n"
    "    && all(min(ivec3(-5,2,4),-1) == ivec3(-5,-1,-1))\n"
    "    && all(max(u, uvec3(1,3,2)) == uvec3(large,3,4))\n"
    "    && all(saturate(ivec3(-2,0,5)) == ivec3(0,0,1))\n"
    "    && limited[0] == 0.0 && limited[2] == 0.5 && limited[7] == 1.0\n"
    "    && min(3,4) == 3 && max(3,4) == 4 && clamp(5,0,3) == 3\n"
    "    && min(t,1.0) == t && saturate(t) == t && min(1,2.5) == 1.0\n"
    "    && (1.0 / lo) < 0.0 && (1.0 / hi) > 0.0\n"
    "    && (1.0 / zeros.x) < 0.0 && (1.0 / zeros.y) < 0.0 && (1.0 / zeros.z) > 0.0\n"
    "    && all(min(nan,a) != min(nan,a)) && all(max(a,nan) != max(a,nan))\n"
    "    && all(saturate(nan) != saturate(nan)) && all(clamp(a,nan,b) != clamp(a,nan,b));\n"
    "}\n"
    "const VERIFIED = verify_limits();\n"
    "const vec3 LIMITED = clamp(vec3(-2,0.5,3),0.0,1.0);\n"
    "const i32 INTEGER = min(-12,8);\n"
    "const f32 NEGZERO = min((f32)0.0,(f32)-0.0);\n"
    "const f32 POSZERO = max((f32)-0.0,(f32)0.0);\n"
    "i64 main() {\n"
    "  if (!VERIFIED || !verify_limits() || LIMITED.y != 0.5 || INTEGER != -12) return 1;\n"
    "  vec3 v = clamp(first(),lower(),upper());\n"
    "  if (calls != 123 || !all(v == vec3(0,0.5,1))) return 2;\n"
    "  calls = 0;\n"
    "  v = min(lower(),first());\n"
    "  if (calls != 21 || !all(v == vec3(-1,0,0))) return 3;\n"
    "  calls = 0;\n"
    "  f32 value = max(lower(),upper());\n"
    "  if (calls != 23 || value != 1.0) return 4;\n"
    "  print(42);\n"
    "  return 0;\n"
    "}\n");
  struct CompilerArena storage = {0};
  struct Ast* program = parse_program(&parser);
  assert(semantic_analyze(program, &storage));
  unsigned checked = 0;
  for (struct Ast* g = program->function.program->globals; g; g = g->storage_next) {
    if (!strcmp(g->var_decl.name, "VERIFIED")) {
      assert(g->var_decl.value->comptime.bits == 1); checked++;
    } else if (!strcmp(g->var_decl.name, "LIMITED")) {
      assert(g->var_decl.constant_data[0] == 0 && g->var_decl.constant_data[1] == 0x3f000000u &&
             g->var_decl.constant_data[2] == 0x3f800000u); checked++;
    } else if (!strcmp(g->var_decl.name, "INTEGER")) {
      assert((u32)g->var_decl.value->comptime.bits == 0xfffffff4u); checked++;
    } else if (!strcmp(g->var_decl.name, "NEGZERO")) {
      assert(g->var_decl.value->comptime.bits == 0x80000000u); checked++;
    } else if (!strcmp(g->var_decl.name, "POSZERO")) {
      assert(g->var_decl.value->comptime.bits == 0); checked++;
    }
  }
  assert(checked == 5);
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
  check_program("i32 min(i32 a,i32 b){return a+b;} const V=min(2,3);i64 main(){print(min(1,2));return 0;}", TRUE);
  check_program("i64 main(){vec3 v=min(vec3(1),vec2(2));return 0;}", FALSE);
  check_program("i64 main(){vec3 v=clamp(vec3(1),0.0,dvec3(2));return 0;}", FALSE);
  check_program("i64 main(){f64 a=1.0;vec3 v=min(vec3(1),a);return 0;}", FALSE);
  check_program("i64 main(){f32 a=1.0;f64 b=2.0;f64 v=min(a,b);return 0;}", FALSE);
  check_program("i64 main(){bool v=saturate(true);return 0;}", FALSE);
  check_program("i64 main(){mask[3] v=saturate(vec3(1)>0);return 0;}", FALSE);
  check_program("i64 main(){vec3 v=clamp(vec3(1),0.0);return 0;}", FALSE);
  check_program("i64 main(){uvec3 v=min(uvec3(1),-1);return 0;}", FALSE);
  check_program("i64 main(){max(1,2);return 0;}", FALSE);
}

static void vector_real_math(void) {
  struct Parser parser;
  parser_init(&parser,
    "global i32 calls = 0;\n"
    "vec3 base() @noinline { calls = calls * 10 + 1; return vec3(2,3,4); }\n"
    "f32 exponent() @noinline { calls = calls * 10 + 2; return 2.0; }\n"
    "bool verify_real_math() {\n"
    "  f32 zero = 0.0;\n"
    "  f32 negzero = -0.0;\n"
    "  f32 one = 1.0;\n"
    "  f64 pi = 3.141592653589793;\n"
    "  vec3 v = vec3(0,0.5,1);\n"
    "  vec3 s = sin(v);\n"
    "  vec3 c = cos(v);\n"
    "  vec3 q = pow(vec3(2,3,4), 2.0);\n"
    "  simd f32[8] wide = exp2((simd f32[8])2.0);\n"
    "  dvec3 angles = degrees(atan2(dvec3(1,1,-1),dvec3(1,-1,-1)));\n"
    "  f32 bad = log((f32)-1.0);\n"
    "  return sin(zero) == 0.0 && cos(zero) == 1.0 && tan(zero) == 0.0\n"
    "    && asin(zero) == 0.0 && acos(one) == 0.0 && atan(zero) == 0.0\n"
    "    && abs(sin(pi / 2.0) - 1.0) < 0.000000000001\n"
    "    && abs(degrees(pi) - 180.0) < 0.000000000001\n"
    "    && abs(radians(180.0) - pi) < 0.000000000001\n"
    "    && abs(s.y - (f32)0.47942554) < 0.000001 && abs(c.z - (f32)0.5403023) < 0.000001\n"
    "    && all(q == vec3(4,9,16)) && all(pow((f32)2.0,vec3(1,2,3)) == vec3(2,4,8))\n"
    "    && all(abs(log2(q) - vec3(2,3.169925,4)) < 0.00001)\n"
    "    && exp(zero) == 1.0 && log(one) == 0.0 && exp2(one) == 2.0 && log2(one) == 0.0\n"
    "    && wide[7] == 4.0 && all(abs(angles - dvec3(45,135,-135)) < 0.000000000001)\n"
    "    && bad != bad && (1.0 / sin(negzero)) < 0.0 && (1.0 / radians(negzero)) < 0.0\n"
    "    && atan2(zero, (f32)-1.0) > 3.0 && atan2(negzero, (f32)-1.0) < -3.0;\n"
    "}\n"
    "const VERIFIED = verify_real_math();\n"
    "const vec3 POWERS = pow(vec3(2,3,4),2.0);\n"
    "const f32 NEGZERO = sin((f32)-0.0);\n"
    "i64 main() {\n"
    "  if (!VERIFIED || !verify_real_math() || POWERS.z != 16.0) return 1;\n"
    "  vec3 p = pow(base(), exponent());\n"
    "  if (calls != 12 || !all(p == vec3(4,9,16))) return 2;\n"
    "  calls = 0;\n"
    "  p = pow(exponent(), base());\n"
    "  if (calls != 21 || !all(p == vec3(4,8,16))) return 3;\n"
    "  print(42);\n"
    "  return 0;\n"
    "}\n");
  struct CompilerArena storage = {0};
  struct Ast* program = parse_program(&parser);
  assert(semantic_analyze(program, &storage));
  unsigned checked = 0;
  for (struct Ast* g = program->function.program->globals; g; g = g->storage_next) {
    if (!strcmp(g->var_decl.name, "VERIFIED")) {
      assert(g->var_decl.value->comptime.bits == 1); checked++;
    } else if (!strcmp(g->var_decl.name, "POWERS")) {
      assert(g->var_decl.constant_data[0] == 0x40800000u &&
             g->var_decl.constant_data[1] == 0x41100000u &&
             g->var_decl.constant_data[2] == 0x41800000u); checked++;
    } else if (!strcmp(g->var_decl.name, "NEGZERO")) {
      assert(g->var_decl.value->comptime.bits == 0x80000000u); checked++;
    }
  }
  assert(checked == 3);
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
  check_program("internal f32 sin(f32 x){return x;} const V=sin((f32)2.0);i64 main(){print(sin((f32)1.0));return 0;}", TRUE);
  check_program("f32 sin(f32 x){return x;} i64 main(){return 0;}", FALSE);
  check_program("f32 powf(f32 x,f32 y){return x+y;} i64 main(){return 0;}", FALSE);
  check_program("extern f64 cos(f64 x); i64 main(){print(cos(0.0));return 0;}", TRUE);
  check_program("i64 main(){vec3 v=pow(vec3(1),vec2(2));return 0;}", FALSE);
  check_program("i64 main(){vec3 v=atan2(vec3(1),dvec3(2));return 0;}", FALSE);
  check_program("i64 main(){f64 a=1.0;vec3 v=pow(vec3(1),a);return 0;}", FALSE);
  check_program("i64 main(){f32 a=1.0;f64 b=2.0;f64 v=pow(a,b);return 0;}", FALSE);
  check_program("i64 main(){i32 v=sin(1);return 0;}", FALSE);
  check_program("i64 main(){mask[3] v=sin(vec3(1)>0);return 0;}", FALSE);
  check_program("i64 main(){vec3 v=pow(vec3(1));return 0;}", FALSE);
  check_program("i64 main(){sin(1.0);return 0;}", FALSE);
  check_program("i64 main(){f64 v=atan2(1.0,2.0,3.0);return 0;}", FALSE);
}

static b8 matrix_condition(void* context, struct Ast* prefix,
                           struct Ast* condition, b8* selected) {
  (*(int*)context)++;
  return semantic_select_file_condition(prefix, condition, NULL, NULL, selected);
}

static void matrix_types(void) {
  struct Parser p;
  struct CompilerArena storage = {0};
  parser_init(&p,
    "// Matrices contain columns, not rows. Each column is a native SIMD value.\n"
    "mat3 copy_matrix(mat3 m) { return m; }\n"
    "struct Transform alias Transform { mat3 basis; vec3 translation; }\n"
    "\n"
    "bool verify_matrices() {\n"
    "  mat2 a = {{1.0,2.0},{3.0,4.0}};\n"
    "  mat3 b = {vec3(1,2,3),vec3(4,5,6),vec3(7,8,9)};\n"
    "  mat4 c = {vec4(1,0,0,0),vec4(0,1,0,0),vec4(0,0,1,0),vec4(0,0,0,1)};\n"
    "  dmat2 da = {dvec2(1,2),dvec2(3,4)};\n"
    "  dmat3 db = {dvec3(1,2,3),dvec3(4,5,6),dvec3(7,8,9)};\n"
    "  dmat4 dc = {dvec4(1),dvec4(2),dvec4(3),dvec4(4)};\n"
    "  mat3 m = copy_matrix(b);\n"
    "  m.c1 += vec3(1,2,3);\n"
    "  m.c2.x = 10.0;\n"
    "  Transform t = {m,vec3(0)};\n"
    "  mat3[2] values = {b,m};\n"
    "  return a.c1.y == 4.0 && c.c3.w == 1.0 && da.c1.x == 3.0\n"
    "    && db.c2.z == 9.0 && dc.c3.w == 4.0\n"
    "    && all(t.basis.c1 == vec3(5,7,9)) && t.basis.c2.x == 10.0\n"
    "    && values[0].c1.y == 5.0 && values[1].c1.y == 7.0;\n"
    "}\n"
    "const VERIFIED = verify_matrices();\n"
    "mat3 get_basis() { mat3 m = {vec3(1,0,0),vec3(0,1,0),vec3(0,0,1)}; return m; }\n"
    "\n"
    "i64 main() {\n"
    "  if (!VERIFIED || !verify_matrices()) return 1;\n"
    "  mat3 m = get_basis();\n"
    "  mat3* ptr = &m;\n"
    "  ptr->c1.z = 6.0;\n"
    "  if (m.c1.z != 6.0) return 2;\n"
    "  if (size(mat2) != 2 * size(vec2) || size(mat3) != 3 * size(vec3)\n"
    "      || size(mat4) != 4 * size(vec4) || size(dmat3) != 3 * size(dvec3)\n"
    "      || alignment(mat3) != alignment(vec3) || alignment(dmat4) != alignment(dvec4)\n"
    "      || offset(mat3, c1) != size(vec3)) return 3;\n"
    "  print(42);\n"
    "  return 0;\n"
    "}\n");
  struct Ast* program = parse_program(&p);
  unsigned seen = 0;
  for (struct StructDef* def = program->function.program->struct_defs; def; def = def->next) {
    if (def->name[0] != '$') continue;
    b8 wide = def->alias[0] == 'd';
    unsigned width = (unsigned)def->alias[strlen(def->alias)-1] - '0';
    assert(width >= 2 && width <= 4 && def->field_count == (int)width);
    seen |= 1u << (width - 2 + (wide ? 3 : 0));
    for (unsigned c = 0; c < width; c++) {
      assert(def->fields[c].type == type_vector(wide ? TYPE_R64 : TYPE_R32,width));
      assert(def->fields[c].name[0] == 'c' && def->fields[c].name[1] == '0' + (int)c);
    }
  }
  assert(seen == 63 && semantic_analyze(program, &storage));
  assert(program->function.program->globals->var_decl.value->comptime.bits == 1);
  compiler_arena_dispose(&storage);
  parser_dispose(&p);
  check_program("const mat2 M={{1.0,2.0},{3.0,4.0}}; i64 main(){mat2 n=M; print(n.c1.y); return 0;}", TRUE);
  check_program("i64 main(){mat2 m={{1.0,2.0}};return 0;}", FALSE);
  check_program("i64 main(){mat3 m={vec2(1),vec3(2),vec3(3)};return 0;}", FALSE);
  check_program("i64 main(){mat2 m={vec2(1),vec2(2)}; dmat2 n=m;return 0;}", FALSE);
  check_program("i64 main(){mat2 m={vec2(1),vec2(2)};print(m.c2.x);return 0;}", FALSE);
  check_program("struct mat3 alias mat3 { i32 value; } i64 main(){mat3 m={1};print(m.value);return 0;}", TRUE);
  check_program("struct mat3 { i32 value; } i64 main(){struct mat3 m={1};mat3 n={vec3(1),vec3(2),vec3(3)};return 0;}", TRUE);
  check_program("enum mat2 : u8 { A } i64 main(){mat2 m=mat2.A;return 0;}", TRUE);
  check_program("i64 main(){i32 mat4=1;print(mat4);return 0;}", TRUE);
  int conditions = 0;
  parser_init(&p,"bool ok(){mat2 m={vec2(1),vec2(2)};return m.c1.y==2.0;} "
    "@comptime if(ok()){const N=1;} i64 main(){return N-1;}");
  p.condition=matrix_condition; p.condition_context=&conditions;
  program=parse_program(&p);
  assert(conditions == 1 && semantic_analyze(program,&storage));
  compiler_arena_dispose(&storage);parser_dispose(&p);
  parser_init(&p,"i64 main(){return 0;}");
  program=parse_program(&p);
  assert(!program->function.program->struct_defs);
  parser_dispose(&p);
}

static void matrix_constructors(void) {
  struct Parser p;
  struct CompilerArena storage = {0};
  parser_init(&p,
    "// Constructor inputs are in column order.\n"
    "global i32 calls = 0;\n"
    "f32 next_component() { calls += 1; return (f32)calls; }\n"
    "mat2 next_matrix() { calls += 1; return mat2(1,2,3,4); }\n"
    "\n"
    "bool verify_matrix_constructors() {\n"
    "  mat2 a = mat2(1,2,3,4);\n"
    "  mat3 b = mat3(a);\n"
    "  mat4 c = mat4(b);\n"
    "  dmat4 d = dmat4(c);\n"
    "  dmat3 e = dmat3(d);\n"
    "  dmat2 f = dmat2(e);\n"
    "  mat3 diag = mat3(2.0);\n"
    "  mat3 mixed = mat3(vec2(1,2),3,ivec3(4,5,6),dvec3(7,8,9));\n"
    "  mat4 zero = mat4(0);\n"
    "  mat4 flat = mat4(1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16);\n"
    "  return all(a.c0 == vec2(1,2)) && all(a.c1 == vec2(3,4))\n"
    "    && all(b.c0 == vec3(1,2,0)) && all(b.c1 == vec3(3,4,0))\n"
    "    && all(b.c2 == vec3(0,0,1)) && all(c.c3 == vec4(0,0,0,1))\n"
    "    && all(d.c1 == dvec4(3,4,0,0)) && all(e.c2 == dvec3(0,0,1))\n"
    "    && all(f.c1 == dvec2(3,4)) && all(diag.c1 == vec3(0,2,0))\n"
    "    && all(mixed.c2 == vec3(7,8,9)) && all(mixed.c1 == vec3(4,5,6))\n"
    "    && all(zero.c3 == vec4(0)) && all(flat.c3 == vec4(13,14,15,16));\n"
    "}\n"
    "const VERIFIED = verify_matrix_constructors();\n"
    "const mat2 BASE = mat2(1,2,3,4);\n"
    "const EXPANDED = mat4(BASE);\n"
    "const dmat3 NESTED = dmat3(mat2(2));\n"
    "mat3 make_basis() { return mat3(vec3(1,2,3),vec3(4,5,6),vec3(7,8,9)); }\n"
    "mat2 identity_copy(mat2 m) { return m; }\n"
    "\n"
    "struct Holder alias Holder { mat2 m; }\n"
    "i64 main() {\n"
    "  if (!VERIFIED || !verify_matrix_constructors()) return 1;\n"
    "  if (!all(EXPANDED.c1 == vec4(3,4,0,0)) || NESTED.c2.z != 1.0) return 2;\n"
    "  mat2 s = mat2(next_component());\n"
    "  if (calls != 1 || !all(s.c0 == vec2(1,0)) || s.c1.y != 1.0) return 3;\n"
    "  mat2 a = mat2(next_component(),next_component(),next_component(),next_component());\n"
    "  if (calls != 5 || !all(a.c0 == vec2(2,3)) || !all(a.c1 == vec2(4,5))) return 4;\n"
    "  mat3 b = mat3(next_matrix());\n"
    "  if (calls != 6 || !all(b.c1 == vec3(3,4,0))) return 5;\n"
    "  Holder h = {identity_copy(mat2(make_basis()))};\n"
    "  dmat4 expanded = dmat4(h.m);\n"
    "  if (!all(expanded.c1 == dvec4(4,5,0,0)) || expanded.c3.w != 1.0) return 6;\n"
    "  mat2[2] arr = {mat2(1),mat2(2)};\n"
    "  mat3 from_array = mat3(arr[1]);\n"
    "  if (from_array.c1.y != 2.0 || from_array.c2.z != 1.0) return 7;\n"
    "  print(42);\n"
    "  return 0;\n"
    "}\n");
  struct Ast* program = parse_program(&p);
  assert(semantic_analyze(program, &storage));
  struct Ast* first_global = program->function.program->globals;
  assert(first_global && first_global->storage_next);
  assert(first_global->storage_next->var_decl.value->comptime.bits == 1);
  compiler_arena_dispose(&storage); parser_dispose(&p);
  check_program("i64 main(){mat2 a=mat2();return 0;}", FALSE);
  check_program("i64 main(){mat2 a=mat2(1,2,3);return 0;}", FALSE);
  check_program("i64 main(){mat2 a=mat2(vec3(1),vec2(2));return 0;}", FALSE);
  check_program("i64 main(){mat3 a=mat3(vec3(1));return 0;}", FALSE);
  check_program("i64 main(){mat2 a=mat2(true);return 0;}", FALSE);
  check_program("i64 main(){mat2 a=mat2(vec4(1)>0.0);return 0;}", FALSE);
  check_program("i64 main(){mat2 a=mat2(1);mat3 b=mat3(a,vec3(1));return 0;}", FALSE);
  check_program("struct Fake alias Fake {vec2 c0,c1;} i64 main(){Fake f={vec2(1),vec2(2)};mat2 m=mat2(f);return 0;}", FALSE);
  check_program("i64 main(){mat2 m=mat2(1);mat2* ptr=&m;mat3 a=mat3(ptr);return 0;}", FALSE);
  check_program("i64 main(){mat2 a=mat3(1);return 0;}", FALSE);
  check_program("i64 main(){mat2(1);return 0;}", FALSE);
  check_program("struct mat2 alias mat2 {i32 x;} i64 main(){mat2 a={1};return 0;}", TRUE);
  check_program("struct mat2 alias mat2 {i32 x;} i64 main(){mat2 a=mat2(1);return 0;}", FALSE);
  check_program("global mat2 g={{1.0,0.0},{0.0,1.0}};const mat3 C=mat3(g);i64 main(){return 0;}", FALSE);
  check_program("i64 main(){mat2 a=@comptime mat2(1);return 0;}", TRUE);
  int conditions = 0;
  parser_init(&p,"const mat2 A=mat2(1); @comptime if(A.c0.x==1.0){const N=1;} i64 main(){return N-1;}");
  p.condition=matrix_condition; p.condition_context=&conditions;
  program=parse_program(&p);
  assert(conditions == 1 && semantic_analyze(program,&storage));
  compiler_arena_dispose(&storage); parser_dispose(&p);
  check_program("i64 main(){mat2 a=mat2(vec4(1,2,3,4));return 0;}", TRUE);
  check_program("const M=mat4(1);i64 main(){return 0;}", TRUE);
  check_program("global mat2 G=@comptime mat2(1);i64 main(){return 0;}", TRUE);
  check_program("mat2 make(){return mat2(3);} bool verify(){mat3 b=mat3(make());return b.c0.x==3.0 && b.c2.z==1.0;} const OK=verify();i64 main(){return 0;}", TRUE);
}

static void matrix_indexing(void) {
  struct Parser p;
  struct CompilerArena storage = {0};
  parser_init(&p,
    "struct Holder alias Holder { mat3 m; }\n"
    "global i32 calls = 0;\n"
    "i32 next_column() { calls += 1; return 1; }\n"
    "i32 next_row() { calls += 10; return 2; }\n"
    "f32 next_value() { calls += 100; return 4.0; }\n"
    "bool verify_matrix_indexing() {\n"
    "  mat3 a = mat3(1,2,3,4,5,6,7,8,9);\n"
    "  i32 c = 1;\n"
    "  i32 r = 2;\n"
    "  vec3 v = a[c];\n"
    "  if (!all(v == vec3(4,5,6)) || a[c][r] != 6.0) return false;\n"
    "  a[c] = a[0];\n"
    "  a[c] *= 2.0;\n"
    "  a[c][r] += 4.0;\n"
    "  a[c].xy = a[c].yx;\n"
    "  if (!all(a.c1 == vec3(4,2,10))) return false;\n"
    "  mat2 b = mat2(1);\n"
    "  mat4 d = mat4(2);\n"
    "  dmat2 e = dmat2(3);\n"
    "  dmat3 f = dmat3(4);\n"
    "  dmat4 g = dmat4(5);\n"
    "  simd u8[3] bytes = {255,1,2}; bytes[0]+=1; bytes[1]<<=2;\n"
    "  return bytes[0]==0 && bytes[1]==4 && b[1][1] == 1.0 && d[3][3] == 2.0 && e[0][0] == 3.0\n"
    "    && f[1][1] == 4.0 && g[3][3] == 5.0;\n"
    "}\n"
    "const VERIFIED = verify_matrix_indexing();\n"
    "const mat3 CONSTANT = mat3(1,2,3,4,5,6,7,8,9);\n"
    "const ELEMENT = CONSTANT[2][1];\n"
    "const vec3 COLUMN = CONSTANT[1];\n"
    "i64 main() {\n"
    "  if (!VERIFIED || !verify_matrix_indexing() || ELEMENT != 8.0 || COLUMN.z != 6.0) return 1;\n"
    "  Holder[2] arr = {{mat3(1)},{mat3(2)}};\n"
    "  arr[1].m[next_column()][next_row()] += next_value();\n"
    "  if (calls != 111 || arr[1].m.c1.z != 4.0 || arr[1].m.c2.z != 2.0) return 2;\n"
    "  mat3* ptr = &arr[1].m;\n"
    "  ptr[0][2] = vec3(1,2,3);\n"
    "  vec3* col = &ptr[0][2];\n"
    "  col[0].x = 8.0;\n"
    "  if (!all(arr[1].m[2] == vec3(8,2,3))) return 3;\n"
    "  print(42);\n"
    "  return 0;\n"
    "}\n");
  struct Ast* program = parse_program(&p);
  assert(semantic_analyze(program, &storage));
  struct Ast* first_global = program->function.program->globals;
  assert(first_global && first_global->storage_next);
  assert(first_global->storage_next->var_decl.value->comptime.bits == 1);
  compiler_arena_dispose(&storage); parser_dispose(&p);
  check_program("i64 main(){mat2 a=mat2(1);vec2 b=a[2];return 0;}", FALSE);
  check_program("i64 main(){mat3 a=mat3(1);vec3 b=a[-1];return 0;}", FALSE);
  check_program("i64 main(){mat3 a=mat3(1);f32 b=a[0][3];return 0;}", FALSE);
  check_program("i64 main(){mat3 a=mat3(1);vec3 b=a[1.0];return 0;}", FALSE);
  check_program("i64 main(){mat3 a=mat3(1);a[1]=vec4(1);return 0;}", FALSE);
  check_program("i64 main(){mat3 a=mat3(1);a[1][0]&=1;return 0;}", FALSE);
  check_program("const mat3 A=mat3(1);i64 main(){A[1]=vec3(2);return 0;}", FALSE);
  check_program("const mat3 A=mat3(1);i64 main(){A[1][0]=2.0;return 0;}", FALSE);
  check_program("const mat3 A=mat3(1);i64 main(){vec3* p=&A[1];return 0;}", FALSE);
  check_program("struct mat2 alias mat2 {vec2 c0,c1;} i64 main(){mat2 a={vec2(1),vec2(2)};vec2 b=a[0];return 0;}", FALSE);
  check_program("i64 main(){mat2 a=mat2(1);*a=vec2(2);return 0;}", FALSE);
  check_program("i64 main(){mat2 a=mat2(1);vec2 b=*a;return 0;}", FALSE);
  check_program("f32 f(i32 i){mat2 a=mat2(1);return a[i][0];} const X=f(2); i64 main(){return 0;}", FALSE);
  check_program("f32 f(i32 i){mat2 a=mat2(1);return a[0][i];} const X=f(-1); i64 main(){return 0;}", FALSE);
  check_program("i64 main(){vec3 v=vec3(1);v[1]+=2.0;return 0;}", TRUE);
  check_program("i64 main(){mask[3] v={true,false,true};v[1]|=true;return 0;}", FALSE);
  check_program("bool f(){simd u8[3] v={255,1,2};v[0]+=1;v[1]<<=2;return v[0]==0 && v[1]==4;} const OK=f(); i64 main(){return 0;}", TRUE);
  check_program("i64 main(){i32[3] v={1,2,3};v[1]+=2;return 0;}", TRUE);
}

static void matrix_arithmetic(void) {
  struct Parser p;
  struct CompilerArena storage = {0};
  parser_init(&p,
    "struct Holder alias Holder { mat3 m; }\n"
    "global i32 calls = 0;\n"
    "i32 next_index() { calls = calls * 10 + 1; return 1; }\n"
    "f32 next_scale() { calls = calls * 10 + 2; return 2.0; }\n"
    "mat3 make_matrix() { calls = calls * 10 + 3; return mat3(1,2,3,4,5,6,7,8,9); }\n"
    "mat3 add(mat3 a, mat3 b) { return a + b; }\n"
    "bool verify_arithmetic() {\n"
    "  mat3 a = mat3(1,2,3,4,5,6,7,8,9);\n"
    "  mat3 b = mat3(2.0);\n"
    "  mat3 c = (a + b) * 2.0 - b;\n"
    "  if (!all(c.c0 == vec3(4,4,6)) || !all(c.c1 == vec3(8,12,12)) || !all(c.c2 == vec3(14,16,20))) return false;\n"
    "  c = 2.0 * a / 2.0;\n"
    "  c += c;\n"
    "  c -= a;\n"
    "  c *= 2.0;\n"
    "  c /= 2.0;\n"
    "  if (!all(c.c0 == a.c0) || !all(c.c1 == a.c1) || !all(c.c2 == a.c2)) return false;\n"
    "  Holder[2] hs = {{mat3(1)},{mat3(2)}};\n"
    "  hs[1].m += a;\n"
    "  hs[1].m *= 2.0;\n"
    "  if (!all(hs[1].m.c2 == vec3(14,16,22))) return false;\n"
    "  mat3[2] ms = {a,b};\n"
    "  ms[0] += b;\n"
    "  ms[0] -= b;\n"
    "  if (!all(ms[0].c2 == a.c2)) return false;\n"
    "  mat2 m2 = mat2(1) + mat2(2);\n"
    "  mat4 m4 = mat4(2) - mat4(1);\n"
    "  dmat2 d2 = dmat2(2) * 2.0;\n"
    "  dmat3 d3 = 2.0 * dmat3(3);\n"
    "  dmat4 d4 = dmat4(8) / 2.0;\n"
    "  mat4 resized = mat4(a+b);\n"
    "  mat3 result = add(a,b);\n"
    "  return m2[0][0] == 3.0 && m4[3][3] == 1.0 && d2[1][1] == 4.0 && d3[2][2] == 6.0 && d4[3][3] == 4.0 && resized[3][3] == 1.0 && result[2][2] == 11.0;\n"
    "}\n"
    "const VERIFIED = verify_arithmetic();\n"
    "const mat3 C = mat3(1) + mat3(2) * 2.0;\n"
    "i64 main() {\n"
    "  if (!VERIFIED || !verify_arithmetic() || C[2][2] != 5.0) return 1;\n"
    "  mat3[2] arr = {mat3(1),mat3(2)};\n"
    "  arr[next_index()] *= next_scale();\n"
    "  if (calls != 12 || arr[1][2][2] != 4.0) return 2;\n"
    "  mat3 val = make_matrix() * next_scale();\n"
    "  if (calls != 1232 || val[2][2] != 18.0) return 3;\n"
    "  mat3* ptr = &arr[1];\n"
    "  ptr[0] += val;\n"
    "  if (!all(arr[1].c2 == vec3(14,16,22))) return 4;\n"
    "  print(42);\n"
    "  return 0;\n"
    "}\n");
  struct Ast* program = parse_program(&p);
  assert(semantic_analyze(program, &storage));
  struct Ast* first_global = program->function.program->globals;
  assert(first_global && first_global->storage_next && first_global->storage_next->var_decl.value->comptime.bits == 1);
  compiler_arena_dispose(&storage); parser_dispose(&p);
  check_program("i64 main(){mat3 a=mat3(1);mat3 b=mat3(2);mat3 c=a*b;return 0;}", TRUE);
  check_program("i64 main(){mat3 a=mat3(1);mat3 b=a+mat2(1);return 0;}", FALSE);
  check_program("i64 main(){mat3 a=mat3(1);mat3 b=a+dmat3(1);return 0;}", FALSE);
  check_program("i64 main(){mat3 a=mat3(1);mat3 b=2.0/a;return 0;}", FALSE);
  check_program("i64 main(){mat3 a=mat3(1);f64 s=2.0;a*=s;return 0;}", FALSE);
  check_program("i64 main(){mat3 a=mat3(1);a*=vec3(1);return 0;}", FALSE);
  check_program("i64 main(){mat3 a=mat3(1);a+=1;return 0;}", FALSE);
  check_program("i64 main(){mat3 a=mat3(1);a*=mat3(1);return 0;}", TRUE);
  check_program("const mat3 A=mat3(1);i64 main(){A*=2;return 0;}", FALSE);
  check_program("struct mat2 alias mat2 {vec2 c0,c1;} i64 main(){mat2 a={vec2(1),vec2(2)};a+=a;return 0;}", FALSE);
  check_program("i64 main(){mat3 a=mat3(1);mat3 b=a*true;return 0;}", FALSE);
  check_program("i64 main(){mat3 a=mat3(1);mat3 b=a+2;return 0;}", FALSE);
  check_program("i64 main(){mat3 a=mat3(1);mat3 b=@comptime (mat3(2)+mat3(3));return 0;}", TRUE);
}

static void matrix_products(void) {
  struct Parser p;
  struct CompilerArena storage = {0};
  parser_init(&p,
    "global i32 calls = 0;\n"
    "mat3 make_matrix() { calls = calls * 10 + 1; return mat3(1,2,3,4,5,6,7,8,9); }\n"
    "vec3 make_vector() { calls = calls * 10 + 2; return vec3(2,3,4); }\n"
    "struct Holder alias Holder { mat3 m; }\n"
    "vec3 transform(mat3 m, vec3 v) { return m*v; }\n"
    "bool verify_products() {\n"
    "  mat3 m = mat3(1,2,3,4,5,6,7,8,9);\n"
    "  vec3 v = vec3(2,3,4);\n"
    "  if (!all(m*v == vec3(42,51,60))) return false;\n"
    "  if (!all(v*m == vec3(20,47,74))) return false;\n"
    "  if (!all((m + m) * v == vec3(84,102,120))) return false;\n"
    "  if (!all(mat3(2) * (m*v) == vec3(84,102,120))) return false;\n"
    "  if ((m*v).z != 60.0) return false;\n"
    "  Holder h = {m};\n"
    "  mat3[2] a = {mat3(1),h.m};\n"
    "  if (!all(a[1]*v == vec3(42,51,60))) return false;\n"
    "  if (!all(vec2(2,3)*mat2(1,2,3,4) == vec2(8,18))) return false;\n"
    "  if (!all(mat2(1,2,3,4)*vec2(2,3) == vec2(11,16))) return false;\n"
    "  mat4 t = mat4(1,0,0,0, 0,1,0,0, 0,0,1,0, 10,20,30,1);\n"
    "  if (!all(t*vec4(1,2,3,1) == vec4(11,22,33,1))) return false;\n"
    "  if (!all(t*vec4(1,2,3,0) == vec4(1,2,3,0))) return false;\n"
    "  if (!all(dmat2(2)*dvec2(3,4) == dvec2(6,8))) return false;\n"
    "  if (!all(dvec3(1,2,3)*dmat3(2) == dvec3(2,4,6))) return false;\n"
    "  if (!all(dmat4(3)*dvec4(1,2,3,4) == dvec4(3,6,9,12))) return false;\n"
    "  simd f32[3] raw = v;\n"
    "  if (!all(transform(m,raw) == vec3(42,51,60))) return false;\n"
    "  mat4 cancellation = mat4(vec4(100000000000000000000.0),vec4(1),vec4(-100000000000000000000.0),vec4(1));\n"
    "  if (!all(cancellation*vec4(1) == vec4(0))) return false;\n"
    "  return true;\n"
    "}\n"
    "const VERIFIED = verify_products();\n"
    "const mat3 M = mat3(1,2,3,4,5,6,7,8,9);\n"
    "const PRODUCT = M * vec3(2,3,4);\n"
    "const vec3 REVERSE = vec3(2,3,4) * mat3(1,2,3,4,5,6,7,8,9);\n"
    "i64 main() {\n"
    "  if (!VERIFIED || !verify_products() || !all(PRODUCT == vec3(42,51,60)) || !all(REVERSE == vec3(20,47,74))) return 1;\n"
    "  vec3 v = make_matrix()*make_vector();\n"
    "  if (calls != 12 || !all(v == vec3(42,51,60))) return 2;\n"
    "  v = make_vector()*make_matrix();\n"
    "  if (calls != 1221 || !all(v == vec3(20,47,74))) return 3;\n"
    "  print(42);\n"
    "  return 0;\n"
    "}\n"
  );
  struct Ast* program = parse_program(&p);
  assert(semantic_analyze(program, &storage));
  struct Ast* first_global = program->function.program->globals;
  assert(first_global && first_global->storage_next && first_global->storage_next->var_decl.value->comptime.bits == 1);
  struct Ast* product = first_global->storage_next->storage_next->storage_next;
  assert(product && product->var_decl.constant_data);
  assert(product->var_decl.constant_data[0] == 0x42280000 && product->var_decl.constant_data[1] == 0x424c0000 && product->var_decl.constant_data[2] == 0x42700000);
  compiler_arena_dispose(&storage); parser_dispose(&p);
  check_program("i64 main(){vec3 v=mat2(1)*vec3(1);return 0;}", FALSE);
  check_program("i64 main(){vec3 v=vec3(1)*dmat3(1);return 0;}", FALSE);
  check_program("i64 main(){vec3 v=mat3(1)*ivec3(1);return 0;}", FALSE);
  check_program("i64 main(){vec3 v=mat3(1)*(vec3(1)>0);return 0;}", FALSE);
  check_program("i64 main(){vec3 v=mat3(1)/vec3(1);return 0;}", FALSE);
  check_program("struct Fake alias Fake {vec3 c0,c1,c2;} i64 main(){Fake f={vec3(1),vec3(1),vec3(1)};vec3 v=f*vec3(1);return 0;}", FALSE);
  check_program("global mat3 M={{1.0,0.0,0.0},{0.0,1.0,0.0},{0.0,0.0,1.0}}; const vec3 V=M*vec3(1); i64 main(){return 0;}", FALSE);
  check_program("i64 main(){mat3 m=mat3(1);mat3* p=&m;vec3 v=p[0]*vec3(1);return 0;}", TRUE);
  check_program("i64 main(){vec3 v=@comptime (mat3(2)*vec3(1,2,3)); return 0;}", TRUE);
  check_program("i64 main(){mat3 m=mat3(1);vec3 v=vec3(1);v+=m*v;return 0;}", TRUE);
  check_program("i64 main(){f32 x=mat3(1)*vec3(1);return 0;}", FALSE);
  check_program("i64 main(){i32[2] a={1,2};i32* p=&a[0];i32* q=&a[1];isize x=(q-p)*2;return 0;}", TRUE);
}

static void matrix_composition(void) {
  struct Parser p;
  struct CompilerArena storage = {0};
  parser_init(&p,
    "global i32 calls = 0;\n"
    "mat2 make_a() { calls = calls * 10 + 1; return mat2(1,2,3,4); }\n"
    "mat2 make_b() { calls = calls * 10 + 2; return mat2(5,6,7,8); }\n"
    "struct Holder alias Holder { mat2 m; }\n"
    "i32 index_once() { calls = calls * 10 + 3; return 0; }\n"
    "mat2 mutate(mat2* p) { *p = mat2(99); return mat2(5,6,7,8); }\n"
    "bool verify_composition() {\n"
    "  mat2 a = mat2(1,2,3,4);\n"
    "  mat2 b = mat2(5,6,7,8);\n"
    "  mat2 c = a*b;\n"
    "  if (!all(c.c0 == vec2(23,34)) || !all(c.c1 == vec2(31,46))) return false;\n"
    "  c = b*a;\n"
    "  if (!all(c.c0 == vec2(19,22)) || !all(c.c1 == vec2(43,50))) return false;\n"
    "  a *= b;\n"
    "  if (!all(a.c0 == vec2(23,34)) || !all(a.c1 == vec2(31,46))) return false;\n"
    "  a *= a;\n"
    "  if (!all(a.c0 == vec2(1583,2346)) || !all(a.c1 == vec2(2139,3170))) return false;\n"
    "  Holder h = {mat2(1,2,3,4)};\n"
    "  h.m *= b;\n"
    "  if (!all(h.m.c0 == vec2(23,34))) return false;\n"
    "  mat2[2] arr = {mat2(1,2,3,4),b};\n"
    "  arr[0] *= arr[1];\n"
    "  if (!all(arr[0].c1 == vec2(31,46))) return false;\n"
    "  mat3 m = mat3(1,2,3,4,5,6,7,8,9);\n"
    "  mat3 n = mat3(0,1,0,1,0,0,0,0,2);\n"
    "  mat3 product = m*n;\n"
    "  if (!all(product.c0 == vec3(4,5,6)) || !all(product.c1 == vec3(1,2,3)) || !all(product.c2 == vec3(14,16,18))) return false;\n"
    "  if (!all((m*n)*vec3(1,2,3) == vec3(48,57,66))) return false;\n"
    "  mat4 translate = mat4(1,0,0,0,0,1,0,0,0,0,1,0,10,20,30,1);\n"
    "  mat4 scale = mat4(2,0,0,0,0,3,0,0,0,0,4,0,0,0,0,1);\n"
    "  if (!all((translate*scale)*vec4(1,2,3,1) == vec4(12,26,42,1))) return false;\n"
    "  if (!all((scale*translate)*vec4(1,2,3,1) == vec4(22,66,132,1))) return false;\n"
    "  dmat2 d2 = dmat2(2)*dmat2(3);\n"
    "  dmat3 d3 = dmat3(2)*dmat3(3);\n"
    "  dmat4 d4 = dmat4(2)*dmat4(3);\n"
    "  if (!all(d2.c0 == dvec2(6,0)) || !all(d3.c1 == dvec3(0,6,0)) || !all(d4.c3 == dvec4(0,0,0,6))) return false;\n"
    "  mat4 cancellation = mat4(vec4(100000000000000000000.0),vec4(1),vec4(-100000000000000000000.0),vec4(1));\n"
    "  mat4 sums = cancellation*mat4(vec4(1),vec4(1),vec4(1),vec4(1));\n"
    "  if (!all(sums.c0 == vec4(0))) return false;\n"
    "  return true;\n"
    "}\n"
    "const VERIFIED = verify_composition();\n"
    "const mat2 PRODUCT = mat2(1,2,3,4)*mat2(5,6,7,8);\n"
    "i64 main() {\n"
    "  if (!VERIFIED || !verify_composition() || !all(PRODUCT.c1 == vec2(31,46))) return 1;\n"
    "  mat2 c = make_a()*make_b();\n"
    "  if (calls != 12 || !all(c.c0 == vec2(23,34))) return 2;\n"
    "  mat2[1] arr = {mat2(1,2,3,4)};\n"
    "  arr[index_once()] *= make_b();\n"
    "  if (calls != 1232 || !all(arr[0].c1 == vec2(31,46))) return 3;\n"
    "  mat2 a = mat2(1,2,3,4);\n"
    "  a *= mutate(&a);\n"
    "  if (!all(a.c0 == vec2(23,34)) || !all(a.c1 == vec2(31,46))) return 4;\n"
    "  print(42);\n"
    "  return 0;\n"
    "}\n"
  );
  struct Ast* program = parse_program(&p);
  assert(semantic_analyze(program, &storage));
  struct Ast* verified = program->function.program->globals->storage_next;
  assert(verified && verified->var_decl.value->comptime.bits == 1);
  struct Ast* product = verified->storage_next;
  assert(product && product->var_decl.constant_data);
  assert(product->var_decl.constant_data[0] == 0x41b80000 && product->var_decl.constant_data[1] == 0x42080000);
  assert(product->var_decl.constant_data[2] == 0x41f80000 && product->var_decl.constant_data[3] == 0x42380000);
  compiler_arena_dispose(&storage); parser_dispose(&p);
  check_program("i64 main(){mat3 a=mat3(1)*mat2(1);return 0;}", FALSE);
  check_program("i64 main(){mat3 a=mat3(1)*dmat3(1);return 0;}", FALSE);
  check_program("i64 main(){mat3 a=mat3(1)/mat3(1);return 0;}", FALSE);
  check_program("i64 main(){mat3 a=mat3(1);a*=mat2(1);return 0;}", FALSE);
  check_program("i64 main(){mat3 a=mat3(1);a*=dmat3(1);return 0;}", FALSE);
  check_program("i64 main(){mat3 a=mat3(1);a/=mat3(1);return 0;}", FALSE);
  check_program("const mat3 M=mat3(1);i64 main(){M*=mat3(2);return 0;}", FALSE);
  check_program("struct Fake alias Fake {vec2 c0,c1;} i64 main(){Fake f={vec2(1),vec2(2)};mat2 m=mat2(1)*f;return 0;}", FALSE);
  check_program("i64 main(){mat3 a=mat3(1);a*=mat3(2)*mat3(3);a*=2;return 0;}", TRUE);
  check_program("i64 main(){mat3 a=@comptime (mat3(2)*mat3(3));return 0;}", TRUE);
  check_program("i64 main(){mat3 a=mat3(1);mat3* p=&a;p[0]*=mat3(2);return 0;}", TRUE);
}

static void matrix_temporaries(void) {
  struct Parser p;
  struct CompilerArena storage = {0};
  parser_init(&p,
    "global i32 calls = 0;\n"
    "mat3 make_matrix() { calls = calls*10+1; return mat3(1,2,3,4,5,6,7,8,9); }\n"
    "i32 next_column() { calls = calls*10+2; return 1; }\n"
    "i32 next_row() { calls = calls*10+3; return 2; }\n"
    "mat3 pure_matrix() { return mat3(1,2,3,4,5,6,7,8,9); }\n"
    "bool verify_temporaries(i32 c, i32 r) {\n"
    "  if (!all((mat3(2)*pure_matrix())[c] == vec3(8,10,12))) return false;\n"
    "  if (pure_matrix()[c][r] != 6.0) return false;\n"
    "  if (pure_matrix()[c].z != 6.0) return false;\n"
    "  if (!all(pure_matrix()[c].zyx.yx == vec2(5,6))) return false;\n"
    "  if (!all(mat2(1,2,3,4)[1] == vec2(3,4))) return false;\n"
    "  if (mat4(1)[3][3] != 1.0) return false;\n"
    "  if (dmat2(2)[0].x != 2.0 || dmat3(3)[1][1] != 3.0 || dmat4(4)[2][2] != 4.0) return false;\n"
    "  if (!all((pure_matrix()+mat3(1))[1] == vec3(4,6,6))) return false;\n"
    "  return true;\n"
    "}\n"
    "const VERIFIED = verify_temporaries(1,2);\n"
    "const vec3 COLUMN = pure_matrix()[1];\n"
    "const f32 ELEMENT = mat3(1,2,3,4,5,6,7,8,9)[2][1];\n"
    "i64 main() {\n"
    "  if (!VERIFIED || !verify_temporaries(1,2) || ELEMENT != 8.0 || !all(COLUMN == vec3(4,5,6))) return 1;\n"
    "  f32 v = make_matrix()[next_column()][next_row()];\n"
    "  if (calls != 123 || v != 6.0) return 2;\n"
    "  calls = 0;\n"
    "  vec2 pair = make_matrix()[next_column()].xz;\n"
    "  if (calls != 12 || !all(pair == vec2(4,6))) return 3;\n"
    "  mat3 m = mat3(1);\n"
    "  m[1][2] = 9.0;\n"
    "  if (m[1][2] != 9.0) return 4;\n"
    "  print(42);\n"
    "  return 0;\n"
    "}\n"
  );
  struct Ast* program = parse_program(&p);
  assert(semantic_analyze(program, &storage));
  struct Ast* verified = program->function.program->globals->storage_next;
  assert(verified && verified->var_decl.value->comptime.bits == 1);
  struct Ast* column = verified->storage_next;
  assert(column && column->var_decl.constant_data);
  assert(column->var_decl.constant_data[0] == 0x40800000 && column->var_decl.constant_data[1] == 0x40a00000 && column->var_decl.constant_data[2] == 0x40c00000);
  assert(column->storage_next->var_decl.value->comptime.bits == 0x41000000);
  compiler_arena_dispose(&storage); parser_dispose(&p);
  check_program("i64 main(){vec3 v=mat3(1)[3];return 0;}", FALSE);
  check_program("i64 main(){vec3 v=mat3(1)[-1];return 0;}", FALSE);
  check_program("i64 main(){f32 v=mat3(1)[0][3];return 0;}", FALSE);
  check_program("i64 main(){vec3 v=mat3(1)[1.0];return 0;}", FALSE);
  check_program("i64 main(){mat3(1)[0]=vec3(2);return 0;}", FALSE);
  check_program("i64 main(){mat3(1)[0][0]=2.0;return 0;}", FALSE);
  check_program("i64 main(){mat3(1)[0].xy=vec2(2);return 0;}", FALSE);
  check_program("i64 main(){vec3* p=&mat3(1)[0];return 0;}", FALSE);
  check_program("i64 main(){f32* p=&mat3(1)[0][0];return 0;}", FALSE);
  check_program("f32 f(i32 i){return mat2(1)[i][0];} const X=f(2); i64 main(){return 0;}", FALSE);
  check_program("f32 f(i32 i){return mat2(1)[0][i];} const X=f(-1); i64 main(){return 0;}", FALSE);
  check_program("struct mat2 alias mat2 {vec2 c0,c1;} mat2 f(){mat2 x={vec2(1),vec2(2)};return x;} i64 main(){vec2 b=f()[0];return 0;}", FALSE);
  check_program("i64 main(){mat2 a=mat2(1);mat2* p=&a;vec2 b=p[0][1];return 0;}", TRUE);
}

static void matrix_transpose(void) {
  struct Parser p;
  struct CompilerArena storage = {0};
  parser_init(&p,
    "global i32 calls = 0;\n"
    "mat3 make_matrix() { calls += 1; return mat3(1,2,3,4,5,6,7,8,9); }\n"
    "bool verify_transpose() {\n"
    "  mat3 a = mat3(1,2,3,4,5,6,7,8,9);\n"
    "  mat3 b = transpose(a);\n"
    "  if (!all(b[0] == vec3(1,4,7)) || !all(b[1] == vec3(2,5,8)) || !all(b[2] == vec3(3,6,9))) return false;\n"
    "  mat3 c = transpose(transpose(a));\n"
    "  if (!all(c[0] == a[0]) || !all(c[1] == a[1]) || !all(c[2] == a[2])) return false;\n"
    "  if (!all(transpose(mat2(1,2,3,4))[0] == vec2(1,3))) return false;\n"
    "  if (!all(transpose(dmat2(1,2,3,4))[1] == dvec2(2,4))) return false;\n"
    "  if (transpose(dmat3(1,2,3,4,5,6,7,8,9))[2][0] != 3.0) return false;\n"
    "  if (transpose(mat4(1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16))[3][0] != 4.0) return false;\n"
    "  if (transpose(dmat4(1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16))[0][3] != 13.0) return false;\n"
    "  if (!all(transpose(a*2.0)[1] == vec3(4,10,16))) return false;\n"
    "  mat2 z = transpose(mat2(-0.0,1,2,3));\n"
    "  if (1.0/z[0][0] >= 0.0) return false;\n"
    "  return true;\n"
    "}\n"
    "const VERIFIED = verify_transpose();\n"
    "const mat3 T = transpose(mat3(1,2,3,4,5,6,7,8,9));\n"
    "i64 main() {\n"
    "  if (!VERIFIED || !verify_transpose() || !all(T[0] == vec3(1,4,7))) return 1;\n"
    "  mat3 m = transpose(make_matrix());\n"
    "  if (calls != 1 || !all(m[2] == vec3(3,6,9))) return 2;\n"
    "  m = transpose(m);\n"
    "  if (!all(m[1] == vec3(4,5,6))) return 3;\n"
    "  print(42);\n"
    "  return 0;\n"
    "}\n"
  );
  struct Ast* program = parse_program(&p);
  assert(semantic_analyze(program, &storage));
  struct Ast* verified = program->function.program->globals->storage_next;
  assert(verified && verified->var_decl.value->comptime.bits == 1);
  struct Ast* t = verified->storage_next;
  assert(t && t->var_decl.constant_data);
  assert(t->var_decl.constant_data[0] == 0x3f800000 && t->var_decl.constant_data[1] == 0x40800000 && t->var_decl.constant_data[2] == 0x40e00000);
  compiler_arena_dispose(&storage); parser_dispose(&p);
  check_program("i64 main(){mat2 m=transpose();return 0;}", FALSE);
  check_program("i64 main(){mat2 m=transpose(mat2(1),mat2(1));return 0;}", FALSE);
  check_program("i64 main(){mat2 m=transpose(vec2(1));return 0;}", FALSE);
  check_program("i64 main(){mat2 m=transpose(1);return 0;}", FALSE);
  check_program("i64 main(){mat3 m=transpose(mat2(1));return 0;}", FALSE);
  check_program("i64 main(){mat2 a=mat2(1);mat2* p=&a;mat2 m=transpose(p);return 0;}", FALSE);
  check_program("struct mat2 alias mat2 {vec2 c0,c1;} i64 main(){mat2 a={vec2(1),vec2(2)};mat2 m=transpose(a);return 0;}", FALSE);
  check_program("i32 transpose(i32 x){return x+1;} const X=transpose(2); i64 main(){return 0;}", TRUE);
  check_program("i64 main(){mat2 a=mat2(1);transpose(a);return 0;}", FALSE);
}

static void matrix_determinant(void) {
  struct Parser p;
  struct CompilerArena storage = {0};
  parser_init(&p,
    "global i32 calls = 0;\n"
    "mat3 make_matrix() { calls += 1; return mat3(1,2,3,4,5,6,7,8,10); }\n"
    "bool verify_determinant() {\n"
    "  if (determinant(mat2(1,2,3,4)) != -2.0) return false;\n"
    "  if (determinant(dmat2(1,2,3,4)) != -2.0) return false;\n"
    "  mat3 a = mat3(1,2,3,4,5,6,7,8,10);\n"
    "  if (determinant(a) != -3.0 || determinant(transpose(a)) != -3.0) return false;\n"
    "  if (determinant(dmat3(a)) != -3.0) return false;\n"
    "  mat4 b = mat4(1,0,4,3,2,2,1,0,3,1,0,1,4,3,2,1);\n"
    "  if (determinant(b) != -1.0 || determinant(transpose(b)) != -1.0) return false;\n"
    "  if (determinant(dmat4(b)) != -1.0) return false;\n"
    "  if (determinant(mat4(2)) != 16.0 || determinant(mat3(-2)) != -8.0) return false;\n"
    "  if (determinant(mat3(0)) != 0.0 || determinant(mat2(1,2,1,2)) != 0.0) return false;\n"
    "  if (determinant(mat4(1)*b) != -1.0) return false;\n"
    "  f64 widened = determinant(a);\n"
    "  if (widened != -3.0) return false;\n"
    "  return true;\n"
    "}\n"
    "const VERIFIED = verify_determinant();\n"
    "const f32 DET = determinant(mat3(1,2,3,4,5,6,7,8,10));\n"
    "const f64 DET64 = determinant(dmat4(2));\n"
    "i64 main() {\n"
    "  if (!VERIFIED || !verify_determinant() || DET != -3.0 || DET64 != 16.0) return 1;\n"
    "  if (determinant(make_matrix()) != -3.0 || calls != 1) return 2;\n"
    "  print(42);\n"
    "  return 0;\n"
    "}\n"
  );
  struct Ast* program = parse_program(&p);
  assert(semantic_analyze(program, &storage));
  struct Ast* verified = program->function.program->globals->storage_next;
  assert(verified && verified->var_decl.value->comptime.bits == 1);
  struct Ast* d = verified->storage_next;
  assert(d && d->var_decl.value->comptime.bits == 0xc0400000);
  assert(d->storage_next && d->storage_next->var_decl.value->comptime.bits == 0x4030000000000000ULL);
  compiler_arena_dispose(&storage); parser_dispose(&p);
  check_program("i64 main(){f32 d=determinant();return 0;}", FALSE);
  check_program("i64 main(){f32 d=determinant(mat2(1),mat2(1));return 0;}", FALSE);
  check_program("i64 main(){f32 d=determinant(vec2(1));return 0;}", FALSE);
  check_program("i64 main(){f32 d=determinant(1);return 0;}", FALSE);
  check_program("i64 main(){f32 d=determinant(dmat2(1));return 0;}", FALSE);
  check_program("i64 main(){mat2 a=mat2(1);mat2* p=&a;f32 d=determinant(p);return 0;}", FALSE);
  check_program("struct mat2 alias mat2 {vec2 c0,c1;} i64 main(){mat2 a={vec2(1),vec2(2)};f32 d=determinant(a);return 0;}", FALSE);
  check_program("i32 determinant(i32 x){return x+1;} const X=determinant(2); i64 main(){return 0;}", TRUE);
  check_program("i64 main(){determinant(mat2(1));return 0;}", FALSE);
}

static void matrix_inverse(void) {
  struct Parser p;
  struct CompilerArena storage = {0};
  parser_init(&p,
    "global i32 calls = 0;\n"
    "mat3 make_inverse_input() { calls += 1; return mat3(1,2,3,0,1,4,0,0,1); }\n"
    "bool verify_inverse() {\n"
    "  mat2 a = mat2(1,2,3,4);\n"
    "  mat2 ai = inverse(a);\n"
    "  if (ai[0][0] != -2.0 || ai[0][1] != 1.0 || ai[1][0] != 1.5 || ai[1][1] != -0.5) return false;\n"
    "  dmat2 ad = inverse(dmat2(a));\n"
    "  if (ad[1][0] != 1.5) return false;\n"
    "  mat3 b = mat3(1,2,3,0,1,4,0,0,1);\n"
    "  mat3 bi = inverse(b);\n"
    "  if (bi[0][1] != -2.0 || bi[0][2] != 5.0 || bi[1][2] != -4.0) return false;\n"
    "  mat3 id = b*bi;\n"
    "  dmat3 id64 = dmat3(b)*inverse(dmat3(b));\n"
    "  for (i32 c=0;c<3;c++) { for (i32 r=0;r<3;r++) {\n"
    "    if (c==r) { if (id[c][r]!=1.0 || id64[c][r]!=1.0) return false; }\n"
    "    else { if (id[c][r]!=0.0 || id64[c][r]!=0.0) return false; }\n"
    "  } }\n"
    "  mat4 m = mat4(1,0,4,3,2,2,1,0,3,1,0,1,4,3,2,1);\n"
    "  mat4 mi = inverse(m);\n"
    "  mat4 left = m*mi;\n"
    "  mat4 right = mi*m;\n"
    "  dmat4 dd = inverse(dmat4(m))*dmat4(m);\n"
    "  for (i32 c=0;c<4;c++) { for (i32 r=0;r<4;r++) {\n"
    "    if (c==r) { if (left[c][r]!=1.0 || right[c][r]!=1.0 || dd[c][r]!=1.0) return false; }\n"
    "    else { if (left[c][r]!=0.0 || right[c][r]!=0.0 || dd[c][r]!=0.0) return false; }\n"
    "  } }\n"
    "  mat4 translation = mat4(vec4(1,0,0,0),vec4(0,1,0,0),vec4(0,0,1,0),vec4(10,20,30,1));\n"
    "  vec4 local = inverse(translation)*vec4(11,22,33,1);\n"
    "  if (local.x!=1.0 || local.y!=2.0 || local.z!=3.0 || local.w!=1.0) return false;\n"
    "  if (inverse(inverse(mat3(2)))[1][1]!=2.0) return false;\n"
    "  f32 invalid = inverse(mat2(0))[0][0];\n"
    "  if (invalid == invalid) return false;\n"
    "  return true;\n"
    "}\n"
    "const VERIFIED = verify_inverse();\n"
    "const mat4 INV = inverse(mat4(2));\n"
    "i64 main() {\n"
    "  if (!VERIFIED || !verify_inverse() || INV[1][1]!=0.5) return 1;\n"
    "  if (inverse(make_inverse_input())[0][2]!=5.0 || calls!=1) return 2;\n"
    "  print(42);\n"
    "  return 0;\n"
    "}\n"
  );
  struct Ast* program = parse_program(&p);
  assert(semantic_analyze(program, &storage));
  struct Ast* verified = program->function.program->globals->storage_next;
  assert(verified && verified->var_decl.value->comptime.bits == 1);
  compiler_arena_dispose(&storage); parser_dispose(&p);
  check_program("i64 main(){mat2 m=inverse();return 0;}", FALSE);
  check_program("i64 main(){mat2 m=inverse(mat2(1),mat2(1));return 0;}", FALSE);
  check_program("i64 main(){vec2 v=inverse(vec2(1));return 0;}", FALSE);
  check_program("i64 main(){mat2 m=inverse(dmat2(1));return 0;}", FALSE);
  check_program("i64 main(){mat2 a=mat2(1);mat2* p=&a;mat2 m=inverse(p);return 0;}", FALSE);
  check_program("struct mat2 alias mat2 {vec2 c0,c1;} i64 main(){mat2 a={vec2(1),vec2(2)};mat2 m=inverse(a);return 0;}", FALSE);
  check_program("i32 inverse(i32 x){return x+1;} const X=inverse(2); i64 main(){return 0;}", TRUE);
  check_program("i64 main(){inverse(mat2(1));return 0;}", FALSE);
}

static void matrix_try_inverse(void) {
  struct Parser p;
  struct CompilerArena storage = {0};
  parser_init(&p,
    "struct Holder alias Holder { mat3 matrix; }\n"
    "global i32 calls = 0;\n"
    "global mat3 output = @comptime mat3(7);\n"
    "mat3 make_input() { calls += 1; return mat3(2); }\n"
    "mat3* make_destination() { calls *= 10; return &output; }\n"
    "bool verify_checked_inverse() {\n"
    "  mat2 a = mat2(1,2,3,4);\n"
    "  if (!try_inverse(a, &a)) return false;\n"
    "  if (a[0][0]!=-2.0 || a[1][0]!=1.5) return false;\n"
    "  if (try_inverse(mat2(0), &a)) return false;\n"
    "  if (a[0][0]!=-2.0 || a[1][0]!=1.5) return false;\n"
    "  mat3 b = mat3(7);\n"
    "  if (!try_inverse(mat3(2), &b) || b[1][1]!=0.5) return false;\n"
    "  mat4 c = mat4(7);\n"
    "  if (!try_inverse(mat4(2), &c) || c[3][3]!=0.5) return false;\n"
    "  dmat2 d = dmat2(7);\n"
    "  dmat3 e = dmat3(7);\n"
    "  dmat4 f = dmat4(7);\n"
    "  if (!try_inverse(dmat2(2), &d) || d[0][0]!=0.5) return false;\n"
    "  if (!try_inverse(dmat3(2), &e) || e[1][1]!=0.5) return false;\n"
    "  if (!try_inverse(dmat4(2), &f) || f[3][3]!=0.5) return false;\n"
    "  f32 zero = 0.0;\n"
    "  f32 inf = 1.0 / zero;\n"
    "  f32 nan = zero / zero;\n"
    "  if (try_inverse(mat2(inf), &a) || try_inverse(mat2(nan), &a)) return false;\n"
    "  if (try_inverse(mat2(1.0e30), &a)) return false;\n"
    "  if (try_inverse(mat2(1.0e-30), &a)) return false;\n"
    "  if (try_inverse(mat2(1.0e-39,0,0,1), &a)) return false;\n"
    "  if (a[0][0]!=-2.0 || a[1][0]!=1.5) return false;\n"
    "  mat3[2] items = {mat3(7),mat3(9)};\n"
    "  i32 i = 1;\n"
    "  if (!try_inverse(mat3(4), &items[i]) || items[1][1][1]!=0.25 || items[0][0][0]!=7.0) return false;\n"
    "  Holder holder = {mat3(9)};\n"
    "  if (!try_inverse(mat3(4), &holder.matrix) || holder.matrix[2][2]!=0.25) return false;\n"
    "  if (try_inverse(mat3(0), &holder.matrix) || holder.matrix[2][2]!=0.25) return false;\n"
    "  f64 z64 = 0.0;\n"
    "  if (try_inverse(dmat2(1.0/z64), &d) || try_inverse(dmat2(z64/z64), &d)) return false;\n"
    "  if (d[0][0]!=0.5 || d[0][1]!=0.0 || d[1][0]!=0.0 || d[1][1]!=0.5) return false;\n"
    "  if (try_inverse(mat3(1), null)) return false;\n"
    "  return true;\n"
    "}\n"
    "const VERIFIED = verify_checked_inverse();\n"
    "i64 main() {\n"
    "  if (!VERIFIED || !verify_checked_inverse()) return 1;\n"
    "  if (!try_inverse(make_input(), make_destination()) || calls!=10 || output[0][0]!=0.5) return 2;\n"
    "  mat3* p = &output;\n"
    "  if (try_inverse(mat3(0), p) || output[0][0]!=0.5) return 3;\n"
    "  p = null;\n"
    "  if (try_inverse(mat3(1), p)) return 4;\n"
    "  print(42);\n"
    "  return 0;\n"
    "}\n"
  );
  struct Ast* program = parse_program(&p);
  assert(semantic_analyze(program, &storage));
  struct Ast* verified = program->function.program->globals;
  while (verified && (verified->kind != AST_CONST_DECL || strcmp(verified->var_decl.name, "VERIFIED") != 0)) verified = verified->storage_next;
  assert(verified && verified->var_decl.value->comptime.bits == 1);
  compiler_arena_dispose(&storage); parser_dispose(&p);
  check_program("i64 main(){mat2 a=mat2(1);bool b=try_inverse(a);return 0;}", FALSE);
  check_program("i64 main(){mat2 a=mat2(1);bool b=try_inverse(vec2(1),&a);return 0;}", FALSE);
  check_program("i64 main(){dmat2 a=dmat2(1);bool b=try_inverse(mat2(1),&a);return 0;}", FALSE);
  check_program("i64 main(){mat2 a=mat2(1);mat2** p=null;bool b=try_inverse(a,p);return 0;}", FALSE);
  check_program("i64 main(){mat2[2] a={mat2(1),mat2(1)};bool b=try_inverse(mat2(1),a);return 0;}", FALSE);
  check_program("i64 main(){const mat2 a=mat2(1);bool b=try_inverse(a,&a);return 0;}", FALSE);
  check_program("i64 main(){mat2 a=mat2(1);try_inverse(a,&a);return 0;}", FALSE);
  check_program("global mat2 a=@comptime mat2(1);const X=try_inverse(mat2(2),&a);i64 main(){return 0;}", FALSE);
  check_program("bool try_inverse(i32 x){return x==1;} const X=try_inverse(1);i64 main(){return 0;}", TRUE);
}

static void matrix_transform(void) {
  struct Parser p;
  struct CompilerArena storage = {0};
  parser_init(&p,
    "global i32 calls = 0;\n"
    "vec3 next_vector() { calls += 1; return vec3(2, 3, 4); }\n"
    "bool verify_transforms() {\n"
    "  vec3 offset = vec3(10, 20, 30);\n"
    "  mat4 t = translate(offset);\n"
    "  mat4 s = scale(vec3(2, 3, 4));\n"
    "  for (i32 c = 0; c < 4; c++) {\n"
    "    for (i32 r = 0; r < 4; r++) {\n"
    "      f32 expected_t = 0;\n"
    "      f32 expected_s = 0;\n"
    "      if (c == r) { expected_t = 1; expected_s = 1; }\n"
    "      if (c == 3 && r < 3) expected_t = offset[r];\n"
    "      if (c == r && r < 3) expected_s = (f32)(r + 2);\n"
    "      if (t[c][r] != expected_t || s[c][r] != expected_s) return false;\n"
    "    }\n"
    "  }\n"
    "  vec4 p = t * s * vec4(1, 2, 3, 1);\n"
    "  if (p.x != 12 || p.y != 26 || p.z != 42 || p.w != 1) return false;\n"
    "  vec4 d = t * s * vec4(1, 2, 3, 0);\n"
    "  if (d.x != 2 || d.y != 6 || d.z != 12 || d.w != 0) return false;\n"
    "  vec4 q = s * t * vec4(1, 2, 3, 1);\n"
    "  if (q.x != 22 || q.y != 66 || q.z != 132 || q.w != 1) return false;\n"
    "  dmat4 wide = translate(dvec3(1, -2, 3)) * scale(dvec3(-2, 0, 4));\n"
    "  dvec4 w = wide * dvec4(2, 3, 4, 1);\n"
    "  if (w.x != -3 || w.y != -2 || w.z != 19 || w.w != 1) return false;\n"
    "  if (translate(vec3(3, 4, 5))[3].z != 5 || scale(vec3(7))[1][1] != 7) return false;\n"
    "  return true;\n"
    "}\n"
    "const VERIFIED = verify_transforms();\n"
    "const mat4 CT_TRANSLATION = translate(vec3(8, 9, 10));\n"
    "i64 main() {\n"
    "  if (!VERIFIED || !verify_transforms() || CT_TRANSLATION[3].y != 9) return 1;\n"
    "  mat4 t = translate(next_vector());\n"
    "  mat4 s = scale(next_vector());\n"
    "  if (calls != 2 || t[3].x != 2 || s[2][2] != 4) return 2;\n"
    "  print(42);\n"
    "  return 0;\n"
    "}\n"
  );
  struct Ast* program = parse_program(&p);
  assert(semantic_analyze(program, &storage));
  struct Ast* verified = program->function.program->globals;
  while (verified && strcmp(verified->var_decl.name, "VERIFIED") != 0) verified = verified->storage_next;
  assert(verified && verified->var_decl.value->comptime.bits == 1);
  compiler_arena_dispose(&storage); parser_dispose(&p);
  check_program("i64 main(){ if (translate(vec3(1))[3][0]!=1) return 1; return 0;}", TRUE);
  check_program("i64 main(){ if (scale(dvec3(2))[0][0]!=2) return 1; return 0;}", TRUE);
  check_program("i64 main(){mat4 m=translate(vec2(1));return 0;}", FALSE);
  check_program("i64 main(){mat4 m=scale(2.0);return 0;}", FALSE);
  check_program("i64 main(){mat4 m=scale(ivec3(2));return 0;}", FALSE);
  check_program("i64 main(){mat4 m=translate(vec3(1),vec3(2));return 0;}", FALSE);
  check_program("i64 main(){mat4 m=translate(dvec3(1));return 0;}", FALSE);
  check_program("i64 main(){translate(vec3(1));return 0;}", FALSE);
  check_program("i32 translate(i32 x){return x;} const X=translate(1);i64 main(){return 0;}", TRUE);
  check_program("struct mat4 alias mat4 {i32 x;} i64 main(){mat4 m={1};return 0;}", TRUE);
  check_program("struct mat4 alias mat4 {i32 x;} i64 main(){if (translate(vec3(1))[3][0]!=1) return 1;return 0;}", FALSE);
  check_program("struct mat4 alias mat4 {i32 x;} i64 main(){if (translate(dvec3(1))[3][0]!=1) return 1;return 0;}", TRUE);
}

static void matrix_rotation(void) {
  struct Parser p;
  struct CompilerArena storage = {0};
  parser_init(&p,
    "global i32 calls = 0;\n"
    "vec3 next_axis() { calls = calls * 10 + 1; return vec3(0, 0, 1); }\n"
    "f32 next_angle() { calls = calls * 10 + 2; return radians((f32)90); }\n"
    "bool verify_rotations() {\n"
    "  f32 a = radians((f32)90);\n"
    "  vec4 x = rotate_x(a) * vec4(0, 1, 0, 1);\n"
    "  vec4 y = rotate_y(a) * vec4(0, 0, 1, 0);\n"
    "  vec4 z = rotate_z(a) * vec4(1, 0, 0, 1);\n"
    "  if (abs(x.y) > 0.00001 || abs(x.z-1) > 0.00001 || x.w != 1) return false;\n"
    "  if (abs(y.z) > 0.00001 || abs(y.x-1) > 0.00001 || y.w != 0) return false;\n"
    "  if (abs(z.x) > 0.00001 || abs(z.y-1) > 0.00001 || z.w != 1) return false;\n"
    "  mat4 r = rotate(normalize(vec3(1, 1, 1)), radians((f32)120));\n"
    "  vec4 p = r * vec4(1, 0, 0, 0);\n"
    "  if (abs(p.x) > 0.00001 || abs(p.y-1) > 0.00001 || abs(p.z) > 0.00001) return false;\n"
    "  mat4 ident = transpose(r) * r;\n"
    "  for (i32 c=0; c<4; c++) {\n"
    "    for (i32 row=0; row<4; row++) {\n"
    "      f32 target = 0;\n"
    "      if (c==row) target=1;\n"
    "      if (abs(ident[c][row]-target)>0.00001) return false;\n"
    "    }\n"
    "  }\n"
    "  if (abs(determinant(r)-1)>0.00001) return false;\n"
    "  f64 b = radians(90.0);\n"
    "  dmat4 wide = rotate(dvec3(0,1,0), b);\n"
    "  dvec4 v = wide * dvec4(0,0,1,1);\n"
    "  if (abs(v.x-1)>0.000000000001 || abs(v.z)>0.000000000001 || v.w!=1) return false;\n"
    "  if (abs(rotate_y(b)[2][0]-1)>0.000000000001) return false;\n"
    "  if (abs(rotate_x(b)[1][2]-1)>0.000000000001) return false;\n"
    "  if (abs(rotate_z(b)[0][1]-1)>0.000000000001) return false;\n"
    "  if (rotate_z((f32)0)[0][0]!=1) return false;\n"
    "  mat4 neg = rotate_z(-a);\n"
    "  if (abs(neg[0][1]+1)>0.00001) return false;\n"
    "  return true;\n"
    "}\n"
    "const VERIFIED = verify_rotations();\n"
    "const mat4 CT_ROTATION = rotate(vec3(0, 0, 1), radians((f32)90));\n"
    "i64 main() {\n"
    "  if (!VERIFIED || !verify_rotations() || abs(CT_ROTATION[0][1]-1)>0.00001) return 1;\n"
    "  mat4 r = rotate(next_axis(), next_angle());\n"
    "  if (calls != 12 || abs(r[0][1]-1)>0.00001) return 2;\n"
    "  print(42);\n"
    "  return 0;\n"
    "}\n"
  );
  struct Ast* program = parse_program(&p);
  assert(semantic_analyze(program, &storage));
  struct Ast* verified = program->function.program->globals;
  while (verified && strcmp(verified->var_decl.name, "VERIFIED") != 0) verified = verified->storage_next;
  assert(verified && verified->var_decl.value->comptime.bits == 1);
  compiler_arena_dispose(&storage); parser_dispose(&p);
  check_program("i64 main(){if(rotate_x(0.0)[0][0]!=1)return 1;return 0;}", TRUE);
  check_program("i64 main(){mat4 m=rotate(vec3(1,0,0),0.0);return 0;}", TRUE);
  check_program("i64 main(){dmat4 m=rotate_z(0.0);return 0;}", TRUE);
  check_program("i64 main(){mat4 m=rotate_z(0.0);return 0;}", FALSE);
  check_program("i64 main(){mat4 m=rotate_x(1);return 0;}", FALSE);
  check_program("i64 main(){mat4 m=rotate_x(vec3(1));return 0;}", FALSE);
  check_program("i64 main(){mat4 m=rotate(vec2(1),0.0);return 0;}", FALSE);
  check_program("i64 main(){mat4 m=rotate(ivec3(1),0.0);return 0;}", FALSE);
  check_program("i64 main(){mat4 m=rotate(vec3(1),true);return 0;}", FALSE);
  check_program("i64 main(){f64 a=0.0;mat4 m=rotate(vec3(1),a);return 0;}", FALSE);
  check_program("i64 main(){mat4 m=rotate(vec3(1));return 0;}", FALSE);
  check_program("i64 main(){rotate_z(0.0);return 0;}", FALSE);
  check_program("i32 rotate_x(i32 x){return x;} const X=rotate_x(1);i64 main(){return 0;}", TRUE);
  check_program("struct mat4 alias mat4 {i32 x;} i64 main(){if(rotate_x((f32)0)[0][0]!=1)return 1;return 0;}", FALSE);
}

static void matrix_camera(void) {
  struct Parser p;
  struct CompilerArena storage = {0};
  parser_init(&p,
    "global i32 calls = 0;\n"
    "vec3 next_eye() { calls = calls * 10 + 1; return vec3(1,2,3); }\n"
    "vec3 next_target() { calls = calls * 10 + 2; return vec3(1,2,2); }\n"
    "vec3 next_up() { calls = calls * 10 + 3; return vec3(0,1,0); }\n"
    "bool verify_camera() {\n"
    "  vec3 eye = vec3(1,2,3);\n"
    "  vec3 target = vec3(1,2,2);\n"
    "  vec3 up = vec3(0,1,0);\n"
    "  mat4 rh = look_at_rh(eye, target, up);\n"
    "  mat4 lh = look_at_lh(eye, target, up);\n"
    "  vec4 p = rh * vec4(eye,1);\n"
    "  if (p.x!=0 || p.y!=0 || p.z!=0 || p.w!=1) return false;\n"
    "  p = lh * vec4(eye,1);\n"
    "  if (p.x!=0 || p.y!=0 || p.z!=0 || p.w!=1) return false;\n"
    "  if ((rh * vec4(target,1)).z!=-1 || (lh * vec4(target,1)).z!=1) return false;\n"
    "  if ((rh * vec4(1,0,0,0)).x!=1 || (lh * vec4(1,0,0,0)).x!=-1) return false;\n"
    "  if (rh[3].x!=-1 || rh[3].y!=-2 || rh[3].z!=-3) return false;\n"
    "  if (lh[3].x!=1 || lh[3].y!=-2 || lh[3].z!=3) return false;\n"
    "  vec3 e = vec3(3,-2,5);\n"
    "  vec3 t = vec3(-1,4,2);\n"
    "  vec3 u = vec3(0,3,1);\n"
    "  mat4 r = look_at_rh(e,t,u);\n"
    "  mat4 l = look_at_lh(e,t,u);\n"
    "  if (length((r*vec4(e,1)).xyz)>0.00001 || length((l*vec4(e,1)).xyz)>0.00001) return false;\n"
    "  vec4 tr = r*vec4(t,1);\n"
    "  vec4 tl = l*vec4(t,1);\n"
    "  f32 d = distance(e,t);\n"
    "  if (abs(tr.x)>0.00001 || abs(tr.y)>0.00001 || abs(tr.z+d)>0.00001 || tr.w!=1) return false;\n"
    "  if (abs(tl.x)>0.00001 || abs(tl.y)>0.00001 || abs(tl.z-d)>0.00001 || tl.w!=1) return false;\n"
    "  mat3 basis = mat3(r);\n"
    "  mat3 ident = basis * transpose(basis);\n"
    "  for (i32 c=0;c<3;c++) { for (i32 j=0;j<3;j++) {\n"
    "    f32 want=0; if(c==j) want=1;\n"
    "    if(abs(ident[c][j]-want)>0.00001) return false;\n"
    "  }}\n"
    "  if(abs(determinant(basis)-1)>0.00001 || abs(determinant(mat3(l))-1)>0.00001) return false;\n"
    "  dvec3 de = dvec3(e); dvec3 dt = dvec3(t); dvec3 du = dvec3(u);\n"
    "  dmat4 dr = look_at_rh(de,dt,du);\n"
    "  dmat4 dl = look_at_lh(de,dt,du);\n"
    "  if(length((dr*dvec4(de,1)).xyz)>0.000000000001 || length((dl*dvec4(de,1)).xyz)>0.000000000001) return false;\n"
    "  if(abs((dr*dvec4(dt,1)).z+distance(de,dt))>0.000000000001) return false;\n"
    "  if(abs((dl*dvec4(dt,1)).z-distance(de,dt))>0.000000000001) return false;\n"
    "  mat4 bad = look_at_rh(eye,eye,up);\n"
    "  if (bad[0][0] == bad[0][0]) return false;\n"
    "  bad = look_at_lh(eye,target,vec3(0,0,1));\n"
    "  if (bad[0][0] == bad[0][0]) return false;\n"
    "  return true;\n"
    "}\n"
    "const VERIFIED = verify_camera();\n"
    "const mat4 CT_VIEW = look_at_rh(vec3(1,2,3),vec3(1,2,2),vec3(0,1,0));\n"
    "i64 main() {\n"
    "  if(!VERIFIED || !verify_camera() || CT_VIEW[3].z!=-3) return 1;\n"
    "  mat4 view = look_at_rh(next_eye(),next_target(),next_up());\n"
    "  if(calls!=123 || view[3].z!=-3) return 2;\n"
    "  print(42); return 0;\n"
    "}\n"
  );
  struct Ast* program = parse_program(&p);
  assert(semantic_analyze(program, &storage));
  struct Ast* verified = program->function.program->globals;
  while (verified && strcmp(verified->var_decl.name, "VERIFIED") != 0) verified = verified->storage_next;
  assert(verified && verified->var_decl.value->comptime.bits == 1);
  compiler_arena_dispose(&storage); parser_dispose(&p);
  check_program("i64 main(){if(look_at_rh(vec3(0),vec3(0,0,-1),vec3(0,1,0))[0][0]!=1)return 1;return 0;}", TRUE);
  check_program("i64 main(){dmat4 v=look_at_lh(dvec3(0),dvec3(0,0,1),dvec3(0,1,0));return 0;}", TRUE);
  check_program("i64 main(){mat4 v=look_at_lh(vec3(0),vec3(1),dvec3(2));return 0;}", FALSE);
  check_program("i64 main(){mat4 v=look_at_rh(ivec3(0),ivec3(1),ivec3(2));return 0;}", FALSE);
  check_program("i64 main(){mat4 v=look_at_rh(vec2(0),vec2(1),vec2(2));return 0;}", FALSE);
  check_program("i64 main(){mat4 v=look_at_rh(vec3(0),vec3(1));return 0;}", FALSE);
  check_program("i64 main(){mat4 v=look_at_lh(vec3(0),vec3(1),vec3(2),vec3(3));return 0;}", FALSE);
  check_program("i64 main(){look_at_rh(vec3(0),vec3(1),vec3(2));return 0;}", FALSE);
  check_program("i32 look_at_rh(i32 x){return x;} const X=look_at_rh(1);i64 main(){return 0;}", TRUE);
  check_program("struct mat4 alias mat4 {i32 x;} i64 main(){if(look_at_rh(vec3(0),vec3(1),vec3(2))[0][0]!=1)return 1;return 0;}", FALSE);
}

static void matrix_perspective(void) {
  struct Parser p;
  struct CompilerArena storage = {0};
  parser_init(&p,
    "global i32 calls = 0;\n"
    "f32 next_arg(i32 id, f32 value) { calls = calls * 10 + id; return value; }\n"
    "bool verify_perspective() {\n"
    "  {\n"
    "    mat4 p = perspective_rh_zo(radians((f32)90), 2.0, 1.0, 100.0);\n"
    "    vec4 a = p * vec4(2,1,-1,1);\n"
    "    vec4 b = p * vec4(0,0,-100,1);\n"
    "    if (!(abs(a.x/a.w-1)<0.00001 && abs(a.y/a.w-1)<0.00001 && abs(a.z/a.w-(0))<0.00001)) return false;\n"
    "    if (!(abs(b.z/b.w-(1))<0.00001 && b.w==100)) return false;\n"
    "    vec4 mid = p * vec4(0,0,-2,1);\n"
    "    if (!(abs(mid.z/mid.w-(0.5050505050505051))<0.00001)) return false;\n"
    "  }\n"
    "  {\n"
    "    mat4 p = perspective_lh_zo(radians((f32)90), 2.0, 1.0, 100.0);\n"
    "    vec4 a = p * vec4(2,1,1,1);\n"
    "    vec4 b = p * vec4(0,0,100,1);\n"
    "    if (!(abs(a.x/a.w-1)<0.00001 && abs(a.y/a.w-1)<0.00001 && abs(a.z/a.w-(0))<0.00001)) return false;\n"
    "    if (!(abs(b.z/b.w-(1))<0.00001 && b.w==100)) return false;\n"
    "    vec4 mid = p * vec4(0,0,2,1);\n"
    "    if (!(abs(mid.z/mid.w-(0.5050505050505051))<0.00001)) return false;\n"
    "  }\n"
    "  {\n"
    "    mat4 p = perspective_rh_no(radians((f32)90), 2.0, 1.0, 100.0);\n"
    "    vec4 a = p * vec4(2,1,-1,1);\n"
    "    vec4 b = p * vec4(0,0,-100,1);\n"
    "    if (!(abs(a.x/a.w-1)<0.00001 && abs(a.y/a.w-1)<0.00001 && abs(a.z/a.w-(-1))<0.00001)) return false;\n"
    "    if (!(abs(b.z/b.w-(1))<0.00001 && b.w==100)) return false;\n"
    "    vec4 mid = p * vec4(0,0,-2,1);\n"
    "    if (!(abs(mid.z/mid.w-(0.01010101010100994))<0.00001)) return false;\n"
    "  }\n"
    "  {\n"
    "    mat4 p = perspective_lh_no(radians((f32)90), 2.0, 1.0, 100.0);\n"
    "    vec4 a = p * vec4(2,1,1,1);\n"
    "    vec4 b = p * vec4(0,0,100,1);\n"
    "    if (!(abs(a.x/a.w-1)<0.00001 && abs(a.y/a.w-1)<0.00001 && abs(a.z/a.w-(-1))<0.00001)) return false;\n"
    "    if (!(abs(b.z/b.w-(1))<0.00001 && b.w==100)) return false;\n"
    "    vec4 mid = p * vec4(0,0,2,1);\n"
    "    if (!(abs(mid.z/mid.w-(0.01010101010100994))<0.00001)) return false;\n"
    "  }\n"
    "  {\n"
    "    mat4 p = perspective_rh_zo_reversed(radians((f32)90), 2.0, 1.0, 100.0);\n"
    "    vec4 a = p * vec4(2,1,-1,1);\n"
    "    vec4 b = p * vec4(0,0,-100,1);\n"
    "    if (!(abs(a.x/a.w-1)<0.00001 && abs(a.y/a.w-1)<0.00001 && abs(a.z/a.w-(1))<0.00001)) return false;\n"
    "    if (!(abs(b.z/b.w-(0))<0.00001 && b.w==100)) return false;\n"
    "    vec4 mid = p * vec4(0,0,-2,1);\n"
    "    if (!(abs(mid.z/mid.w-(0.494949494949495))<0.00001)) return false;\n"
    "  }\n"
    "  {\n"
    "    mat4 p = perspective_lh_zo_reversed(radians((f32)90), 2.0, 1.0, 100.0);\n"
    "    vec4 a = p * vec4(2,1,1,1);\n"
    "    vec4 b = p * vec4(0,0,100,1);\n"
    "    if (!(abs(a.x/a.w-1)<0.00001 && abs(a.y/a.w-1)<0.00001 && abs(a.z/a.w-(1))<0.00001)) return false;\n"
    "    if (!(abs(b.z/b.w-(0))<0.00001 && b.w==100)) return false;\n"
    "    vec4 mid = p * vec4(0,0,2,1);\n"
    "    if (!(abs(mid.z/mid.w-(0.494949494949495))<0.00001)) return false;\n"
    "  }\n"
    "  {\n"
    "    mat4 p = perspective_rh_zo_reversed_infinite(radians((f32)90), 2.0, 1.0);\n"
    "    vec4 a = p * vec4(2,1,-1,1);\n"
    "    vec4 b = p * vec4(0,0,-100,1);\n"
    "    if (!(abs(a.x/a.w-1)<0.00001 && abs(a.y/a.w-1)<0.00001 && abs(a.z/a.w-(1))<0.00001)) return false;\n"
    "    if (!(abs(b.z/b.w-(0.01))<0.00001 && b.w==100)) return false;\n"
    "    vec4 mid = p * vec4(0,0,-2,1);\n"
    "    if (!(abs(mid.z/mid.w-(0.5))<0.00001)) return false;\n"
    "  }\n"
    "  {\n"
    "    mat4 p = perspective_lh_zo_reversed_infinite(radians((f32)90), 2.0, 1.0);\n"
    "    vec4 a = p * vec4(2,1,1,1);\n"
    "    vec4 b = p * vec4(0,0,100,1);\n"
    "    if (!(abs(a.x/a.w-1)<0.00001 && abs(a.y/a.w-1)<0.00001 && abs(a.z/a.w-(1))<0.00001)) return false;\n"
    "    if (!(abs(b.z/b.w-(0.01))<0.00001 && b.w==100)) return false;\n"
    "    vec4 mid = p * vec4(0,0,2,1);\n"
    "    if (!(abs(mid.z/mid.w-(0.5))<0.00001)) return false;\n"
    "  }\n"
    "  {\n"
    "    dmat4 p = perspective_rh_zo(radians((f64)90), 2.0, 1.0, 100.0);\n"
    "    dvec4 a = p * dvec4(2,1,-1,1);\n"
    "    dvec4 b = p * dvec4(0,0,-100,1);\n"
    "    if (!(abs(a.x/a.w-1)<0.000000000001 && abs(a.y/a.w-1)<0.000000000001 && abs(a.z/a.w-(0))<0.000000000001)) return false;\n"
    "    if (!(abs(b.z/b.w-(1))<0.000000000001 && b.w==100)) return false;\n"
    "    dvec4 mid = p * dvec4(0,0,-2,1);\n"
    "    if (!(abs(mid.z/mid.w-(0.5050505050505051))<0.000000000001)) return false;\n"
    "  }\n"
    "  {\n"
    "    dmat4 p = perspective_lh_zo(radians((f64)90), 2.0, 1.0, 100.0);\n"
    "    dvec4 a = p * dvec4(2,1,1,1);\n"
    "    dvec4 b = p * dvec4(0,0,100,1);\n"
    "    if (!(abs(a.x/a.w-1)<0.000000000001 && abs(a.y/a.w-1)<0.000000000001 && abs(a.z/a.w-(0))<0.000000000001)) return false;\n"
    "    if (!(abs(b.z/b.w-(1))<0.000000000001 && b.w==100)) return false;\n"
    "    dvec4 mid = p * dvec4(0,0,2,1);\n"
    "    if (!(abs(mid.z/mid.w-(0.5050505050505051))<0.000000000001)) return false;\n"
    "  }\n"
    "  {\n"
    "    dmat4 p = perspective_rh_no(radians((f64)90), 2.0, 1.0, 100.0);\n"
    "    dvec4 a = p * dvec4(2,1,-1,1);\n"
    "    dvec4 b = p * dvec4(0,0,-100,1);\n"
    "    if (!(abs(a.x/a.w-1)<0.000000000001 && abs(a.y/a.w-1)<0.000000000001 && abs(a.z/a.w-(-1))<0.000000000001)) return false;\n"
    "    if (!(abs(b.z/b.w-(1))<0.000000000001 && b.w==100)) return false;\n"
    "    dvec4 mid = p * dvec4(0,0,-2,1);\n"
    "    if (!(abs(mid.z/mid.w-(0.01010101010100994))<0.000000000001)) return false;\n"
    "  }\n"
    "  {\n"
    "    dmat4 p = perspective_lh_no(radians((f64)90), 2.0, 1.0, 100.0);\n"
    "    dvec4 a = p * dvec4(2,1,1,1);\n"
    "    dvec4 b = p * dvec4(0,0,100,1);\n"
    "    if (!(abs(a.x/a.w-1)<0.000000000001 && abs(a.y/a.w-1)<0.000000000001 && abs(a.z/a.w-(-1))<0.000000000001)) return false;\n"
    "    if (!(abs(b.z/b.w-(1))<0.000000000001 && b.w==100)) return false;\n"
    "    dvec4 mid = p * dvec4(0,0,2,1);\n"
    "    if (!(abs(mid.z/mid.w-(0.01010101010100994))<0.000000000001)) return false;\n"
    "  }\n"
    "  {\n"
    "    dmat4 p = perspective_rh_zo_reversed(radians((f64)90), 2.0, 1.0, 100.0);\n"
    "    dvec4 a = p * dvec4(2,1,-1,1);\n"
    "    dvec4 b = p * dvec4(0,0,-100,1);\n"
    "    if (!(abs(a.x/a.w-1)<0.000000000001 && abs(a.y/a.w-1)<0.000000000001 && abs(a.z/a.w-(1))<0.000000000001)) return false;\n"
    "    if (!(abs(b.z/b.w-(0))<0.000000000001 && b.w==100)) return false;\n"
    "    dvec4 mid = p * dvec4(0,0,-2,1);\n"
    "    if (!(abs(mid.z/mid.w-(0.494949494949495))<0.000000000001)) return false;\n"
    "  }\n"
    "  {\n"
    "    dmat4 p = perspective_lh_zo_reversed(radians((f64)90), 2.0, 1.0, 100.0);\n"
    "    dvec4 a = p * dvec4(2,1,1,1);\n"
    "    dvec4 b = p * dvec4(0,0,100,1);\n"
    "    if (!(abs(a.x/a.w-1)<0.000000000001 && abs(a.y/a.w-1)<0.000000000001 && abs(a.z/a.w-(1))<0.000000000001)) return false;\n"
    "    if (!(abs(b.z/b.w-(0))<0.000000000001 && b.w==100)) return false;\n"
    "    dvec4 mid = p * dvec4(0,0,2,1);\n"
    "    if (!(abs(mid.z/mid.w-(0.494949494949495))<0.000000000001)) return false;\n"
    "  }\n"
    "  {\n"
    "    dmat4 p = perspective_rh_zo_reversed_infinite(radians((f64)90), 2.0, 1.0);\n"
    "    dvec4 a = p * dvec4(2,1,-1,1);\n"
    "    dvec4 b = p * dvec4(0,0,-100,1);\n"
    "    if (!(abs(a.x/a.w-1)<0.000000000001 && abs(a.y/a.w-1)<0.000000000001 && abs(a.z/a.w-(1))<0.000000000001)) return false;\n"
    "    if (!(abs(b.z/b.w-(0.01))<0.000000000001 && b.w==100)) return false;\n"
    "    dvec4 mid = p * dvec4(0,0,-2,1);\n"
    "    if (!(abs(mid.z/mid.w-(0.5))<0.000000000001)) return false;\n"
    "  }\n"
    "  {\n"
    "    dmat4 p = perspective_lh_zo_reversed_infinite(radians((f64)90), 2.0, 1.0);\n"
    "    dvec4 a = p * dvec4(2,1,1,1);\n"
    "    dvec4 b = p * dvec4(0,0,100,1);\n"
    "    if (!(abs(a.x/a.w-1)<0.000000000001 && abs(a.y/a.w-1)<0.000000000001 && abs(a.z/a.w-(1))<0.000000000001)) return false;\n"
    "    if (!(abs(b.z/b.w-(0.01))<0.000000000001 && b.w==100)) return false;\n"
    "    dvec4 mid = p * dvec4(0,0,2,1);\n"
    "    if (!(abs(mid.z/mid.w-(0.5))<0.000000000001)) return false;\n"
    "  }\n"
    "  return true;\n"
    "}\n"
    "const VERIFIED = verify_perspective();\n"
    "const mat4 CT_PROJECTION = perspective_rh_zo_reversed_infinite(radians((f32)90),2.0,1.0);\n"
    "i64 main() {\n"
    "  if (!VERIFIED || !verify_perspective() || CT_PROJECTION[3].z!=1) return 1;\n"
    "  mat4 p = perspective_rh_zo(next_arg(1,radians((f32)90)),next_arg(2,2),next_arg(3,1),next_arg(4,100));\n"
    "  if(calls!=1234 || p[2].w!=-1) return 2;\n"
    "  print(42); return 0;\n"
    "}\n"
  );
  struct Ast* program = parse_program(&p);
  assert(semantic_analyze(program, &storage));
  struct Ast* verified = program->function.program->globals;
  while (verified && strcmp(verified->var_decl.name, "VERIFIED") != 0) verified = verified->storage_next;
  assert(verified && verified->var_decl.value->comptime.bits == 1);
  compiler_arena_dispose(&storage); parser_dispose(&p);
  check_program("i64 main(){if(perspective_rh_zo(1.0,1.0,0.1,100.0)[2][3]!=-1)return 1;return 0;}", TRUE);
  check_program("i64 main(){mat4 p=perspective_rh_zo((f32)1,1,1,100);return 0;}", TRUE);
  check_program("i64 main(){mat4 p=perspective_rh_zo(vec3(1),1,1,100);return 0;}", FALSE);
  check_program("i64 main(){mat4 p=perspective_rh_zo((f32)1,1,1);return 0;}", FALSE);
  check_program("i64 main(){mat4 p=perspective_rh_zo_reversed_infinite((f32)1,1,1,100);return 0;}", FALSE);
  check_program("i64 main(){f64 a=1;mat4 p=perspective_rh_zo((f32)1,a,1,100);return 0;}", FALSE);
  check_program("i64 main(){perspective_rh_zo(1.0,1.0,1.0,100.0);return 0;}", FALSE);
  check_program("i32 perspective_rh_zo(i32 x){return x;} const X=perspective_rh_zo(1);i64 main(){return 0;}", TRUE);
}

static void verified_source_file(const char* path) {
  FILE* f = fopen(path, "rb");
  assert(f);
  char source[16384];
  size_t length = fread(source, 1, sizeof(source)-1, f);
  assert(!ferror(f) && feof(f));
  fclose(f);
  source[length] = 0;
  struct Parser parser;
  struct CompilerArena storage = {0};
  diagnostic_set_source(path, source);
  parser_init(&parser, source);
  parser.input_path = path;
  struct Ast* program = parse_program(&parser);
  assert(semantic_analyze(program, &storage));
  struct Ast* verified = program->function.program->globals;
  while (verified && strcmp(verified->var_decl.name, "VERIFIED") != 0)
    verified = verified->storage_next;
  assert(verified && verified->var_decl.value->comptime.bits == 1);
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
  diagnostic_set_source(NULL, NULL);
}

static void math_library_file(const char* path) {
  verified_source_file(path);
  check_program("i64 main(){mat4 m=ortho_rh_zo(-1,1,-1,1,1,2);return 0;}", FALSE);
}

static void soa_storage(void) {
  const char* source =
    "struct Particle alias Particle {vec3 position;vec3 velocity;f32 lifetime;} "
    "i64 compute(){soa Particle[4] p;soa struct Particle[4] q;"
    "if(p.position[3].z!=0.0 || p.lifetime[0]!=0.0)return 0;"
    "for(i32 i=0;i<4;i++){p.velocity[i]=vec3(1,2,3);p.position[i]+=p.velocity[i]*2.0;p.lifetime[i]+=1.0;}"
    "q=p;if(q.position[3].z!=6.0 || q.lifetime[1]!=1.0)return 0;"
    "q.position[1].x=9.0;if(p.position[1].x!=2.0)return 0;return 1;}"
    "const VERIFIED=compute();i64 main(){return 0;}";
  struct Parser parser; parser_init(&parser, source);
  struct Ast* program = parse_program(&parser);
  struct CompilerArena storage = {0};
  assert(semantic_analyze(program, &storage));
  struct StructDef* def = program->function.program->struct_defs;
  unsigned soa_count = 0;
  for (; def; def=def->next) if (struct_is_native_soa(def)) {
    soa_count++; assert(def->field_count == 3);
    for (int i=0;i<3;i++) assert(def->fields[i].array_length == 4);
    assert(def->fields[0].type == type_vector(TYPE_R32,3));
  }
  assert(soa_count == 1);
  assert(program->function.program->globals->var_decl.value->comptime.bits == 1);
  compiler_arena_dispose(&storage); parser_dispose(&parser);
  check_program("struct P alias P {i32 n;vec3 v;} i64 main(){soa P[3] p; p.n[2]=7; p.n[1]+=2; vec3* q=&p.v[0]; print(size(p)); print(size(p.v)); return 0;}", TRUE);
  check_program("struct P alias P {i32 n;} i64 main(){soa P[3] p; print(p.n[3]);return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} i64 main(){soa P[3] p; print(p.n[-1]);return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} i64 main(){soa P[3] p; print(p[0].n);return 0;}", TRUE);
  check_program("struct P alias P {i32 n;} i64 main(){soa P[3] p; soa P[4] q; p=q;return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} i64 main(){soa P[3] p; p.n=1;return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} i64 main(){soa P[9223372036854775807] p;return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} global soa P[3] p; i64 main(){return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} i64 main(){persist soa P[3] p;return 0;}", FALSE);
  check_program("struct P alias P {bool active;char c;u32 flags;dvec3 p;} i64 main(){soa P[5] s;s.active[4]=true;s.flags[2]|=4; s.p[1]=dvec3(1);return 0;}", TRUE);
  check_program("struct P alias P {i32 n;} struct Q alias Q {i32 n;} i64 main(){soa P[3] p;soa Q[3] q;p=q;return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} i64 main(){soa P[3] p;P a={1};p=a;return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} i64 main(){soa P[3] p; P* q=&p;return 0;}", FALSE);
  check_program("i64 main(){i32 soa=3;return soa;}", TRUE);
}

static void soa_views(void) {
  const char* source =
    "struct P alias P {f32 life;vec3 pos;vec3 vel;} "
    "i32 bump(f32[2] a,f32[2] b){a[0]+=2.0;b[0]+=3.0;return 1;} "
    "i32 update(vec3[3] p,vec3[3] v,f32[3] life){"
    "for(i32 i=0;i<3;i++){p[i]+=v[i]*2.0;life[i]+=1.0;}return bump(life,life);} "
    "i32 fill(f32[2] a){a=7.0;return 1;} "
    "bool verify(){soa P[4] p;p.vel[2]=vec3(1,2,3);p.life[3]=99.0;"
    "i32 r=update(p.pos,p.vel,p.life);"
    "if(r!=1 || p.pos[2].z!=6.0 || p.life[0]!=6.0 || p.life[2]!=1.0 || p.life[3]!=99.0)return false;"
    "r=fill(p.life);return r==1 && p.life[0]==7.0 && p.life[1]==7.0 && p.life[2]==1.0 && p.life[3]==99.0;} "
    "const OK=verify();i64 main(){return 0;}";
  struct Parser parser; parser_init(&parser,source);
  struct Ast* program=parse_program(&parser); struct CompilerArena storage={0};
  assert(semantic_analyze(program,&storage));
  assert(program->function.program->globals->var_decl.value->comptime.bits==1);
  compiler_arena_dispose(&storage); parser_dispose(&parser);
  check_program("struct P alias P {f32 n;} void f(f32[2] n){n[1]+=1.0;} i64 main(){soa P[3] p;f(p.n);return 0;}", TRUE);
  check_program("void inner(i32[3] a){} void outer(i32[2] a){inner(a);} i64 main(){return 0;}", FALSE);
  check_program("i32 f(i32[2] a){a[0]+=1;return a[0];} global i32[2] A=0; i32 g(){return f(A);} const X=g();i64 main(){return 0;}", FALSE);
  check_program("i32 f(i32[2] a){a[0]+=1;return a[0];} i32 g(){persist i32[2] a=0;return f(a);} const X=g();i64 main(){return 0;}", FALSE);
  check_program("struct P alias P {f32 n;} void f(f32[4] n){} i64 main(){soa P[3] p;f(p.n);return 0;}", FALSE);
  check_program("struct P alias P {f32 n;} void f(i32[3] n){} i64 main(){soa P[3] p;f(p.n);return 0;}", FALSE);
  check_program("struct P alias P {f32 n;} void f(f32[3] n){} i64 main(){soa P[3] p;f(&p.n[0]);return 0;}", FALSE);
  check_program("i32 f(i32[2] a){a[2]=4;return 0;} i64 main(){return 0;}", FALSE);
  check_program("i32 f(i32[2] a,i32 i){a[i]=4;return 0;} i32 g(){i32[3] a=0;return f(a,2);} const X=g();i64 main(){return 0;}", FALSE);
  check_program("i32 f(i32[2] a){a[0]=4;return 0;} i32 g(){const i32[2] A={1,2};return f(A);} const X=g();i64 main(){return 0;}", FALSE);
  check_program("i32 f(i32[] a){return a[0];} i32 g(){i32[2] a=1;return f(a);} const X=g();i64 main(){return 0;}", FALSE);
  check_program("i32 f(i32* a){return a[0];} i32 g(){i32[2] a=1;return f(a);} const X=g();i64 main(){return 0;}", FALSE);
  check_program("i32 f(i32[2] a){return a[0];} i64 main(){i32[2] a=1;print(@comptime f(a));return 0;}", FALSE);
  check_program("struct P alias P {f32 n;} i64 main(){soa P[4] p;simd f32[4] v=vector_load_unaligned(p.n,4);vector_store_unaligned(p.n,v+1.0);return 0;}", TRUE);
  check_program("struct P alias P {f32 n;} i64 main(){soa P[3] p;simd f32[4] v=vector_load_unaligned(p.n,4);return 0;}", FALSE);
}

static void soa_records(void) {
  const char* source =
    "struct P alias P {vec3 v;i32 n;bool b;} "
    "P identity(P x){return x;} "
    "bool verify(){soa P[3] p; P x={vec3(1,2,3),7,true};p[1]=x; "
    "P y=identity(p[1]);p[2]=p[1];p[1].n+=3;p[1].v.xy=p[1].v.yx; "
    "p[1].v.z+=4.0; p[0]=p[0]; "
    "return y.n==7 && y.b && y.v.z==3.0 && p[2].n==7 && p[1].n==10 && "
    "p.v[1].x==2.0 && p[1].v.z==7.0 && !p[0].b;} "
    "const OK=verify();i64 main(){return 0;}";
  struct Parser parser; parser_init(&parser,source);
  struct Ast* program=parse_program(&parser); struct CompilerArena storage={0};
  assert(semantic_analyze(program,&storage));
  assert(program->function.program->globals->var_decl.value->comptime.bits==1);
  compiler_arena_dispose(&storage); parser_dispose(&parser);
  check_program("struct P alias P {i32 n;} i64 main(){soa P[3] p;P* x=&p[0];return 0;}", FALSE);
  check_program("struct P alias P {i32 n; void update(){n=4;}} i64 main(){soa P[3] p;p[0].update();return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} i64 main(){soa P[3] p;print(p[0].missing);return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} P fetch(i32 i){soa P[3] p;return p[i];} i64 main(){P x=fetch(0);return 0;}", TRUE);
  check_program("struct P alias P {i32 n;} i64 main(){soa P[3] p;i32* x=&p[0].n;*x=4;return 0;}", TRUE);
  check_program("struct P alias P {i32 n;} i64 main(){soa P[3] p;P x=p[3];return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} i64 main(){soa P[3] p;p[-1].n=4;return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} struct Q alias Q {i32 n;} i64 main(){soa P[3] p;Q x={1};p[0]=x;return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} i64 main(){soa P[3] p;P x={1};p[0]+=x;return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} i32 f(i32 i){soa P[3] p;P x=p[i];return x.n;} const X=f(3);i64 main(){return 0;}", FALSE);
}

static void soa_initialization(void) {
  const char* source =
    "struct P alias P {vec3 v;i32 n;bool b;} "
    "P make(i32[1] calls){calls[0]+=1;P x={vec3(1,2,3),calls[0],true};return x;} "
    "bool verify(){i32[1] calls=0;soa P[3] p=make(calls); "
    "P initial={vec3(7),9,false};soa P[3] q=initial; "
    "soa P[1] one={vec3(5),6,true}; "
    "P[3] a=initial;a[1].v=vec3(8);a[1].n=12;a[2].b=true;soa P[3] s=a; "
    "a[1].v=vec3(0);s[0].n=13;p[1].n=7; "
    "return calls[0]==1 && p[0].n==1 && p[2].n==1 && p[2].b && p[2].v.z==3.0 && "
    "q[2].n==9 && q[2].v.x==7.0 && !q[2].b && one[0].n==6 && one[0].b && "
    "s[0].n==13 && a[0].n==9 && s[1].v.x==8.0 && s[1].n==12 && s[2].b;} "
    "const OK=verify();i64 main(){return 0;}";
  struct Parser parser; parser_init(&parser,source);
  struct Ast* program=parse_program(&parser); struct CompilerArena storage={0};
  assert(semantic_analyze(program,&storage));
  assert(program->function.program->globals->var_decl.value->comptime.bits==1);
  compiler_arena_dispose(&storage); parser_dispose(&parser);
  check_program("struct P alias P {i32 n;} i64 main(){P[2] a={ {1},{2} };soa P[3] p=a;return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} i64 main(){P[4] a={ {1},{2},{3},{4} };soa P[3] p=a;return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} struct Q alias Q {i32 n;} i64 main(){Q[3] a={ {1},{2},{3} };soa P[3] p=a;return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} i64 main(){i32[3] a=1;soa P[3] p=a;return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} i64 main(){soa P[3] p=1;return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} i64 main(){soa P[3] p={1,2};return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} void f(P[] a){soa P[3] p=a;} i64 main(){return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} void f(P[3] a){soa P[3] p=a;} i64 main(){return 0;}", TRUE);
  check_program("struct P alias P {i32 n;} i64 main(){soa P[3] a={4};soa P[2] b=a[1];return 0;}", TRUE);
  check_program("struct P alias P {i32 n;} const P[3] A={{1},{2},{3}}; i64 main(){soa P[3] p=A;return 0;}", TRUE);
}

static void soa_conversion(void) {
  const char* source =
    "struct P alias P {vec3 v;i32 n;bool b;} "
    "bool verify(){P[3] a={{vec3(1,2,3),4,false},{vec3(5,6,7),8,true},{vec3(9,10,11),12,false}}; "
    "soa P[3] s=a;s[1].v.y+=10.0;s[2].n+=3;P[3] b=s; "
    "s[1].n=99;b[0].v=vec3(0);soa P[3] t=b;P[3] c=t; "
    "soa P[1] one={vec3(7),8,true};P[1] d=one; "
    "return b[1].v.y==16.0 && b[1].n==8 && b[1].b && b[2].n==15 && !b[2].b && "
    "s[0].v.x==1.0 && a[1].v.y==6.0 && c[0].v.x==0.0 && c[2].v.z==11.0 && "
    "d[0].v.z==7.0 && d[0].n==8 && d[0].b;} "
    "const OK=verify();i64 main(){return 0;}";
  struct Parser parser; parser_init(&parser,source);
  struct Ast* program=parse_program(&parser); struct CompilerArena storage={0};
  assert(semantic_analyze(program,&storage));
  assert(program->function.program->globals->var_decl.value->comptime.bits==1);
  compiler_arena_dispose(&storage); parser_dispose(&parser);
  check_program("struct P alias P {i32 n;} i64 main(){soa P[3] s;P[2] a=s;return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} i64 main(){soa P[3] s;P[4] a=s;return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} struct Q alias Q {i32 n;} i64 main(){soa P[3] s;Q[3] a=s;return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} i64 main(){soa P[3] s;i32[3] a=s;return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} i64 main(){soa P[3] s;P* a=s;return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} i64 main(){soa P[3] s;P[3] a={ {0},{0},{0} };a=s;return 0;}", TRUE);
  check_program("struct P alias P {i32 n;} i64 main(){soa P[3] s;persist P[3] a=s;return 0;}", FALSE);
}

static void soa_assignments(void) {
  const char* source =
    "struct P alias P {vec3 v;i32 n;bool b;} "
    "bool verify(){P[3] a={{vec3(1,2,3),4,false},{vec3(5,6,7),8,true},{vec3(9,10,11),12,false}}; "
    "const P[3] fixed={{vec3(2),1,true},{vec3(4),2,false},{vec3(6),3,true}}; "
    "soa P[3] s;P[3] out=a;s=a;s[1].v.y+=10.0;s[2].n+=3;out=s; "
    "s[1].n=99;out[0].v=vec3(0);soa P[3] t;t=s;t=t; "
    "bool first=out[1].v.y==16.0 && out[1].n==8 && out[1].b && out[2].n==15 && !out[2].b && "
    "s[0].v.x==1.0 && a[1].v.y==6.0 && t[1].n==99; "
    "for(i32 i=0;i<2;i++){s=fixed;out=s;s[0].n=99;} "
    "return first && out[0].v.x==2.0 && out[0].n==1 && out[0].b && out[2].n==3 && s[0].n==99;} "
    "const OK=verify();i64 main(){return 0;}";
  struct Parser parser; parser_init(&parser,source);
  struct Ast* program=parse_program(&parser); struct CompilerArena storage={0};
  assert(semantic_analyze(program,&storage));
  assert(program->function.program->globals->var_decl.value->comptime.bits==1);
  compiler_arena_dispose(&storage); parser_dispose(&parser);
  check_program("struct P alias P {i32 n;} void f(P[3] a){soa P[3] s;s=a;a=s;} i64 main(){return 0;}", TRUE);
  check_program("struct P alias P {i32 n;} i64 main(){soa P[3] s;P[2] a={{1},{2}};a=s;return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} i64 main(){soa P[3] s;P[2] a={{1},{2}};s=a;return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} struct Q alias Q {i32 n;} i64 main(){soa P[3] s;Q[3] a={{1},{2},{3}};a=s;return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} struct Q alias Q {i32 n;} i64 main(){soa P[3] s;Q[3] a={{1},{2},{3}};s=a;return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} i64 main(){soa P[3] s;const P[3] a={{1},{2},{3}};a=s;return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} void f(P[] a){soa P[3] s;s=a;} i64 main(){return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} void f(P[] a){soa P[3] s;a=s;} i64 main(){return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} i64 main(){soa P[3] s;P[3] a={{1},{2},{3}};s+=a;return 0;}", FALSE);
}

static void aosoa_storage(void) {
  const char* source =
    "struct P alias P {vec3 position;f32 life;bool active;} "
    "bool verify(){aosoa(4) P[5] p;aosoa(4) struct P[5] q;"
    "if(p.blocks[1].life[3]!=0.0 || p.blocks[0].position[2].z!=0.0 || p.blocks[1].active[0])return false;"
    "for(i32 b=0;b<2;b++){for(i32 l=0;l<4;l++){p.blocks[b].life[l]=(f32)(b*4+l);}}"
    "p.blocks[1].position[0]=vec3(1,2,3);p.blocks[1].position[0].y+=2.0;"
    "p.blocks[1].life[0]+=1.0;p.blocks[1].active[0]=true;q=p;"
    "q.blocks[1].life[0]=99.0;return p.blocks[1].life[0]==5.0 && q.blocks[1].life[0]==99.0 && "
    "q.blocks[1].position[0].y==4.0 && q.blocks[1].active[0];}"
    "const OK=verify();i64 main(){return 0;}";
  struct Parser parser; parser_init(&parser,source);
  struct Ast* program=parse_program(&parser); struct CompilerArena storage={0};
  assert(semantic_analyze(program,&storage));
  assert(program->function.program->globals->var_decl.value->comptime.bits==1);
  unsigned wrappers=0, blocks=0;
  for(struct StructDef* def=program->function.program->struct_defs;def;def=def->next) {
    if(struct_is_native_aosoa(def)) {
      wrappers++; assert(def->field_count==1 && def->fields[0].array_length==2);
    }
    if(strncmp(def->name,"$aoblock_",9)==0) {
      blocks++; assert(def->field_count==3);
      for(int i=0;i<3;i++) assert(def->fields[i].array_length==4);
    }
  }
  assert(wrappers==1 && blocks==1);
  compiler_arena_dispose(&storage); parser_dispose(&parser);
  check_program("struct P alias P {f32 x;} i64 main(){aosoa(4) P[5] p; print(p.blocks[2].x[0]);return 0;}", FALSE);
  check_program("struct P alias P {f32 x;} i64 main(){aosoa(4) P[5] p; print(p.blocks[1].x[4]);return 0;}", FALSE);
  check_program("struct P alias P {f32 x;} i64 main(){aosoa(4) P[5] p; print(p.blocks[-1].x[0]);return 0;}", FALSE);
  check_program("struct P alias P {f32 x;} i64 main(){aosoa(4) P[5] p; aosoa(4) P[6] q;p=q;return 0;}", FALSE);
  check_program("struct P alias P {f32 x;} i64 main(){aosoa(4) P[5] p; aosoa(8) P[5] q;p=q;return 0;}", TRUE);
  check_program("struct P alias P {f32 x;} i64 main(){aosoa(4) P[9223372036854775807] p;return 0;}", FALSE);
  check_program("struct P alias P {f32 x;} global aosoa(4) P[5] p;i64 main(){return 0;}", FALSE);
  check_program("struct P alias P {f32 x;} i64 main(){persist aosoa(4) P[5] p;return 0;}", FALSE);
  check_program("struct P alias P {f32 x;} i64 main(){aosoa(1) P[1] p; aosoa(64) P[1] q; p.blocks[0].x[0]=1.0;q.blocks[0].x[63]=2.0;return 0;}", TRUE);
  check_program("struct P alias P {f32 x;} i64 main(){aosoa(4) P[5] p; f32* a=&p.blocks[1].x[0];print(size(p));print(size(p.blocks[0]));return 0;}", TRUE);
  check_program("i32 aosoa(i32 n){return n;} i64 main(){print(aosoa(4));return 0;}", TRUE);
}

static void aosoa_logical(void) {
  const char* source =
    "struct P alias P {vec3 pos;f32 life;bool active;i32 id;} "
    "i32 next(i32[1] calls){calls[0]+=1;return 4;} "
    "bool verify(){aosoa(4) P[5] p;i32[1] calls=0;"
    "for(i32 i=0;i<5;i++){p.pos[i]=vec3(i);p.life[i]=(f32)i;p.id[i]=i;}"
    "p.life[next(calls)]+=2.0;p.pos[next(calls)].y+=3.0;"
    "p.pos[next(calls)].xy=p.pos[4].yx;p.active[4]=true;"
    "p.blocks[1].id[1]=99;p.blocks[1].id[0]=10;"
    "aosoa(1) P[2] narrow;narrow.id[1]=11;"
    "aosoa(64) P[65] wide;wide.id[63]=12;wide.id[64]=13;"
    "return calls[0]==3 && p.blocks[1].life[0]==6.0 && p.pos[4].x==7.0 && "
    "p.pos[4][1]==4.0 && p.active[4] && p.id[3]==3 && p.id[4]==10 && "
    "p.blocks[1].id[1]==99 && narrow.blocks[1].id[0]==11 && "
    "wide.blocks[0].id[63]==12 && wide.blocks[1].id[0]==13;}"
    "const OK=verify();i64 main(){return 0;}";
  struct Parser parser; parser_init(&parser,source);
  struct Ast* program=parse_program(&parser); struct CompilerArena storage={0};
  assert(semantic_analyze(program,&storage));
  assert(program->function.program->globals->var_decl.value->comptime.bits==1);
  compiler_arena_dispose(&storage); parser_dispose(&parser);
  check_program("struct P alias P {f32 x;} i64 main(){aosoa(4) P[5] p;print(p.x[5]);return 0;}", FALSE);
  check_program("struct P alias P {f32 x;} i64 main(){aosoa(4) P[5] p;p.x[-1]=0.0;return 0;}", FALSE);
  check_program("struct P alias P {f32 x;} i64 main(){aosoa(4) P[5] p;print(p.x[1.0]);return 0;}", FALSE);
  check_program("struct P alias P {f32 x;} i64 main(){aosoa(4) P[5] p;print(p.missing[0]);return 0;}", FALSE);
  check_program("struct P alias P {f32 x;} void use(f32[5] x){} i64 main(){aosoa(4) P[5] p;use(p.x);return 0;}", FALSE);
  check_program("struct P alias P {f32 x;} i64 main(){aosoa(4) P[5] p;f32* q=p.x;return 0;}", FALSE);
  check_program("struct P alias P {f32 x;} i64 main(){aosoa(4) P[5] p;print(size(p.x));return 0;}", FALSE);
  check_program("struct P alias P {f32 x;} f32 bad(i32 i){aosoa(4) P[5] p;return p.x[i];} const BAD=bad(5);i64 main(){return 0;}", FALSE);
  check_program("struct P alias P {f32 x;} i32 bad(i32 i){aosoa(4) P[5] p;p.x[i]=1.0;return 0;} const BAD=bad(-1);i64 main(){return 0;}", FALSE);
  check_program("struct P alias P {bool active;f32 x;} i64 main(){aosoa(4) P[5] p;bool* b=&p.active[4];f32* x=&p.x[4];*b=true;*x=1.0;print(size(p.x[4]));return 0;}", TRUE);
  check_program("struct P alias P {i32 blocks;} i64 main(){aosoa(4) P[5] p;p.blocks[1].blocks[0]=42;return 0;}", TRUE);
}

static void aosoa_records(void) {
  const char* source =
    "struct P alias P {vec3 v;i32 n;bool b;i32 blocks;} "
    "P identity(P x){return x;} "
    "i32 next(i32[1] calls){calls[0]+=1;return 4;} "
    "bool verify(){aosoa(4) P[5] p;i32[1] calls=0; P x={vec3(1,2,3),7,true,12};"
    "p.blocks[1].n[1]=99;p[next(calls)]=x;P y=identity(p[next(calls)]);"
    "p[3]=p[4];p[next(calls)].n+=3;p[4].v.xy=p[4].v.yx;"
    "p[4].v.z+=4.0;p[4].blocks+=1;p[4]=p[4];P zero=p[0];"
    "aosoa(1) P[2] narrow;narrow[1]=x;aosoa(64) P[65] wide;wide[64]=x;"
    "return calls[0]==3 && y.n==7 && y.b && y.v.z==3.0 && y.blocks==12 && "
    "p[3].n==7 && p[4].n==10 && p.v[4].x==2.0 && p[4].v.z==7.0 && "
    "p[4].blocks==13 && p.blocks[1].blocks[0]==13 && p.blocks[1].n[1]==99 && "
    "!zero.b && zero.n==0 && narrow[1].n==7 && wide[64].n==7;} "
    "const OK=verify();i64 main(){return 0;}";
  struct Parser parser; parser_init(&parser,source);
  struct Ast* program=parse_program(&parser); struct CompilerArena storage={0};
  assert(semantic_analyze(program,&storage));
  assert(program->function.program->globals->var_decl.value->comptime.bits==1);
  compiler_arena_dispose(&storage); parser_dispose(&parser);
  check_program("struct P alias P {i32 n;} i64 main(){aosoa(4) P[5] p;P* x=&p[4];return 0;}", FALSE);
  check_program("struct P alias P {i32 n; void update(){n=4;}} i64 main(){aosoa(4) P[5] p;p[4].update();return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} i64 main(){aosoa(4) P[5] p;print(p[0].missing);return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} P fetch(i32 i){aosoa(4) P[5] p;return p[i];} i64 main(){P x=fetch(4);return 0;}", TRUE);
  check_program("struct P alias P {i32 n;bool b;} i64 main(){aosoa(4) P[5] p;i32* x=&p[4].n;bool* b=&p[4].b;*x=4;*b=true;return 0;}", TRUE);
  check_program("struct P alias P {i32 n;} i64 main(){aosoa(4) P[5] p;P x=p[5];return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} i64 main(){aosoa(4) P[5] p;p[-1].n=4;return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} struct Q alias Q {i32 n;} i64 main(){aosoa(4) P[5] p;Q x={1};p[4]=x;return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} i64 main(){aosoa(4) P[5] p;P x={1};p[4]+=x;return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} i32 f(i32 i){aosoa(4) P[5] p;P x=p[i];return x.n;} const X=f(5);i64 main(){return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} i32 f(i32 i){aosoa(4) P[5] p;P x={1};p[i]=x;return 0;} const X=f(-1);i64 main(){return 0;}", FALSE);
}

static void aosoa_initialization(void) {
  const char* source =
    "struct P alias P {vec3 v;i32 n;bool b;} "
    "P make(i32[1] calls){calls[0]+=1;P x={vec3(1,2,3),calls[0],true};return x;} "
    "bool verify(){i32[1] calls=0;aosoa(4) P[5] p=make(calls); "
    "P initial={vec3(7),9,true};aosoa(2) P[3] q=initial; "
    "aosoa(1) P[2] narrow={vec3(5),6,true};aosoa(64) P[65] wide={vec3(8),12,true}; "
    "aosoa(4) P[3] from_record=p[4];aosoa(4) P[8] exact={vec3(2),3,true}; "
    "initial.n=99;p[1].n=77;from_record[1].n=4; "
    "return calls[0]==1 && p[0].n==1 && p[4].n==1 && p[4].b && p[4].v.z==3.0 && "
    "p.blocks[1].n[1]==0 && !p.blocks[1].b[3] && p.blocks[1].v[2].z==0.0 && "
    "q[2].n==9 && q[2].v.x==7.0 && q[2].b && q.blocks[1].n[1]==0 && "
    "narrow[1].n==6 && wide[63].n==12 && wide[64].n==12 && wide.blocks[1].n[63]==0 && "
    "!wide.blocks[1].b[63] && from_record[2].n==1 && exact[7].n==3 && exact[7].b;} "
    "const OK=verify();i64 main(){return 0;}";
  struct Parser parser; parser_init(&parser,source);
  struct Ast* program=parse_program(&parser); struct CompilerArena storage={0};
  assert(semantic_analyze(program,&storage));
  assert(program->function.program->globals->var_decl.value->comptime.bits==1);
  compiler_arena_dispose(&storage); parser_dispose(&parser);
  check_program("struct P alias P {i32 n;} const P INITIAL={7};i64 main(){aosoa(4) P[5] p=INITIAL;return 0;}", TRUE);
  check_program("struct P alias P {i32 n;} i64 main(){soa P[3] s={7};aosoa(4) P[5] p=s[2];return 0;}", TRUE);
  check_program("struct P alias P {i32 n;} struct Q alias Q {i32 n;} i64 main(){Q q={7};aosoa(4) P[5] p=q;return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} i64 main(){aosoa(4) P[5] p=7;return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} i64 main(){aosoa(4) P[5] p={1,2};return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} i64 main(){P seed={7};P[5] a=seed;aosoa(4) P[5] p=a;return 0;}", TRUE);
  check_program("struct P alias P {i32 n;} i64 main(){aosoa(4) P[5] q={7};aosoa(4) P[5] p=q;return 0;}", TRUE);
  check_program("struct P alias P {i32 n;} i64 main(){persist aosoa(4) P[5] p={7};return 0;}", FALSE);
}

static void aosoa_conversion(void) {
  const char* source =
    "struct Particle alias Particle {\n"
    "  vec3 position;\n"
    "  i32 lifetime;\n"
    "  bool active;\n"
    "}\n"
    "\n"
    "const Particle[5] SEEDS = {{vec3(1), 1, true}, {vec3(2), 2, false}, {vec3(3), 3, true}, {vec3(4), 4, false}, {vec3(5), 5, true}};\n"
    "\n"
    "bool verify() {\n"
    "  Particle seed = {vec3(0), 0, false};\n"
    "  Particle[5] aos = seed;\n"
    "  for (i32 i = 0; i < 5; i++) {\n"
    "    aos[i] = SEEDS[i];\n"
    "  }\n"
    "  aosoa(4) Particle[5] blocked = aos;\n"
    "  blocked.blocks[1].lifetime[3] = 123;\n"
    "  blocked.blocks[1].position[2] = vec3(99);\n"
    "  blocked.blocks[1].active[1] = true;\n"
    "  soa Particle[5] columns = blocked;\n"
    "  aosoa(2) Particle[5] narrower = columns;\n"
    "  aosoa(64) Particle[5] wider = blocked;\n"
    "  aosoa(4) Particle[5] same = blocked;\n"
    "  soa Particle[5] column_copy = columns;\n"
    "  Particle[5] result = narrower;\n"
    "  aosoa(1) Particle[5] constants = SEEDS;\n"
    "  blocked[0].lifetime = 999;\n"
    "  columns[1].position = vec3(77);\n"
    "  narrower[2].active = false;\n"
    "  for (i32 i = 0; i < 5; i++) {\n"
    "    if (result[i].lifetime != aos[i].lifetime || result[i].position.z != aos[i].position.z || result[i].active != aos[i].active) return false;\n"
    "    if (wider[i].lifetime != aos[i].lifetime || same[i].position.x != aos[i].position.x || column_copy[i].position.y != aos[i].position.y || constants[i].active != aos[i].active) return false;\n"
    "  }\n"
    "  return wider.blocks[0].lifetime[63] == 0 && same.blocks[1].lifetime[3] == 0 && same.blocks[1].position[2].x == 0.0 && !same.blocks[1].active[1] && narrower.blocks[2].lifetime[1] == 0 && aos[0].lifetime == 1 && result[2].active;\n"
    "}\n"
    "\n"
    "bool borrowed(Particle[5] input) {\n"
    "  aosoa(4) Particle[5] blocked = input;\n"
    "  return blocked[4].lifetime == input[4].lifetime;\n"
    "}\n"
    "\n"
    "const OK = verify();\n"
    "i64 main() {\n"
    "  Particle[5] source = SEEDS;\n"
    "  if (!OK || !verify() || !borrowed(source)) return 1;\n"
    "  print(42);\n"
    "  return 0;\n"
    "}\n";
  struct Parser parser; parser_init(&parser,source);
  struct Ast* program=parse_program(&parser); struct CompilerArena storage={0};
  assert(semantic_analyze(program,&storage));
  struct Ast* verified = program->function.program->globals;
  while (verified && strcmp(verified->var_decl.name, "OK") != 0) verified = verified->storage_next;
  assert(verified && verified->var_decl.value->comptime.bits==1);
  compiler_arena_dispose(&storage); parser_dispose(&parser);
  check_program("struct P alias P {i32 n;} i64 main(){P seed={0};P[4] a=seed;aosoa(4) P[5] b=a;return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} i64 main(){soa P[4] a;aosoa(4) P[5] b=a;return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} i64 main(){aosoa(4) P[4] a;soa P[5] b=a;return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} i64 main(){aosoa(4) P[5] a;aosoa(8) P[8] b=a;return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} i64 main(){aosoa(4) P[5] a;P[8] b=a;return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} struct Q alias Q {i32 n;} i64 main(){aosoa(4) P[5] a;aosoa(8) Q[5] b=a;return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} struct Q alias Q {i32 n;} i64 main(){soa Q[5] a;aosoa(4) P[5] b=a;return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} struct Q alias Q {i32 n;} i64 main(){aosoa(4) P[5] a;Q[5] b=a;return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} i64 main(){P seed={0};P[5] a=seed;P* ptr=&a[0];aosoa(4) P[5] b=ptr;return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} i64 main(){aosoa(4) P[5] a;persist P[5] b=a;return 0;}", FALSE);
}

static void aosoa_assignments(void) {
  const char* source =
    "struct Particle alias Particle {\n"
    "  vec3 position;\n"
    "  i32 lifetime;\n"
    "  bool active;\n"
    "}\n"
    "\n"
    "const Particle[5] SEEDS = {{vec3(1), 1, true}, {vec3(2), 2, false}, {vec3(3), 3, true}, {vec3(4), 4, false}, {vec3(5), 5, true}};\n"
    "\n"
    "bool verify() {\n"
    "  Particle[5] original = SEEDS;\n"
    "  Particle[5] result = SEEDS;\n"
    "  soa Particle[5] columns;\n"
    "  aosoa(4) Particle[5] narrow;\n"
    "  aosoa(8) Particle[5] wide;\n"
    "  aosoa(4) Particle[5] physical;\n"
    "  aosoa(1) Particle[5] single;\n"
    "  aosoa(64) Particle[5] large;\n"
    "  for (i32 cycle = 0; cycle < 2; cycle++) {\n"
    "    narrow.blocks[1].lifetime[3] = 99;\n"
    "    narrow = original;\n"
    "    if (narrow.blocks[1].lifetime[3] != 0) return false;\n"
    "    narrow[4].position.y += 10.0;\n"
    "    narrow.blocks[1].lifetime[3] = 123;\n"
    "    narrow.blocks[1].active[2] = true;\n"
    "    physical = narrow;\n"
    "    physical = physical;\n"
    "    if (physical.blocks[1].lifetime[3] != 123 || !physical.blocks[1].active[2]) return false;\n"
    "    wide.blocks[0].lifetime[7] = 77;\n"
    "    wide.blocks[0].active[6] = true;\n"
    "    wide = narrow;\n"
    "    if (wide.blocks[0].lifetime[7] != 0 || wide.blocks[0].active[6]) return false;\n"
    "    columns = wide;\n"
    "    single = columns;\n"
    "    large = single;\n"
    "    result = large;\n"
    "    for (i32 i = 0; i < 5; i++) {\n"
    "      if (result[i].lifetime != original[i].lifetime || result[i].active != original[i].active || result[i].position.x != original[i].position.x) return false;\n"
    "    }\n"
    "    if (result[4].position.y != 15.0 || large.blocks[0].lifetime[63] != 0 || narrow.blocks[1].lifetime[3] != 123) return false;\n"
    "    columns[4].lifetime = 55;\n"
    "    if (result[4].lifetime != 5 || single[4].lifetime != 5) return false;\n"
    "    narrow = columns;\n"
    "    if (narrow[4].lifetime != 55 || narrow.blocks[1].lifetime[3] != 0) return false;\n"
    "    wide = SEEDS;\n"
    "    if (wide[4].position.y != 5.0 || wide[4].lifetime != 5) return false;\n"
    "  }\n"
    "  return original[4].position.y == 5.0 && original[4].lifetime == 5;\n"
    "}\n"
    "\n"
    "void borrowed(Particle[5] values) {\n"
    "  aosoa(4) Particle[5] blocked;\n"
    "  blocked = values;\n"
    "  blocked[4].lifetime += 10;\n"
    "  values = blocked;\n"
    "}\n"
    "\n"
    "const OK = verify();\n"
    "i64 main() {\n"
    "  Particle[5] input = SEEDS;\n"
    "  borrowed(input);\n"
    "  if (!OK || !verify() || input[4].lifetime != 15 || input[0].lifetime != 1) return 1;\n"
    "  print(42);\n"
    "  return 0;\n"
    "}\n";
  struct Parser parser; parser_init(&parser,source);
  struct Ast* program=parse_program(&parser); struct CompilerArena storage={0};
  assert(semantic_analyze(program,&storage));
  struct Ast* verified = program->function.program->globals;
  while (verified && (verified->kind != AST_CONST_DECL || strcmp(verified->var_decl.name, "OK") != 0)) verified = verified->storage_next;
  assert(verified && verified->var_decl.value->comptime.bits==1);
  compiler_arena_dispose(&storage); parser_dispose(&parser);
  check_program("struct P alias P {i32 n;} i64 main(){P seed={0};P[4] a=seed;aosoa(4) P[5] b;b=a;return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} i64 main(){soa P[4] a;aosoa(4) P[5] b;b=a;return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} i64 main(){aosoa(4) P[4] a;soa P[5] b;b=a;return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} i64 main(){aosoa(4) P[5] a;aosoa(8) P[8] b;b=a;return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} i64 main(){P seed={0};aosoa(4) P[5] a;P[8] b=seed;b=a;return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} struct Q alias Q {i32 n;} i64 main(){aosoa(4) P[5] a;aosoa(8) Q[5] b;b=a;return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} struct Q alias Q {i32 n;} i64 main(){soa Q[5] a;aosoa(4) P[5] b;b=a;return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} struct Q alias Q {i32 n;} i64 main(){Q seed={0};aosoa(4) P[5] a;Q[5] b=seed;b=a;return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} void f(P[] a){aosoa(4) P[5] b;b=a;} i64 main(){return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} void f(P[] a){aosoa(4) P[5] b;a=b;} i64 main(){return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} i64 main(){aosoa(4) P[2] a;const P[2] b={{1},{2}};b=a;return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} i64 main(){aosoa(4) P[5] a;aosoa(8) P[5] b;b+=a;return 0;}", FALSE);
}

static void aosoa_components(void) {
  const char* source =
    "struct P alias P {vec3 pos;vec3 vel;dvec2 uv;ivec4 ids;f32 life;bool active;} "
    "bool bump(f32[4] values){values[0]+=2.0;return true;} "
    "bool verify(){aosoa_components(4) P[5] p;"
    "if(p.blocks[1].pos.x[3]!=0.0 || p.blocks[1].active[3])return false;"
    "for(i32 b=0;b<2;b++){for(i32 l=0;l<4;l++){p.blocks[b].pos.x[l]=(f32)(b*4+l);}}"
    "p.blocks[1].pos.y[0]=6.0;p.blocks[1].vel.z[0]=7.0;p.blocks[1].uv.y[0]=8.0;"
    "p.blocks[1].ids.w[0]=9;p.blocks[1].active[0]=true;p.blocks[1].life[0]=3.0;"
    "if(!bump(p.blocks[1].pos.x))return false;"
    "aosoa_components(4) struct P[5] q=p;q.blocks[1].pos.x[0]=99.0;"
    "q=p;q.blocks[1].pos.x[0]+=1.0;"
    "aosoa_components(1) P[1] single;single.blocks[0].vel.x[0]=11.0;"
    "aosoa_components(64) P[1] wide;wide.blocks[0].ids.w[63]=12;"
    "return p.blocks[1].pos.x[0]==6.0 && q.blocks[1].pos.x[0]==7.0 && "
    "q.blocks[1].pos.y[0]==6.0 && q.blocks[1].vel.z[0]==7.0 && q.blocks[1].uv.y[0]==8.0 && "
    "q.blocks[1].ids.w[0]==9 && q.blocks[1].active[0] && q.blocks[1].life[0]==3.0 && "
    "q.blocks[1].pos.x[3]==7.0 && single.blocks[0].vel.x[0]==11.0 && wide.blocks[0].ids.w[63]==12;}"
    "const OK=verify();i64 main(){return 0;}";
  struct Parser parser; parser_init(&parser,source);
  struct Ast* program=parse_program(&parser); struct CompilerArena storage={0};
  assert(semantic_analyze(program,&storage));
  assert(program->function.program->globals->var_decl.value->comptime.bits==1);
  unsigned wrappers=0, blocks=0, columns=0;
  for(struct StructDef* def=program->function.program->struct_defs;def;def=def->next) {
    if(struct_is_component_aosoa(def)) {
      wrappers++; assert(def->field_count==1 && def->fields[0].type==TYPE_STRUCT);
      assert(struct_is_split_layout(def));
    }
    if(strncmp(def->name,"$aocblock_",10)==0) {
      blocks++; assert(def->field_count==6);
      assert(def->fields[0].type==TYPE_STRUCT && def->fields[0].array_length==0);
      assert(strcmp(def->fields[0].struct_name,def->fields[1].struct_name)==0);
      assert(def->fields[4].type==TYPE_R32 && def->fields[4].array_length>0);
    }
    if(strncmp(def->name,"$aocfield_",10)==0) {
      columns++; assert(def->field_count>=2 && def->field_count<=4);
      for(int i=0;i<def->field_count;i++) {
        assert(type_is_numeric(def->fields[i].type) && !type_is_vector(def->fields[i].type));
        assert(def->fields[i].array_length==def->fields[0].array_length);
      }
    }
  }
  assert(wrappers==3 && blocks==3 && columns==9);
  compiler_arena_dispose(&storage); parser_dispose(&parser);
  check_program("struct P alias P {vec3 pos;} i64 main(){aosoa_components(4) P[5] p;print(p.blocks[2].pos.x[0]);return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} i64 main(){aosoa_components(4) P[5] p;print(p.blocks[1].pos.x[4]);return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} i64 main(){aosoa_components(4) P[5] p;print(p.blocks[0].pos.w[0]);return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} i64 main(){aosoa_components(4) P[5] p;print(p.pos[0].x);return 0;}", TRUE);
  check_program("struct P alias P {vec3 pos;} i64 main(){aosoa_components(4) P[5] p;P r=p[0];return 0;}", TRUE);
  check_program("struct P alias P {vec3 pos;} i64 main(){aosoa_components(4) P[5] p;aosoa(4) P[5] q;p=q;return 0;}", TRUE);
  check_program("struct P alias P {vec3 pos;} i64 main(){aosoa_components(4) P[5] p;aosoa_components(8) P[5] q;p=q;return 0;}", TRUE);
  check_program("struct P alias P {vec3 pos;} i64 main(){aosoa_components(4) P[5] p={vec3(1)};return 0;}", TRUE);
  check_program("struct P alias P {vec3 pos;} i64 main(){aosoa_components(4) P[9223372036854775807] p;return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} i64 main(){persist aosoa_components(4) P[5] p;return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} global aosoa_components(4) P[5] p;i64 main(){return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} i64 main(){aosoa_components(4) P[5] p; f32* ptr=&p.blocks[1].pos.x[0];print(size(p));print(size(p.blocks[0].pos.x));return 0;}", TRUE);
  check_program("i32 aosoa_components(i32 n){return n;} i64 main(){print(aosoa_components(4));return 0;}", TRUE);
}

static void aosoa_component_logical(void) {
  const char* source =
    "struct P alias P {vec3 pos;f32 life;dvec2 uv;ivec4 ids;bool active;}\n"
    "i32 next(i32[1] calls){calls[0]+=1;return 4;}\n"
    "bool verify(){\n"
    "  aosoa_components(4) P[5] p;\n"
    "  i32[1] calls=0;\n"
    "  for(i32 i=0;i<5;i++) {p.pos.x[i]=(f32)i;p.pos.z[i]=(f32)(i+10);p.life[i]=(f32)i;p.ids.w[i]=i;}\n"
    "  p.pos.y[next(calls)]=7.0;\n"
    "  p.pos.x[next(calls)]+=3.0;\n"
    "  p.life[next(calls)]+=2.0;\n"
    "  p.uv.y[4]=8.0;p.ids.w[4]+=9;p.active[4]=true;\n"
    "  p.blocks[1].pos.z[1]=99.0;\n"
    "  aosoa_components(1) P[2] narrow;narrow.pos.y[1]=11.0;\n"
    "  aosoa_components(64) P[65] wide;wide.uv.y[63]=12.0;wide.uv.y[64]=13.0;\n"
    "  return calls[0]==3 && p.pos.x[3]==3.0 && p.pos.x[4]==7.0 && p.pos.y[4]==7.0 &&\n"
    "    p.pos.z[4]==14.0 && p.blocks[1].pos.x[0]==7.0 && p.blocks[1].pos.z[1]==99.0 &&\n"
    "    p.blocks[1].life[0]==6.0 && p.uv.y[4]==8.0 && p.blocks[1].uv.y[0]==8.0 &&\n"
    "    p.ids.w[4]==13 && p.active[4] && narrow.blocks[1].pos.y[0]==11.0 &&\n"
    "    wide.blocks[0].uv.y[63]==12.0 && wide.blocks[1].uv.y[0]==13.0;\n"
    "}\n"
    "const OK=verify();\n"
    "i64 main(){\n"
    "  if(!OK || !verify())return 1;\n"
    "  aosoa_components(4) P[5] p;\n"
    "  f32* x=&p.pos.x[4];bool* active=&p.active[4];\n"
    "  *x=2.0;*active=true;\n"
    "  if(p.blocks[1].pos.x[0]!=2.0 || !p.blocks[1].active[0])return 2;\n"
    "  print(42);return 0;\n"
    "}\n";
  struct Parser parser; parser_init(&parser,source);
  struct Ast* program=parse_program(&parser); struct CompilerArena storage={0};
  assert(semantic_analyze(program,&storage));
  assert(program->function.program->globals->var_decl.value->comptime.bits==1);
  compiler_arena_dispose(&storage); parser_dispose(&parser);
  check_program("struct P alias P {vec3 pos;} i64 main(){aosoa_components(4) P[5] p;print(p.pos.x[5]);return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} i64 main(){aosoa_components(4) P[5] p;p.pos.x[-1]=1.0;return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} i64 main(){aosoa_components(4) P[5] p;print(p.pos.w[0]);return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} i64 main(){aosoa_components(4) P[5] p;print(p.pos.xy[0]);return 0;}", FALSE);
  check_program("struct P alias P {f32 life;} i64 main(){aosoa_components(4) P[5] p;print(p.life.x[0]);return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} i64 main(){aosoa_components(4) P[5] p;print(p.missing.x[0]);return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} i64 main(){aosoa_components(4) P[5] p;print(p.pos.x[1.0]);return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} void use(f32[5] a){} i64 main(){aosoa_components(4) P[5] p;use(p.pos.x);return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} i64 main(){aosoa_components(4) P[5] p;f32* a=p.pos.x;return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} i64 main(){aosoa_components(4) P[5] p;print(size(p.pos.x));return 0;}", FALSE);
  check_program("struct P alias P {f32 life;} i64 main(){aosoa_components(4) P[5] p;f32* a=p.life;return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} f32 bad(i32 i){aosoa_components(4) P[5] p;return p.pos.x[i];} const BAD=bad(5);i64 main(){return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} i32 bad(i32 i){aosoa_components(4) P[5] p;p.pos.x[i]=1.0;return 0;} const BAD=bad(-1);i64 main(){return 0;}", FALSE);
  check_program("struct P alias P {f32 life;} i64 main(){aosoa_components(4) P[5] p;p.life[4]+=1.0;return 0;}", TRUE);
  check_program("struct P alias P {vec3 blocks;} i64 main(){aosoa_components(4) P[5] p;p.blocks[1].blocks.x[0]=1.0;return 0;}", TRUE);
}

static void aosoa_component_vectors(void) {
  const char* source =
    "struct P alias P {f32 life;vec3 pos;dvec2 uv;ivec4 ids;}\n"
    "i32 next(i32[1] calls){calls[0]+=1;return 4;}\n"
    "vec3 twice(vec3 v){return v*2.0;}\n"
    "bool verify(){\n"
    "  aosoa_components(4) P[5] p;\n"
    "  i32[1] calls=0;\n"
    "  for(i32 i=0;i<5;i++){p.pos[i]=vec3(i,i+1,i+2);p.life[i]=(f32)i;}\n"
    "  vec3 a=p.pos[next(calls)];\n"
    "  p.pos[next(calls)]=twice(a);\n"
    "  p.pos[next(calls)]+=vec3(1,2,3);\n"
    "  p.pos[next(calls)].y+=2.0;\n"
    "  p.pos[next(calls)].xz=p.pos[4].zx;\n"
    "  p.pos[next(calls)].xy+=vec2(1,2);\n"
    "  p.pos[4].r+=2.0;\n"
    "  p.uv[4]=dvec2(3,4);p.uv[4]*=2.0;\n"
    "  p.ids[4]=ivec4(1,2,3,4);p.ids[4]<<=1;\n"
    "  p.blocks[1].pos.z[1]=99.0;\n"
    "  p.pos[0]=p.pos[4];\n"
    "  p.pos[4]=p.pos[4];\n"
    "  i32 lane=2;\n"
    "  aosoa_components(1) P[2] narrow;narrow.pos[1]=vec3(1,2,3);\n"
    "  aosoa_components(64) P[65] wide;wide.pos[64]=vec3(4,5,6);\n"
    "  return calls[0]==6 && a.x==4.0 && a.y==5.0 && a.z==6.0 &&\n"
    "    p.pos[4].x==18.0 && p.pos[4].y==16.0 && p.pos[4][lane]==9.0 &&\n"
    "    p.pos[0].x==18.0 && p.pos[4].zy.x==9.0 && p.pos.x[4]==18.0 &&\n"
    "    p.blocks[1].pos.y[0]==16.0 && p.blocks[1].pos.z[1]==99.0 &&\n"
    "    p.uv[4].x==6.0 && p.uv[4].y==8.0 && p.ids[4].w==8 && p.life[4]==4.0 &&\n"
    "    narrow.pos[1].z==3.0 && wide.pos[64].y==5.0;\n"
    "}\n"
    "const OK=verify();\n"
    "i64 main(){\n"
    "  if(!OK || !verify())return 1;\n"
    "  aosoa_components(4) P[5] p;\n"
    "  f32* y=&p.pos[4].y;*y=7.0;\n"
    "  if(p.pos[4].y!=7.0 || p.blocks[1].pos.y[0]!=7.0)return 2;\n"
    "  print(42);return 0;\n"
    "}\n";
  struct Parser parser; parser_init(&parser,source);
  struct Ast* program=parse_program(&parser); struct CompilerArena storage={0};
  assert(semantic_analyze(program,&storage));
  assert(program->function.program->globals->var_decl.value->comptime.bits==1);
  compiler_arena_dispose(&storage); parser_dispose(&parser);
  check_program("struct P alias P {vec3 pos;} i64 main(){aosoa_components(4) P[5] p;vec3 a=p.pos[5];return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} i64 main(){aosoa_components(4) P[5] p;p.pos[-1]=vec3(0);return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} i64 main(){aosoa_components(4) P[5] p;vec3* a=&p.pos[0];return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} i64 main(){aosoa_components(4) P[5] p;p.pos[0]=dvec3(1);return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} i64 main(){aosoa_components(4) P[5] p;p.pos[0].xx=vec2(1);return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} i64 main(){aosoa_components(4) P[5] p;p.pos[0].w=1.0;return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} i64 main(){aosoa_components(4) P[5] p;p.pos[0][1]=1.0;return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} i64 main(){aosoa_components(4) P[5] p;f32* a=&p.pos[0][1];return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} i64 main(){aosoa_components(4) P[5] p;vec3* a=p.pos;return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} i64 main(){aosoa_components(4) P[5] p;p.pos[0].xy=vec2(1);return 0;}", TRUE);
  check_program("struct P alias P {vec3 pos;} i64 main(){aosoa_components(4) P[5] p;p.pos[0].z+=1.0;return 0;}", TRUE);
  check_program("struct P alias P {vec3 pos;} i64 main(){aosoa_components(4) P[5] p;f32 x=p.pos[0][1];return 0;}", TRUE);
  check_program("struct P alias P {vec3 pos;} i64 main(){aosoa_components(4) P[5] p;vec3 a=p.pos[0];p.pos[1]=a;return 0;}", TRUE);
  check_program("struct P alias P {vec3 pos;} i64 main(){aosoa_components(4) P[5] p;f32* x=&p.pos[0].y;return 0;}", TRUE);
  check_program("struct P alias P {vec3 pos;} vec3 get(i32 i){aosoa_components(4) P[5] p;return p.pos[i];} const BAD=get(5);i64 main(){return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} i32 put(i32 i){aosoa_components(4) P[5] p;p.pos[i]=vec3(1);return 0;} const BAD=put(-1);i64 main(){return 0;}", FALSE);
}

static void aosoa_component_records(void) {
  const char* source =
    "struct P alias P {vec3 pos;i32 n;dvec2 uv;bool active;ivec4 blocks;}\n"
    "P identity(P p){return p;}\n"
    "i32 next(i32[1] calls){calls[0]+=1;return 4;}\n"
    "bool verify(){\n"
    "  aosoa_components(4) P[5] p;\n"
    "  i32[1] calls=0;\n"
    "  P x={vec3(1,2,3),7,dvec2(4,5),true,ivec4(1,2,3,4)};\n"
    "  p.blocks[1].pos.x[1]=99.0;\n"
    "  p[next(calls)]=x;\n"
    "  P y=identity(p[next(calls)]);\n"
    "  p[3]=p[4];\n"
    "  p[next(calls)].pos+=vec3(2,3,4);\n"
    "  p[next(calls)].pos.y+=1.0;\n"
    "  p[4].pos.xz=p[4].pos.zx;\n"
    "  p[4].blocks.w+=2;\n"
    "  p[4].blocks.xy=ivec2(8,9);\n"
    "  p[4].n+=3;\n"
    "  p[4].uv*=2.0;\n"
    "  p[4]=p[4];\n"
    "  P zero=p[0];\n"
    "  aosoa_components(1) P[2] narrow;narrow[1]=x;\n"
    "  aosoa_components(64) P[65] wide;wide[64]=x;\n"
    "  return calls[0]==4 && y.n==7 && y.active && y.pos.z==3.0 && y.blocks.w==4 &&\n"
    "    p[3].n==7 && p[3].pos.x==1.0 && p[4].n==10 && p[4].pos.x==7.0 &&\n"
    "    p[4].pos.y==6.0 && p[4].pos.z==3.0 && p[4].blocks.w==6 &&\n"
    "    p[4].blocks.x==8 && p[4].blocks.y==9 && p[4].uv.y==10.0 &&\n"
    "    p.blocks[1].pos.x[1]==99.0 && p.blocks[1].blocks.w[0]==6 &&\n"
    "    !zero.active && zero.n==0 && zero.pos.z==0.0 && narrow[1].pos.z==3.0 && wide[64].uv.y==5.0;\n"
    "}\n"
    "const OK=verify();\n"
    "i64 main(){\n"
    "  if(!OK || !verify())return 1;\n"
    "  aosoa_components(4) P[5] p;\n"
    "  f32* y=&p[4].pos.y;*y=7.0;\n"
    "  i32* n=&p[4].n;*n=8;\n"
    "  i32* w=&p[4].blocks.w;*w=9;\n"
    "  P a=p[4];\n"
    "  if(a.pos.y!=7.0 || a.n!=8 || a.blocks.w!=9)return 2;\n"
    "  print(42);return 0;\n"
    "}\n";
  struct Parser parser; parser_init(&parser,source);
  struct Ast* program=parse_program(&parser); struct CompilerArena storage={0};
  assert(semantic_analyze(program,&storage));
  assert(program->function.program->globals->var_decl.value->comptime.bits==1);
  compiler_arena_dispose(&storage); parser_dispose(&parser);
  check_program("struct P alias P {vec3 pos;} i64 main(){aosoa_components(4) P[5] p;P a=p[5];return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} i64 main(){aosoa_components(4) P[5] p;P a=p[-1];return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} i64 main(){aosoa_components(4) P[5] p;P* a=&p[0];return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} i64 main(){aosoa_components(4) P[5] p;vec3* a=&p[0].pos;return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} i64 main(){aosoa_components(4) P[5] p;p[0].pos[1]=1.0;return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} i64 main(){aosoa_components(4) P[5] p;p[0].missing=1;return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} i64 main(){aosoa_components(4) P[5] p;P a=p[0];p[1]=a;return 0;}", TRUE);
  check_program("struct P alias P {vec3 pos;} i64 main(){aosoa_components(4) P[5] p;p[0].pos.xy=vec2(1);return 0;}", TRUE);
  check_program("struct P alias P {vec3 pos;} i64 main(){aosoa_components(4) P[5] p;f32* x=&p[0].pos.z;return 0;}", TRUE);
  check_program("struct P alias P {vec3 pos;} i64 main(){aosoa_components(4) P[5] p;p[0].pos+=vec3(1);return 0;}", TRUE);
  check_program("struct P alias P {vec3 pos;} i64 main(){aosoa_components(4) P[5] p;P a=p[0];p[0]+=a;return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} struct Q alias Q {vec3 pos;} i64 main(){aosoa_components(4) P[5] p;Q x={vec3(1)};p[0]=x;return 0;}", FALSE);
  check_program("struct P alias P {i32 n;void update(){n=4;}} i64 main(){aosoa_components(4) P[5] p;p[0].update();return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} P get(i32 i){aosoa_components(4) P[5] p;return p[i];} const P BAD=get(5);i64 main(){return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} i32 put(i32 i){aosoa_components(4) P[5] p;P x={vec3(1)};p[i]=x;return 0;} const BAD=put(-1);i64 main(){return 0;}", FALSE);
  check_program("struct P alias P {i32 blocks;} bool verify(){aosoa_components(4) P[5] p;p[4].blocks=7;P x=p[4];return x.blocks==7 && p[4].blocks==7;} const OK=verify();i64 main(){return 0;}", TRUE);
}

static void aosoa_component_initialization(void) {
  const char* source =
    "struct P alias P {vec3 pos;i32 n;dvec2 uv;bool active;ivec4 ids;}\n"
    "P make(i32[1] calls){calls[0]+=1;P p={vec3(1,2,3),7,dvec2(4,5),true,ivec4(6,7,8,9)};return p;}\n"
    "const P SEED={vec3(9),10,dvec2(11),true,ivec4(12)};\n"
    "bool verify(){\n"
    "  i32[1] calls=0;\n"
    "  aosoa_components(4) P[5] p=make(calls);\n"
    "  if(calls[0]!=1)return false;\n"
    "  for(i32 i=0;i<5;i++){\n"
    "    if(p[i].pos.x!=1.0 || p[i].pos.y!=2.0 || p[i].pos.z!=3.0 || p[i].n!=7 || p[i].uv.y!=5.0 || !p[i].active || p[i].ids.w!=9)return false;\n"
    "  }\n"
    "  if(p.blocks[1].pos.z[1]!=0.0 || p.blocks[1].n[2]!=0 || p.blocks[1].uv.y[3]!=0.0 || p.blocks[1].active[1] || p.blocks[1].ids.w[3]!=0)return false;\n"
    "  aosoa_components(2) P[3] q={vec3(4),8,dvec2(6),true,ivec4(2)};\n"
    "  aosoa_components(64) P[65] w=SEED;\n"
    "  aosoa_components(1) P[2] n=p[4];\n"
    "  P[2] aos=SEED;soa P[2] soa_source=SEED;aosoa(2) P[2] blocked=SEED;\n"
    "  aosoa_components(4) P[3] from_aos=aos[1];\n"
    "  aosoa_components(4) P[3] from_soa=soa_source[1];\n"
    "  aosoa_components(4) P[3] from_blocked=blocked[1];\n"
    "  p.blocks[1].pos.x[3]=99.0;\n"
    "  aosoa_components(4) P[5] copy=p;\n"
    "  p[4].n=88;copy[4].pos.x=77.0;\n"
    "  return q[2].pos.z==4.0 && q[2].n==8 && !q.blocks[1].active[1] &&\n"
    "    w[63].n==10 && w[64].ids.x==12 && w.blocks[1].ids.x[63]==0 &&\n"
    "    n[1].n==7 && p[4].n==88 && copy[4].n==7 && p[4].pos.x==1.0 && copy[4].pos.x==77.0 &&\n"
    "    copy.blocks[1].pos.x[3]==99.0 && from_aos[2].n==10 && from_soa[2].uv.y==11.0 && from_blocked[2].ids.z==12;\n"
    "}\n"
    "const OK=verify();\n"
    "i64 main(){if(!OK || !verify())return 1;print(42);return 0;}\n";
  struct Parser parser; parser_init(&parser,source);
  struct Ast* program=parse_program(&parser); struct CompilerArena storage={0};
  assert(semantic_analyze(program,&storage));
  struct Ast* verified=program->function.program->globals;
  while(verified && (verified->kind!=AST_CONST_DECL || strcmp(verified->var_decl.name,"OK")!=0)) verified=verified->storage_next;
  assert(verified && verified->var_decl.value->comptime.bits==1);
  compiler_arena_dispose(&storage); parser_dispose(&parser);
  check_program("struct P alias P {vec3 pos;} struct Q alias Q {vec3 pos;} i64 main(){aosoa_components(4) P[5] p={vec3(1)};return 0;}", TRUE);
  check_program("struct P alias P {vec3 pos;} struct Q alias Q {vec3 pos;} i64 main(){P p={vec3(1)};aosoa_components(4) P[5] q=p;return 0;}", TRUE);
  check_program("struct P alias P {vec3 pos;} struct Q alias Q {vec3 pos;} i64 main(){aosoa_components(4) P[5] p={};return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} struct Q alias Q {vec3 pos;} i64 main(){aosoa_components(4) P[5] p={vec3(1),1};return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} struct Q alias Q {vec3 pos;} i64 main(){aosoa_components(4) P[5] p=1;return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} struct Q alias Q {vec3 pos;} i64 main(){Q p={vec3(1)};aosoa_components(4) P[5] q=p;return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} struct Q alias Q {vec3 pos;} i64 main(){P seed={vec3(1)}; P[5] p=seed; aosoa_components(4) P[5] q=p;return 0;}", TRUE);
  check_program("struct P alias P {vec3 pos;} struct Q alias Q {vec3 pos;} i64 main(){soa P[5] p; aosoa_components(4) P[5] q=p;return 0;}", TRUE);
  check_program("struct P alias P {vec3 pos;} struct Q alias Q {vec3 pos;} i64 main(){aosoa(4) P[5] p; aosoa_components(4) P[5] q=p;return 0;}", TRUE);
  check_program("struct P alias P {vec3 pos;} struct Q alias Q {vec3 pos;} i64 main(){aosoa_components(8) P[5] p; aosoa_components(4) P[5] q=p;return 0;}", TRUE);
  check_program("struct P alias P {vec3 pos;} struct Q alias Q {vec3 pos;} i64 main(){aosoa_components(4) P[6] p; aosoa_components(4) P[5] q=p;return 0;}", FALSE);
}

static void aosoa_component_conversion(void) {
  const char* source =
    "struct P alias P {vec3 pos;i32 n;dvec2 uv;bool active;ivec4 ids;}\n"
    "const P[5] SEEDS={{vec3(1,2,3),1,dvec2(1,2),true,ivec4(1,2,3,4)}, {vec3(2,3,4),2,dvec2(2,3),false,ivec4(2,3,4,5)}, {vec3(3,4,5),3,dvec2(3,4),true,ivec4(3,4,5,6)}, {vec3(4,5,6),4,dvec2(4,5),false,ivec4(4,5,6,7)}, {vec3(5,6,7),5,dvec2(5,6),true,ivec4(5,6,7,8)}};\n"
    "bool equal(P a,P b){return a.pos.x==b.pos.x && a.pos.y==b.pos.y && a.pos.z==b.pos.z && a.n==b.n && a.uv.x==b.uv.x && a.uv.y==b.uv.y && a.active==b.active && a.ids.x==b.ids.x && a.ids.y==b.ids.y && a.ids.z==b.ids.z && a.ids.w==b.ids.w;}\n"
    "bool verify(){\n"
    "  P[5] aos=SEEDS;\n"
    "  soa P[5] columns=aos;\n"
    "  aosoa(4) P[5] blocked=columns;\n"
    "  blocked.blocks[1].pos[2]=vec3(99);\n"
    "  aosoa_components(4) P[5] c=aos;\n"
    "  aosoa_components(2) P[5] from_soa=columns;\n"
    "  aosoa_components(8) P[5] from_block=blocked;\n"
    "  aosoa_components(1) P[5] from_const=SEEDS;\n"
    "  c.blocks[1].pos.x[2]=99.0;c.blocks[1].uv.y[3]=88.0;c.blocks[1].active[1]=true;c.blocks[1].ids.w[3]=123;\n"
    "  aosoa_components(64) P[5] wide=c;\n"
    "  aosoa_components(4) P[5] physical=c;\n"
    "  P[5] back=c;\n"
    "  soa P[5] back_soa=c;\n"
    "  aosoa(8) P[5] back_block=c;\n"
    "  c[0].n=999; columns[1].pos=vec3(77); back[2].ids.w=555;\n"
    "  for(i32 i=0;i<5;i++){\n"
    "    if(!equal(wide[i],SEEDS[i]) || !equal(physical[i],SEEDS[i]) || !equal(from_soa[i],SEEDS[i]) || !equal(from_block[i],SEEDS[i]) || !equal(from_const[i],SEEDS[i]) || !equal(back_soa[i],SEEDS[i]) || !equal(back_block[i],SEEDS[i]))return false;\n"
    "    if(i!=2 && !equal(back[i],SEEDS[i]))return false;\n"
    "  }\n"
    "  return c[0].n==999 && aos[0].n==1 && back[2].ids.w==555 && wide.blocks[0].pos.x[63]==0.0 && wide.blocks[0].uv.y[6]==0.0 && !wide.blocks[0].active[5] && wide.blocks[0].ids.w[7]==0 && physical.blocks[1].pos.x[2]==99.0 && physical.blocks[1].uv.y[3]==88.0 && physical.blocks[1].active[1] && physical.blocks[1].ids.w[3]==123 && back_block.blocks[0].pos[7].x==0.0 && !back_block.blocks[0].active[5] && from_block.blocks[0].pos.x[6]==0.0 && from_soa.blocks[2].n[1]==0;\n"
    "}\n"
    "bool borrowed(P[5] input){aosoa_components(4) P[5] c=input;return equal(c[4],input[4]);}\n"
    "const OK=verify();\n"
    "i64 main(){P[5] source=SEEDS;if(!OK || !verify() || !borrowed(source))return 1;print(42);return 0;}\n";
  struct Parser parser; parser_init(&parser,source);
  struct Ast* program=parse_program(&parser); struct CompilerArena storage={0};
  assert(semantic_analyze(program,&storage));
  struct Ast* verified=program->function.program->globals;
  while(verified && (verified->kind!=AST_CONST_DECL || strcmp(verified->var_decl.name,"OK")!=0)) verified=verified->storage_next;
  assert(verified && verified->var_decl.value->comptime.bits==1);
  compiler_arena_dispose(&storage); parser_dispose(&parser);
  check_program("struct P alias P {vec3 pos;} struct Q alias Q {vec3 pos;} i64 main(){P seed={vec3(0)}; P[4] p=seed; aosoa_components(4) P[5] q=p;return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} struct Q alias Q {vec3 pos;} i64 main(){soa P[4] p; aosoa_components(4) P[5] q=p;return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} struct Q alias Q {vec3 pos;} i64 main(){aosoa(4) P[5] p; aosoa_components(4) Q[5] q=p;return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} struct Q alias Q {vec3 pos;} i64 main(){aosoa_components(4) P[5] p; P[4] q=p;return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} struct Q alias Q {vec3 pos;} i64 main(){aosoa_components(4) P[5] p; soa Q[5] q=p;return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} struct Q alias Q {vec3 pos;} i64 main(){aosoa_components(4) P[5] p; aosoa(8) P[4] q=p;return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} struct Q alias Q {vec3 pos;} i64 main(){aosoa_components(4) P[5] p; aosoa_components(8) Q[5] q=p;return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} struct Q alias Q {vec3 pos;} i64 main(){P seed={vec3(0)}; P* p=&seed; aosoa_components(4) P[5] q=p;return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} struct Q alias Q {vec3 pos;} i64 main(){P seed={vec3(0)}; P[5] p=seed; aosoa_components(4) P[5] q=p; q=p;return 0;}", TRUE);
  check_program("struct P alias P {vec3 pos;} struct Q alias Q {vec3 pos;} i64 main(){aosoa_components(4) P[5] p; P seed={vec3(0)}; P[5] q=seed; q=p;return 0;}", TRUE);
  check_program("struct P alias P {vec3 pos;} struct Q alias Q {vec3 pos;} i64 main(){aosoa_components(4) P[5] p; soa P[5] q; q=p;return 0;}", TRUE);
  check_program("struct P alias P {vec3 pos;} struct Q alias Q {vec3 pos;} i64 main(){aosoa_components(4) P[5] p; aosoa_components(8) P[5] q=p;return 0;}", TRUE);
  check_program("struct P alias P {vec3 pos;} struct Q alias Q {vec3 pos;} i64 main(){aosoa_components(4) P[5] p; P[5] q=p;return 0;}", TRUE);
  check_program("struct P alias P {vec3 pos;} struct Q alias Q {vec3 pos;} i64 main(){aosoa_components(4) P[5] p; soa P[5] q=p;return 0;}", TRUE);
  check_program("struct P alias P {vec3 pos;} struct Q alias Q {vec3 pos;} i64 main(){aosoa_components(4) P[5] p; aosoa(8) P[5] q=p;return 0;}", TRUE);
}

static void aosoa_component_assignments(void) {
  const char* source =
    "struct P alias P {vec3 pos;i32 n;dvec2 uv;bool active;ivec4 ids;}\n"
    "const P[5] SEEDS={{vec3(1,2,3),1,dvec2(1,2),true,ivec4(1,2,3,4)}, {vec3(2,3,4),2,dvec2(2,3),false,ivec4(2,3,4,5)}, {vec3(3,4,5),3,dvec2(3,4),true,ivec4(3,4,5,6)}, {vec3(4,5,6),4,dvec2(4,5),false,ivec4(4,5,6,7)}, {vec3(5,6,7),5,dvec2(5,6),true,ivec4(5,6,7,8)}};\n"
    "bool equal(P a,P b){return a.pos.x==b.pos.x && a.pos.y==b.pos.y && a.pos.z==b.pos.z && a.n==b.n && a.uv.x==b.uv.x && a.uv.y==b.uv.y && a.active==b.active && a.ids.x==b.ids.x && a.ids.y==b.ids.y && a.ids.z==b.ids.z && a.ids.w==b.ids.w;}\n"
    "bool verify(){\n"
    "  P[5] aos=SEEDS;\n"
    "  P[5] result=SEEDS;\n"
    "  soa P[5] columns;\n"
    "  aosoa(4) P[5] blocked;\n"
    "  aosoa_components(4) P[5] c;\n"
    "  aosoa_components(8) P[5] wide;\n"
    "  aosoa_components(4) P[5] physical;\n"
    "  aosoa_components(1) P[5] single;\n"
    "  aosoa_components(64) P[5] large;\n"
    "  for(i32 cycle=0;cycle<2;cycle++){\n"
    "    c.blocks[1].pos.x[3]=77.0;c.blocks[1].active[2]=true;\n"
    "    c=aos;\n"
    "    if(c.blocks[1].pos.x[3]!=0.0 || c.blocks[1].active[2])return false;\n"
    "    c[4].pos.y+=10.0;c[4].uv.x+=20.0;c[4].ids.w+=30;\n"
    "    c.blocks[1].pos.x[2]=99.0;c.blocks[1].uv.y[3]=88.0;c.blocks[1].active[1]=true;c.blocks[1].ids.w[3]=123;\n"
    "    physical=c;physical=physical;\n"
    "    if(physical.blocks[1].pos.x[2]!=99.0 || physical.blocks[1].uv.y[3]!=88.0 || !physical.blocks[1].active[1] || physical.blocks[1].ids.w[3]!=123)return false;\n"
    "    wide.blocks[0].ids.w[7]=999;wide.blocks[0].active[5]=true;\n"
    "    wide=c;\n"
    "    if(wide.blocks[0].ids.w[7]!=0 || wide.blocks[0].active[5])return false;\n"
    "    columns=wide;single=columns;large=single;blocked=large;result=blocked;\n"
    "    for(i32 i=0;i<5;i++){\n"
    "      P expected=SEEDS[i];\n"
    "      if(i==4){expected.pos.y+=10.0;expected.uv.x+=20.0;expected.ids.w+=30;}\n"
    "      if(!equal(result[i],expected) || !equal(physical[i],expected) || !equal(wide[i],expected))return false;\n"
    "    }\n"
    "    if(large.blocks[0].pos.x[63]!=0.0 || blocked.blocks[1].pos[3].x!=0.0 || c.blocks[1].pos.x[2]!=99.0)return false;\n"
    "    blocked[0].n=55;c=blocked;\n"
    "    if(c[0].n!=55 || result[0].n!=1 || c.blocks[1].pos.x[2]!=0.0)return false;\n"
    "    columns=c;c=columns;result=c;\n"
    "    if(result[0].n!=55 || aos[0].n!=1)return false;\n"
    "    c=SEEDS;\n"
    "    for(i32 i=0;i<5;i++){if(!equal(c[i],SEEDS[i]))return false;}\n"
    "  }\n"
    "  return equal(aos[4],SEEDS[4]);\n"
    "}\n"
    "void borrowed(P[5] input){aosoa_components(4) P[5] c;c=input;c[4].n+=10;input=c;}\n"
    "const OK=verify();\n"
    "i64 main(){P[5] source=SEEDS;borrowed(source);if(!OK || !verify() || source[4].n!=15 || source[0].n!=1)return 1;print(42);return 0;}\n";
  struct Parser parser; parser_init(&parser,source);
  struct Ast* program=parse_program(&parser); struct CompilerArena storage={0};
  assert(semantic_analyze(program,&storage));
  struct Ast* verified=program->function.program->globals;
  while(verified && (verified->kind!=AST_CONST_DECL || strcmp(verified->var_decl.name,"OK")!=0)) verified=verified->storage_next;
  assert(verified && verified->var_decl.value->comptime.bits==1);
  compiler_arena_dispose(&storage); parser_dispose(&parser);
  check_program("struct P alias P {vec3 pos;} struct Q alias Q {vec3 pos;} i64 main(){P seed={vec3(0)};P[4] p=seed;aosoa_components(4) P[5] q;q=p;return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} struct Q alias Q {vec3 pos;} i64 main(){soa P[4] p;aosoa_components(4) P[5] q;q=p;return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} struct Q alias Q {vec3 pos;} i64 main(){aosoa(4) P[5] p;aosoa_components(4) Q[5] q;q=p;return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} struct Q alias Q {vec3 pos;} i64 main(){aosoa_components(4) P[5] p;P seed={vec3(0)};P[4] q=seed;q=p;return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} struct Q alias Q {vec3 pos;} i64 main(){aosoa_components(4) P[5] p;soa Q[5] q;q=p;return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} struct Q alias Q {vec3 pos;} i64 main(){aosoa_components(4) P[5] p;aosoa(8) P[4] q;q=p;return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} struct Q alias Q {vec3 pos;} i64 main(){aosoa_components(4) P[5] p;aosoa_components(8) Q[5] q;q=p;return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} struct Q alias Q {vec3 pos;} i64 main(){P seed={vec3(0)};P* p=&seed;aosoa_components(4) P[5] q;q=p;return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} struct Q alias Q {vec3 pos;} i64 main(){aosoa_components(4) P[5] p;P seed={vec3(0)};P* q=&seed;q=p;return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} struct Q alias Q {vec3 pos;} i64 main(){aosoa_components(4) P[5] p;aosoa_components(8) P[5] q;q=p;return 0;}", TRUE);
  check_program("struct P alias P {vec3 pos;} struct Q alias Q {vec3 pos;} i64 main(){aosoa_components(4) P[5] p;aosoa(8) P[5] q;q=p;return 0;}", TRUE);
  check_program("struct P alias P {vec3 pos;} struct Q alias Q {vec3 pos;} i64 main(){aosoa_components(4) P[5] p;const P[5] q={{vec3(0)},{vec3(0)},{vec3(0)},{vec3(0)},{vec3(0)}};q=p;return 0;}", FALSE);
}

static void aosoa_recursive_storage(void) {
  const char* source =
    "struct Motion alias Motion { vec3 position; dvec2 uv; i32 code; }\n"
    "struct Transform alias Transform { Motion local; struct Motion previous; bool dirty; }\n"
    "struct Entity alias Entity { u32 flags; Transform transform; ivec4 ids; }\n"
    "i32 fill(f32[4] values) { values[0]=5.0; values[3]+=2.0; return 1; }\n"
    "bool verify() {\n"
    "  aosoa_components(4) Entity[5] entities;\n"
    "  if (entities.blocks[1].transform.local.position.z[3]!=0.0 || entities.blocks[1].transform.dirty[3]) return false;\n"
    "  for (i32 b=0;b<2;b++) {\n"
    "    for (i32 l=0;l<4;l++) {\n"
    "      entities.blocks[b].transform.local.position.x[l]=(f32)(b*4+l);\n"
    "      entities.blocks[b].transform.local.uv.y[l]=(f64)(b*4+l+20);\n"
    "      entities.blocks[b].transform.previous.code[l]=b*4+l+100;\n"
    "      entities.blocks[b].transform.dirty[l]=true;\n"
    "      entities.blocks[b].ids.w[l]=b*4+l+30;\n"
    "      entities.blocks[b].flags[l]=(u32)(b*4+l+50);\n"
    "    }\n"
    "  }\n"
    "  if(fill(entities.blocks[0].transform.local.position.x)!=1) return false;\n"
    "  if(entities.blocks[0].transform.local.position.x[0]!=5.0 || entities.blocks[0].transform.local.position.x[3]!=5.0) return false;\n"
    "  if(entities.blocks[1].transform.local.uv.y[0]!=24.0 || entities.blocks[1].transform.previous.code[3]!=107 || entities.blocks[1].ids.w[3]!=37 || entities.blocks[1].flags[3]!=57) return false;\n"
    "  if(entities.blocks[1].transform.local.code[3]!=0 || entities.blocks[1].transform.previous.position.x[0]!=0.0) return false;\n"
    "  aosoa_components(4) Entity[5] copy=entities;\n"
    "  copy.blocks[1].transform.local.position.x[3]=99.0;\n"
    "  if(entities.blocks[1].transform.local.position.x[3]!=7.0) return false;\n"
    "  entities=copy; entities=entities;\n"
    "  if(entities.blocks[1].transform.local.position.x[3]!=99.0) return false;\n"
    "  aosoa_components(1) Entity[1] one;\n"
    "  one.blocks[0].transform.previous.uv.x[0]=2.5;\n"
    "  aosoa_components(64) Entity[1] large;\n"
    "  large.blocks[0].transform.local.position.z[63]=12.0;\n"
    "  return one.blocks[0].transform.previous.uv.x[0]==2.5 && large.blocks[0].transform.local.position.z[63]==12.0;\n"
    "}\n"
    "const OK=verify();\n"
    "i64 main() {\n"
    "  aosoa_components(4) Entity[5] entities;\n"
    "  simd f32[4] x=vector_load_unaligned(entities.blocks[0].transform.local.position.x,4);\n"
    "  vector_store_unaligned(entities.blocks[0].transform.local.position.x,x+2.0);\n"
    "  f32* address=&entities.blocks[0].transform.local.position.x[2];\n"
    "  if(size(entities)!=688 || size(entities.blocks[0].transform.local.position.x)!=16) return 2;\n"
    "  if(!OK || !verify() || address[0]!=2.0) return 1;\n"
    "  print(42);return 0;\n"
    "}\n";
  struct Parser parser; parser_init(&parser,source);
  struct Ast* program=parse_program(&parser); struct CompilerArena storage={0};
  assert(semantic_analyze(program,&storage));
  struct Ast* verified=program->function.program->globals;
  while(verified && (verified->kind!=AST_CONST_DECL || strcmp(verified->var_decl.name,"OK")!=0)) verified=verified->storage_next;
  assert(verified && verified->var_decl.value->comptime.bits==1);
  compiler_arena_dispose(&storage); parser_dispose(&parser);
  check_program("struct Motion alias Motion {vec3 pos;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x;x[0].flags=1;return 0;}", TRUE);
  check_program("struct Motion alias Motion {vec3 pos;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x;x.flags[0]=1;return 0;}", TRUE);
  check_program("struct Motion alias Motion {vec3 pos;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x;x.motion.pos.x[0]=1.0;return 0;}", TRUE);
  check_program("struct Motion alias Motion {vec3 pos;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x;x.blocks[0].motion.pos.x[4]=1.0;return 0;}", FALSE);
  check_program("struct Motion alias Motion {vec3 pos;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x;x.blocks[2].motion.pos.x[0]=1.0;return 0;}", FALSE);
  check_program("struct Motion alias Motion {vec3 pos;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x;Entity[5] y=x;return 0;}", TRUE);
  check_program("struct Motion alias Motion {vec3 pos;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x;Entity seed={{vec3(0)},0};Entity[5] y=seed;y=x;return 0;}", TRUE);
  check_program("struct Motion alias Motion {vec3 pos;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){Entity seed={{vec3(0)},0};Entity[5] x=seed;aosoa_components(4) Entity[5] y=x;return 0;}", TRUE);
  check_program("struct Motion alias Motion {vec3 pos;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){Entity seed={{vec3(0)},0};Entity[5] x=seed;aosoa_components(4) Entity[5] y;y=x;return 0;}", TRUE);
  check_program("struct Motion alias Motion {vec3 pos;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x;aosoa_components(8) Entity[5] y=x;return 0;}", TRUE);
  check_program("struct Motion alias Motion {vec3 pos;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x;aosoa_components(8) Entity[5] y;y=x;return 0;}", TRUE);
  check_program("struct Motion alias Motion {vec3 pos;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x;Entity seed={{vec3(0)},0};aosoa_components(4) Entity[5] y=seed;return 0;}", TRUE);
  check_program("struct Motion alias Motion {vec3 pos;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[9223372036854775807] x;return 0;}", FALSE);
}

static void aosoa_recursive_logical(void) {
  const char* source =
    "struct Motion alias Motion { vec3 position; dvec2 uv; i32 code; }\n"
    "struct Transform alias Transform { Motion local; struct Motion previous; bool dirty; }\n"
    "struct Entity alias Entity { Transform transform; u32 flags; ivec4 ids; }\n"
    "i32 next(i32[1] calls) { calls[0]+=1; return 4; }\n"
    "bool verify() {\n"
    "  aosoa_components(4) Entity[5] entities;\n"
    "  i32[1] calls=0;\n"
    "  for(i32 i=0;i<5;i++) {\n"
    "    entities.transform.local.position.x[i]=(f32)i;\n"
    "    entities.transform.local.uv.y[i]=(f64)(i+20);\n"
    "    entities.transform.previous.code[i]=i+100;\n"
    "    entities.flags[i]=(u32)(i+50);\n"
    "    entities.ids.w[i]=i+30;\n"
    "  }\n"
    "  entities.transform.local.position.x[next(calls)]+=3.0;\n"
    "  entities.transform.previous.position.z[next(calls)]=9.0;\n"
    "  entities.transform.dirty[next(calls)]=true;\n"
    "  entities.blocks[1].transform.local.position.y[1]=99.0;\n"
    "  if(calls[0]!=3 || entities.transform.local.position.x[3]!=3.0 || entities.transform.local.position.x[4]!=7.0) return false;\n"
    "  if(entities.blocks[1].transform.local.position.x[0]!=7.0 || entities.blocks[1].transform.previous.position.z[0]!=9.0 || !entities.transform.dirty[4]) return false;\n"
    "  if(entities.transform.local.uv.y[4]!=24.0 || entities.transform.previous.code[4]!=104 || entities.flags[4]!=54 || entities.ids.w[4]!=34) return false;\n"
    "  if(entities.transform.local.position.y[4]!=0.0 || entities.blocks[1].transform.local.position.y[1]!=99.0) return false;\n"
    "  aosoa_components(1) Entity[2] narrow;\n"
    "  narrow.transform.previous.uv.x[1]=2.5;\n"
    "  aosoa_components(64) Entity[65] wide;\n"
    "  wide.transform.local.position.z[63]=12.0;\n"
    "  wide.transform.local.position.z[64]=13.0;\n"
    "  return narrow.blocks[1].transform.previous.uv.x[0]==2.5 && wide.blocks[0].transform.local.position.z[63]==12.0 && wide.blocks[1].transform.local.position.z[0]==13.0;\n"
    "}\n"
    "const OK=verify();\n"
    "i64 main() {\n"
    "  aosoa_components(4) Entity[5] entities;\n"
    "  f32* address=&entities.transform.local.position.x[4];\n"
    "  *address=2.0;\n"
    "  bool* dirty=&entities.transform.dirty[4];\n"
    "  *dirty=true;\n"
    "  if(!OK || !verify() || entities.blocks[1].transform.local.position.x[0]!=2.0 || !entities.blocks[1].transform.dirty[0]) return 1;\n"
    "  print(42);return 0;\n"
    "}\n";
  struct Parser parser; parser_init(&parser,source);
  struct Ast* program=parse_program(&parser); struct CompilerArena storage={0};
  assert(semantic_analyze(program,&storage));
  assert(program->function.program->globals->var_decl.value->comptime.bits==1);
  compiler_arena_dispose(&storage); parser_dispose(&parser);
  check_program("struct Motion alias Motion {vec3 pos;i32 code;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x;x.motion.pos.x[5]=1.0;return 0;}", FALSE);
  check_program("struct Motion alias Motion {vec3 pos;i32 code;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x;x.motion.pos.x[-1]=1.0;return 0;}", FALSE);
  check_program("struct Motion alias Motion {vec3 pos;i32 code;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x;x.motion.pos.w[0]=1.0;return 0;}", FALSE);
  check_program("struct Motion alias Motion {vec3 pos;i32 code;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x;x.motion.code.x[0]=1;return 0;}", FALSE);
  check_program("struct Motion alias Motion {vec3 pos;i32 code;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x;x.motion.pos.x[1.0]=1.0;return 0;}", FALSE);
  check_program("struct Motion alias Motion {vec3 pos;i32 code;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x;x.motion.missing[0]=1;return 0;}", FALSE);
  check_program("struct Motion alias Motion {vec3 pos;i32 code;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x;vec3 v=x.motion.pos[0];return 0;}", TRUE);
  check_program("struct Motion alias Motion {vec3 pos;i32 code;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x;Motion m=x.motion[0];return 0;}", TRUE);
  check_program("struct Motion alias Motion {vec3 pos;i32 code;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x;Entity v=x[0];return 0;}", TRUE);
  check_program("struct Motion alias Motion {vec3 pos;i32 code;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x;f32* p=x.motion.pos.x;return 0;}", FALSE);
  check_program("struct Motion alias Motion {vec3 pos;i32 code;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x;print(size(x.motion.pos.x));return 0;}", FALSE);
  check_program("struct Motion alias Motion {vec3 pos;i32 code;} struct Entity alias Entity {Motion motion;u32 flags;} f32 bad(i32 i){aosoa_components(4) Entity[5] x;return x.motion.pos.x[i];} const BAD=bad(5);i64 main(){return 0;}", FALSE);
  check_program("struct Motion alias Motion {vec3 pos;i32 code;} struct Entity alias Entity {Motion motion;u32 flags;} f32 bad(i32 i){aosoa_components(4) Entity[5] x;return x.motion.pos.x[i];} const BAD=bad(-1);i64 main(){return 0;}", FALSE);
}

static void aosoa_recursive_vectors(void) {
  const char* source =
    "struct Motion alias Motion { i32 code; vec3 position; dvec2 uv; ivec4 ids; }\n"
    "struct Transform alias Transform { bool dirty; Motion local; struct Motion previous; }\n"
    "struct Entity alias Entity { u32 flags; Transform transform; vec3 velocity; }\n"
    "i32 next(i32[1] calls){calls[0]+=1;return 4;}\n"
    "vec3 twice(vec3 v){return v*2.0;}\n"
    "bool verify(){\n"
    "  aosoa_components(4) Entity[5] e;\n"
    "  i32[1] calls=0;\n"
    "  for(i32 i=0;i<5;i++){\n"
    "    e.transform.local.position[i]=vec3(i,i+1,i+2);\n"
    "    e.transform.previous.position[i]=vec3(10,20,30);\n"
    "    e.transform.local.code[i]=i+100;\n"
    "  }\n"
    "  vec3 a=e.transform.local.position[next(calls)];\n"
    "  e.transform.local.position[next(calls)]=twice(a);\n"
    "  e.transform.local.position[next(calls)]+=vec3(1,2,3);\n"
    "  e.transform.local.position[next(calls)].y+=2.0;\n"
    "  e.transform.local.position[next(calls)].xz=e.transform.local.position[4].zx;\n"
    "  e.transform.local.position[next(calls)].xy+=vec2(1,2);\n"
    "  e.transform.local.position[4].r+=2.0;\n"
    "  e.transform.previous.uv[4]=dvec2(3,4);e.transform.previous.uv[4]*=2.0;\n"
    "  e.transform.local.ids[4]=ivec4(1,2,3,4);e.transform.local.ids[4]<<=1;\n"
    "  e.blocks[1].transform.local.position.z[1]=99.0;\n"
    "  e.transform.previous.position[0]=e.transform.local.position[4];\n"
    "  e.transform.local.position[4]=e.transform.local.position[4];\n"
    "  e.velocity[4]=vec3(7,8,9);\n"
    "  i32 lane=2;\n"
    "  aosoa_components(1) Entity[2] narrow;narrow.transform.local.position[1]=vec3(1,2,3);\n"
    "  aosoa_components(64) Entity[65] wide;wide.transform.previous.position[64]=vec3(4,5,6);\n"
    "  return calls[0]==6 && a.x==4.0 && a.y==5.0 && a.z==6.0 &&\n"
    "    e.transform.local.position[4].x==18.0 && e.transform.local.position[4].y==16.0 && e.transform.local.position[4][lane]==9.0 &&\n"
    "    e.transform.previous.position[0].x==18.0 && e.transform.local.position[4].zy.x==9.0 && e.transform.local.position.x[4]==18.0 &&\n"
    "    e.blocks[1].transform.local.position.y[0]==16.0 && e.blocks[1].transform.local.position.z[1]==99.0 &&\n"
    "    e.transform.previous.uv[4].x==6.0 && e.transform.previous.uv[4].y==8.0 && e.transform.local.ids[4].w==8 && e.transform.local.code[4]==104 &&\n"
    "    e.transform.previous.position[4].z==30.0 && e.velocity[4].y==8.0 &&\n"
    "    narrow.transform.local.position[1].z==3.0 && wide.transform.previous.position[64].y==5.0;\n"
    "}\n"
    "const OK=verify();\n"
    "i64 main(){\n"
    "  if(!OK || !verify())return 1;\n"
    "  aosoa_components(4) Entity[5] e;\n"
    "  f32* y=&e.transform.local.position[4].y;*y=7.0;\n"
    "  if(e.transform.local.position[4].y!=7.0 || e.blocks[1].transform.local.position.y[0]!=7.0)return 2;\n"
    "  print(42);return 0;\n"
    "}\n";
  struct Parser parser; parser_init(&parser,source);
  struct Ast* program=parse_program(&parser); struct CompilerArena storage={0};
  assert(semantic_analyze(program,&storage));
  assert(program->function.program->globals->var_decl.value->comptime.bits==1);
  compiler_arena_dispose(&storage); parser_dispose(&parser);
  check_program("struct Motion alias Motion {vec3 pos;i32 code;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x;vec3 a=x.motion.pos[5];return 0;}", FALSE);
  check_program("struct Motion alias Motion {vec3 pos;i32 code;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x;x.motion.pos[-1]=vec3(0);return 0;}", FALSE);
  check_program("struct Motion alias Motion {vec3 pos;i32 code;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x;vec3* a=&x.motion.pos[0];return 0;}", FALSE);
  check_program("struct Motion alias Motion {vec3 pos;i32 code;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x;x.motion.pos[0]=dvec3(1);return 0;}", FALSE);
  check_program("struct Motion alias Motion {vec3 pos;i32 code;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x;x.motion.pos[0].xx=vec2(1);return 0;}", FALSE);
  check_program("struct Motion alias Motion {vec3 pos;i32 code;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x;x.motion.pos[0].w=1.0;return 0;}", FALSE);
  check_program("struct Motion alias Motion {vec3 pos;i32 code;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x;x.motion.pos[0][1]=1.0;return 0;}", FALSE);
  check_program("struct Motion alias Motion {vec3 pos;i32 code;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x;f32* a=&x.motion.pos[0][1];return 0;}", FALSE);
  check_program("struct Motion alias Motion {vec3 pos;i32 code;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x;vec3* a=x.motion.pos;return 0;}", FALSE);
  check_program("struct Motion alias Motion {vec3 pos;i32 code;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x;Motion m=x.motion[0];return 0;}", TRUE);
  check_program("struct Motion alias Motion {vec3 pos;i32 code;} struct Entity alias Entity {Motion motion;u32 flags;} vec3 bad(i32 i){aosoa_components(4) Entity[5] x;return x.motion.pos[i];} const BAD=bad(5);i64 main(){return 0;}", FALSE);
  check_program("struct Motion alias Motion {vec3 pos;i32 code;} struct Entity alias Entity {Motion motion;u32 flags;} vec3 bad(i32 i){aosoa_components(4) Entity[5] x;return x.motion.pos[i];} const BAD=bad(-1);i64 main(){return 0;}", FALSE);
  check_program("struct Pair alias Pair {f32 x;f32 y;} struct E alias E {Pair pair;} i64 main(){aosoa_components(4) E[5] e;vec2 v=e.pair[0];return 0;}", FALSE);
}

static void aosoa_recursive_records(void) {
  const char* source =
    "struct Motion alias Motion { vec3 position; dvec2 uv; i32 code; }\n"
    "struct Transform alias Transform { Motion local; struct Motion previous; bool dirty; }\n"
    "struct Entity alias Entity { Transform transform; vec3 velocity; u32 blocks; }\n"
    "i32 next(i32[1] calls){calls[0]+=1;return 4;}\n"
    "Entity update(Entity e){e.transform.local.position+=e.velocity;e.blocks=e.blocks+1;return e;}\n"
    "Motion update_motion(Motion m){m.position+=vec3(1);m.code=m.code+1;return m;}\n"
    "bool verify(){\n"
    "  aosoa_components(4) Entity[5] e;\n"
    "  i32[1] calls=0;\n"
    "  Entity seed={{{vec3(1,2,3),dvec2(4,5),6},{vec3(7,8,9),dvec2(10,11),12},true},vec3(2,3,4),13};\n"
    "  e[next(calls)]=seed;\n"
    "  Entity copy=e[next(calls)];\n"
    "  e[next(calls)]=update(copy);\n"
    "  e[next(calls)].transform.local.position.y+=2.0;\n"
    "  e[next(calls)].transform.local.position.xz=e[4].transform.local.position.zx;\n"
    "  Motion m=e[next(calls)].transform.local;\n"
    "  e[next(calls)].transform.previous=update_motion(m);\n"
    "  Transform t=e[next(calls)].transform;\n"
    "  e[0].transform=t;\n"
    "  e[1]=e[4];e[4]=e[4];\n"
    "  e.transform.local[2]=m;\n"
    "  e[4].transform.local=e[4].transform.local;\n"
    "  e[4].blocks+=2;\n"
    "  e.blocks[1].transform.local.position.x[1]=99.0;\n"
    "  aosoa_components(1) Entity[2] narrow;narrow[1]=seed;\n"
    "  aosoa_components(64) Entity[65] wide;wide[64]=seed;\n"
    "  return calls[0]==8 && copy.transform.local.position.x==1.0 &&\n"
    "    e[4].transform.local.position.x==7.0 && e[4].transform.local.position.y==7.0 && e[4].transform.local.position.z==3.0 &&\n"
    "    e[4].transform.previous.position.x==8.0 && e[4].transform.previous.code==7 && e[4].transform.previous.uv.y==5.0 &&\n"
    "    e[0].transform.local.position.y==7.0 && e[0].transform.dirty && e[0].blocks==0 &&\n"
    "    e[1].blocks==14 && e[4].blocks==16 && e[2].transform.local.code==6 &&\n"
    "    e.blocks[1].transform.local.position.x[1]==99.0 &&\n"
    "    narrow[1].transform.previous.code==12 && wide[64].transform.local.position.z==3.0;\n"
    "}\n"
    "const OK=verify();\n"
    "i64 main(){\n"
    "  if(!OK || !verify())return 1;\n"
    "  aosoa_components(4) Entity[5] e;\n"
    "  f32* y=&e[4].transform.local.position.y;*y=7.0;\n"
    "  if(e[4].transform.local.position.y!=7.0 || e.blocks[1].transform.local.position.y[0]!=7.0)return 2;\n"
    "  print(42);return 0;\n"
    "}\n";
  struct Parser parser; parser_init(&parser,source);
  struct Ast* program=parse_program(&parser); struct CompilerArena storage={0};
  assert(semantic_analyze(program,&storage));
  assert(program->function.program->globals->var_decl.value->comptime.bits==1);
  compiler_arena_dispose(&storage); parser_dispose(&parser);
  check_program("struct Motion alias Motion {vec3 pos;i32 code;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x;Entity a=x[5];return 0;}", FALSE);
  check_program("struct Motion alias Motion {vec3 pos;i32 code;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x;x[-1].motion.code=1;return 0;}", FALSE);
  check_program("struct Motion alias Motion {vec3 pos;i32 code;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x;Motion m=x[5].motion;return 0;}", FALSE);
  check_program("struct Motion alias Motion {vec3 pos;i32 code;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x;Motion* a=&x[0].motion;return 0;}", FALSE);
  check_program("struct Motion alias Motion {vec3 pos;i32 code;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x;Entity* a=&x[0];return 0;}", FALSE);
  check_program("struct Motion alias Motion {vec3 pos;i32 code;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x;vec3* a=&x[0].motion.pos;return 0;}", FALSE);
  check_program("struct Motion alias Motion {vec3 pos;i32 code;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x;x[0].motion=x[0];return 0;}", FALSE);
  check_program("struct Motion alias Motion {vec3 pos;i32 code;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x;x.motion[0]=x[0];return 0;}", FALSE);
  check_program("struct Motion alias Motion {vec3 pos;i32 code;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x;x[0].motion+=x[0].motion;return 0;}", FALSE);
  check_program("struct Motion alias Motion {vec3 pos;i32 code;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x;x[0].missing=1;return 0;}", FALSE);
  check_program("struct Motion alias Motion {vec3 pos;i32 code;} struct Entity alias Entity {Motion motion;u32 flags;} Motion bad(i32 i){aosoa_components(4) Entity[5] x;return x[i].motion;} const BAD=bad(5);i64 main(){return 0;}", FALSE);
  check_program("struct Motion alias Motion {vec3 pos;i32 code;} struct Entity alias Entity {Motion motion;u32 flags;} Motion bad(i32 i){aosoa_components(4) Entity[5] x;return x[i].motion;} const BAD=bad(-1);i64 main(){return 0;}", FALSE);
  check_program("struct P alias P {vec3 pos;} struct E alias E {P blocks;} i64 main(){aosoa_components(4) E[5] e;e[4].blocks.pos.y=3.0;P p=e[4].blocks;return 0;}", TRUE);
}

static void aosoa_recursive_initialization(void) {
  const char* source =
    "struct Motion alias Motion { vec3 position; dvec2 uv; i32 code; }\n"
    "struct Transform alias Transform { Motion local; struct Motion previous; bool dirty; }\n"
    "struct Entity alias Entity { Transform transform; ivec4 ids; u32 flags; }\n"
    "Entity make(i32[1] calls){calls[0]+=1;Entity e={{{vec3(1,2,3),dvec2(4,5),6},{vec3(7,8,9),dvec2(10,11),12},true},ivec4(13,14,15,16),17};return e;}\n"
    "const Entity SEED={{{vec3(2),dvec2(3),4},{vec3(5),dvec2(6),7},true},ivec4(8),9};\n"
    "bool verify(){\n"
    "  i32[1] calls=0;\n"
    "  aosoa_components(4) Entity[5] e=make(calls);\n"
    "  if(calls[0]!=1)return false;\n"
    "  for(i32 i=0;i<5;i++){\n"
    "    Entity r=e[i];\n"
    "    if(r.transform.local.position.x!=1.0 || r.transform.local.position.y!=2.0 || r.transform.local.position.z!=3.0 || r.transform.local.uv.y!=5.0 || r.transform.local.code!=6 || r.transform.previous.position.z!=9.0 || r.transform.previous.uv.x!=10.0 || r.transform.previous.code!=12 || !r.transform.dirty || r.ids.w!=16 || r.flags!=17)return false;\n"
    "  }\n"
    "  for(i32 i=1;i<4;i++){\n"
    "    if(e.blocks[1].transform.local.position.z[i]!=0.0 || e.blocks[1].transform.local.uv.y[i]!=0.0 || e.blocks[1].transform.local.code[i]!=0 || e.blocks[1].transform.previous.position.x[i]!=0.0 || e.blocks[1].transform.previous.uv.x[i]!=0.0 || e.blocks[1].transform.previous.code[i]!=0 || e.blocks[1].transform.dirty[i] || e.blocks[1].ids.w[i]!=0 || e.blocks[1].flags[i]!=0)return false;\n"
    "  }\n"
    "  aosoa_components(2) Entity[3] q={{{vec3(2),dvec2(3),4},{vec3(5),dvec2(6),7},true},ivec4(8),9};\n"
    "  aosoa_components(64) Entity[65] w=SEED;\n"
    "  Entity seed=SEED;\n"
    "  aosoa_components(1) Entity[2] n=seed;\n"
    "  Entity[2] aos=seed;\n"
    "  aosoa_components(4) Entity[3] from_aos=aos[1];\n"
    "  aosoa_components(4) Entity[3] from_split=e[4];\n"
    "  e.blocks[1].transform.previous.code[3]=99;\n"
    "  aosoa_components(4) Entity[5] copy=e;\n"
    "  e[4].transform.local.code=88;copy[4].transform.local.position.x=77.0;\n"
    "  seed.transform.local.code=100;\n"
    "  return q[2].transform.previous.position.z==5.0 && q[2].flags==9 && !q.blocks[1].transform.dirty[1] &&\n"
    "    w[63].transform.local.code==4 && w[64].ids.x==8 && w.blocks[1].ids.x[63]==0 &&\n"
    "    n[1].transform.local.code==4 && e[4].transform.local.code==88 && copy[4].transform.local.code==6 && e[4].transform.local.position.x==1.0 && copy[4].transform.local.position.x==77.0 &&\n"
    "    copy.blocks[1].transform.previous.code[3]==99 && from_aos[2].transform.previous.uv.y==6.0 && from_split[2].transform.local.code==6 && from_split.blocks[0].transform.local.code[3]==0;\n"
    "}\n"
    "const OK=verify();\n"
    "i64 main(){if(!OK || !verify())return 1;print(42);return 0;}\n";
  struct Parser parser; parser_init(&parser,source);
  struct Ast* program=parse_program(&parser); struct CompilerArena storage={0};
  assert(semantic_analyze(program,&storage));
  struct Ast* verified=program->function.program->globals;
  while(verified && (verified->kind!=AST_CONST_DECL || strcmp(verified->var_decl.name,"OK")!=0)) verified=verified->storage_next;
  assert(verified && verified->var_decl.value->comptime.bits==1);
  compiler_arena_dispose(&storage); parser_dispose(&parser);
  check_program("struct Motion alias Motion {vec3 pos;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x={};return 0;}", FALSE);
  check_program("struct Motion alias Motion {vec3 pos;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x={{vec3(1)},0,1};return 0;}", FALSE);
  check_program("struct Motion alias Motion {vec3 pos;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x={vec3(1),0};return 0;}", FALSE);
  check_program("struct Motion alias Motion {vec3 pos;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x=1;return 0;}", FALSE);
  check_program("struct Motion alias Motion {vec3 pos;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){Motion m={vec3(1)};aosoa_components(4) Entity[5] x=m;return 0;}", FALSE);
  check_program("struct Motion alias Motion {vec3 pos;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){Entity seed={{vec3(0)},0};Entity[5] a=seed;aosoa_components(4) Entity[5] x=a;return 0;}", TRUE);
  check_program("struct Motion alias Motion {vec3 pos;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){aosoa_components(8) Entity[5] a;aosoa_components(4) Entity[5] x=a;return 0;}", TRUE);
}

static void aosoa_recursive_conversion(void) {
  const char* source =
    "struct Motion alias Motion {vec3 pos; dvec2 uv; i32 code;}\n"
    "struct Transform alias Transform {Motion local; struct Motion previous; bool dirty;}\n"
    "struct Entity alias Entity {Transform transform; ivec4 ids; u32 flags;}\n"
    "const Entity[5] SEEDS={\n"
    "  {{{vec3(1,2,3),dvec2(4,5),6},{vec3(7,8,9),dvec2(10,11),12},true},ivec4(13,14,15,16),17},\n"
    "  {{{vec3(2,3,4),dvec2(5,6),7},{vec3(8,9,10),dvec2(11,12),13},false},ivec4(14,15,16,17),18},\n"
    "  {{{vec3(3,4,5),dvec2(6,7),8},{vec3(9,10,11),dvec2(12,13),14},true},ivec4(15,16,17,18),19},\n"
    "  {{{vec3(4,5,6),dvec2(7,8),9},{vec3(10,11,12),dvec2(13,14),15},false},ivec4(16,17,18,19),20},\n"
    "  {{{vec3(5,6,7),dvec2(8,9),10},{vec3(11,12,13),dvec2(14,15),16},true},ivec4(17,18,19,20),21}\n"
    "};\n"
    "bool motion_equal(Motion a,Motion b){return a.pos.x==b.pos.x && a.pos.y==b.pos.y && a.pos.z==b.pos.z && a.uv.x==b.uv.x && a.uv.y==b.uv.y && a.code==b.code;}\n"
    "bool equal(Entity a,Entity b){return motion_equal(a.transform.local,b.transform.local) && motion_equal(a.transform.previous,b.transform.previous) && a.transform.dirty==b.transform.dirty && a.ids.x==b.ids.x && a.ids.y==b.ids.y && a.ids.z==b.ids.z && a.ids.w==b.ids.w && a.flags==b.flags;}\n"
    "bool verify(){\n"
    "  Entity[5] aos=SEEDS;\n"
    "  aosoa_components(4) Entity[5] narrow=aos;\n"
    "  aosoa_components(1) Entity[5] from_const=SEEDS;\n"
    "  narrow.blocks[1].transform.local.pos.x[1]=99.0;\n"
    "  narrow.blocks[1].transform.previous.uv.y[2]=88.0;\n"
    "  narrow.blocks[1].transform.dirty[3]=true;\n"
    "  narrow.blocks[1].ids.w[3]=77;\n"
    "  narrow.blocks[1].flags[3]=66;\n"
    "  aosoa_components(8) Entity[5] wide=narrow;\n"
    "  aosoa_components(64) Entity[5] wider=wide;\n"
    "  aosoa_components(2) Entity[5] small=wider;\n"
    "  aosoa_components(4) Entity[5] physical=narrow;\n"
    "  Entity[5] back=small;\n"
    "  Entity[5] back_wide=wider;\n"
    "  for(i32 i=0;i<5;i++){\n"
    "    if(!equal(narrow[i],SEEDS[i]) || !equal(wide[i],SEEDS[i]) || !equal(wider[i],SEEDS[i]) || !equal(small[i],SEEDS[i]) || !equal(physical[i],SEEDS[i]) || !equal(from_const[i],SEEDS[i]) || !equal(back[i],SEEDS[i]) || !equal(back_wide[i],SEEDS[i]))return false;\n"
    "  }\n"
    "  narrow[0].transform.local.code=100; aos[1].transform.previous.pos.x=200.0; back[2].ids.w=300;\n"
    "  if(wide[0].transform.local.code!=6 || narrow[1].transform.previous.pos.x!=8.0 || small[2].ids.w!=18)return false;\n"
    "  for(i32 i=5;i<8;i++){\n"
    "    if(wide.blocks[0].transform.local.pos.x[i]!=0.0 || wide.blocks[0].transform.previous.uv.y[i]!=0.0 || wide.blocks[0].transform.dirty[i] || wide.blocks[0].ids.w[i]!=0 || wide.blocks[0].flags[i]!=0)return false;\n"
    "  }\n"
    "  return wider.blocks[0].transform.local.code[63]==0 && small.blocks[2].transform.previous.code[1]==0 && physical.blocks[1].transform.local.pos.x[1]==99.0 && physical.blocks[1].transform.previous.uv.y[2]==88.0 && physical.blocks[1].transform.dirty[3] && physical.blocks[1].ids.w[3]==77 && physical.blocks[1].flags[3]==66;\n"
    "}\n"
    "bool borrowed(Entity[5] input){aosoa_components(4) Entity[5] split=input;Entity[5] back=split;return equal(input[4],back[4]);}\n"
    "const OK=verify();\n"
    "i64 main(){Entity[5] input=SEEDS;if(!OK || !verify() || !borrowed(input))return 1;print(42);return 0;}\n";
  struct Parser parser; parser_init(&parser,source);
  struct Ast* program=parse_program(&parser); struct CompilerArena storage={0};
  assert(semantic_analyze(program,&storage));
  struct Ast* verified=program->function.program->globals;
  while(verified && (verified->kind!=AST_CONST_DECL || strcmp(verified->var_decl.name,"OK")!=0)) verified=verified->storage_next;
  assert(verified && verified->var_decl.value->comptime.bits==1);
  compiler_arena_dispose(&storage); parser_dispose(&parser);
  check_program("struct Motion alias Motion {vec3 pos;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){Entity seed={{vec3(0)},0};Entity[4] x=seed;aosoa_components(4) Entity[5] y=x;return 0;}", FALSE);
  check_program("struct Motion alias Motion {vec3 pos;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x;Entity[4] y=x;return 0;}", FALSE);
  check_program("struct Motion alias Motion {vec3 pos;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x;aosoa_components(8) Entity[4] y=x;return 0;}", FALSE);
  check_program("struct Motion alias Motion {vec3 pos;} struct Entity alias Entity {Motion motion;u32 flags;} struct Other alias Other {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x;Other[5] y=x;return 0;}", FALSE);
  check_program("struct Motion alias Motion {vec3 pos;} struct Entity alias Entity {Motion motion;u32 flags;} struct Other alias Other {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x;aosoa_components(8) Other[5] y=x;return 0;}", FALSE);
  check_program("struct Motion alias Motion {vec3 pos;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){Entity seed={{vec3(0)},0};Entity* x=&seed;aosoa_components(4) Entity[5] y=x;return 0;}", FALSE);
}

static void aosoa_recursive_assignments(void) {
  const char* source =
    "struct Motion alias Motion {vec3 pos; dvec2 uv; i32 code;}\n"
    "struct Transform alias Transform {Motion local; struct Motion previous; bool dirty;}\n"
    "struct Entity alias Entity {Transform transform; ivec4 ids; u32 flags;}\n"
    "const Entity[5] SEEDS={\n"
    "  {{{vec3(1,2,3),dvec2(4,5),6},{vec3(7,8,9),dvec2(10,11),12},true},ivec4(13,14,15,16),17},\n"
    "  {{{vec3(2,3,4),dvec2(5,6),7},{vec3(8,9,10),dvec2(11,12),13},false},ivec4(14,15,16,17),18},\n"
    "  {{{vec3(3,4,5),dvec2(6,7),8},{vec3(9,10,11),dvec2(12,13),14},true},ivec4(15,16,17,18),19},\n"
    "  {{{vec3(4,5,6),dvec2(7,8),9},{vec3(10,11,12),dvec2(13,14),15},false},ivec4(16,17,18,19),20},\n"
    "  {{{vec3(5,6,7),dvec2(8,9),10},{vec3(11,12,13),dvec2(14,15),16},true},ivec4(17,18,19,20),21}\n"
    "};\n"
    "bool motion_equal(Motion a,Motion b){return a.pos.x==b.pos.x && a.pos.y==b.pos.y && a.pos.z==b.pos.z && a.uv.x==b.uv.x && a.uv.y==b.uv.y && a.code==b.code;}\n"
    "bool equal(Entity a,Entity b){return motion_equal(a.transform.local,b.transform.local) && motion_equal(a.transform.previous,b.transform.previous) && a.transform.dirty==b.transform.dirty && a.ids.x==b.ids.x && a.ids.y==b.ids.y && a.ids.z==b.ids.z && a.ids.w==b.ids.w && a.flags==b.flags;}\n"
    "bool verify(){\n"
    "  Entity[5] aos=SEEDS;\n"
    "  Entity[5] result=SEEDS;\n"
    "  aosoa_components(4) Entity[5] narrow;\n"
    "  aosoa_components(8) Entity[5] wide;\n"
    "  aosoa_components(64) Entity[5] wider;\n"
    "  aosoa_components(1) Entity[5] single;\n"
    "  aosoa_components(4) Entity[5] physical;\n"
    "  for(i32 cycle=0;cycle<2;cycle++){\n"
    "    narrow.blocks[1].transform.local.pos.x[3]=99.0;\n"
    "    narrow.blocks[1].transform.dirty[2]=true;\n"
    "    narrow=aos;\n"
    "    if(narrow.blocks[1].transform.local.pos.x[3]!=0.0 || narrow.blocks[1].transform.dirty[2])return false;\n"
    "    narrow[4].transform.local.pos.y+=10.0;\n"
    "    narrow[4].transform.previous.uv.x+=20.0;\n"
    "    narrow[4].ids.w+=30;\n"
    "    narrow.blocks[1].transform.local.pos.x[1]=99.0;\n"
    "    narrow.blocks[1].transform.previous.uv.y[2]=88.0;\n"
    "    narrow.blocks[1].transform.dirty[3]=true;\n"
    "    narrow.blocks[1].ids.w[3]=77;\n"
    "    narrow.blocks[1].flags[3]=66;\n"
    "    physical=narrow;physical=physical;\n"
    "    if(physical.blocks[1].transform.local.pos.x[1]!=99.0 || physical.blocks[1].transform.previous.uv.y[2]!=88.0 || !physical.blocks[1].transform.dirty[3] || physical.blocks[1].ids.w[3]!=77 || physical.blocks[1].flags[3]!=66)return false;\n"
    "    wide.blocks[0].transform.previous.code[7]=123;\n"
    "    wide.blocks[0].transform.dirty[5]=true;\n"
    "    wide=narrow;wider=wide;single=wider;result=single;\n"
    "    for(i32 i=0;i<5;i++){\n"
    "      Entity expected=SEEDS[i];\n"
    "      if(i==4){expected.transform.local.pos.y+=10.0;expected.transform.previous.uv.x+=20.0;expected.ids.w+=30;}\n"
    "      if(!equal(result[i],expected) || !equal(wide[i],expected) || !equal(physical[i],expected) || !equal(single[i],expected))return false;\n"
    "    }\n"
    "    if(wide.blocks[0].transform.previous.code[7]!=0 || wide.blocks[0].transform.dirty[5] || wider.blocks[0].flags[63]!=0 || narrow.blocks[1].transform.local.pos.x[1]!=99.0)return false;\n"
    "    result[0].transform.local.code=55;\n"
    "    narrow=result;\n"
    "    if(narrow[0].transform.local.code!=55 || wide[0].transform.local.code!=6 || narrow.blocks[1].transform.local.pos.x[1]!=0.0)return false;\n"
    "    narrow=SEEDS;\n"
    "    for(i32 i=0;i<5;i++){if(!equal(narrow[i],SEEDS[i]))return false;}\n"
    "  }\n"
    "  return equal(aos[0],SEEDS[0]) && equal(aos[4],SEEDS[4]);\n"
    "}\n"
    "void borrowed(Entity[5] input){aosoa_components(4) Entity[5] split;split=input;split[4].transform.local.code+=10;input=split;}\n"
    "const OK=verify();\n"
    "i64 main(){Entity[5] input=SEEDS;borrowed(input);if(!OK || !verify() || input[4].transform.local.code!=20 || !equal(input[0],SEEDS[0]))return 1;print(42);return 0;}\n";
  struct Parser parser; parser_init(&parser,source);
  struct Ast* program=parse_program(&parser); struct CompilerArena storage={0};
  assert(semantic_analyze(program,&storage));
  struct Ast* verified=program->function.program->globals;
  while(verified && (verified->kind!=AST_CONST_DECL || strcmp(verified->var_decl.name,"OK")!=0)) verified=verified->storage_next;
  assert(verified && verified->var_decl.value->comptime.bits==1);
  compiler_arena_dispose(&storage); parser_dispose(&parser);
  check_program("struct Motion alias Motion {vec3 pos;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){Entity seed={{vec3(0)},0};Entity[4] x=seed;aosoa_components(4) Entity[5] y;y=x;return 0;}", FALSE);
  check_program("struct Motion alias Motion {vec3 pos;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x;Entity seed={{vec3(0)},0};Entity[4] y=seed;y=x;return 0;}", FALSE);
  check_program("struct Motion alias Motion {vec3 pos;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x;aosoa_components(8) Entity[4] y;y=x;return 0;}", FALSE);
  check_program("struct Motion alias Motion {vec3 pos;} struct Entity alias Entity {Motion motion;u32 flags;} struct Other alias Other {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x;Other seed={{vec3(0)},0};Other[5] y=seed;y=x;return 0;}", FALSE);
  check_program("struct Motion alias Motion {vec3 pos;} struct Entity alias Entity {Motion motion;u32 flags;} struct Other alias Other {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x;aosoa_components(8) Other[5] y;y=x;return 0;}", FALSE);
  check_program("struct Motion alias Motion {vec3 pos;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){Entity seed={{vec3(0)},0};Entity* x=&seed;aosoa_components(4) Entity[5] y;y=x;return 0;}", FALSE);
  check_program("struct Motion alias Motion {vec3 pos;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x;Entity seed={{vec3(0)},0};Entity* y=&seed;y=x;return 0;}", FALSE);
  check_program("struct Motion alias Motion {vec3 pos;} struct Entity alias Entity {Motion motion;u32 flags;} i64 main(){aosoa_components(4) Entity[5] x;const Entity[5] y={{{vec3(0)},0},{{vec3(0)},0},{{vec3(0)},0},{{vec3(0)},0},{{vec3(0)},0}};y=x;return 0;}", FALSE);
}

static void native_views(void) {
  check_program("i64 main(){i32[4] a=0;view i32[] v={a,4};view i32[] c=v;c[1]+=2;v=c;return v[1];}", TRUE);
  check_program("struct P alias P {vec3 pos;i32 n;} i64 main(){P p={vec3(0),1};P[4] a=p;view P[] v={a,4};view struct P[] c=v;c[2].pos.y+=1.0;P q=c[2];v[0]=q;return v[0].n;}", TRUE);
  check_program("i64 main(){view i32[] v;return (i64)v.length;}", TRUE);
  check_program("i64 main(){view i32[] v;v[0.5]=1;return 0;}", FALSE);
  check_program("i64 main(){f32[4] a=0.0;view i32[] v={a,4};return 0;}", FALSE);
  check_program("i64 main(){i32[4] a=0;view i32[] v={a,4};view u32[] u=v;return 0;}", FALSE);
  check_program("i64 main(){const i32[2] a={1,2};view i32[] v={a,2};return 0;}", FALSE);
  check_program("i64 main(){view i32[] v;return *v;}", FALSE);
  check_program("i64 main(){persist view i32[] v;return 0;}", FALSE);
  check_program("i32 f(){view i32[] v;return 0;} const N=f();i64 main(){return N;}", FALSE);
}

static u64 view_test_layout(void* context, struct StructDef* structs, struct Ast* query) {
  (void)context; (void)structs;
  assert(query->type_expr.type == TYPE_I32 && query->type_expr.shape == 0);
  assert(query->kind == AST_SIZE || query->kind == AST_ALIGNMENT);
  return 4;
}

static void view_layout_queries(void) {
  check_program("i64 main(){view i32[] v;usize n=4;usize a=layout_size(v,n);usize b=layout_alignment(v);return (i64)(a+b);}", TRUE);
  check_program("struct P alias P{vec3 pos;u32 n;} i64 main(){view P[] v;return (i64)layout_size(v,4);}", TRUE);
  check_program("i64 main(){view i32[] v;return (i64)layout_size(v,0);}", TRUE);
  check_program("i64 main(){view i32[] v;return (i64)layout_size(v,-1);}", FALSE);
  check_program("i64 main(){view i32[] v;i32 n=4;return (i64)layout_size(v,n);}", FALSE);
  check_program("i64 main(){view i32[] v;return (i64)layout_size(v,1.5);}", FALSE);
  check_program("i64 main(){i32[4] v=0;return (i64)layout_size(v,4);}", FALSE);
  check_program("i64 main(){view i32[] v;return (i64)layout_alignment(v.data);}", FALSE);
  check_program("i64 main(){view i32[] v;return (i64)layout_size(v[0],4);}", FALSE);
  struct Parser parser;
  parser_init(&parser, "i64 main(){view i32[] v;const A=layout_size(v,3);const B=layout_alignment(v);const C=layout_size(v,(usize)-1);i32[A+B] a=0;return (i64)C;}");
  struct CompilerArena storage={0};
  struct Ast* program=parse_program(&parser);
  assert(semantic_analyze_unit_with_layout(program,TRUE,view_test_layout,NULL,&storage));
  struct Ast** body=program->function.body->block.statements;
  assert(body[1]->var_decl.value->comptime.bits == 12);
  assert(body[2]->var_decl.value->comptime.bits == 4);
  assert(body[3]->var_decl.value->comptime.bits == 0);
  assert(body[4]->array_decl.length == 16);
  compiler_arena_dispose(&storage);parser_dispose(&parser);
}

static void view_binding(void) {
  check_program("i64 main(){i32[4] a=0;view i32[] v;bool ok=layout_bind(&v,a,16,4);if(ok)v[0]=42;return 0;}", TRUE);
  check_program("i64 main(){view i32[] v;bool ok=layout_bind(&v,null,0,0);return 0;}", TRUE);
  check_program("i64 main(){view i32[] v;void* mem=null;bool ok=layout_bind(&v,mem,16,4);return 0;}", TRUE);
  check_program("i64 main(){i32[4] a=0;view i32[] v;bool ok=layout_bind(v,a,16,4);return 0;}", FALSE);
  check_program("i64 main(){i32[4] a=0;bool ok=layout_bind(&a[0],a,16,4);return 0;}", FALSE);
  check_program("i64 main(){view i32[] v;bool ok=layout_bind(&v,null,0);return 0;}", FALSE);
  check_program("i64 main(){view i32[] v;f32[4] a=0.0;bool ok=layout_bind(&v,a,16,4);return 0;}", FALSE);
  check_program("i64 main(){view i32[] v;i32** p=null;bool ok=layout_bind(&v,p,16,4);return 0;}", FALSE);
  check_program("i64 main(){view i32[] v;const i32[2] a={1,2};bool ok=layout_bind(&v,a,8,2);return 0;}", FALSE);
  check_program("i64 main(){view i32[] v;i32 n=4;bool ok=layout_bind(&v,null,0,n);return 0;}", FALSE);
  check_program("i64 main(){view i32[] v;bool ok=layout_bind(&v,null,-1,0);return 0;}", FALSE);
  check_program("i64 main(){view i32[] v;layout_bind(&v,null,0,0);return 0;}", FALSE);
  check_program("i64 main(){view i32[] v;const OK=layout_bind(&v,null,0,0);return 0;}", FALSE);
  check_program("bool layout_bind(i32 x){return x==0;} i64 main(){bool ok=layout_bind(0);return 0;}", TRUE);
}

static u64 soa_view_test_layout(void* context, struct StructDef* structs, struct Ast* query) {
  (void)context; (void)structs;
  assert(query->type_expr.shape == 0);
  assert(query->kind == AST_SIZE || query->kind == AST_ALIGNMENT);
  switch (query->type_expr.type) {
    case TYPE_U8: return 1;
    case TYPE_R64: return 8;
    case TYPE_I32: return 4;
    default: assert(0); return 0;
  }
}
static void native_soa_view(void) {
  const char* head = "struct P alias P{u8 tag; f64 weight; i32 value;} ";
  const char* positive[] = {
    "i64 main(){view soa P[] v;align(16) u8[128] a=0; if(!layout_bind(&v,a,size(a),5)) return 1;v.value[4]+=2;v.weight[1]=2.0;v.tag[0]=7; i32* p=&v.value[4];v.length=2; view soa P[] copy=v;copy=v;return (i64)*p;}",
    "i64 main(){view soa struct P[] v;void* p=null;bool ok=layout_bind(&v,p,0,0);usize n=layout_size(v,9);return (i64)(n+layout_alignment(v));}",
    "i64 main(){view soa P[] v;u8* p=null;bool ok=layout_bind(&v,p,0,0);return 0;}"
  };
  const char* negative[] = {
    "i64 main(){view soa P[] v;return v.missing[0];}",
    "i64 main(){view soa P[] v;i32* p=v.value;return 0;}",
    "i64 main(){view soa P[] v;P[2] a={ {0,0.0,0},{0,0.0,0} };bool ok=layout_bind(&v,a,32,2);return 0;}",
    "i64 main(){view soa P[] v;const u8[2] a={1,2};bool ok=layout_bind(&v,a,2,1);return 0;}",
    "i64 main(){view soa P[] v;u8** p=null;bool ok=layout_bind(&v,p,8,1);return 0;}",
    "i64 main(){view soa P[] v;return (i64)layout_size(v,-1);}",
    "i64 main(){view soa P[] v;return (i64)layout_size(v,1.5);}",
    "i64 main(){view soa P[] v;view P[] a;v=a;return 0;}",
    "i64 main(){view soa P[] v;return (i64)v.extent;}",
    "i64 main(){view soa P[] v;return (i64)v.data;}",
    "i64 main(){view soa P[] v;layout_bind(&v,null,0,0);return 0;}"
  };
  char source[2048];
  for (size_t i=0;i<sizeof(positive)/sizeof(*positive);i++) {
    snprintf(source,sizeof(source),"%s%s",head,positive[i]);check_program(source,TRUE);
  }
  for (size_t i=0;i<sizeof(negative)/sizeof(*negative);i++) {
    snprintf(source,sizeof(source),"%s%s",head,negative[i]);check_program(source,FALSE);
  }
  check_program("struct P alias P{vec3 pos;bool active; i32 length; i32 blocks;} i64 main(){view soa P[] v;v.pos[2]+=vec3(1);v.pos[0].y+=2.0;v.pos[1].xy=vec2(1);bool* p=&v.active[0];v.length[2]=4;v.blocks[0]=3;v.length=3;return v.length[2];}",TRUE);
  check_program("struct soa alias soa{i32 x;} i64 main(){view soa[] v;return 0;}",TRUE);
  snprintf(source,sizeof(source),"%si64 main(){view soa P[] v;const A=layout_size(v,3);const B=layout_alignment(v);const C=layout_size(v,(usize)-1);const D=layout_size(v,0);i32[A+B] a=0;return (i64)(C+D);}",head);
  struct Parser parser;parser_init(&parser,source);
  struct CompilerArena storage={0};struct Ast* program=parse_program(&parser);
  assert(semantic_analyze_unit_with_layout(program,TRUE,soa_view_test_layout,NULL,&storage));
  struct Ast* fn=program;
  assert(fn);
  struct Ast** body=fn->function.body->block.statements;
  assert(body[1]->var_decl.value->comptime.bits==48);
  assert(body[2]->var_decl.value->comptime.bits==8);
  assert(body[3]->var_decl.value->comptime.bits==0);
  assert(body[4]->var_decl.value->comptime.bits==0);
  assert(body[5]->array_decl.length==56);
  compiler_arena_dispose(&storage);parser_dispose(&parser);
}

static void soa_view_records(void) {
  const char* head = "struct P alias P{u8 tag; vec3 pos; f64 weight; i32 length; i32 blocks; bool active;} ";
  const char* positive[] = {
    "i64 main(){view soa P[] v; P p={1,vec3(1),2.0,3,4,true}; v[0]=p; P copy=v[0]; v[1]=v[0]; v[1]=v[1]; return copy.length;}",
    "P pass(P x){return x;} P read(){view soa P[] v;return v[0];} i64 main(){view soa P[] v;v[0]=pass(v[1]);P p=read();return p.blocks;}",
    "i64 main(){view soa P[] v;v[0].tag=1;v[0].pos+=vec3(2);v[0].pos.y+=3.0;v[0].pos.xy=v[1].pos.yx;v[0].weight+=2.0;v[0].length=5;v[0].blocks=6;v[0].active=true;v.length=3; i32* a=&v[0].length; f32* b=&v[0].pos.z;return (i64)*a+(i64)*b;}",
    "i64 main(){view soa P[] v;P zero={0,vec3(0),0.0,0,0,false};P[2] a=zero;soa P[2] s;aosoa(2) P[2] b;aosoa_components(2) P[2] c;v[0]=a[0];s[0]=v[0];v[1]=b[0];c[0]=v[1];return 0;}",
    "i64 main(){view soa struct P[] v;P p={1,vec3(2),3.0,4,5,true};v[0]=p;return v[0].blocks;}"
  };
  const char* negative[] = {
    "i64 main(){view soa P[] v;P* p=&v[0];return 0;}",
    "struct Q alias Q{u8 tag;vec3 pos;f64 weight;i32 length;i32 blocks;bool active;} i64 main(){view soa P[] v;Q q={0,vec3(0),0.0,0,0,false};v[0]=q;return 0;}",
    "i64 main(){view soa P[] v;P p={0,vec3(0),0.0,0,0,false};v[0]+=p;return 0;}",
    "i64 main(){view soa P[] v;return v[0].missing;}",
    "i64 main(){view soa P[] v;return v[1.5].length;}",
    "i64 main(){view soa P[] v;P p=v;return 0;}",
    "P make(){view soa P[] v;return v[0];} const VALUE=make(); i64 main(){return 0;}"
  };
  char source[4096];
  for (size_t i=0;i<sizeof(positive)/sizeof(*positive);i++) {
    snprintf(source,sizeof(source),"%s%s",head,positive[i]);check_program(source,TRUE);
  }
  for (size_t i=0;i<sizeof(negative)/sizeof(*negative);i++) {
    snprintf(source,sizeof(source),"%s%s",head,negative[i]);check_program(source,FALSE);
  }
  check_program("struct P alias P{i32 x;void change(){x=1;}} i64 main(){view soa P[] v;v[0].change();return 0;}",FALSE);
}

static void native_aosoa_view(void) {
  const char* head = "struct P alias P{u8 tag; f64 weight; i32 value;} ";
  const char* positive[] = {
    "i64 main(){view aosoa(4) P[] v;align(16) u8[128] a=0;if(!layout_bind(&v,a,size(a),5))return 1;v.value[4]+=2;v[1].weight=2.0;v.tag[0]=7;P p=v[4];v[0]=p;v[0]=v[0];i32* q=&v[4].value;v.length=2;view aosoa(4) P[] copy=v;copy=v;return (i64)*q;}",
    "i64 main(){view aosoa(1) struct P[] v;void* p=null;bool ok=layout_bind(&v,p,0,0);return (i64)(layout_size(v,9)+layout_alignment(v));}",
    "i64 main(){view aosoa(64) P[] v;u8* p=null;bool ok=layout_bind(&v,p,0,0);return 0;}"
  };
  const char* negative[] = {
    "i64 main(){view aosoa(4) P[] v;view aosoa(8) P[] w=v;return 0;}",
    "i64 main(){view aosoa(4) P[] v;view soa P[] w=v;return 0;}",
    "i64 main(){view aosoa(4) P[] v;P* p=&v[0];return 0;}",
    "i64 main(){view aosoa(4) P[] v;i32* p=v.value;return 0;}",
    "i64 main(){view aosoa(4) P[] v;return (i64)v.data;}",
    "i64 main(){view aosoa(4) P[] v;return (i64)v.extent;}",
    "i64 main(){view aosoa(4) P[] v;return (i64)layout_size(v,-1);}",
    "i64 main(){view aosoa(4) P[] v;layout_bind(&v,null,0,0);return 0;}",
    "i64 main(){view aosoa(4) P[] v;return v.missing[0];}"
  };
  char source[4096];
  for (size_t i=0;i<sizeof(positive)/sizeof(*positive);i++) {
    snprintf(source,sizeof(source),"%s%s",head,positive[i]);check_program(source,TRUE);
  }
  for (size_t i=0;i<sizeof(negative)/sizeof(*negative);i++) {
    snprintf(source,sizeof(source),"%s%s",head,negative[i]);check_program(source,FALSE);
  }
  check_program("struct P alias P{vec3 pos;bool active;i32 length;i32 blocks;} i64 main(){view aosoa(8) P[] v;v.pos[2]+=vec3(1);v[0].pos.y+=2.0;v[1].pos.xy=vec2(1);bool* p=&v.active[0];v.length[2]=4;v[0].blocks=3;v.length=3;return v.length[2];}",TRUE);
  check_program("struct aosoa alias aosoa{i32 x;} i64 main(){view aosoa[] v;return 0;}",TRUE);
  snprintf(source,sizeof(source),"%si64 main(){view aosoa(4) P[] v;const A=layout_size(v,5);const B=layout_alignment(v);const C=layout_size(v,(usize)-1);const D=layout_size(v,0);const E=layout_size(v,4);i32[A+B] a=0;return (i64)(C+D+E);}",head);
  struct Parser parser;parser_init(&parser,source);
  struct CompilerArena storage={0};struct Ast* program=parse_program(&parser);
  assert(semantic_analyze_unit_with_layout(program,TRUE,soa_view_test_layout,NULL,&storage));
  struct Ast** body=program->function.body->block.statements;
  assert(body[1]->var_decl.value->comptime.bits==112);
  assert(body[2]->var_decl.value->comptime.bits==8);
  assert(body[3]->var_decl.value->comptime.bits==0);
  assert(body[4]->var_decl.value->comptime.bits==0);
  assert(body[5]->var_decl.value->comptime.bits==56);
  assert(body[6]->array_decl.length==120);
  compiler_arena_dispose(&storage);parser_dispose(&parser);
}

static void aosoa_view_blocks(void) {
  const char* head = "struct P alias P{u8 tag;vec3 position;f32 x;bool active;i32 blocks;} ";
  const char* positive[] = {
    "void bump(f32[4] x){x[1]+=1.0;} i64 main(){view aosoa(4) P[] v;v.blocks[1].x[0]=2.0;bump(v.blocks[1].x);simd f32[4] p=vector_load_unaligned(v.blocks[1].x,4);vector_store_unaligned(v.blocks[1].x,p+1.0);v.blocks[0].position[1].y+=2.0;v.blocks[1].active[3]=true;bool* q=&v.blocks[1].active[3];return (i64)v.blocks[1].x[0];}",
    "i64 main(){view aosoa(4) P[] v;aosoa(4) P[5] fixed;v.blocks[1]=fixed.blocks[0];fixed.blocks[1]=v.blocks[0];v.blocks[0]=v.blocks[1];v[0].blocks=2;v[0].blocks+=3;v.blocks[1].blocks[3]=4;return v[0].blocks;}",
    "i64 main(){aosoa(64) P[5] fixed;view aosoa(64) P[] v;v.blocks[0]=fixed.blocks[0];return (i64)size(v.blocks[0].x);}",
    "i64 main(){view aosoa(1) P[] v;return (i64)size(v.blocks[0]);}"
  };
  const char* negative[] = {
    "i64 main(){view aosoa(4) P[] v;return (i64)size(v.blocks);}",
    "i64 main(){view aosoa(4) P[] v;return (i64)v.blocks[0].x[4];}",
    "i64 main(){view aosoa(4) P[] v;return (i64)v.blocks[0].x[-1];}",
    "i64 main(){view aosoa(4) P[] v;return v.blocks[0].missing[0];}",
    "void bump(f32[8] x){} i64 main(){view aosoa(4) P[] v;bump(v.blocks[0].x);return 0;}",
    "i64 main(){view aosoa(4) P[] v;simd f32[8] x=vector_load_unaligned(v.blocks[0].x,8);return 0;}",
    "i64 main(){view aosoa(4) P[] v;view aosoa(8) P[] w;v.blocks[0]=w.blocks[0];return 0;}",
    "i64 main(){view aosoa(4) P[] v;return (i64)v.blocks[0.5].x[0];}",
    "i64 main(){view aosoa(4) P[] v;const A=v.blocks[0].x[0];return 0;}"
  };
  char source[4096];
  for (size_t i=0;i<sizeof(positive)/sizeof(*positive);i++) {
    snprintf(source,sizeof(source),"%s%s",head,positive[i]);check_program(source,TRUE);
  }
  for (size_t i=0;i<sizeof(negative)/sizeof(*negative);i++) {
    snprintf(source,sizeof(source),"%s%s",head,negative[i]);check_program(source,FALSE);
  }
}

static u64 component_view_test_layout(void* context, struct StructDef* structs, struct Ast* query) {
  (void)context;
  assert(query->type_expr.type == TYPE_STRUCT && query->type_expr.shape == 0);
  assert(strncmp(query->type_expr.struct_name, "$aocblock_4_0_", 14) == 0);
  struct StructDef* block = structs;
  while (block && strcmp(block->name, query->type_expr.struct_name)) block=block->next;
  assert(block && block->field_count == 3);
  assert(block->fields[0].type == TYPE_STRUCT && !block->fields[0].array_length);
  assert(block->fields[1].array_length == 4 && block->fields[2].array_length == 4);
  return query->kind == AST_ALIGNMENT ? 8 : 96;
}
static void component_view_storage(void) {
  const char* head = "struct P alias P{vec3 pos;f64 mass;u8 tag;} ";
  const char* positive[] = {
    "void bump(f32[4] a){a[0]+=1.0;} i64 main(){view aosoa_components(4) P[] v;align(16) u8[256] raw=0;if(!layout_bind(&v,raw,size(raw),5))return 1;v.blocks[1].pos.x[0]=2.0;bump(v.blocks[1].pos.x);simd f32[4] p=vector_load_unaligned(v.blocks[1].pos.x,4);vector_store_unaligned(v.blocks[1].pos.y,p);v.blocks[0].mass[3]=2.0;v.blocks[0].tag[2]=7;f32* x=&v.blocks[0].pos.z[1];return (i64)*x;}",
    "i64 main(){view aosoa_components(4) P[] v;aosoa_components(4) P[5] fixed;v.blocks[1]=fixed.blocks[0];fixed.blocks[1]=v.blocks[0];view aosoa_components(4) P[] w=v;w=v;return (i64)size(w.blocks[0]);}",
    "i64 main(){aosoa_components(64) P[5] fixed;view aosoa_components(64) P[] v;v.blocks[0]=fixed.blocks[0];return (i64)size(v.blocks[0].pos.x);}",
    "i64 main(){view aosoa_components(1) struct P[] v;return (i64)layout_alignment(v);}",
    "i64 main(){view aosoa_components(4) P[] v;return (i64)v.pos.x[0];}",
    "i64 main(){view aosoa_components(4) P[] v;return (i64)v.mass[0];}",
    "i64 main(){view aosoa_components(4) P[] v;return (i64)v.pos[0].x;}"
  };
  const char* negative[] = {
    "i64 main(){view aosoa_components(4) P[] v;P* p=&v[0];return 0;}",
    "i64 main(){view aosoa_components(4) P[] v;view aosoa(4) P[] w=v;return 0;}",
    "i64 main(){view aosoa_components(4) P[] v;view aosoa_components(8) P[] w=v;return 0;}",
    "i64 main(){view aosoa_components(4) P[] v;return (i64)v.blocks[0].pos.x[4];}",
    "i64 main(){view aosoa_components(4) P[] v;return (i64)v.blocks[0].pos.w[0];}",
    "i64 main(){view aosoa_components(4) P[] v;return (i64)size(v.blocks);}",
    "i64 main(){view aosoa_components(4) P[] v;const A=v.blocks[0].pos.x[0];return 0;}"
  };
  char source[4096];
  for(size_t i=0;i<sizeof(positive)/sizeof(*positive);i++){snprintf(source,sizeof(source),"%s%s",head,positive[i]);check_program(source,TRUE);}
  for(size_t i=0;i<sizeof(negative)/sizeof(*negative);i++){snprintf(source,sizeof(source),"%s%s",head,negative[i]);check_program(source,FALSE);}
  check_program("struct aosoa_components alias aosoa_components{i32 x;} i64 main(){view aosoa_components[] v;return 0;}",TRUE);
  check_program("struct Q alias Q{ivec4 i;dvec2 d;bool active;} i64 main(){view aosoa_components(8) Q[] v;v.blocks[0].i.w[2]=3;v.blocks[0].d.y[3]=2.0;v.blocks[0].active[0]=true;return 0;}",TRUE);
  snprintf(source,sizeof(source),"%si64 main(){view aosoa_components(4) P[] v;const A=layout_size(v,5);const B=layout_alignment(v);const C=layout_size(v,(usize)-1);const D=layout_size(v,0);const E=layout_size(v,4);return (i64)(A+B+C+D+E);}",head);
  struct Parser parser;parser_init(&parser,source);
  struct CompilerArena storage={0};struct Ast* program=parse_program(&parser);
  assert(semantic_analyze_unit_with_layout(program,TRUE,component_view_test_layout,NULL,&storage));
  struct Ast** body=program->function.body->block.statements;
  assert(body[1]->var_decl.value->comptime.bits==192);
  assert(body[2]->var_decl.value->comptime.bits==8);
  assert(body[3]->var_decl.value->comptime.bits==0);
  assert(body[4]->var_decl.value->comptime.bits==0);
  assert(body[5]->var_decl.value->comptime.bits==96);
  compiler_arena_dispose(&storage);parser_dispose(&parser);
}

static void component_view_logical(void) {
  const char* head = "struct P alias P{u8 tag;dvec2 d;vec3 pos;ivec4 v;bool active;f64 mass;} ";
  const char* positive[] = {
    "i64 main(){view aosoa_components(4) P[] p;p.pos.x[4]=2.0;p.pos.y[4]+=1.0;p.d.y[5]*=2.0;p.v.w[5]+=3;p.active[5]=true;p.mass[5]=4.0;p.tag[5]=7;f32* a=&p.pos.z[5];return (i64)*a;}",
    "i32 next(){return 4;} i64 main(){view aosoa_components(64) P[] p;p.pos.z[next()]+=2.0;view aosoa_components(64) P[] q=p;q.length=4;return (i64)q.pos.x[3];}",
    "i64 main(){view aosoa_components(1) P[] p;p.blocks[0].d.x[0]=2.0;p.d.x[0]=3.0;return (i64)p.blocks[0].d.x[0];}",
    "i64 main(){view aosoa_components(8) P[] p;f64* a=&p.d.y[0];i32* b=&p.v.w[0];bool* c=&p.active[0];if(*c)return (i64)*a+*b;return 0;}",
    "i64 main(){view aosoa_components(4) P[] p;vec3 x=p.pos[0];return (i64)x.x;}"
  };
  const char* negative[] = {
    "i64 main(){view aosoa_components(4) P[] p;return (i64)p.pos.w[0];}",
    "i64 main(){view aosoa_components(4) P[] p;return (i64)p.d.z[0];}",
    "i64 main(){view aosoa_components(4) P[] p;return (i64)p.mass.x[0];}",
    "i64 main(){view aosoa_components(4) P[] p;return (i64)p.pos.x.y[0];}",
    "i64 main(){view aosoa_components(4) P[] p;return (i64)p.pos.x[1.0];}",
    "i64 main(){view aosoa_components(4) P[] p;P* x=&p[0];return 0;}",
    "void use(f32[4] a){} i64 main(){view aosoa_components(4) P[] p;use(p.pos.x);return 0;}",
    "i64 main(){view aosoa_components(4) P[] p;const A=p.pos.x[0];return 0;}",
    "i64 main(){view aosoa_components(4) P[] p;f64* x=&p.pos.x[0];return 0;}"
  };
  char source[4096];
  for(size_t i=0;i<sizeof(positive)/sizeof(*positive);i++){snprintf(source,sizeof(source),"%s%s",head,positive[i]);check_program(source,TRUE);}
  for(size_t i=0;i<sizeof(negative)/sizeof(*negative);i++){snprintf(source,sizeof(source),"%s%s",head,negative[i]);check_program(source,FALSE);}
}

static void component_view_vectors(void) {
  const char* head = "struct P alias P{u8 tag;vec3 pos;dvec2 d;ivec4 ids;f32 mass;} ";
  const char* positive[] = {
    "i64 main(){view aosoa_components(4) P[] p;vec3 v=p.pos[4];p.pos[4]=v;p.pos[4]+=vec3(1,2,3);p.pos[4]*=2.0;return (i64)p.pos[4].x;}",
    "i64 main(){view aosoa_components(8) P[] p;p.pos[0].xy=p.pos[1].yx;p.pos[0].xz+=vec2(2);p.pos[0].g+=1.0;f32* y=&p.pos[0].y;return (i64)*y;}",
    "i64 main(){view aosoa_components(64) P[] p;p.d[64]=dvec2(3,4);p.d[64]*=2.0;p.ids[64]=ivec4(1,2,3,4);p.ids[64]<<=1;return (i64)p.d[64].y+p.ids[64].w;}",
    "vec3 twice(vec3 x){return x*2.0;} i64 main(){view aosoa_components(1) P[] p;p.pos[1]=twice(p.pos[0]);i32 lane=2;return (i64)p.pos[1][lane];}",
    "i64 main(){view aosoa_components(4) P[] p;view aosoa_components(4) P[] q=p;q.pos[0]=p.pos[0];return 0;}"
  };
  const char* negative[] = {
    "i64 main(){view aosoa_components(4) P[] p;vec3* a=&p.pos[0];return 0;}",
    "i64 main(){view aosoa_components(4) P[] p;p.pos[0]=dvec3(1);return 0;}",
    "i64 main(){view aosoa_components(4) P[] p;p.pos[0].xx=vec2(1);return 0;}",
    "i64 main(){view aosoa_components(4) P[] p;p.pos[0].w=1.0;return 0;}",
    "i64 main(){view aosoa_components(4) P[] p;i32 lane=1;p.pos[0][lane]=1.0;return 0;}",
    "i64 main(){view aosoa_components(4) P[] p;f32* a=&p.pos[0][1];return 0;}",
    "i64 main(){view aosoa_components(4) P[] p;vec3* a=p.pos;return 0;}",
    "i64 main(){view aosoa_components(4) P[] p;const A=p.pos[0];return 0;}",
    "vec3 get(){view aosoa_components(4) P[] p;return p.pos[0];} const A=get();i64 main(){return 0;}",
    "i64 main(){view aosoa_components(4) P[] p;P a=p[0];p[0]+=a;return 0;}"
  };
  char source[4096];
  for(size_t i=0;i<sizeof(positive)/sizeof(*positive);i++){snprintf(source,sizeof(source),"%s%s",head,positive[i]);check_program(source,TRUE);}
  for(size_t i=0;i<sizeof(negative)/sizeof(*negative);i++){snprintf(source,sizeof(source),"%s%s",head,negative[i]);check_program(source,FALSE);}
}

static void component_view_records(void) {
  const char* head = "struct P alias P{u8 tag;vec3 pos;dvec2 d;ivec4 ids;bool active;i32 length;vec2 blocks;f32 mass;} ";
  const char* positive[] = {
    "i64 main(){view aosoa_components(4) P[] p;P a=p[4];p[0]=a;p[1]=p[0];p[1]=p[1];return a.length;}",
    "P update(P a){a.pos+=vec3(1);return a;} P get(){view aosoa_components(8) P[] p;return p[0];} i64 main(){view aosoa_components(8) P[] p;p[0]=update(p[1]);P a=get();return a.ids.w;}",
    "i64 main(){view aosoa_components(64) P[] p;p[64].pos+=vec3(1);p[64].pos.y+=2.0;p[64].pos.xy=p[0].pos.yx;p[64].ids<<=1;p[64].d*=2.0;p[64].active=true;p[64].length=3;p[64].blocks=vec2(3,4);p[64].blocks.x+=2.0;f32* x=&p[64].blocks.y;return (i64)*x;}",
    "i64 main(){view aosoa_components(1) struct P[] p;P a={1,vec3(1),dvec2(2),ivec4(3),true,4,vec2(5),6.0};p[0]=a;P[2] aos=a;soa P[2] s;aosoa(2) P[2] b;aosoa_components(2) P[2] c;p[1]=aos[0];s[0]=p[1];p[0]=b[0];c[0]=p[0];return 0;}",
    "i64 main(){view aosoa_components(4) P[] p;view aosoa_components(4) P[] q=p;q[0]=p[1];return (i64)p[0].mass;}"
  };
  const char* negative[] = {
    "i64 main(){view aosoa_components(4) P[] p;P* q=&p[0];return 0;}",
    "i64 main(){view aosoa_components(4) P[] p;vec3* q=&p[0].pos;return 0;}",
    "struct Q alias Q{u8 tag;vec3 pos;dvec2 d;ivec4 ids;bool active;i32 length;vec2 blocks;f32 mass;} i64 main(){view aosoa_components(4) P[] p;Q q={1,vec3(1),dvec2(2),ivec4(3),true,4,vec2(5),6.0};p[0]=q;return 0;}",
    "i64 main(){view aosoa_components(4) P[] p;P a=p[0];p[0]+=a;return 0;}",
    "i64 main(){view aosoa_components(4) P[] p;return p[0].missing;}",
    "i64 main(){view aosoa_components(4) P[] p;return p[0.5].length;}",
    "P get(){view aosoa_components(4) P[] p;return p[0];} const A=get();i64 main(){return 0;}"
  };
  char source[4096];
  for(size_t i=0;i<sizeof(positive)/sizeof(*positive);i++){snprintf(source,sizeof(source),"%s%s",head,positive[i]);check_program(source,TRUE);}
  for(size_t i=0;i<sizeof(negative)/sizeof(*negative);i++){snprintf(source,sizeof(source),"%s%s",head,negative[i]);check_program(source,FALSE);}
  check_program("struct Q alias Q{i32 x;void change(){x=1;}} i64 main(){view aosoa_components(4) Q[] p;p[0].change();return 0;}",FALSE);
}

static u64 recursive_component_view_layout(void* context, struct StructDef* structs, struct Ast* query) {
  (void)context;
  assert(query->type_expr.type == TYPE_STRUCT && query->type_expr.shape == 0);
  struct StructDef* block = structs;
  while (block && strcmp(block->name, query->type_expr.struct_name)) block=block->next;
  assert(block && !strcmp(recursive_group_record_tag(block), "E") && block->field_count == 3);
  assert(block->fields[0].type == TYPE_STRUCT && !block->fields[0].array_length);
  assert(block->fields[1].array_length == 4);
  struct StructDef* nested=structs;
  while(nested && strcmp(nested->name,block->fields[0].struct_name))nested=nested->next;
  assert(nested && !strcmp(recursive_group_record_tag(nested), "T") && nested->field_count==2);
  assert(nested->fields[0].type==TYPE_STRUCT && nested->fields[1].array_length==4);
  return query->kind == AST_ALIGNMENT ? 8 : 128;
}
static void recursive_component_view(void) {
  const char* head="struct T alias T{vec3 pos;f64 mass;} struct E alias E{T t;u32 tag;ivec2 ids;} ";
  const char* positive[]={
    "i64 main(){view aosoa_components(4) E[] v;v[0]=v[1];return 0;}",
    "i64 main(){view aosoa_components(4) E[] v;E e=v[0];return 0;}",
    "i64 main(){view aosoa_components(4) E[] v;return (i64)v[0].tag;}",
    "i64 main(){view aosoa_components(4) E[] v;T t=v.t[0];return 0;}",
    "void bump(f32[4] x){x[0]+=1.0;} i64 main(){view aosoa_components(4) E[] v;align(16) u8[512] raw=0;if(!layout_bind(&v,raw,size(raw),5))return 1;v.blocks[1].t.pos.x[3]=2.0;bump(v.blocks[1].t.pos.x);simd f32[4] x=vector_load_unaligned(v.blocks[1].t.pos.x,4);vector_store_unaligned(v.blocks[1].t.pos.y,x);v.blocks[0].t.mass[3]=2.0;v.blocks[0].tag[2]=7;v.blocks[0].ids.y[0]=3;f32* p=&v.blocks[0].t.pos.z[1];return (i64)*p;}",
    "i64 main(){view aosoa_components(4) E[] v;aosoa_components(4) E[5] fixed;fixed.blocks[0]=v.blocks[1];v.blocks[1]=fixed.blocks[0];view aosoa_components(4) E[] w=v;w=v;return (i64)size(w.blocks[0]);}",
    "i64 main(){aosoa_components(64) E[5] fixed;view aosoa_components(64) E[] v;v.blocks[0]=fixed.blocks[0];return (i64)size(v.blocks[0].t.pos.x);}",
    "i64 main(){view aosoa_components(1) struct E[] v;v.blocks[0].t.mass[0]=1.0;return (i64)layout_alignment(v);}",
  };
  const char* negative[]={
    "i64 main(){view aosoa_components(4) E[] v;vec3 p=v.t.mass[0];return 0;}",
    "i64 main(){view aosoa_components(4) E[] v;return (i64)v.blocks[0].t.pos.x[4];}",
    "i64 main(){view aosoa_components(4) E[] v;return (i64)v.blocks[0].t.pos.w[0];}",
    "i64 main(){view aosoa_components(4) E[] v;const A=v.blocks[0].t.pos.x[0];return 0;}",
    "i64 main(){view aosoa_components(4) E[] v;view aosoa_components(8) E[] w=v;return 0;}",
    "i64 main(){view aosoa_components(4) E[] v;aosoa_components(8) E[5] fixed;v.blocks[0]=fixed.blocks[0];return 0;}",
  };
  char source[4096];
  for(size_t i=0;i<sizeof(positive)/sizeof(*positive);i++){snprintf(source,sizeof(source),"%s%s",head,positive[i]);check_program(source,TRUE);}
  for(size_t i=0;i<sizeof(negative)/sizeof(*negative);i++){snprintf(source,sizeof(source),"%s%s",head,negative[i]);check_program(source,FALSE);}
  check_program("struct T alias T{vec3 pos;} struct M alias M{struct T t;bool active;} struct E alias E{M m;dvec2 uv;} i64 main(){view aosoa_components(8) E[] v;v.blocks[0].m.t.pos.x[7]=3.0;v.blocks[0].m.active[0]=true;v.blocks[0].uv.y[0]=1.0;return 0;}",TRUE);
  snprintf(source,sizeof(source),"%si64 main(){view aosoa_components(4) E[] v;const A=layout_size(v,5);const B=layout_alignment(v);const C=layout_size(v,(usize)-1);const D=layout_size(v,0);const E_SIZE=layout_size(v,4);return (i64)(A+B+C+D+E_SIZE);}",head);
  struct Parser parser;parser_init(&parser,source);
  struct CompilerArena storage={0};struct Ast* program=parse_program(&parser);
  assert(semantic_analyze_unit_with_layout(program,TRUE,recursive_component_view_layout,NULL,&storage));
  struct Ast** body=program->function.body->block.statements;
  assert(body[1]->var_decl.value->comptime.bits==256);
  assert(body[2]->var_decl.value->comptime.bits==8);
  assert(body[3]->var_decl.value->comptime.bits==0);
  assert(body[4]->var_decl.value->comptime.bits==0);
  assert(body[5]->var_decl.value->comptime.bits==128);
  compiler_arena_dispose(&storage);parser_dispose(&parser);
}

static void recursive_component_view_logical(void) {
  const char* head="struct T alias T{vec3 pos;f64 mass;} struct M alias M{T t;dvec2 uv;bool active;} struct E alias E{M m;u32 tag;ivec4 ids;} ";
  const char* positive[]={
    "i64 main(){view aosoa_components(4) E[] v;E e=v[0];return 0;}",
    "i64 main(){view aosoa_components(4) E[] v;M m=v.m[0];return 0;}",
    "i32 next(){return 4;} i64 main(){view aosoa_components(4) E[] v;v.m.t.pos.x[next()]+=2.0;v.m.t.mass[4]=3.0;v.m.uv.y[4]*=2.0;v.m.active[4]=true;v.tag[4]=7;v.ids.w[4]+=1;f32* p=&v.m.t.pos.z[4];return (i64)*p;}",
    "i64 main(){view aosoa_components(1) E[] v;v.m.t.pos.y[1]=3.0;return (i64)v.blocks[1].m.t.pos.y[0];}",
    "i64 main(){view aosoa_components(64) E[] v;view aosoa_components(64) E[] w=v;w.length=5;f64* p=&w.m.t.mass[4];return (i64)*p;}",
    "i64 main(){view aosoa_components(8) E[] v;bool* p=&v.m.active[0];i32* q=&v.ids.w[0];*p=true;return *q;}",
  };
  const char* negative[]={
    "i64 main(){view aosoa_components(4) E[] v;return (i64)v.m.t.pos.w[0];}",
    "i64 main(){view aosoa_components(4) E[] v;return (i64)v.m.t.mass.x[0];}",
    "i64 main(){view aosoa_components(4) E[] v;return (i64)v.m.t.pos.x[1.0];}",
    "i64 main(){view aosoa_components(4) E[] v;return (i64)v.m.t.pos.x.y[0];}",
    "i64 main(){view aosoa_components(4) E[] v;vec3 p=v.m.t.mass[0];return 0;}",
    "void use(f32[4] a){} i64 main(){view aosoa_components(4) E[] v;use(v.m.t.pos.x);return 0;}",
    "i64 main(){view aosoa_components(4) E[] v;const A=v.m.t.pos.x[0];return 0;}",
    "i64 main(){view aosoa_components(4) E[] v;f64* p=&v.m.t.pos.x[0];return 0;}",
  };
  char source[4096];
  for(size_t i=0;i<sizeof(positive)/sizeof(*positive);i++){snprintf(source,sizeof(source),"%s%s",head,positive[i]);check_program(source,TRUE);}
  for(size_t i=0;i<sizeof(negative)/sizeof(*negative);i++){snprintf(source,sizeof(source),"%s%s",head,negative[i]);check_program(source,FALSE);}
}

static void recursive_component_view_vectors(void) {
  const char* head="struct T alias T{vec3 pos;f64 mass;} struct M alias M{T t;dvec2 uv;bool active;} struct E alias E{M m;u32 tag;ivec4 ids;} ";
  const char* positive[]={
    "i64 main(){view aosoa_components(4) E[] v;E e=v[0];return 0;}",
    "i64 main(){view aosoa_components(4) E[] v;T t=v.m.t[0];return 0;}",
    "i32 next(){return 4;} i64 main(){view aosoa_components(4) E[] v;vec3 p=v.m.t.pos[next()];v.m.t.pos[next()]=p;v.m.t.pos[next()]+=vec3(1);v.m.t.pos[next()]*=2.0;return (i64)v.m.t.pos[4].x;}",
    "i64 main(){view aosoa_components(8) E[] v;v.m.t.pos[0].xz=v.m.t.pos[1].zx;v.m.t.pos[0].xy+=vec2(1);v.m.t.pos[0].g+=1.0;f32* p=&v.m.t.pos[0].b;return (i64)*p;}",
    "i64 main(){view aosoa_components(64) E[] v;v.m.uv[64]=dvec2(3,4);v.m.uv[64]*=2.0;v.ids[64]=ivec4(1,2,3,4);v.ids[64]<<=1;return (i64)v.m.uv[64].y+v.ids[64].w;}",
    "vec3 twice(vec3 x){return x*2.0;} i64 main(){view aosoa_components(1) E[] v;v.m.t.pos[1]=twice(v.m.t.pos[0]);i32 lane=2;return (i64)v.m.t.pos[1][lane];}",
    "i64 main(){view aosoa_components(4) E[] v;view aosoa_components(4) E[] w=v;w.m.t.pos[4]=v.m.t.pos[4];return 0;}",
  };
  const char* negative[]={
    "i64 main(){view aosoa_components(4) E[] v;vec3* p=&v.m.t.pos[0];return 0;}",
    "i64 main(){view aosoa_components(4) E[] v;v.m.t.pos[0]=dvec3(1);return 0;}",
    "i64 main(){view aosoa_components(4) E[] v;v.m.t.pos[0].xx=vec2(1);return 0;}",
    "i64 main(){view aosoa_components(4) E[] v;v.m.t.pos[0].w=1.0;return 0;}",
    "i64 main(){view aosoa_components(4) E[] v;i32 lane=1;v.m.t.pos[0][lane]=1.0;return 0;}",
    "i64 main(){view aosoa_components(4) E[] v;f32* p=&v.m.t.pos[0][1];return 0;}",
    "i64 main(){view aosoa_components(4) E[] v;vec3* p=v.m.t.pos;return 0;}",
    "i64 main(){view aosoa_components(4) E[] v;const A=v.m.t.pos[0];return 0;}",
    "vec3 get(){view aosoa_components(4) E[] v;return v.m.t.pos[0];} const A=get();i64 main(){return 0;}",
  };
  char source[4096];
  for(size_t i=0;i<sizeof(positive)/sizeof(*positive);i++){snprintf(source,sizeof(source),"%s%s",head,positive[i]);check_program(source,TRUE);}
  for(size_t i=0;i<sizeof(negative)/sizeof(*negative);i++){snprintf(source,sizeof(source),"%s%s",head,negative[i]);check_program(source,FALSE);}
  check_program("struct Pair alias Pair{f32 x,y;} struct E alias E{Pair pair;vec3 pos;} i64 main(){view aosoa_components(4) E[] v;vec2 p=v.pair[0];return 0;}",FALSE);
}

static void recursive_component_view_records(void) {
  const char* head="struct T alias T{vec3 pos;f64 mass;} struct M alias M{T t;dvec2 uv;bool active;} struct E alias E{M m;u32 tag;ivec4 ids;} ";
  const char* positive[]={
    "E update(E e){e.m.t.pos+=vec3(1);return e;} i64 main(){view aosoa_components(4) E[] v;E e=v[4];v[0]=update(e);v[4]=v[4];v[0].m.t.pos.xy=v[4].m.t.pos.yx;v[0].m.t.mass+=2.0;return (i64)v[0].tag;}",
    "T update(T t){t.pos*=2.0;return t;} i64 main(){view aosoa_components(8) E[] v;T t=v[4].m.t;v.m.t[5]=update(t);v[0].m.t=v.m.t[5];M m=v.m[0];v[1].m=m;return (i64)v[1].m.t.pos.z;}",
    "i32 next(){return 4;} i64 main(){view aosoa_components(4) E[] v;view aosoa_components(4) E[] w=v;w[next()].m=v[next()].m;f32* p=&v[next()].m.t.pos.y;return (i64)*p;}",
    "i64 main(){view aosoa_components(1) E[] v;aosoa_components(1) E[2] f;f[0]=v[0];v[1]=f[0];return (i64)v[1].ids.w;}",
    "i64 main(){view aosoa_components(64) E[] v;E e=v[64];v[64]=e;v[64].m.t=v[0].m.t;return (i64)v[64].m.t.mass;}",
  };
  const char* negative[]={
    "i64 main(){view aosoa_components(4) E[] v;E* p=&v[0];return 0;}",
    "i64 main(){view aosoa_components(4) E[] v;T* p=&v[0].m.t;return 0;}",
    "i64 main(){view aosoa_components(4) E[] v;T* p=&v.m.t[0];return 0;}",
    "i64 main(){view aosoa_components(4) E[] v;vec3* p=&v[0].m.t.pos;return 0;}",
    "i64 main(){view aosoa_components(4) E[] v;v[0].m.t=v[0].m;return 0;}",
    "i64 main(){view aosoa_components(4) E[] v;E e=v[0];v[0]+=e;return 0;}",
    "i64 main(){view aosoa_components(4) E[] v;T t=v.m.t[0];v.m.t[0]+=t;return 0;}",
    "i64 main(){view aosoa_components(4) E[] v;return (i64)v[0.5].tag;}",
    "E get(){view aosoa_components(4) E[] v;return v[0];} const A=get();i64 main(){return 0;}",
    "T get(){view aosoa_components(4) E[] v;return v.m.t[0];} const A=get();i64 main(){return 0;}",
  };
  char source[4096];
  for(size_t i=0;i<sizeof(positive)/sizeof(*positive);i++){snprintf(source,sizeof(source),"%s%s",head,positive[i]);check_program(source,TRUE);}
  for(size_t i=0;i<sizeof(negative)/sizeof(*negative);i++){snprintf(source,sizeof(source),"%s%s",head,negative[i]);check_program(source,FALSE);}
  check_program("struct T alias T{vec3 pos;void change(){pos=vec3(1);}} struct E alias E{T t;} i64 main(){view aosoa_components(4) E[] v;v[0].t.change();return 0;}",FALSE);
  check_program("struct T alias T{vec3 pos;} struct E alias E{T blocks;i32 length;} i64 main(){view aosoa_components(4) E[] v;T t=v[0].blocks;v[1].blocks=t;v[0].blocks.pos.y+=1.0;v[0].length+=1;return (i64)v.blocks[0].blocks.pos.y[0];}",TRUE);
}

static void view_parameters(void) {
  check_program("void put(view i32[] v){v[0]=42;v.length=1;} i64 main(){i32[4] a=0;view i32[] v={a,4};put(v);return a[0];}", TRUE);
  check_program("void f(view i32[] v); void f(view i32[] x){x[0]+=1;} i64 main(){view i32[] v;f(v);return 0;}", TRUE);
  check_program("void f(view i32[] v,view i32[] w){v[0]=w[1];} void g(view i32[] v){f(v,v);} i64 main(){view i32[] v;g(v);return 0;}", TRUE);
  check_program("struct P alias P{vec3 p;i32 n;} void f(view struct P[] v){v[0].p+=vec3(1);} i64 main(){view P[] v;f(v);return 0;}", TRUE);
  check_program("struct P alias P{vec3 p;i32 n;} void f(view soa P[] v){v[0].p+=vec3(1);v.n[0]+=1;v.length=1;} i64 main(){view soa P[] v;f(v);return 0;}", TRUE);
  check_program("struct P alias P{vec3 p;i32 n;} void f(view aosoa(4) P[] v){v[0].p+=vec3(1);v.blocks[0].n[0]+=1;} i64 main(){view aosoa(4) P[] v;f(v);return 0;}", TRUE);
  check_program("struct T alias T{vec3 p;} struct E alias E{T t;i32 n;} void f(view aosoa_components(4) E[] v){v[0].t.p+=vec3(1);v.blocks[0].t.p.x[0]+=1.0;view aosoa_components(4) E[] w=v;w[1]=v[0];} i64 main(){view aosoa_components(4) E[] v;f(v);return 0;}", TRUE);
  check_program("bool f(view i32[] v,i32[4] a){return layout_bind(&v,a,size(a),4);} i64 main(){view i32[] v;i32[4] a=0;if(!f(v,a))return 1;return 0;}", TRUE);
  check_program("usize f(view i32[] v){return layout_size(v,5)+layout_alignment(v);} i64 main(){view i32[] v;return (i64)f(v);}", TRUE);
  check_program("struct view alias view{i32 n;} i32 f(view v){return v.n;} i64 main(){view v={1};return f(v);}", TRUE);
  check_program("struct view alias view{i32 n;} i32 f(view soa){return soa.n;} i64 main(){view v={1};return f(v);}", TRUE);
  check_program("void f(view i32[] v){} i64 main(){view u32[] v;f(v);return 0;}", FALSE);
  check_program("void f(view i32[] v){} i64 main(){i32[4] a=0;f(a);return 0;}", FALSE);
  check_program("struct P alias P{i32 n;} void f(view soa P[] v){} i64 main(){view P[] v;f(v);return 0;}", FALSE);
  check_program("struct P alias P{vec3 p;} void f(view aosoa(4) P[] v){} i64 main(){view aosoa(8) P[] v;f(v);return 0;}", FALSE);
  check_program("struct P alias P{vec3 p;} void f(view aosoa(4) P[] v){} i64 main(){view aosoa_components(4) P[] v;f(v);return 0;}", FALSE);
  check_program("struct P alias P{i32 n;} struct Q alias Q{i32 n;} void f(view soa P[] v){} i64 main(){view soa Q[] v;f(v);return 0;}", FALSE);
  check_program("void f(view i32[] v); void f(view u32[] v){} i64 main(){return 0;}", FALSE);
  check_program("i32 f(view i32[] v){return 1;} const N=f(0);i64 main(){return N;}", FALSE);
}

static void view_returns(void) {
  check_program("view i32[] empty(){view i32[] v;return v;} i64 main(){view i32[] v=empty();return (i64)v.length;}", TRUE);
  check_program("view i32[] make(i32[4] a){view i32[] v={a,4};return v;} i64 main(){i32[4] a=0;view i32[] v=make(a);v[1]=42;return a[1];}", TRUE);
  check_program("view i32[] f(view i32[] v); view i32[] f(view i32[] x){x.length=1;return x;} i64 main(){view i32[] v;v=f(v);return 0;}", TRUE);
  check_program("view i32[] f(view i32[] v){return v;} void g(view i32[] v){v[0]=1;} i64 main(){view i32[] v;g(f(f(v)));return 0;}", TRUE);
  check_program("struct P alias P{vec3 p;i32 n;} view struct P[] f(view P[] v){return v;} i64 main(){view P[] v=f(v);return 0;}", FALSE);
  check_program("struct P alias P{vec3 p;i32 n;} view struct P[] f(view P[] v){return v;} i64 main(){view P[] v;view P[] w=f(v);return 0;}", TRUE);
  check_program("struct P alias P{vec3 p;i32 n;} view soa P[] f(view soa P[] v){return v;} i64 main(){view soa P[] v;v=f(v);v.p[0]+=vec3(1);return 0;}", TRUE);
  check_program("struct P alias P{vec3 p;i32 n;} view aosoa(4) P[] f(view aosoa(4) P[] v){return v;} i64 main(){view aosoa(4) P[] v;v=f(v);v.blocks[0].n[0]+=1;return 0;}", TRUE);
  check_program("struct T alias T{vec3 p;} struct E alias E{T t;i32 n;} view aosoa_components(4) E[] f(void* p,usize bytes){view aosoa_components(4) E[] v;if(!layout_bind(&v,p,bytes,5))return v;return v;} i64 main(){align(32) u8[512] raw=0;view aosoa_components(4) E[] v=f((void*)&raw[0],size(raw));v[4].t.p+=vec3(1);return 0;}", TRUE);
  check_program("struct view alias view{i32 n;} view f(view v){return v;} i64 main(){view v={1};view w=f(v);return w.n;}", TRUE);
  check_program("view i32[] f(){view u32[] v;return v;} i64 main(){return 0;}", FALSE);
  check_program("view i32[] f(){return 1;} i64 main(){return 0;}", FALSE);
  check_program("view i32[] f(){view i32[] v;} i64 main(){return 0;}", FALSE);
  check_program("view i32[] f(){view i32[] v;return v;} i64 main(){view u32[] v=f();return 0;}", FALSE);
  check_program("view i32[] f(); view u32[] f(){view u32[] v;return v;} i64 main(){return 0;}", FALSE);
  check_program("struct P alias P{vec3 p;} view aosoa(4) P[] f(){view aosoa(8) P[] v;return v;} i64 main(){return 0;}", FALSE);
  check_program("struct P alias P{vec3 p;} view soa P[] f(){view P[] v;return v;} i64 main(){return 0;}", FALSE);
  check_program("view i32[] f(){view i32[] v;return v;} const V=f(); i64 main(){return 0;}", FALSE);
}

static void view_pointer_parameters(void) {
  check_program("bool bind(view i32[]* v,i32[4] a){return layout_bind(v,a,size(a),4);} i64 main(){i32[4] a=0;view i32[] v;if(!bind(&v,a))return 1;v[3]=42;return 0;}", TRUE);
  check_program("void trim(view i32[]* v){v->length=2;} void reset(view i32[]* v){view i32[] empty;*v=empty;} void bump(view i32[]* v){view i32[] local=*v;local[0]+=1;} i64 main(){i32[4] a=0;view i32[] v={a,4};trim(&v);bump(&v);reset(&v);return 0;}", TRUE);
  check_program("bool unbind(view i32[]* v); bool forward(view i32[]* v){return unbind(v);} bool unbind(view i32[]* v){return layout_bind(v,null,0,0);} i64 main(){view i32[] v;bool ok=forward(&v);return 0;}", TRUE);
  check_program("bool f(view i32[]* v){return layout_bind(v,null,0,0);} i64 main(){bool ok=f(null);return 0;}", TRUE);
  check_program("struct P alias P{vec3 p;i32 n;} bool bind(view P[]* v,P[5] a){return layout_bind(v,a,size(a),5);} i64 main(){P initial={vec3(1),1};P[5] a=initial;view P[] v;if(!bind(&v,a))return 1;return v[4].n;}", TRUE);
  check_program("struct P alias P{vec3 p;i32 n;} bool bind(view soa P[]* v,void* p,usize n){return layout_bind(v,p,n,5);} i64 main(){align(32) u8[512] a=0;view soa P[] v;if(!bind(&v,(void*)&a[0],size(a)))return 1;v[4].p+=vec3(1);return 0;}", TRUE);
  check_program("struct P alias P{vec3 p;i32 n;} bool bind(view aosoa(4) P[]* v,void* p,usize n){return layout_bind(v,p,n,5);} i64 main(){align(32) u8[512] a=0;view aosoa(4) P[] v;if(!bind(&v,(void*)&a[0],size(a)))return 1;v.blocks[1].n[0]+=1;return 0;}", TRUE);
  check_program("struct T alias T{vec3 p;} struct E alias E{T t;i32 n;} bool bind(view aosoa_components(4) E[]* v,void* p,usize n){return layout_bind(v,p,n,5);} i64 main(){align(32) u8[512] a=0;view aosoa_components(4) E[] v;if(!bind(&v,(void*)&a[0],size(a)))return 1;v[4].t.p+=vec3(1);return 0;}", TRUE);
  check_program("void f(view i32[]* v){} i64 main(){view u32[] v;f(&v);return 0;}", FALSE);
  check_program("void f(view i32[]* v){} i64 main(){view i32[] v;f(v);return 0;}", FALSE);
  check_program("void f(view i32[]* v){} i64 main(){i32[4] a=0;f(a);return 0;}", FALSE);
  check_program("struct P alias P{vec3 p;} void f(view aosoa(4) P[]* v){} i64 main(){view aosoa(8) P[] v;f(&v);return 0;}", FALSE);
  check_program("struct P alias P{vec3 p;} void f(view soa P[]* v){} i64 main(){view P[] v;f(&v);return 0;}", FALSE);
  check_program("bool f(view i32[]* v,f32[4] a){return layout_bind(v,a,16,4);} i64 main(){return 0;}", FALSE);
  check_program("bool f(i32* v){return layout_bind(v,null,0,0);} i64 main(){return 0;}", FALSE);
  check_program("bool f(view i32[]* v){layout_bind(v,null,0,0);return true;} i64 main(){return 0;}", FALSE);
  check_program("bool f(view i32[]* v){return layout_bind(v,null,0,0);} const OK=f(null); i64 main(){return 0;}", FALSE);
}

static void view_layout_copy(void) {
  check_program("i64 main(){view i32[] a;view i32[] b;bool ok=layout_copy(a,b);return 0;}", TRUE);
  check_program("struct P alias P{vec3 p;i32 n;} bool f(view P[] a,view soa P[] s,view aosoa(4) P[] b,view aosoa_components(8) P[] c){return layout_copy(a,a)&&layout_copy(a,s)&&layout_copy(a,b)&&layout_copy(a,c)&&layout_copy(s,a)&&layout_copy(s,s)&&layout_copy(s,b)&&layout_copy(s,c)&&layout_copy(b,a)&&layout_copy(b,s)&&layout_copy(b,b)&&layout_copy(b,c)&&layout_copy(c,a)&&layout_copy(c,s)&&layout_copy(c,b)&&layout_copy(c,c);} i64 main(){return 0;}", TRUE);
  check_program("struct T alias T{vec3 p;} struct E alias E{T t;} bool f(view E[] a,view aosoa_components(4) E[] b){return layout_copy(b,a)&&layout_copy(a,b);} i64 main(){return 0;}", TRUE);
  check_program("i64 main(){view i32[] a;view u32[] b;bool ok=layout_copy(a,b);return 0;}", FALSE);
  check_program("struct A alias A{i32 n;} struct B alias B{i32 n;} i64 main(){view A[] a;view soa B[] b;bool ok=layout_copy(a,b);return 0;}", FALSE);
  check_program("i64 main(){i32[2] a=0;view i32[] b;bool ok=layout_copy(a,b);return 0;}", FALSE);
  check_program("i64 main(){view i32[] a;bool ok=layout_copy(a);return 0;}", FALSE);
  check_program("i64 main(){view i32[] a;layout_copy(a,a);return 0;}", FALSE);
  check_program("bool layout_copy(i32 a,i32 b){return a==b;} i64 main(){bool ok=layout_copy(1,1);return 0;}", TRUE);
  check_program("bool f(){view i32[] a;return layout_copy(a,a);} const OK=f(); i64 main(){return 0;}", FALSE);
}

static void tail_masks(void) {
  struct Parser parser;
  parser_init(&parser,
    "const WIDTH = 4 + 4;\n"
    "const mask[8] PREFIX = tail_mask(WIDTH, 5);\n"
    "const mask[64] FULL = tail_mask(64, (usize)-1);\n"
    "const mask[3] EMPTY = tail_mask(3, 0);\n"
    "mask[8] make_mask(usize remaining) { return tail_mask(WIDTH, remaining); }\n"
    "bool verify_tail() {\n"
    "  for (usize n = 0; n <= 9; n++) {\n"
    "    mask[8] m = make_mask(n);\n"
    "    for (usize i = 0; i < 8; i++) {\n"
    "      if (m[i] != (i < n)) return false;\n"
    "    }\n"
    "    if (any(m) != (n != 0) || all(m) != (n >= 8)) return false;\n"
    "  }\n"
    "  mask[2] two = tail_mask(2, 1);\n"
    "  mask[3] three = tail_mask(3, 2);\n"
    "  mask[4] four = tail_mask(4, 3);\n"
    "  mask[16] sixteen = tail_mask(16, 15);\n"
    "  mask[32] thirty_two = tail_mask(32, 31);\n"
    "  mask[64] sixty_four = tail_mask(64, 63);\n"
    "  if (!two[0] || two[1] || !three[1] || three[2] || !four[2] || four[3]) return false;\n"
    "  if (!sixteen[14] || sixteen[15] || !thirty_two[30] || thirty_two[31] || !sixty_four[62] || sixty_four[63]) return false;\n"
    "  if (!all(FULL) || any(EMPTY) || !PREFIX[4] || PREFIX[5]) return false;\n"
    "  simd f32[8] ones = (simd f32[8])1.0;\n"
    "  simd f32[8] zeros = (simd f32[8])0.0;\n"
    "  simd f32[8] selected = select(PREFIX, ones, zeros);\n"
    "  return reduce_add(selected) == 5.0;\n"
    "}\n"
    "const VERIFIED = verify_tail();\n"
    "i64 main(){return 0;}\n"
  );
  struct CompilerArena storage = {0};
  struct Ast* program = parse_program(&parser);
  assert(semantic_analyze(program, &storage));
  unsigned checked = 0;
  for (struct Ast* g = program->function.program->globals; g; g = g->storage_next) {
    if (g->kind != AST_CONST_DECL) continue;
    if (strcmp(g->var_decl.name, "VERIFIED") == 0) {
      assert(g->var_decl.value->comptime.bits == 1); checked++;
    } else if (strcmp(g->var_decl.name, "PREFIX") == 0) {
      assert(g->var_decl.constant_data);
      for (unsigned i = 0; i < 8; i++) assert(g->var_decl.constant_data[i] == (i < 5));
      checked++;
    }
  }
  assert(checked == 2);
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
  check_program("i64 main(){mask[8] m=tail_mask(8,0);return 0;}", TRUE);
  check_program("i64 main(){mask[8] m=tail_mask(8,-1);return 0;}", FALSE);
  check_program("i64 main(){mask[8] m=tail_mask(8,1.0);return 0;}", FALSE);
  check_program("i64 main(){usize n=8;mask[8] m=tail_mask(n,1);return 0;}", FALSE);
  check_program("i64 main(){mask[8] m=tail_mask(8);return 0;}", FALSE);
  check_program("i64 main(){mask[4] m=tail_mask(8,1);return 0;}", FALSE);
  check_program("i64 main(){mask[4] m=tail_mask(5,1);return 0;}", FALSE);
  check_program("i64 main(){mask[4] m=tail_mask(0,1);return 0;}", FALSE);
  check_program("i64 main(){mask[4] m=tail_mask(128,1);return 0;}", FALSE);
  check_program("i64 main(){tail_mask(8,1);return 0;}", FALSE);
  check_program("i32 tail_mask(i32 a,i32 b){return a+b;} const ANSWER=tail_mask(1,2); i64 main(){return 0;}", TRUE);
}

static void masked_vector_memory(void) {
  check_program("i64 main(){i32[2] a=0;mask[4] m=tail_mask(4,2);simd i32[4] v=vector_load_masked(a,m);vector_store_masked(a,v,m);return 0;}", TRUE);
  check_program("i64 main(){i32[4] a=0;simd i32[4] v=vector_load_masked(a,4);return 0;}", FALSE);
  check_program("i64 main(){i32[4] a=0;simd i32[4] v={0,0,0,0};vector_store_masked(a,v,tail_mask(8,4));return 0;}", FALSE);
  check_program("i64 main(){i32[4] a=0;simd f32[4] v={0.0,0.0,0.0,0.0};vector_store_masked(a,v,tail_mask(4,4));return 0;}", FALSE);
  check_program("i64 main(){f64[2] a=0;vector_load_masked(a,tail_mask(16,2));return 0;}", FALSE);
  check_program("i64 main(){bool[4] a=false;vector_load_masked(a,tail_mask(4,4));return 0;}", FALSE);
  check_program("i64 main(){i32[4] a=0;vector_load_masked(a,tail_mask(4,4));return 0;}", FALSE);
  check_program("i64 main(){i32[4] a=0;vector_store_masked(a,1,tail_mask(4,4));return 0;}", FALSE);
  check_program("i64 main(){i32[4] a=0;vector_store_masked(a,tail_mask(4,4));return 0;}", FALSE);
  check_program("i32 vector_load_masked(i32 a,i32 b){return a+b;} const OK=vector_load_masked(1,2); i64 main(){return 0;}", TRUE);
  check_program("i32 f(){i32[4] a=0;simd i32[4] v=vector_load_masked(a,tail_mask(4,4));return v[0];} const OK=f(); i64 main(){return 0;}", FALSE);
  check_program("i64 main(){i32** p=null;simd i32[4] v=vector_load_masked(p,tail_mask(4,0));return 0;}", FALSE);
  check_program("i64 main(){const i32[4] a={1,2,3,4};simd i32[4] v=vector_load_masked(a,tail_mask(4,4));return 0;}", FALSE);
}

static void indexed_vector_memory(void) {
  check_program("i64 main(){f32[2] a=0;simd i32[4] idx={1,0,1,0};simd f32[4] v=vector_gather(a,idx);vector_scatter(a,idx,v);return 0;}", TRUE);
  check_program("i64 main(){f64[3] a=0;simd u64[3] idx={2,0,1};dvec3 v=vector_gather(a,idx);vector_scatter(a,idx,v);return 0;}", TRUE);
  check_program("i64 main(){u8[64] a=0;simd u8[64] idx=(simd u8[64])0;simd u8[64] v=vector_gather(a,idx);vector_scatter(a,idx,v);return 0;}", TRUE);
  check_program("i64 main(){i32[4] a=0;simd i32[4] v=vector_gather(a,4);return 0;}", FALSE);
  check_program("i64 main(){i32[4] a=0;simd i32[4] v=vector_gather(a,tail_mask(4,4));return 0;}", FALSE);
  check_program("i64 main(){i32[4] a=0;simd f32[4] idx=vec4(0);simd i32[4] v=vector_gather(a,idx);return 0;}", FALSE);
  check_program("i64 main(){i32[4] a=0;simd i32[4] idx=ivec4(0);vector_scatter(a,idx,vec4(0));return 0;}", FALSE);
  check_program("i64 main(){i32[4] a=0;simd i32[4] idx=ivec4(0);vector_scatter(a,idx,ivec3(0));return 0;}", FALSE);
  check_program("i64 main(){f64[4] a=0;simd i32[16] idx=(simd i32[16])0;simd f64[8] v=vector_gather(a,idx);return 0;}", FALSE);
  check_program("i64 main(){i32** p=null;simd i32[4] idx=ivec4(0);simd i32[4] v=vector_gather(p,idx);return 0;}", FALSE);
  check_program("i64 main(){const i32[4] a={1,2,3,4};simd i32[4] idx=ivec4(0);vector_scatter(a,idx,idx);return 0;}", FALSE);
  check_program("i64 main(){i32[4] a=0;simd i32[4] idx=ivec4(0);vector_gather(a,idx);return 0;}", FALSE);
  check_program("i64 main(){i32[4] a=0;simd i32[4] idx=ivec4(0);vector_scatter(a,idx);return 0;}", FALSE);
  check_program("i32 f(){i32[4] a=0;simd i32[4] idx=ivec4(0);simd i32[4] v=vector_gather(a,idx);return v[0];} const X=f(); i64 main(){return 0;}", FALSE);
  check_program("i32 vector_gather(i32 a,i32 b){return a+b;} const X=vector_gather(1,2); i64 main(){return 0;}", TRUE);
  check_program("void vector_scatter(i32 a,i32 b,i32 c){} i64 main(){vector_scatter(1,2,3);return 0;}", TRUE);
  check_program("i64 main(){i32[4] a=0;simd i32[4] idx={0,-1,1,2};simd i32[4] v=vector_gather(a,idx);return 0;}", TRUE);
}

static void masked_indexed_vector_memory(void) {
  check_program("i64 main(){i32[2] a=0;ivec4 idx=ivec4(1,-1,0,99);mask[4] m={true,false,true,false};ivec4 v=vector_gather_masked(a,idx,m);vector_scatter_masked(a,idx,v,m);return 0;}", TRUE);
  check_program("i64 main(){i32* p=null;ivec4 idx=ivec4(-1);ivec4 v=vector_gather_masked(p,idx,tail_mask(4,0));vector_scatter_masked(p,idx,v,tail_mask(4,0));return 0;}", TRUE);
  check_program("i64 main(){f64[2] a=0;simd u64[3] idx={0,(u64)-1,1};mask[3] m={true,false,true};dvec3 v=vector_gather_masked(a,idx,m);vector_scatter_masked(a,idx,v,m);return 0;}", TRUE);
  check_program("i64 main(){u8[64] a=0;simd u8[64] idx=(simd u8[64])0;simd u8[64] v=vector_gather_masked(a,idx,tail_mask(64,1));vector_scatter_masked(a,idx,v,tail_mask(64,1));return 0;}", TRUE);
  check_program("i64 main(){i32[4] a=0;ivec4 v=vector_gather_masked(a,ivec4(0),tail_mask(3,1));return 0;}", FALSE);
  check_program("i64 main(){i32[4] a=0;ivec4 v=vector_gather_masked(a,ivec4(0),ivec4(1));return 0;}", FALSE);
  check_program("i64 main(){i32[4] a=0;ivec4 v=vector_gather_masked(a,vec4(0),tail_mask(4,1));return 0;}", FALSE);
  check_program("i64 main(){i32[4] a=0;ivec4 v=vector_gather_masked(a,ivec4(0));return 0;}", FALSE);
  check_program("i64 main(){i32[4] a=0;vector_scatter_masked(a,ivec4(0),ivec4(1),tail_mask(3,1));return 0;}", FALSE);
  check_program("i64 main(){i32[4] a=0;vector_scatter_masked(a,ivec4(0),vec4(1),tail_mask(4,1));return 0;}", FALSE);
  check_program("i64 main(){i32[4] a=0;vector_scatter_masked(a,ivec4(0),ivec4(1));return 0;}", FALSE);
  check_program("i64 main(){const i32[4] a={1,2,3,4};vector_scatter_masked(a,ivec4(0),ivec4(1),tail_mask(4,0));return 0;}", FALSE);
  check_program("i64 main(){i32[4] a=0;vector_gather_masked(a,ivec4(0),tail_mask(4,0));return 0;}", FALSE);
  check_program("i32 f(){i32[4] a=0;ivec4 v=vector_gather_masked(a,ivec4(0),tail_mask(4,0));return v[0];} const X=f(); i64 main(){return 0;}", FALSE);
  check_program("i32 vector_gather_masked(i32 a,i32 b,i32 c){return a+b+c;} const X=vector_gather_masked(1,2,3); i64 main(){return 0;}", TRUE);
  check_program("void vector_scatter_masked(i32 a,i32 b,i32 c,i32 d){} i64 main(){vector_scatter_masked(1,2,3,4);return 0;}", TRUE);
}

static void vector_compaction(void) {
  struct Parser parser;
  parser_init(&parser,
    "global i32 calls = 0;\n"
    "ivec4 get_values(){calls=calls*10+1;return ivec4(10,20,30,40);}\n"
    "mask[4] get_mask(){calls=calls*10+2;mask[4] m={false,true,false,true};return m;}\n"
    "bool verify_compaction(){\n"
    "  for (u32 pattern=0; pattern<16; pattern++) {\n"
    "    mask[4] m={(pattern&1)!=0,(pattern&2)!=0,(pattern&4)!=0,(pattern&8)!=0};\n"
    "    ivec4 input=ivec4(10,20,30,40);\n"
    "    ivec4 packed=vector_compress(input,m);\n"
    "    ivec4 restored=vector_expand(packed,m);\n"
    "    usize pos=0;\n"
    "    for (usize i=0;i<4;i++) {\n"
    "      if(m[i]) {if(packed[pos]!=input[i]||restored[i]!=input[i])return false;pos++;}\n"
    "      else if(restored[i]!=0)return false;\n"
    "    }\n"
    "    for(usize i=pos;i<4;i++){if(packed[i]!=0)return false;}\n"
    "  }\n"
    "  mask[3] m3={true,false,true};dvec3 a=dvec3(1.5,-2.5,3.5);\n"
    "  dvec3 b=vector_compress(a,m3);dvec3 c=vector_expand(b,m3);\n"
    "  if(b[0]!=1.5||b[1]!=3.5||b[2]!=0.0||c[0]!=1.5||c[1]!=0.0||c[2]!=3.5)return false;\n"
    "  return true;\n"
    "}\n"
    "const VERIFIED=verify_compaction();\n"
    "i64 main(){\n"
    "  if(!VERIFIED||!verify_compaction())return 1;\n"
    "  ivec4 a=vector_compress(get_values(),get_mask());\n"
    "  if(calls!=12||a[0]!=20||a[1]!=40||a[2]!=0||a[3]!=0)return 2;\n"
    "  calls=0;ivec4 b=vector_expand(get_values(),get_mask());\n"
    "  if(calls!=12||b[0]!=0||b[1]!=10||b[2]!=0||b[3]!=20)return 3;\n"
    "  simd u8[64] wide=(simd u8[64])7;\n"
    "  simd u8[64] packed=vector_compress(wide,tail_mask(64,63));\n"
    "  simd u8[64] restored=vector_expand(packed,tail_mask(64,63));\n"
    "  if(packed[62]!=7||packed[63]!=0||restored[62]!=7||restored[63]!=0)return 4;\n"
    "  print(42);return 0;\n"
    "}\n"
  );
  struct CompilerArena storage = {0};
  struct Ast* program = parse_program(&parser);
  assert(semantic_analyze(program, &storage));
  unsigned checked = 0;
  for (struct Ast* g = program->function.program->globals; g; g = g->storage_next) {
    if (g->kind == AST_CONST_DECL && strcmp(g->var_decl.name, "VERIFIED") == 0) {
      assert(g->var_decl.value->comptime.bits == 1); checked++;
    }
  }
  assert(checked == 1);
  compiler_arena_dispose(&storage); parser_dispose(&parser);
  check_program("i64 main(){ivec4 v=vector_compress(ivec4(1),tail_mask(3,1));return 0;}", FALSE);
  check_program("i64 main(){ivec4 v=vector_expand(ivec4(1),ivec4(1));return 0;}", FALSE);
  check_program("i64 main(){mask[4] v=vector_compress(tail_mask(4,1),tail_mask(4,1));return 0;}", FALSE);
  check_program("i64 main(){vector_compress(ivec4(1),tail_mask(4,1));return 0;}", FALSE);
  check_program("i64 main(){ivec4 v=vector_expand(ivec4(1));return 0;}", FALSE);
  check_program("i32 vector_compress(i32 a,i32 b){return a+b;} const X=vector_compress(1,2); i64 main(){return 0;}", TRUE);
}

static void compacted_vector_memory(void) {
  check_program("global i32 calls=0;\ni32* address(i32* p){calls=calls*10+1;return p;}\nivec4 value(){calls=calls*10+2;return ivec4(10,20,30,40);}\nmask[4] selection(){calls=calls*10+3;mask[4] m={false,true,false,true};return m;}\ni64 main(){\n  for(u32 pattern=0;pattern<16;pattern++){\n    i32[5] a=99;\n    mask[4] m={(pattern&1)!=0,(pattern&2)!=0,(pattern&4)!=0,(pattern&8)!=0};\n    ivec4 input=ivec4(10,20,30,40);\n    usize n=vector_compress_store(a,input,m);\n    ivec4 r=vector_expand_load(a,m);\n    usize pos=0;\n    for(usize i=0;i<4;i++){\n      if(m[i]){if(a[pos]!=input[i]||r[i]!=input[i])return 1;pos++;}\n      else if(r[i]!=0)return 2;\n    }\n    if(n!=pos)return 3;\n    for(usize i=pos;i<5;i++){if(a[i]!=99)return 4;}\n  }\n  i32[2] a=0;\n  usize n=vector_compress_store(address(&a[0]),value(),selection());\n  if(n!=2||calls!=123||a[0]!=20||a[1]!=40)return 5;\n  calls=0;ivec4 r=vector_expand_load(address(&a[0]),selection());\n  if(calls!=13||r[0]!=0||r[1]!=20||r[2]!=0||r[3]!=40)return 6;\n  mask[4] sparse={false,true,false,true};\n  n=vector_compress_store(a,ivec4(1,2,3,4),sparse);\n  r=vector_expand_load(a,sparse);\n  if(n!=2||a[0]!=2||a[1]!=4||r[1]!=2||r[3]!=4)return 7;\n  i32* none=null;mask[4] empty=tail_mask(4,0);\n  n=vector_compress_store(none,r,empty);r=vector_expand_load(none,empty);\n  if(n!=0||reduce_add(r)!=0)return 8;\n  f64[2] d=0;mask[3] m3={true,false,true};\n  n=vector_compress_store(d,dvec3(1.5,2.5,3.5),m3);\n  dvec3 dr=vector_expand_load(d,m3);\n  if(n!=2||d[1]!=3.5||dr[0]!=1.5||dr[1]!=0.0||dr[2]!=3.5)return 9;\n  u8[64] bytes=0;simd u8[64] wide=(simd u8[64])7;\n  n=vector_compress_store(bytes,wide,tail_mask(64,64));\n  wide=vector_expand_load(bytes,tail_mask(64,63));\n  if(n!=64||bytes[63]!=7||wide[62]!=7||wide[63]!=0)return 10;\n  print(42);return 0;\n}\n", TRUE);
  check_program("extern usize memory_page_size();\nextern void* memory_reserve(usize size);\nextern i32 memory_commit(void* address,usize size);\nextern i32 memory_release(void* address,usize size);\ni64 main(){\n  usize page=memory_page_size();if(page<16)return 1;\n  void* base=memory_reserve(page*2);if(base==null)return 2;\n  if(memory_commit(base,page)==0){memory_release(base,page*2);return 3;}\n  i32* p=(i32*)((u8*)base+page-8);\n  mask[8] m={false,false,true,false,false,false,false,true};\n  simd i32[8] v={10,11,20,13,14,15,16,22};\n  usize n=vector_compress_store(p,v,m);\n  simd i32[8] r=vector_expand_load(p,m);\n  if(n!=2||p[0]!=20||p[1]!=22||r[2]!=20||r[7]!=22||r[0]!=0||r[6]!=0){memory_release(base,page*2);return 4;}\n  i32 result=p[0]+p[1];\n  if(memory_release(base,page*2)==0)return 5;\n  print(result);return 0;\n}\n", TRUE);
  check_program("i64 main(){i32[1] a=0;mask[4] m={false,false,false,true};usize n=vector_compress_store(a,ivec4(1),m);ivec4 v=vector_expand_load(a,m);return 0;}", TRUE);
  check_program("i64 main(){i32[4] a=0;usize n=vector_compress_store(a,vec4(1),tail_mask(4,2));return 0;}", FALSE);
  check_program("i64 main(){i32[4] a=0;usize n=vector_compress_store(a,ivec4(1),tail_mask(3,2));return 0;}", FALSE);
  check_program("i64 main(){i32[4] a=0;ivec4 v=vector_expand_load(a,ivec4(1));return 0;}", FALSE);
  check_program("i64 main(){i32[4] a=0;vector_compress_store(a,ivec4(1),tail_mask(4,2));return 0;}", FALSE);
  check_program("i64 main(){i32[4] a=0;vector_expand_load(a,tail_mask(4,2));return 0;}", FALSE);
  check_program("i64 main(){const i32[4] a={1,2,3,4};usize n=vector_compress_store(a,ivec4(1),tail_mask(4,2));return 0;}", FALSE);
  check_program("i64 main(){i32[4] a=0;usize n=vector_compress_store(a,ivec4(1));return 0;}", FALSE);
  check_program("i64 main(){f64[2] a=0;simd f64[8] v=vector_expand_load(a,tail_mask(16,1));return 0;}", FALSE);
  check_program("i32 f(){i32[4] a=0;ivec4 v=vector_expand_load(a,tail_mask(4,1));return v[0];} const X=f(); i64 main(){return 0;}", FALSE);
  check_program("i32 f(){i32[4] a=0;usize n=vector_compress_store(a,ivec4(1),tail_mask(4,1));return (i32)n;} const X=f(); i64 main(){return 0;}", FALSE);
  check_program("i32 vector_expand_load(i32 a,i32 b){return a+b;} const X=vector_expand_load(1,2);i64 main(){return 0;}", TRUE);
  check_program("i32 vector_compress_store(i32 a,i32 b,i32 c){return a+b+c;} const X=vector_compress_store(1,2,3);i64 main(){return 0;}", TRUE);
}

static void fundamental_updates(void) {
  struct Parser parser;
  parser_init(&parser,
    "struct Inner alias Inner { i32 flags; f32 mass; }\n"
    "struct Body alias Body {\n"
    "  Inner data;\n"
    "  i32 counter;\n"
    "  void tick() { counter++; counter += 2; }\n"
    "}\n"
    "struct Cursor alias Cursor { i32* current; }\n"
    "\n"
    "bool verify_updates() {\n"
    "  Body b = {{3, 8.0}, 5};\n"
    "  b.data.flags |= 4;\n"
    "  b.data.flags &= 6;\n"
    "  b.data.flags ^= 2;\n"
    "  b.data.flags <<= 2;\n"
    "  b.data.flags >>= 1;\n"
    "  b.data.flags %= 3;\n"
    "  b.data.mass /= 2.0;\n"
    "  b.data.mass *= 3.0;\n"
    "  b.data.mass--;\n"
    "  b.counter++;\n"
    "  b.counter -= 2;\n"
    "  i32[3] a = {2, 3, 4};\n"
    "  a[1]++;\n"
    "  a[2] *= 3;\n"
    "  a[0]--;\n"
    "  vec3 v = vec3(1,2,3);\n"
    "  v.x++;\n"
    "  v[1]--;\n"
    "  return b.data.flags == 2 && b.data.mass == 11.0 && b.counter == 4 &&\n"
    "    a[0] == 1 && a[1] == 4 && a[2] == 12 && v.x == 2.0 && v.y == 1.0;\n"
    "}\n"
    "const VERIFIED = verify_updates();\n"
    "global i32 calls = 0;\n"
    "usize index_once() { calls = calls * 10 + 1; return 1; }\n"
    "i32 amount_once() { calls = calls * 10 + 2; return 7; }\n"
    "i32* pointer_once(i32* p) { calls = calls * 10 + 1; return p; }\n"
    "void update_unsized(i32[] a) { a[0] += 2; a[1]--; }\n"
    "\n"
    "i64 main() {\n"
    "  if (!VERIFIED || !verify_updates()) return 1;\n"
    "  Body b = {{3, 8.0}, 5};\n"
    "  Body* p = &b;\n"
    "  p->data.mass *= 2.0;\n"
    "  p->data.flags |= 8;\n"
    "  p->counter--;\n"
    "  b.tick();\n"
    "  if (b.data.mass != 16.0 || b.data.flags != 11 || b.counter != 7) return 2;\n"
    "  i32[4] a = {10, 20, 30, 40};\n"
    "  i32* raw = &a[0];\n"
    "  *raw += 3;\n"
    "  raw[1] *= 2;\n"
    "  (*raw)++;\n"
    "  update_unsized(a);\n"
    "  if (a[0] != 16 || a[1] != 39) return 3;\n"
    "  calls = 0;\n"
    "  a[index_once()] += amount_once();\n"
    "  if (calls != 12 || a[1] != 46) return 4;\n"
    "  calls = 0;\n"
    "  *pointer_once(raw) += amount_once();\n"
    "  if (calls != 12 || a[0] != 23) return 5;\n"
    "  Cursor c = {raw};\n"
    "  c.current += 2;\n"
    "  c.current--;\n"
    "  Cursor* cp = &c;\n"
    "  cp->current++;\n"
    "  if (*c.current != 30) return 6;\n"
    "  i32** pp = &raw;\n"
    "  *pp += 2;\n"
    "  (*pp)--;\n"
    "  if (*raw != 46) return 7;\n"
    "  Body[2] records = b;\n"
    "  records[1].counter += 2;\n"
    "  Body* cursor = &records[0];\n"
    "  Body** slot = &cursor;\n"
    "  *slot += 1;\n"
    "  if (cursor->counter != 9 || records[0].counter != 7) return 8;\n"
    "  view i32[] values = {a, 4};\n"
    "  values.length -= 1;\n"
    "  values[2]++;\n"
    "  if (values.length != 3 || a[2] != 31) return 9;\n"
    "  print(42); return 0;\n"
    "}\n"
  );
  struct CompilerArena storage = {0};
  struct Ast* program = parse_program(&parser);
  assert(semantic_analyze(program, &storage));
  unsigned checked = 0;
  for (struct Ast* g = program->function.program->globals; g; g = g->storage_next) {
    if (g->kind == AST_CONST_DECL && strcmp(g->var_decl.name, "VERIFIED") == 0) {
      assert(g->var_decl.value->comptime.bits == 1); checked++;
    }
  }
  assert(checked == 1);
  compiler_arena_dispose(&storage); parser_dispose(&parser);
  check_program("struct P alias P {i32 x;} i64 main(){const P p={1};p.x++;return 0;}", FALSE);
  check_program("struct P alias P {bool x;} i64 main(){P p={false};p.x++;return 0;}", FALSE);
  check_program("struct P alias P {f32 x;} i64 main(){P p={1.0};p.x%=2.0;return 0;}", FALSE);
  check_program("struct P alias P {i32 x;} i64 main(){P p={1};p.x/=0;return 0;}", FALSE);
  check_program("struct P alias P {i32 x;} i64 main(){P p={1};p.x<<=32;return 0;}", FALSE);
  check_program("i64 main(){i32[2] a=0;a[2]++;return 0;}", FALSE);
  check_program("i64 main(){i32 x=0;i32* p=&x;*p+=true;return 0;}", FALSE);
  check_program("struct P alias P {void* p;} i64 main(){P p={null};p.p++;return 0;}", FALSE);
  check_program("i64 main(){i32 x=0;i32* p=&x;i32** q=&p;*q*=2;return 0;}", FALSE);
  check_program("i64 main(){vec3 v=vec3(1);v.xy++;return 0;}", FALSE);
  check_program("i64 main(){mat4 m=mat4(1);m++;return 0;}", FALSE);
  check_program("struct P alias P {vec3 v;} i64 main(){aosoa_components(4) P[5] p;p.v[0][1]++;return 0;}", FALSE);
}

static void fundamental_array_fields(void) {
  struct Parser parser;
  parser_init(&parser,
    "struct Sample alias Sample { i32 x; i32 y; }\n"
    "struct Chunk alias Chunk {\n"
    "  i32[4] blocks;\n"
    "  vec3[2] points;\n"
    "  Sample[2] samples;\n"
    "  i32 flag;\n"
    "  const ZERO = {0, { {0.0,0.0,0.0}, {0.0,0.0,0.0} }, {{0,0},{0,0}}, 0};\n"
    "}\n"
    "struct Outer alias Outer { Chunk data; }\n"
    "Chunk make_chunk(i32 n) {\n"
    "  Chunk c = {{n, 2, 3, 4}, {vec3(1,2,3), vec3(4,5,6)}, {{7,8},{9,10}}, 11};\n"
    "  return c;\n"
    "}\n"
    "i32 sum_first(i32[2] data) { return data[0] + data[1]; }\n"
    "bool verify_fields() {\n"
    "  Chunk a = make_chunk(1);\n"
    "  Chunk b = a;\n"
    "  b.blocks[2] += 5;\n"
    "  b.points[1].z++;\n"
    "  b.samples[0].x *= 2;\n"
    "  b.blocks = a.blocks;\n"
    "  b.blocks[0]++;\n"
    "  i32[4] copied = b.blocks;\n"
    "  a.blocks = 9;\n"
    "  Outer outer = {b};\n"
    "  outer.data.samples[1].y--;\n"
    "  Chunk c = {copied, b.points, b.samples, 42};\n"
    "  Chunk z = Chunk.ZERO;\n"
    "  return a.blocks[2] == 9 && b.blocks[2] == 3 && b.blocks[0] == 2 &&\n"
    "    b.points[1].z == 7.0 && b.samples[0].x == 14 && b.samples[1].y == 10 &&\n"
    "    outer.data.samples[1].y == 9 && c.blocks[0] == 2 && c.flag == 42 &&\n"
    "    z.blocks[3] == 0 && z.samples[1].x == 0 && sum_first(c.blocks) == 4;\n"
    "}\n"
    "const VERIFIED = verify_fields();\n"
    "const Chunk FOLDED = make_chunk(12);\n"
    "global Chunk persistent_chunk = {{1,2,3,4}, {{1.0,2.0,3.0},{4.0,5.0,6.0}}, {{7,8},{9,10}}, 11};\n"
    "global i32 calls = 0;\n"
    "i32 next_value() { calls++; return calls; }\n"
    "void update(i32[4] values) { values[1] += 20; }\n"
    "i64 main() {\n"
    "  if (!VERIFIED || !verify_fields()) return 1;\n"
    "  Chunk c = FOLDED;\n"
    "  if (c.blocks[0] != 12 || c.points[1].z != 6.0 || c.samples[1].y != 10 || c.flag != 11) return 2;\n"
    "  Chunk* p = &c;\n"
    "  update(p->blocks);\n"
    "  p->blocks[3]++;\n"
    "  if (p->blocks[1] != 22 || c.blocks[3] != 5) return 3;\n"
    "  if (persistent_chunk.samples[1].y != 10 || persistent_chunk.points[0].y != 2.0) return 4;\n"
    "  Chunk d = {next_value(), vec3(2), c.samples, 0};\n"
    "  if (calls != 1 || d.blocks[0] != 1 || d.blocks[3] != 1 || d.points[1].x != 2.0) return 5;\n"
    "  d.blocks = c.blocks;\n"
    "  if (d.blocks[1] != 22) return 6;\n"
    "  print(42); return 0;\n"
    "}\n"
  );
  struct CompilerArena storage = {0};
  struct Ast* program = parse_program(&parser);
  assert(semantic_analyze(program, &storage));
  unsigned checked = 0;
  for (struct Ast* g = program->function.program->globals; g; g = g->storage_next) {
    if (g->kind == AST_CONST_DECL && strcmp(g->var_decl.name, "VERIFIED") == 0) {
      assert(g->var_decl.value->comptime.bits == 1); checked++;
    }
  }
  assert(checked == 1);
  compiler_arena_dispose(&storage); parser_dispose(&parser);
  check_program("struct S alias S { i32[2] x; } i64 main() { S s = {{1}}; return 0; }", FALSE);
  check_program("struct S alias S { i32[2] x; } i64 main() { S s = {{1,2,3}}; return 0; }", FALSE);
  check_program("struct S alias S { i32[2] x; } i64 main() { S s = {0}; s.x[2] = 1; return 0; }", FALSE);
  check_program("struct S alias S { i32[2] x; } i64 main() { S s = {0}; i32[3] a = 0; s.x = a; return 0; }", FALSE);
  check_program("struct S alias S { i32[2] x; } i64 main() { S s = {0}; f32[2] a = 0.0; s.x = a; return 0; }", FALSE);
  check_program("struct S alias S { S[2] x; } i64 main() { return 0; }", FALSE);
  check_program("struct S alias S { i64[9223372036854775807] x; } i64 main() { return 0; }", FALSE);
  check_program("struct S alias S { i32[2] x; } i64 main() { S s = {0}; s.x += 1; return 0; }", FALSE);
  check_program("struct S alias S { i32[2] x; } void f(i32[3] a) {} i64 main() { S s = {0}; f(s.x); return 0; }", FALSE);
}

static void fundamental_pointer_arrays(void) {
  check_program("struct Node alias Node { i32 value; Node*[2] links; } i64 main() { Node n = {3, null}; Node m = {4, null}; n.links[1] = &m; n.links[1]->value++; Node*[2] table = {&n, &m}; table[0]->links[1] = &n; return 0; }", TRUE);
  check_program("struct S alias S { i32*[2] slots; } void set(i32** p, i32* v) { *p = v; } i64 main() { i32 n = 1; i32*[2] a = {&n, null}; i32*[2] b = a; S s = {b}; set(&s.slots[1], &n); s.slots[0][0]++; b = s.slots; return 0; }", TRUE);
  check_program("global i32 n = 1; global i32*[2] slots = {&n, null}; i64 main() { return 0; }", TRUE);
  check_program("i64 main() { void*[2] a = null; a[0] = null; return 0; }", TRUE);
  check_program("i64 main() { i32*[2] a = null; a[2] = null; return 0; }", FALSE);
  check_program("i64 main() { i32*[2] a = null; a[-1] = null; return 0; }", FALSE);
  check_program("i64 main() { i32*[2] a = null; f32 n = 0.0; a[0] = &n; return 0; }", FALSE);
  check_program("i64 main() { i32*[2] a = null; i32*[3] b = a; return 0; }", FALSE);
  check_program("i64 main() { i32*[2] a = null; i32[2] b = a; return 0; }", FALSE);
  check_program("i64 main() { i32*[2] a = null; i32* b = a; return 0; }", FALSE);
  check_program("i64 main() { i32*[2] a = null; i32[2] b = 0; b = a; return 0; }", FALSE);
  check_program("i64 main() { i32*[2] a = null; vec2 v = vector_load_unaligned(a, 2); return 0; }", FALSE);
  check_program("struct A alias A { i32 x; } struct B alias B { i32 x; } i64 main() { A*[2] a = null; B*[2] b = a; return 0; }", FALSE);
}

static void fundamental_multidim_arrays(void) {
  struct Parser parser;
  parser_init(&parser,
    "struct Cell alias Cell { i32 value; }\n"
    "struct Grid alias Grid { i32[2][3] values; vec3[2][2] points; Cell[2][2] cells; }\n"
    "void update(i32[3] row) { row[2] += 10; }\n"
    "bool verify_grid() {\n"
    "  i32[2][3] a = {{1,2,3},{4,5,6}};\n"
    "  i32[2][3] b = a;\n"
    "  b[1][2]++;\n"
    "  b[0] = b[1];\n"
    "  i32[3] row = b[0];\n"
    "  b[0] = 9;\n"
    "  i32[2][3][4] cube = 0;\n"
    "  cube[1][2][3] = 17;\n"
    "  cube[0] = cube[1];\n"
    "  Grid g = {a, vec3(1), {{ {2}, {3} }, { {4}, {5} }}};\n"
    "  g.values[0][1] += 8;\n"
    "  g.points[1][1].z++;\n"
    "  g.cells[1][0].value++;\n"
    "  return a[1][2] == 6 && b[0][1] == 9 && row[2] == 7 && cube[0][2][3] == 17 && cube[1][1][3] == 0 && g.values[0][1] == 10 && g.points[1][1].z == 2.0 && g.cells[1][0].value == 5;\n"
    "}\n"
    "const VERIFIED = verify_grid();\n"
    "global i32[2][3] persistent_grid = {{11,12,13},{14,15,16}};\n"
    "global i32 calls = 0;\n"
    "i32 next_value() { calls++; return calls; }\n"
    "i64 main() {\n"
    "  if (!VERIFIED || !verify_grid()) return 1;\n"
    "  i32[2][3] a = next_value();\n"
    "  if (calls != 1 || a[1][2] != 1) return 2;\n"
    "  update(a[1]);\n"
    "  if (a[1][2] != 11 || a[0][2] != 1) return 3;\n"
    "  if (size(a) != 24 || size(a[0]) != 12 || size(i32[2][3]) != 24) return 4;\n"
    "  if (persistent_grid[1][2] != 16) return 5;\n"
    "  Grid g = {a, vec3(0), {{ {1}, {2} }, {{3}, {4}}}};\n"
    "  Grid* ptr = &g;\n"
    "  ptr->values[1][0]++;\n"
    "  if (g.values[1][0] != 2) return 6;\n"
    "  i32* p = &g.values[1][2];\n"
    "  *p += 1;\n"
    "  if (g.values[1][2] != 12) return 7;\n"
    "  Cell[2][2] c = {{ {1}, {2} }, {{3}, {4}}};\n"
    "  if (c[1][1].value != 4) return 8;\n"
    "  print(42); return 0;\n"
    "}\n"
  );
  struct CompilerArena storage = {0};
  struct Ast* program = parse_program(&parser);
  assert(semantic_analyze(program, &storage));
  unsigned checked = 0;
  for (struct Ast* g = program->function.program->globals; g; g = g->storage_next) {
    if (g->kind == AST_CONST_DECL && strcmp(g->var_decl.name, "VERIFIED") == 0) {
      assert(g->var_decl.value->comptime.bits == 1); checked++;
    }
  }
  assert(checked == 1);
  compiler_arena_dispose(&storage); parser_dispose(&parser);
  check_program("i64 main() { i32[2][3] a=0; a[2][0]=1; return 0; }", FALSE);
  check_program("i64 main() { i32[2][3] a=0; a[0][3]=1; return 0; }", FALSE);
  check_program("i64 main() { i32[2][3] a=0; a[0][-1]=1; return 0; }", FALSE);
  check_program("i64 main() { i32[2][3] a=0; i32[3][2] b=a; return 0; }", FALSE);
  check_program("i64 main() { i32[2][3] a={{1,2},{3,4}}; return 0; }", FALSE);
  check_program("i64 main() { i32[2][3] a=0; i32* p=a; return 0; }", FALSE);
  check_program("i64 main() { i32[2][3] a=0; i32* p=&a[0]; return 0; }", FALSE);
  check_program("i64 main() { i32[2][3] a=0; vec2 v=vector_load_unaligned(a,2); return 0; }", FALSE);
  check_program("i64 main() { i32[2][3] a=0; i32[3] b=a[1]; return 0; }", TRUE);
  check_program("i64 main() { i32[2][3] a=0; a[0]=a[1]; return 0; }", TRUE);
  check_program("i64 main() { i32[2][3] a=0; a[0]+=1; return 0; }", FALSE);
}

static void fundamental_array_pointers(void) {
  check_program(
    "struct Cell alias Cell { i32 value; }\n"
    "struct Grid alias Grid { i32[4] row; }\n"
    "void update(i32[4]* row) { (*row)[1] += 5; }\n"
    "i32[4]* advance(i32[4]* row) { return row + 1; }\n"
    "void clear(i32[4] row) { row = 0; }\n"
    "i64 main() {\n"
    "  i32[3][4] grid = {{1,2,3,4},{5,6,7,8},{9,10,11,12}};\n"
    "  i32[4]* row = &grid[0];\n"
    "  (*row)[0] = 20;\n"
    "  update(row);\n"
    "  if (grid[0][0] != 20 || grid[0][1] != 7) return 1;\n"
    "  row++;\n"
    "  if ((*row)[2] != 7 || row[0][3] != 8) return 2;\n"
    "  i32[4]* end = advance(row);\n"
    "  if (end - row != 1 || end[0][1] != 10) return 3;\n"
    "  row += 1;\n"
    "  if (row != end) return 4;\n"
    "  row--;\n"
    "  (*row) = grid[0];\n"
    "  if (grid[1][0] != 20 || grid[1][1] != 7) return 5;\n"
    "  clear(row[0]);\n"
    "  if (grid[1][1] != 0 || grid[0][1] != 7) return 6;\n"
    "  Grid g = {{2,3,4,5}};\n"
    "  row = &g.row;\n"
    "  row[0][2]++;\n"
    "  if (g.row[2] != 5) return 7;\n"
    "  Cell[2] cells = {{1},{2}};\n"
    "  Cell[2]* cp = &cells;\n"
    "  (*cp)[1].value++;\n"
    "  if (cells[1].value != 3) return 8;\n"
    "  if (size(*row) != 16 || size(row) != size(i32*) || size(i32[4]*) != size(i32*)) return 9;\n"
    "  print(42); return 0;\n"
    "}\n"
    , TRUE);
  check_program("i64 main() { i32[4] a=0; i32[3]* p=&a; return 0; }", FALSE);
  check_program("i64 main() { i32[4] a=0; i32* p=&a; return 0; }", FALSE);
  check_program("i64 main() { i32[4] a=0; i32[4]* p=a; return 0; }", FALSE);
  check_program("i64 main() { i32[4] a=0; i32[4]* p=&a; (*p)[4]=1; return 0; }", FALSE);
  check_program("i64 main() { i32[4] a=0; i32[4]* p=&a; (*p)[-1]=1; return 0; }", FALSE);
  check_program("i64 main() { i32[4]* p=null; i32* q=p; return 0; }", FALSE);
  check_program("i64 main() { i32[4]* p=null; i32[5]* q=null; isize n=p-q; return 0; }", FALSE);
  check_program("i64 main() { i32[4]* p=null; i32[4]* q=p; return 0; }", TRUE);
  check_program("i64 main() { i32[4] a=0; atomic_load(&a, memory_order.RELAXED); return 0; }", FALSE);
  check_program("i64 main() { i32[4]* p=null; atomic_store(p, 1, memory_order.RELAXED); return 0; }", FALSE);
  check_program("i64 main() { i32[4] a=0; i32[4]* p=&a; simd i32[4] v=vector_load_unaligned(p,4); return 0; }", FALSE);
  check_program("i64 main() { i32[4] a=0; i32[4]* p=&a; simd i32[4] v=vector_load_unaligned(*p,4); return 0; }", TRUE);
}

static u64 alias_test_layout(void* context, struct StructDef* structs, struct Ast* query) {
  (void)context; (void)structs;
  assert(query->type_expr.resolved);
  if (query->type_expr.type == TYPE_I32) {
    assert(query->kind == AST_SIZE && query->type_expr.shape == 4);
    return 16;
  }
  assert(query->type_expr.type == type_vector(TYPE_R32, 3));
  assert(query->kind == AST_ALIGNMENT && !query->type_expr.shape);
  return 16;
}

static b8 alias_condition(void* context, struct Ast* prefix, struct Ast* condition, b8* selected) {
  (void)context;
  struct TypeAlias* aliases = prefix->function.program->type_aliases;
  assert(aliases && strcmp(aliases->name, "V") == 0);
  b8 valid = semantic_select_file_condition(prefix, condition, NULL, NULL, selected);
  assert(prefix->function.program->type_aliases == aliases);
  return valid;
}

static void fundamental_type_aliases(void) {
  struct Parser parser;
  parser_init(&parser,
    "alias u32 EntityID;\n"
    "alias EntityID ID;\n"
    "alias simd f32[3] Vec;\n"
    "alias simd f32[8] Batch;\n"
    "alias simd f32[2] vec2;\n"
    "alias mask[4] Flags;\n"
    "alias i32[4] Row;\n"
    "alias Row OtherRow;\n"
    "alias i32* IntPtr;\n"
    "alias Row* RowPtr;\n"
    "struct Item alias Item { ID id; Vec position; Row data; }\n"
    "alias Item Record;\n"
    "alias struct Item Tagged;\n"
    "union Word { u32 u; f32 f; }\n"
    "alias union Word Bits;\n"
    "enum State : u8 { Idle, Active }\n"
    "alias State Status;\n"
    "Vec twice(Vec value);\n"
    "simd f32[3] twice(simd f32[3] value) { return value * 2.0; }\n"
    "void fill(OtherRow row) { row = 5; }\n"
    "IntPtr identity(i32* value) { return value; }\n"
    "RowPtr row_identity(i32[4]* row) { return row; }\n"
    "bool verify() {\n"
    "  Vec a = Vec(1,2,3);\n"
    "  simd f32[3] b = twice(a);\n"
    "  a = b;\n"
    "  a.y += 1.0;\n"
    "  Batch c = Batch(2.0);\n"
    "  vec2 d = vec2(4,5);\n"
    "  Flags mask_value = {true,false,true,false};\n"
    "  OtherRow row = {1,2,3,4};\n"
    "  Record record = {7,a,row};\n"
    "  Tagged copy = record;\n"
    "  copy.data[1] += 2;\n"
    "  Status status = Status.Active;\n"
    "  return a.x==2.0 && a.y==5.0 && a.z==6.0 && c[7]==2.0 && d.y==5.0 && mask_value[2] && copy.id==7 && copy.data[1]==4 && record.data[1]==2 && status==State.Active;\n"
    "}\n"
    "const VERIFIED = verify();\n"
    "i64 main() {\n"
    "  if (!VERIFIED || !verify()) return 1;\n"
    "  OtherRow row = 0;\n"
    "  fill(row);\n"
    "  RowPtr p = row_identity(&row);\n"
    "  (*p)[2] += 3;\n"
    "  IntPtr q = identity(&row[2]);\n"
    "  *q += 1;\n"
    "  if (row[2] != 9) return 2;\n"
    "  if (size(Row) != size(i32[4]) || alignment(Vec) != alignment(simd f32[3]) || size(IntPtr) != size(i32*) || size(Tagged) != size(Item)) return 3;\n"
    "  ID id = (ID)2;\n"
    "  if (id != 2 || offset(Record, data) != offset(Item, data)) return 4;\n"
    "  print(42);\n"
    "  return 0;\n"
    "}\n"
  );
  struct CompilerArena storage={0};
  struct Ast* program=parse_program(&parser);
  assert(semantic_analyze(program,&storage));
  assert(program->function.program->globals->var_decl.value->comptime.bits==1);
  compiler_arena_dispose(&storage); parser_dispose(&parser);
  parser_init(&parser, "alias i32[4] Row; alias simd f32[3] V; const S=size(Row); const A=alignment(V); i64 main(){return 0;}");
  program=parse_program(&parser);
  assert(semantic_analyze_unit_with_layout(program, TRUE, alias_test_layout, NULL, &storage));
  assert(program->function.program->globals->var_decl.value->comptime.bits == 16);
  assert(program->function.program->globals->storage_next->var_decl.value->comptime.bits == 16);
  compiler_arena_dispose(&storage); parser_dispose(&parser);
  parser_init(&parser, "alias simd f32[3] V; bool verify(){V a=V(1,2,3);return a.z==3.0;} @comptime if (verify()) {alias V Selected;} else {alias i32 Selected;} i64 main(){Selected a=Selected(1);return 0;}");
  parser.condition=alias_condition;
  program=parse_program(&parser);
  assert(semantic_analyze(program,&storage));
  compiler_arena_dispose(&storage); parser_dispose(&parser);
  check_program("alias simd f32[3] V; i64 main(){V a=V(1,2,3);simd f32[3] b=a; a=b; return 0;}", TRUE);
  check_program("alias i32 T; alias T U; i64 main(){T x=1;U y=x;T[4] a=0; a[0]=y; return 0;}", TRUE);
  check_program("alias simd f32[3] V; i64 main(){ V a=V(1,2); return 0;}", FALSE);
  check_program("alias simd f32[3] V; i64 main(){ V a=vec4(1); return 0;}", FALSE);
  check_program("alias i32 A; alias u32 B; void f(A x); void f(B x) {} i64 main(){return 0;}", FALSE);
  check_program("alias i32 A; i32 A(){return 0;} i64 main(){return 0;}", FALSE);
  check_program("alias i32 A; global i32 A=0; i64 main(){return 0;}", FALSE);
  check_program("alias i32 A; struct X alias A {i32 n;} i64 main(){return 0;}", FALSE);
  check_program("struct A alias A {i32 n;} struct B alias B {i32 n;} alias A X; i64 main(){X x={1}; B b=x; return 0;}", FALSE);
  check_program("alias i32[4] Row; i64 main(){Row row=0;row[4]=1;return 0;}", FALSE);
  check_program("alias i32[4] Row; i64 main(){i32[3] a=0; Row b=a;return 0;}", FALSE);
  check_program("alias i32* P; i64 main(){u32 a=1; P p=&a;return 0;}", FALSE);
  check_program("struct Body alias Body {f32 x;} alias Body Particle; i64 main(){soa Particle[4] p; aosoa(4) Particle[4] a; view soa Particle[] v; p.x[1]=1.0; a.x[2]=2.0; return 0;}", TRUE);
  check_program("alias f32 Scalar; alias simd Scalar[4] V; i64 main(){V v=V(1);return 0;}", TRUE);
  check_program("alias i32 I; alias I[2][3] Matrix; i64 main(){Matrix a=0; a[1][2]=1; return 0;}", TRUE);
  check_program("alias i32* P; i64 main(){i32 a=1; P p=&a; P* pp=&p; **pp=3; return 0;}", TRUE);
  check_program("alias i32[4] Row; i64 main(){Row r=0; Row* p=&r; (*p)[3]=9; return 0;}", TRUE);
  check_program("alias i32*[2] Ptrs; i64 main(){Ptrs p=null; i32 x=0; p[0]=&x;return 0;}", TRUE);
}

static void fundamental_uninitialized(void) {
  struct Parser parser;
  parser_init(&parser, "i64 main(){i32 a=uninitialized; i32[4] b=uninitialized; i32 c=0; return 0;}");
  struct Ast* program = parse_program(&parser);
  struct Ast* body = program->function.body;
  assert(body && body->kind == AST_BLOCK);
  assert(body->block.statements[0]->uninitialized_storage && !body->block.statements[0]->var_decl.value);
  assert(body->block.statements[1]->uninitialized_storage && !body->block.statements[1]->array_decl.initializer);
  assert(!body->block.statements[2]->uninitialized_storage && body->block.statements[2]->var_decl.value);
  struct CompilerArena storage = {0};
  assert(semantic_analyze(program, &storage));
  compiler_arena_dispose(&storage); parser_dispose(&parser);
  check_program("i64 main(){ i32 a=uninitialized; a=4; return a; }", TRUE);
  check_program("i64 main(){ i32 uninitialized=5; i32 a=(uninitialized); return a; }", TRUE);
  check_program("i64 main(){ i32 a=uninitialized; a=vec3(1); return 0; }", FALSE);
  check_program("global i32 a=uninitialized; i64 main(){return 0;}", FALSE);
  check_program("global i32[4] a=uninitialized; i64 main(){return 0;}", FALSE);
  check_program("struct P alias P {i32 x;} global P a=uninitialized; i64 main(){return 0;}", FALSE);
  check_program("i64 main(){persist i32 a=uninitialized; return 0;}", FALSE);
  check_program("i64 main(){thread_local i32[4] a=uninitialized; return 0;}", FALSE);
  check_program("i32 f(){i32 a=uninitialized; a=3; return a;} const X=f(); i64 main(){return 0;}", FALSE);
  check_program("i32 f(){i32[2] a=uninitialized; a=3; return a[0];} const X=f(); i64 main(){return 0;}", FALSE);
  check_program("struct P alias P {i32 x;} i32 f(){P a=uninitialized; a.x=3; return a.x;} const X=f(); i64 main(){return 0;}", FALSE);
  check_program("i64 main(){i32[4] a=uninitialized; a[4]=1; return 0;}", FALSE);
  check_program("i64 main(){i32 a=uninitialized; a=3; const N=4; i32[N] b=uninitialized; b=1; return 0;}", TRUE);
}

static void fundamental_aggregate_alignment(void) {
  struct Parser parser;
  parser_init(&parser, "align(64) struct A alias A {u8 x; align(32) i32 y,z; u8 tail;} i64 main(){A a={1,2,3,4};return a.y;}");
  struct Ast* program = parse_program(&parser);
  struct StructDef* def = program->function.program->struct_defs;
  while (def && strcmp(def->name,"A")) def=def->next;
  assert(def && def->explicit_alignment == 64 && def->field_count == 4);
  assert(def->fields[0].alignment_prefix == 0 && def->fields[1].explicit_alignment == 32);
  assert(def->fields[1].alignment_prefix == 1 && def->fields[2].alignment_prefix == 2);
  assert(def->fields[3].explicit_alignment == 0 && def->fields[3].alignment_prefix == 2);
  struct CompilerArena storage = {0};
  assert(semantic_analyze(program,&storage));
  compiler_arena_dispose(&storage); parser_dispose(&parser);
  check_program("align(64) struct A alias A {u8 x; align(32) i32 y,z; u8 tail;} i64 main(){A a={1,2,3,4};return a.y;}", TRUE);
  check_program("align(64) struct A alias A {i32 x;} struct B alias B {u8 x; A a;} i64 main(){ B b={1,{2}}; b.a.x+=3; return b.a.x;}", TRUE);
  check_program("struct A alias A {align(64) i32 x; i32 y;} i32 f(){A a={1,2};a.x+=a.y;return a.x;} const R=f(); i64 main(){return R;}", TRUE);
  check_program("align(1) struct A alias A {align(1) u64 x;} i64 main(){A a={1};return 0;}", TRUE);
  check_program("align(64) struct A alias A {i32 x;} i64 main(){ A[2] a= {{1},{1}}; view A[] v; bool ok=layout_bind(&v,a,size(a),2);return 0;}", TRUE);
}

static void fundamental_temporary_aggregates(void) {
  struct Parser parser;
  parser_init(&parser, "struct Inner alias Inner { i32 id; vec3 position; }\nalign(32) struct Outer alias Outer { u8 tag; Inner inner; i32[3] data; Inner[2] children; }\nOuter make(i32 id) { Outer o = {1,{id,vec3(1,2,3)},{7,8,9},{{10,vec3(4)},{20,vec3(5)}}}; return o; }\ni32 fold() { Inner i = make(12).inner; i32[3] copy = make(2).data; return i.id + copy[1] + make(3).children[1].id; }\nconst RESULT = fold();\nconst DIRECT = make(9).data[2];\ni64 main(){ if (RESULT != 40 || DIRECT != 9) return 1; if (make(4).inner.position.y != 2.0) return 2; if (make(8).children[0].id != 10) return 3; vec2 v = make(1).inner.position.zy; if (v.x != 3.0) return 4; print(42);return 0; }\n");
  struct CompilerArena storage = {0};
  struct Ast* program = parse_program(&parser);
  assert(semantic_analyze(program, &storage));
  unsigned verified = 0;
  for (struct Ast* g = program->function.program->globals; g; g = g->storage_next) {
    if (g->kind != AST_CONST_DECL) continue;
    if (strcmp(g->var_decl.name, "RESULT") == 0) {
      assert(g->var_decl.value->comptime.bits == 40); verified++;
    } else if (strcmp(g->var_decl.name, "DIRECT") == 0) {
      assert(g->var_decl.value->comptime.bits == 9); verified++;
    }
  }
  assert(verified == 2);
  compiler_arena_dispose(&storage); parser_dispose(&parser);
  check_program("struct A alias A {i32 x; i32[3] data;} A make(){A a={7,{1,2,3}};return a;} i64 main(){make().x=2;return 0;}", FALSE);
  check_program("struct A alias A {i32 x; i32[3] data;} A make(){A a={7,{1,2,3}};return a;} i64 main(){i32* p=&make().x;return 0;}", FALSE);
  check_program("struct A alias A {i32 x; i32[3] data;} A make(){A a={7,{1,2,3}};return a;} i64 main(){i32* p=make().data;return 0;}", FALSE);
  check_program("struct A alias A {i32 x; i32[3] data;} A make(){A a={7,{1,2,3}};return a;} void mutate(i32[3] a){a[0]=1;} i64 main(){mutate(make().data);return 0;}", FALSE);
  check_program("struct A alias A {i32 x; i32[3] data;} A make(){A a={7,{1,2,3}};return a;} i64 main(){return make().data[3];}", FALSE);
  check_program("struct A alias A {i32 x; i32[3] data;} A make(){A a={7,{1,2,3}};return a;} i64 main(){return make().nope;}", FALSE);
  check_program("struct A alias A {i32 x; i32[3] data;} A make(){A a={7,{1,2,3}};return a;} i64 main(){i32* p=&make().data[0];return 0;}", FALSE);
  check_program("struct A alias A {i32 x;i32 f(){return x;}} A make(){A a={1};return a;} i64 main(){return make().f();}", FALSE);
  check_program("struct A alias A {i32 x; i32[3] data;} A make(){A a={7,{1,2,3}};return a;} i64 main(){return make().data[-1];}", FALSE);
  check_program("struct A alias A {i32 x; i32[3] data;} A make(){A a={7,{1,2,3}};return a;} i64 main(){i32[2] a=make().data;return 0;}", FALSE);
}

static void fundamental_embedded_views(void) {
  check_program("struct Motion alias Motion { vec3 position; u32 flags; }\nstruct Particle alias Particle { Motion motion; vec3 velocity; }\nstruct Body alias Body { vec3 position; f32 mass; }\nstruct System alias System {\n  view i32[] ids;\n  view soa Body[] columns;\n  view aosoa(4) Body[] blocked;\n  view aosoa_components(4) Particle[] particles;\n  usize count;\n}\nstruct World alias World { System system; }\nstruct BlockOwner alias BlockOwner { view aosoa(4) Body[] blocks; }\nglobal i32 calls = 0;\ni32 pick() { calls++; return 1; }\nvoid update(System* s) {\n  s->particles[1].motion.position.x += 2.0;\n  s->blocked.position[1].y += 1.0;\n  s->ids[0] += 1;\n}\ni64 main() {\n  view i32[] ids;\n  view soa Body[] columns;\n  view aosoa(4) Body[] blocked;\n  view aosoa_components(4) Particle[] particles;\n  System s = {ids, columns, blocked, particles, 0};\n  World w = {s};\n  i32[8] ints = 0;\n  align(64) u8[1024] bytes = 0;\n  align(64) u8[1024] bytes2 = 0;\n  align(64) u8[1024] bytes3 = 0;\n  if (!layout_bind(&w.system.ids, ints, size(ints), 8)) return 1;\n  if (!layout_bind(&w.system.columns, bytes, size(bytes), 5)) return 2;\n  if (!layout_bind(&w.system.blocked, bytes2, size(bytes2), 5)) return 3;\n  if (!layout_bind(&w.system.particles, bytes3, size(bytes3), 5)) return 4;\n  if (layout_size(w.system.particles, 5) != layout_size(particles, 5)) return 5;\n  if (layout_alignment(w.system.blocked) != layout_alignment(blocked)) return 6;\n  w.system.ids[0] = 10;\n  w.system.columns.position[1] = vec3(1,2,3);\n  w.system.columns[1].mass = 9.0;\n  if (!layout_copy(w.system.blocked, w.system.columns)) return 7;\n  w.system.particles.blocks[0].motion.position.x[1] = 5.0;\n  w.system.particles.motion.position.y[1] = 6.0;\n  w.system.particles.motion.position[1].z = 7.0;\n  update(&w.system);\n  Particle p = w.system.particles[1];\n  if (p.motion.position.x != 7.0 || p.motion.position.y != 6.0 || p.motion.position.z != 7.0) return 8;\n  Motion m = w.system.particles.motion[1];\n  m.flags = 4;\n  w.system.particles[2].motion = m;\n  if (w.system.particles[2].motion.flags != 4) return 9;\n  if (w.system.blocked[1].position.y != 3.0 || ints[0] != 11) return 10;\n  System copy = w.system;\n  copy.particles.length = 2;\n  if (w.system.particles.length != 5) return 11;\n  copy.particles[1].motion.flags = 9;\n  if (w.system.particles[1].motion.flags != 9) return 12;\n  System[2] systems = s;\n  systems[1] = w.system;\n  systems[pick()].particles[1].motion.position.y += 1.0;\n  if (calls != 1 || w.system.particles[1].motion.position.y != 7.0) return 13;\n  if (layout_size(systems[pick()].particles, 5) != layout_size(particles, 5) || calls != 1) return 14;\n  BlockOwner holder = {w.system.blocked};\n  holder.blocks[1].mass += 1.0;\n  holder.blocks.blocks[0].mass[1] += 1.0;\n  if (holder.blocks.mass[1] != 11.0) return 15;\n  if (layout_bind(&w.system.blocked, null, 1, 5)) return 16;\n  if (w.system.blocked.length != 5) return 17;\n  print(42);\n  return 0;\n}\n", TRUE);
  check_program("struct Body alias Body {vec3 position; f32 mass;} struct S alias S {view aosoa_components(4) Body[] bodies; view i32[] ints;} i64 main(){S s=uninitialized;return 0;}", FALSE);
  check_program("struct Body alias Body {vec3 position; f32 mass;} struct S alias S {view aosoa_components(4) Body[] bodies; view i32[] ints;} i64 main(){S[2] s=uninitialized;return 0;}", FALSE);
  check_program("struct Body alias Body {vec3 position; f32 mass;} struct S alias S {view aosoa_components(4) Body[] bodies; view i32[] ints;} i64 main(){view aosoa_components(4) Body[] a;view i32[] b;S s={a,b};s.bodies[0].missing=1;return 0;}", FALSE);
  check_program("struct Body alias Body {vec3 position; f32 mass;} struct S alias S {view aosoa_components(4) Body[] bodies; view i32[] ints;} i64 main(){view aosoa_components(4) Body[] a;view i32[] b;S s={a,b};Body* p=&s.bodies[0];return 0;}", FALSE);
  check_program("struct Body alias Body {vec3 position; f32 mass;} struct S alias S {view aosoa_components(4) Body[] bodies; view i32[] ints;} i64 main(){view aosoa_components(4) Body[] a;view i32[] b;S s={a,b};vec3* p=&s.bodies.position[0];return 0;}", FALSE);
  check_program("struct Body alias Body {vec3 position; f32 mass;} struct S alias S {view aosoa_components(4) Body[] bodies; view i32[] ints;} i64 main(){view aosoa_components(4) Body[] a;view i32[] b;S s={a,b};if(layout_copy(s.ints,s.bodies))return 1;return 0;}", FALSE);
  check_program("struct Body alias Body {vec3 position; f32 mass;} struct S alias S {view aosoa_components(4) Body[] bodies; view i32[] ints;} i64 main(){view aosoa_components(4) Body[] a;view i32[] b;S s={a,b};if(layout_bind(&s.ints,(f32*)null,16,4))return 1;return 0;}", FALSE);
  check_program("struct Body alias Body {vec3 position; f32 mass;} struct S alias S {view aosoa_components(4) Body[] bodies; view i32[] ints;} S make(){view aosoa_components(4) Body[] a;view i32[] b;S s={a,b};return s;} i64 main(){return make().ints.length;}", FALSE);
  check_program("struct Body alias Body {vec3 position; f32 mass;} struct S alias S {view aosoa_components(4) Body[] bodies; view i32[] ints;} i64 main(){view aosoa_components(8) Body[] a;view i32[] b;S s={a,b};return 0;}", FALSE);
  check_program("struct S alias S {view i32[] ids;} global S s={{null,0}}; i64 main(){return 0;}", FALSE);
}

static void fundamental_labeled_escapes(void) {
  struct Parser parser;
  parser_init(&parser, "i32 escape(i32 x) { return x + 1; }\n\ni32 search() {\n  i32 count = 0;\n  i32 x = 0;\n  i32 y = 0;\n  outer: for (x = 0; x < 4; x++) {\n    inner: for (y = 0; y < 4; y++) {\n      switch (y) {\n        case 0: continue;\n        case 1: count += 1; break;\n        case 2:\n          if (x == 2) escape outer;\n          escape inner;\n        default: count += 100;\n      }\n      count += 2;\n    }\n    count += 10;\n  }\n  // x=2, y=2: neither increment nor the enclosing loop's suffix runs.\n  if (x != 2 || y != 2 || count != 29) return -1;\n  again: while (true) {\n    while (true) { escape again; }\n    count += 1000;\n  }\n  again: @nounroll for (i32 i = 0; i < 4; i++) {\n    if (i == 1) escape again;\n    count += 12;\n  }\n  i32 outer = 0;\n  outer: while (true) {\n    outer = escape(outer);\n    escape outer;\n  }\n  return count + outer;\n}\nconst VERIFIED = search();\ni64 main() {\n  if (VERIFIED != 42 || search() != 42) return 1;\n  print(42);\n  return 0;\n}\n");
  struct CompilerArena storage = {0};
  struct Ast* program = parse_program(&parser);
  assert(semantic_analyze(program, &storage));
  assert(program->function.program->globals->var_decl.value->comptime.bits == 42);
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
  // File-scope conditional evaluation clones function bodies. Verify that
  // lexical labels resolve in the clone, never to original AST addresses.
  parser_init(&parser, "i32 choose(){i32 r=0; done:while(true){@comptime if (true){r=7;escape done;}r=99;}return r;} @comptime if (choose()==7){const PICK=7;} i64 main(){return PICK-7;}");
  int conditions = 0;
  parser.condition = matrix_condition; parser.condition_context = &conditions;
  program = parse_program(&parser);
  assert(semantic_analyze(program, &storage));
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
  check_program("alias i32 escape; i64 main(){escape x=3;return x-3;}", TRUE);
  check_program("i64 main(){escape missing;return 0;}", FALSE);
  check_program("i64 main(){outer:while(true){escape missing;}return 0;}", FALSE);
  check_program("i64 main(){outer:while(true){outer:while(true){escape outer;}}return 0;}", FALSE);
  check_program("i64 main(){outer:while(false){} escape outer; return 0;}", FALSE);
  check_program("i64 main(){escape later; later:while(false){} return 0;}", FALSE);
  check_program("i32 f(){escape outer;return 0;} i64 main(){outer:while(true){print(f());escape outer;}return 0;}", FALSE);
  check_program("i64 main(){outer:while(true){if(false)escape missing;escape outer;}return 0;}", FALSE);
  check_program("i32 f(){outer:while(true){escape outer;return 1;}} i64 main(){return 0;}", FALSE);
  check_program("i32 f(){escape missing;return 0;} const V=f(); i64 main(){return 0;}", FALSE);
}

static void fundamental_defer(void) {
  struct Parser parser;
  parser_init(&parser, "i32 defer(i32 n) { return n + 1; }\n\ni32 cleanup_return(i32[2] state) {\n  defer state[0] += 100;\n  defer { state[0] *= 2; state[1] += 1; }\n  state[0] = 7;\n  return state[0];\n}\n\ni32 check_cleanup() {\n  i32[2] state = 0;\n  i32 result = cleanup_return(state);\n  if (result != 7 || state[0] != 114 || state[1] != 1) return -1;\n  i32 x = 1;\n  i32 y = 2;\n  {\n    defer x += y;\n    defer x *= 3;\n    y = 4;\n  }\n  if (x != 7) return -2;\n  if (true) defer x += 2;\n  if (false) defer x += 1000;\n  if (x != 9) return -3;\n  i32 count = 0;\n  for (i32 i = 0; i < 4; i++) {\n    defer count += 1;\n    if (i == 0) continue;\n    switch (i) {\n      case 1: defer count += 10; break;\n      case 2: defer count += 20; continue;\n      default: defer count += 30;\n    }\n    if (i == 3) break;\n    count += 100;\n  }\n  if (count != 164) return -4;\n  outer: while (true) {\n    defer count += 1000;\n    while (true) {\n      defer count += 2000;\n      escape outer;\n    }\n    count += 10000;\n  }\n  if (count != 3164) return -5;\n  i32 shadow = 2;\n  {\n    defer state[0] += shadow;\n    {\n      i32 shadow = 90;\n      defer state[1] += shadow;\n    }\n  }\n  if (state[0] != 116 || state[1] != 91) return -6;\n  @comptime if (true) { defer x += 1; }\n  if (x != 10) return -7;\n  return defer(41);\n}\nconst VERIFIED = check_cleanup();\n\nvoid append(i32* value, i32 digit) {\n  *value = *value * 10 + digit;\n}\nvoid falloff(i32* value) {\n  defer append(value, 1);\n  defer append(value, 2);\n}\ni32 shadow_exit(i32* value) {\n  i32 x = 3;\n  defer append(value, x);\n  {\n    i32 x = 9;\n    defer append(value, x);\n    return x;\n  }\n}\ni64 main() {\n  if (VERIFIED != 42 || check_cleanup() != 42) return 1;\n  i32 value = 0;\n  falloff(&value);\n  if (value != 21) return 2;\n  i32 returned = shadow_exit(&value);\n  if (returned != 9 || value != 2193) return 3;\n  print(42);\n  return 0;\n}\n");
  struct CompilerArena storage = {0};
  struct Ast* program = parse_program(&parser);
  assert(semantic_analyze(program, &storage));
  assert(program->function.program->globals->var_decl.value->comptime.bits == 42);
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
  check_program("i64 main(){defer missing();return 0;}", FALSE);
  check_program("i64 main(){defer x += 1;i32 x=0;return 0;}", FALSE);
  check_program("i64 main(){const x=1;defer x += 1;return 0;}", FALSE);
  check_program("i32 f(){defer print(1);} i64 main(){return 0;}", FALSE);
  check_program("i32 f() @nodiscard {return 1;} i64 main(){defer f();return 0;}", FALSE);
}

static void fundamental_switch_values(void) {
  struct Parser parser;
  parser_init(&parser, "enum Kind : u8 { ROCK, STONE, WATER, LAVA, OTHER }\n\n i32 classify(Kind k) {\n  switch (k) {\n    default: return 3;\n    case Kind.ROCK, Kind.STONE: return 1;\n    case Kind.WATER, Kind.LAVA: return 2;\n  }\n}\n\ni32 signed_case(i8 n) {\n  const i8 LOW = -128;\n  switch (n) {\n    case LOW, -1, 0: return 1;\n    case 1, 127: return 2;\n    default: return 3;\n  }\n}\n\ni32 wide_case(u64 n) {\n  switch (n) {\n    case 0, 18446744073709551615: return 1;\n    default: return 0;\n  }\n}\n\ni32 many(i32 n) {\n  switch (n) {\n    case 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39: return 1;\n    default: return 0;\n  }\n}\n\ni32 verify_cases() {\n  if (classify(Kind.STONE) != 1 || classify(Kind.LAVA) != 2 || classify(Kind.OTHER) != 3) return -1;\n  if (signed_case(-128) != 1 || signed_case(-1) != 1 || signed_case(127) != 2 || signed_case(12) != 3) return -2;\n  if (wide_case(18446744073709551615) != 1 || wide_case(1) != 0) return -3;\n  if (many(39) != 1 || many(40) != 0) return -4;\n  i32 count = 0;\n  outer: for (i32 i = 0; i < 8; i++) {\n    switch (i) {\n      case 0, 1: defer count += 1; continue;\n      case 2, 3: defer count += 2; break;\n      case 4, 5: defer count += 4; escape outer;\n      default: count += 1000;\n    }\n    count += 16;\n  }\n  if (count != 42) return -5;\n  switch (10) { case 1, 2: count += 100; }\n  return count;\n}\nconst VERIFIED = verify_cases();\n\ni32 selector(i32* calls) {\n  *calls += 1;\n  return 2;\n}\n\ni64 main() {\n  if (VERIFIED != 42 || verify_cases() != 42) return 1;\n  i32 calls = 0;\n  i32 result = 0;\n  switch (selector(&calls)) {\n    case 1, 2, 3: defer result += 2; result = 40;\n    default: result = 99;\n  }\n  if (calls != 1 || result != 42) return 2;\n  print(result);\n  return 0;\n}\n");
  struct CompilerArena storage = {0};
  struct Ast* program = parse_program(&parser);
  assert(semantic_analyze(program, &storage));
  assert(program->function.program->globals->var_decl.value->comptime.bits == 42);
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
  check_program("i64 main(){switch(1){case 1,1:break;}return 0;}", FALSE);
  check_program("i64 main(){const i32 K=2;switch(1){case 1,K:break;case 3,2:break;}return 0;}", FALSE);
  check_program("i64 main(){i8 x=1;switch(x){case 1,128:break;}return 0;}", FALSE);
  check_program("i64 main(){i32 x=1;switch(x){case 1,x:break;}return 0;}", FALSE);
  check_program("enum E:u8 {A,B} enum F:u8 {A} i64 main(){E x=E.A;switch(x){case E.A,F.A:break;}return 0;}", FALSE);
  check_program("i64 main(){switch(1){case 1,2:i32 x=1;case 3,4:print(x);}return 0;}", FALSE);
  check_program("i32 f(i32 x){switch(x){case 1,2:return 1;}} i64 main(){return 0;}", FALSE);
  check_program("i32 twice(i32 n){return n*2;} i64 main(){switch(2){case 1,@comptime(twice(1)):break;default:break;}return 0;}", TRUE);
  // File-scope selection clones the function body and all label expressions.
  int conditions = 0;
  parser_init(&parser,
    "i32 classify(i32 n){switch(n){case 1,2:return 42;default:return 0;}} "
    "@comptime if (classify(2)==42) { const SELECTED=42; } "
    "i64 main(){return SELECTED-42;}");
  parser.condition = matrix_condition;
  parser.condition_context = &conditions;
  program = parse_program(&parser);
  assert(conditions == 1);
  assert(semantic_analyze(program, &storage));
  assert(program->function.program->globals->var_decl.value->comptime.bits == 42);
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
}

static void fundamental_switch_ranges(void) {
  struct Parser parser;
  parser_init(&parser, "enum Kind : u8 { A, B, C, D, E }\n\ni32 classify(i32 n) {\n  switch (n) {\n    default: return 0;\n    case -100..-10, 0, 10..20: return 1;\n    case -9..-1, 21..21: return 2;\n    case 100..2000000000: return 3;\n  }\n}\n\ni32 small(i8 n) {\n  const i8 LOW = -128;\n  switch (n) {\n    case LOW..-1: return 1;\n    case 0..127: return 2;\n    default: return 3;\n  }\n}\n\ni32 wide(u64 n) {\n  switch (n) {\n    case 0..9223372036854775807: return 1;\n    case 9223372036854775808..18446744073709551615: return 2;\n    default: return 0;\n  }\n}\n\ni32 signed_wide(i64 n) {\n  switch (n) {\n    case -9223372036854775808..-1: return 1;\n    case 0..9223372036854775807: return 2;\n    default: return 0;\n  }\n}\n\ni32 enums(Kind k) {\n  switch (k) {\n    case Kind.A..Kind.C: return 1;\n    case Kind.D, Kind.E: return 2;\n    default: return 0;\n  }\n}\n\ni32 twice(i32 n) { return n*2; }\n\ni32 verify_ranges() {\n  if (classify(-100)!=1 || classify(-10)!=1 || classify(-9)!=2 || classify(-1)!=2) return -1;\n  if (classify(0)!=1 || classify(9)!=0 || classify(10)!=1 || classify(20)!=1 || classify(21)!=2 || classify(22)!=0) return -2;\n  if (classify(100)!=3 || classify(2000000000)!=3 || classify(2000000001)!=0) return -3;\n  if (small(-128)!=1 || small(-1)!=1 || small(0)!=2 || small(127)!=2) return -4;\n  if (wide(0)!=1 || wide(9223372036854775807)!=1 || wide(9223372036854775808)!=2 || wide(18446744073709551615)!=2) return -5;\n  if (signed_wide(-9223372036854775808)!=1 || signed_wide(-1)!=1 || signed_wide(0)!=2 || signed_wide(9223372036854775807)!=2) return -6;\n  if (enums(Kind.B)!=1 || enums(Kind.C)!=1 || enums(Kind.D)!=2) return -7;\n  i32 count = 0;\n  outer: for (i32 i=0;i<8;i++) {\n    switch (i) {\n      case 0..1: defer count += 1; continue;\n      case 2..3: defer count += 2; break;\n      case 4..5: defer count += 4; escape outer;\n      default: count += 1000;\n    }\n    count += 16;\n  }\n  switch (5) { case @comptime(twice(2))..@comptime(twice(3)): break; default: return -8; }\n  switch (7) { case 0..6: return -9; }\n  return count;\n}\nconst VERIFIED = verify_ranges();\n\ni32 selector(i32* calls) { *calls += 1; return 12; }\n\ni64 main() {\n  if (VERIFIED!=42 || verify_ranges()!=42) return 1;\n  i32 calls = 0;\n  i32 result = 0;\n  switch (selector(&calls)) {\n    case 1, 10..20: defer result += 2; result = 40;\n    default: result = 99;\n  }\n  if (calls!=1 || result!=42) return 2;\n  print(result);\n  return 0;\n}\n");
  struct CompilerArena storage = {0};
  struct Ast* program = parse_program(&parser);
  assert(semantic_analyze(program, &storage));
  assert(program->function.program->globals->var_decl.value->comptime.bits == 42);
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
  check_program("i64 main(){switch(1){case 1..5:break;case 5..9:break;}return 0;}", FALSE);
  check_program("i64 main(){switch(1){case 1..5,3:break;}return 0;}", FALSE);
  check_program("i64 main(){switch(1){case 5..1:break;}return 0;}", FALSE);
  check_program("i64 main(){i8 x=0;switch(x){case 0..-1:break;}return 0;}", FALSE);
  check_program("i64 main(){i8 x=0;switch(x){case 0..128:break;}return 0;}", FALSE);
  check_program("i64 main(){i32 x=1;switch(x){case 0..x:break;}return 0;}", FALSE);
  check_program("enum E:u8{A,B} enum F:u8{A,B} i64 main(){E x=E.A;switch(x){case E.A..F.B:break;}return 0;}", FALSE);
  check_program("i64 main(){switch(1){case 0..1.5:break;}return 0;}", FALSE);
  check_program("i64 main(){switch(1){case 2..3:break;case 1..4:break;}return 0;}", FALSE);
  check_program("i64 main(){switch(1){case 2:break;case 2..2:break;}return 0;}", FALSE);
  // The prefix-clone path must clone the upper endpoint as well.
  int conditions = 0;
  parser_init(&parser,
    "i32 classify(i32 n){switch(n){case 1..5:return 42;default:return 0;}} "
    "@comptime if (classify(3)==42) { const SELECTED=42; } "
    "i64 main(){return SELECTED-42;}");
  parser.condition = matrix_condition;
  parser.condition_context = &conditions;
  program = parse_program(&parser);
  assert(conditions == 1);
  assert(semantic_analyze(program, &storage));
  assert(program->function.program->globals->var_decl.value->comptime.bits == 42);
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
  check_program("i64 main(){f32 x=1.;f32 y=.5;return 0;}", TRUE);
}

static void fundamental_fallthrough(void) {
  struct Parser parser;
  parser_init(&parser, "i32 fallthrough() { return 2; }\ni32 classify(i32 n) {\n  switch (n) {\n    case 0, 1: fallthrough;\n    default: fallthrough;\n    case 2..4: return 7;\n  }\n}\ni32 check(i32 n) {\n  i32 result = 0;\n  switch (n) {\n    case 0:\n      defer result += 1;\n      defer result *= 2;\n      result = 3;\n      fallthrough;\n    case 1, 2:\n      if (result != 7 && n == 0) return -1;\n      result += 10;\n      defer result += 2;\n      fallthrough;\n    default:\n      result += 21;\n    case 3:\n      result = 99;\n  }\n  return result;\n}\ni32 verify() {\n  if (classify(0)!=7 || classify(100)!=7 || classify(3)!=7) return -1;\n  if (check(0)!=40 || check(1)!=33 || check(5)!=21 || check(3)!=99) return -2;\n  i32 total = 0;\n  outer: for (i32 i=0;i<5;i++) {\n    switch(i) {\n      case 0: defer total += 1; continue; fallthrough;\n      case 1: defer total += 2; break; fallthrough;\n      case 2: defer total += 4; escape outer; fallthrough;\n      default: total += 100;\n    }\n    total += 10;\n  }\n  if (total!=17) return -3;\n  switch (0) {\n    case 0:\n      i32 local = 1;\n      defer total += local;\n      switch (1) { case 1: fallthrough; case 2: total += 2; }\n      fallthrough;\n    case 1:\n      i32 local = 20;\n      total += local;\n  }\n  return total + fallthrough();\n}\nconst VERIFIED = verify();\ni32 selector(i32* calls) { *calls += 1; return 1; }\ni64 main() {\n  if (VERIFIED!=42 || verify()!=42) return 1;\n  i32 calls=0;\n  i32 result=0;\n  switch (selector(&calls)) {\n    case 0..1: defer result += 2; result=10; fallthrough;\n    default: result *= 3; fallthrough;\n    case 2: result += 6;\n  }\n  if (calls!=1 || result!=42) return 2;\n  print(result);\n  return 0;\n}\n");
  struct CompilerArena storage = {0};
  struct Ast* program = parse_program(&parser);
  assert(semantic_analyze(program, &storage));
  assert(program->function.program->globals->var_decl.value->comptime.bits == 42);
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
  check_program("i32 f(i32 x){switch(x){case 0:fallthrough;default:break;}} i64 main(){return 0;}", FALSE);
  check_program("i32 f(i32 x){switch(x){case 0:if(x==0) break;fallthrough;default:return 1;}} i64 main(){return 0;}", FALSE);
  check_program("i64 main(){switch(0){case 0:i32 a=1;fallthrough;case 1:print(a);}return 0;}", FALSE);
  int conditions = 0;
  parser_init(&parser,
    "i32 f(i32 n){switch(n){case 0:fallthrough;default:return 42;}} "
    "@comptime if (f(0)==42) { const SELECTED=42; } i64 main(){return SELECTED-42;}");
  parser.condition = matrix_condition;
  parser.condition_context = &conditions;
  program = parse_program(&parser);
  assert(conditions == 1);
  assert(semantic_analyze(program, &storage));
  assert(program->function.program->globals->var_decl.value->comptime.bits == 42);
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
}

static void fundamental_enum_switch(void) {
  struct Parser parser;
  parser_init(&parser, "enum Direction : u8 { NORTH, SOUTH, EAST, WEST }\nenum Sparse : i64 { LOW = -9223372036854775808, A = -3, ALIAS = -3, B = 5, HIGH = 9223372036854775807 }\nenum Wide : u64 { ZERO = 0, TOP = 18446744073709551615 }\ni32 direction(Direction d) {\n  switch(d) {\n    case Direction.NORTH: return 1;\n    case Direction.SOUTH: return 2;\n    case Direction.EAST, Direction.WEST: return 3;\n  }\n}\ni32 sparse(Sparse s) {\n  switch(s) {\n    case Sparse.LOW: return 4;\n    case Sparse.A..Sparse.B: return 5;\n    case Sparse.HIGH: return 6;\n  }\n}\ni32 wide(Wide w) {\n  switch(w) {\n    case Wide.ZERO: fallthrough;\n    case Wide.TOP: return 7;\n  }\n}\ni32 partial(Direction d) {\n  i32 x=8;\n  switch(d) { case Direction.NORTH: x=0; }\n  return x;\n}\ni32 fallback(Direction d) {\n  switch(d) {\n    case Direction.NORTH..Direction.WEST: return 9;\n    default: return 10;\n  }\n}\ni32 verify() {\n  if (direction(Direction.NORTH)!=1 || direction(Direction.SOUTH)!=2 || direction(Direction.WEST)!=3) return -1;\n  if (sparse(Sparse.LOW)!=4 || sparse(Sparse.ALIAS)!=5 || sparse((Sparse)0)!=5 || sparse(Sparse.HIGH)!=6) return -2;\n  if (wide(Wide.ZERO)!=7 || wide(Wide.TOP)!=7) return -3;\n  if (partial((Direction)99)!=8 || fallback((Direction)99)!=10) return -4;\n  i32 x=0;\n  switch(Direction.SOUTH) {\n    case Direction.NORTH: x=99;\n    case Direction.SOUTH: defer x+=2; x=40; fallthrough;\n    case Direction.EAST, Direction.WEST: break;\n  }\n  return x;\n}\nconst VERIFIED=verify();\nDirection selector(i32* calls) { *calls+=1; return Direction.EAST; }\ni64 main() {\n  if (VERIFIED!=42 || verify()!=42) return 1;\n  i32 calls=0;\n  if(direction(selector(&calls))!=3 || calls!=1) return 2;\n  print(VERIFIED);\n  return 0;\n}\n");
  struct CompilerArena storage = {0};
  struct Ast* program = parse_program(&parser);
  assert(semantic_analyze(program, &storage));
  assert(program->function.program->globals->var_decl.value->comptime.bits == 42);
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
  check_program("enum E:u8{A,B} i32 f(E e){switch(e){case E.A:return 1;}} i64 main(){return 0;}", FALSE);
  check_program("enum E:u8{A,B} i32 f(E e){switch(e){case E.A:break;case E.B:return 1;}} i64 main(){return 0;}", FALSE);
  check_program("enum E:u8{A,B} i32 f(E e){switch(e){case E.A:if(e==E.A)break;fallthrough;case E.B:return 1;}} i64 main(){return 0;}", FALSE);
  check_program("enum E:u8{A=1,B=3} i32 f(E e){switch(e){case E.A:return 1;case E.B:return 2;}} const X=f((E)2);i64 main(){return 0;}", FALSE);
  check_program("enum E:u8{A=1,B=1} i32 f(E e){switch(e){case E.A:return 1;}} i64 main(){return 0;}", TRUE);
  check_program("enum E:u8{A,B} alias E EA; i32 f(EA e){switch(e){case E.A,E.B:return 1;}} i64 main(){return 0;}", TRUE);
  check_program("enum E:u8{A,B} void f(E e){switch(e){case E.A:break;}} i64 main(){return 0;}", TRUE);
}

static void fundamental_do_while(void) {
  struct Parser parser;
  parser_init(&parser, "i32 do(i32 n) { return n; }\ni32 verify() {\n  i32 x=0;\n  do { x+=1; } while(false);\n  if(x!=1) return -1;\n  i32 n=0;\n  do {\n    defer n+=1;\n    if(n<2) continue;\n    x+=10;\n  } while(n<4);\n  if(n!=4 || x!=21) return -2;\n  do { defer x+=1; break; } while(false);\n  if(x!=22) return -3;\n  outer: do {\n    defer x+=10;\n    do {\n      defer x+=10;\n      switch(x) { case 22: escape outer; default: break; }\n    } while(false);\n    x=0;\n  } while(false);\n  if(x!=42) return -4;\n  @nounroll do { x+=1; } while(false);\n  return do(x-1);\n}\nconst VERIFIED=verify();\nglobal i32 tests=0;\nbool condition(i32 n) { tests+=1; return n<3; }\ni32 early_return(i32* n) {\n  do { defer *n+=1; return *n; } while(condition(0));\n  return -1;\n}\ni64 main() {\n  if(VERIFIED!=42 || verify()!=42) return 1;\n  i32 n=0;\n  do { defer n+=1; continue; } while(condition(n));\n  if(n!=3 || tests!=3) return 2;\n  do { break; } while(condition(0));\n  if(tests!=3) return 3;\n  stop: do { escape stop; } while(condition(0));\n  if(tests!=3) return 4;\n  i32 returned=10;\n  if(early_return(&returned)!=10 || returned!=11 || tests!=3) return 5;\n  print(VERIFIED);\n  return 0;\n}\n");
  struct CompilerArena storage = {0};
  struct Ast* program = parse_program(&parser);
  assert(semantic_analyze(program, &storage));
  assert(program->function.program->globals->var_decl.value->comptime.bits == 42);
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
  check_program("i64 main(){do {} while(1);return 0;}", FALSE);
  check_program("i64 main(){do {i32 hidden=0;} while(hidden==0);return 0;}", FALSE);
  check_program("i64 main(){do {i32 hidden=0;} while(false);print(hidden);return 0;}", FALSE);
  check_program("i64 main(){do {escape absent;} while(false);return 0;}", FALSE);
  check_program("i32 f(){do {} while(true);return 0;} i64 main(){return 0;}", TRUE);
}

static void fundamental_switch_expr(void) {
  struct Parser parser;
  parser_init(&parser, "enum Material : u8 { ICE, WOOD, ROCK }\nstruct Pair alias Pair { i32 x; vec3 v; }\ni32 verify() {\n  i32 zero=0;\n  i32 x = switch (5) { case 0,1: 1 / zero; case 2..8: 20; default: 1 / zero; };\n  f32 friction = switch (Material.WOOD) { case Material.ICE: 0.05; case Material.WOOD: 0.4; case Material.ROCK: 0.75; };\n  vec3 v = switch (x) { case 20: vec3(1,2,3); default: vec3(0); };\n  Pair p = switch (x) { case 20: {22, v}; default: {0, vec3(0)}; };\n  if (friction != (f32)0.4 || p.v.z != 3.0) return -1;\n  return x + p.x;\n}\nconst VERIFIED = verify();\nconst INFERRED = switch (2) { case 2: 42; default: 0; };\nconst vec3 COLOR = switch (2) { case 2: vec3(1,2,3); default: vec3(0); };\nglobal i32 calls=0;\ni32 choose(i32 x) { calls+=1; return x; }\ni32 value(i32 x) { calls+=10; return x; }\nPair pick(i32 x) {\n  return switch (x) { case 1: {42,vec3(1,2,3)}; default: {0,vec3(0)}; };\n}\ni64 main() {\n  if (VERIFIED!=42 || verify()!=42 || INFERRED!=42 || COLOR.z!=3.0) return 1;\n  i32 v = switch (choose(1)) { case 0: value(0); case 1: switch(choose(2)) { case 2: value(42); default: value(0); }; default: value(0); };\n  if (v!=42 || calls!=12) return 2;\n  Pair p=pick(1);\n  if(p.x!=42 || p.v.y!=2.0) return 3;\n  print(v);\n  return 0;\n}\n");
  struct CompilerArena storage = {0};
  struct Ast* program = parse_program(&parser);
  assert(semantic_analyze(program, &storage));
  assert(program->function.program->globals->var_decl.value->comptime.bits == 42);
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
  check_program("i64 main(){i32 x=switch(0){case 0:1;};return 0;}", FALSE);
  check_program("i64 main(){i32 x=switch(0){};return 0;}", FALSE);
  check_program("i64 main(){i32 x=switch(0){case 0..9:1;case 9:2;default:0;};return 0;}", FALSE);
  check_program("i64 main(){i32 x=switch(0){case 0:1;default:true;};return 0;}", FALSE);
  check_program("i64 main(){vec3 x=switch(0){case 0:vec3(1);default:vec2(0);};return 0;}", FALSE);
  check_program("enum E:u8{A,B} i32 f(E e){return switch(e){case E.A:1;};} i64 main(){return 0;}", FALSE);
  check_program("enum E:u8{A=1,B=3} const X=switch((E)2){case E.A:1;case E.B:2;}; i64 main(){return 0;}", FALSE);
  check_program("struct A alias A{i32 x;} struct B alias B{i32 x;} i64 main(){B b={1};A a=switch(0){case 0:{1};default:b;};return 0;}", FALSE);
  check_program("i64 main(){i32 x=switch(true){default:1;};return 0;}", FALSE);
  check_program("const X=switch(0){case 0:1;default:2.0;};i64 main(){return 0;}", FALSE);
  check_program("i32 f(i32 v){return switch(v){default:1;};} i64 main(){return f(1);}", TRUE);
  check_program("i64 main(){i32 x=(switch(0){case 0:1;default:2;})+3;return 0;}", TRUE);
}

static void fundamental_overloads(void) {
  struct Parser parser;
  parser_init(&parser, "alias simd f32[2] V2;\nf32 dot(V2 a, V2 b) @expression { a.x*b.x+a.y*b.y; }\nf32 dot(vec3 a, vec3 b) @expression { a.x*b.x+a.y*b.y+a.z*b.z; }\ni32 choose(i32 n) { return n+1; }\ni32 choose(i64 n) { return 9; }\ni32 choose(i32 a, i32 b) { return a+b; }\nstruct A alias A { i32 n; }\nstruct B alias B { i32 n; }\ni32 val(A a) { return a.n; }\ni32 val(B b) { return b.n+1; }\ni32 widening(i64 a) { return 4; }\ni32 widening(bool a) { return 5; }\ni32 f(i32 a);\ni32 f(f32 a);\ni32 f(f32 a) { return 3; }\ni32 f(i32 a) { return 2; }\ni32 verify() {\n  V2 a=V2(1,2); vec3 b=vec3(1,2,3);\n  A aa={3}; B bb={4};\n  i16 small=1;\n  if(dot(a,a)!=5.0 || dot(b,b)!=14.0) return 0;\n  if(choose(1)!=2 || choose((i64)1)!=9 || choose(3,4)!=7) return 0;\n  if(val(aa)!=3 || val(bb)!=5 || widening(small)!=4 || widening(true)!=5) return 0;\n  if(f(1)!=2 || f((f32)1.0)!=3) return 0;\n  return 42;\n}\ni32 recurse(i32 n) { if (n==0) return 0; return 1+recurse(n-1); }\ni32 recurse(bool n) { if(n) return recurse(3); return 0; }\nconst VERIFIED=verify();\nconst RECURSIVE=recurse(true);\nglobal i32 effects=0;\ni32 once() { effects+=1; return 2; }\ni64 main() { if(VERIFIED!=42 || verify()!=42 || RECURSIVE!=3) return 1; if(choose(once())!=3 || effects!=1) return 2; print(42); return 0; }\n");
  struct CompilerArena storage = {0};
  struct Ast* program = parse_program(&parser);
  assert(semantic_analyze(program, &storage));
  assert(program->function.program->globals->var_decl.value->comptime.bits == 42);
  assert(program->function.program->globals->storage_next->var_decl.value->comptime.bits == 3);
  int overloaded=0;
  for (struct Ast* f=program;f;f=f->function.next) {
    if (f->function.merged_declaration || !f->function_link_name) continue;
    overloaded++;
    for(struct Ast* g=f->function.next;g;g=g->function.next)
      if (!g->function.merged_declaration && g->function_link_name)
        assert(strcmp(f->function_link_name,g->function_link_name)!=0);
  }
  assert(overloaded==13);
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
  check_program("i32 f(i32 a){return 1;} i32 f(i64 a){return 2;} i64 main(){i16 n=1;return f(n);}", FALSE);
  check_program("i32 f(i32 a){return 1;} i32 f(bool a){return 2;} i64 main(){return f(vec3(1));}", FALSE);
  check_program("alias simd f32[2] V; i32 f(V a){return 1;} i32 f(simd f32[2] a){return 2;} i64 main(){return 0;}", FALSE);
  check_program("i32 f(i32 a){return 1;} i64 f(i32 a){return 2;} i64 main(){return 0;}", FALSE);
  check_program("i32 f(i32 a); i32 f(i64 a){return 2;} i64 main(){return 0;}", FALSE);
  check_program("i32 f(i32 a){return 1;} i32 f(bool a){return 2;} i64 main(){return f();}", FALSE);
  check_program("i32 f(i32 a){return 1;} i32 f(bool a){return 2;} i32 f(i32* a){return 3;} i64 main(){return 0;}", FALSE);
  check_program("extern i32 f(i32 a); i32 f(i64 a){return 2;} i64 main(){return 0;}", FALSE);
  check_program("callback i32 Fn(i32); i32 f(i32 a){return 1;} i32 f(bool a){return 2;} i64 main(){Fn cb=f;return 0;}", FALSE);
  check_program("i32 f(i32 a,i64 b){return 1;} i32 f(i64 a,i32 b){return 2;} i64 main(){return f(1,2);}", FALSE);
  check_program("i32 f(i32 a){return 1;} i32 f(i32 a); i64 f(i32 a); i64 main(){return 0;}", FALSE);
  check_program("i32 f(i32 a){return 1;} bool f(i64 a){return true;} i64 main(){bool b=f(1);return 0;}", FALSE);
  check_program("i32 f(i32 a){return 1;} i32 f(i64 a){return 2;} i32 f(bool a) @nodiscard {return 3;} i64 main(){f(true);return 0;}", FALSE);
  check_program("enum A:u8{X} enum B:u8{Y} i32 f(A a){return 1;} i32 f(B b){return 2;} const V=f(B.Y);i64 main(){return V;}", TRUE);
  check_program("i32 f(f32 a){return 1;} i32 f(bool a){return 2;} const V=f(1.0); i64 main(){return V;}", TRUE);
  int conditions = 0;
  parser_init(&parser, "i32 f(i32 a){return 42;} i32 f(bool a){return 0;} @comptime if (f(1)==42){const SELECTED=42;} i64 main(){return SELECTED-42;}");
  parser.condition = matrix_condition;
  parser.condition_context = &conditions;
  program = parse_program(&parser);
  assert(conditions == 1 && semantic_analyze(program, &storage));
  assert(program->function.program->globals->var_decl.value->comptime.bits == 42);
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
}

static void fundamental_custom_operators(void) {
  struct Parser parser;
  parser_init(&parser, "struct Pair alias Pair {\n  i32 x,y;\n  Pair operator +(Pair rhs) { Pair r={x+rhs.x,y+rhs.y}; return r; }\n  Pair operator -(Pair rhs) { Pair r={x-rhs.x,y-rhs.y}; return r; }\n  Pair operator *(i32 rhs) { Pair r={x*rhs,y*rhs}; x=99; return r; }\n  i32 operator /(i32 rhs) { return (x+y)/rhs; }\n}\nalias simd f32[2] V2;\nstruct Matrix alias Matrix {\n  V2[2] columns;\n  V2 operator *(V2 rhs) @expression { columns[0]*rhs.x + columns[1]*rhs.y; }\n}\nalias Pair PairAlias;\nstruct Wrapper alias Wrapper { Pair value; }\ni32 measure(Pair p) { return p.x+p.y; }\ni32 measure(i32 p) { return p; }\nPair make(i32 n) { Pair p={n,n+1}; return p; }\ni32 verify() {\n  Pair a={2,3}; Pair b={4,5};\n  Pair c=(a+b)*2-b;\n  if (c.x!=8 || c.y!=11 || a.x!=2 || b.x!=4) return 0;\n  if ((make(3)+a).x!=5) return 0;\n  i32 d=c/1;\n  if (d!=19) return 0;\n  PairAlias aa={1,2};\n  Wrapper wrap={{3,4}};\n  if (measure(wrap.value+aa)!=10) return 0;\n  Matrix m={{V2(1,2),V2(3,4)}};\n  V2 v=m*V2(2,3);\n  if (v.x!=11.0 || v.y!=16.0) return 0;\n  if ((m*V2(2,3)).y!=16.0) return 0;\n  mat2 native=mat2(1);\n  vec2 n=native*vec2(2,3);\n  if (n.x!=2 || n.y!=3) return 0;\n  return 42;\n}\nconst VERIFIED=verify();\nglobal i32 effects=0;\nPair once(i32 n) { effects=effects*10+n; return make(n); }\ni64 main(){\n  if(VERIFIED!=42 || verify()!=42)return 1;\n  Pair p=once(1)+once(2);\n  if(effects!=12 || p.x!=3 || p.y!=5)return 2;\n  print(42);return 0;\n}\n");
  struct CompilerArena storage = {0};
  struct Ast* program = parse_program(&parser);
  assert(semantic_analyze(program, &storage));
  assert(program->function.program->globals->var_decl.value->comptime.bits == 42);
  int operators=0;
  for (struct Ast* f=program; f; f=f->function.next) {
    if (!f->function.method_name || strncmp(f->function.method_name,"$operator_",10)) continue;
    assert(f->function.is_internal && f->function.parameter_count==2);
    assert(f->function.parameters[0].type==TYPE_STRUCT && !f->function.parameters[0].array_length);
    operators++;
  }
  assert(operators==5);
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
  check_program("struct A alias A { i32 x; A operator +(A b){return b;} A operator +(i32 b){A a={b};return a;} } i64 main(){return 0;}", TRUE);
  check_program("struct A alias A { i32 x; A operator +(A b){return b;} } i64 main(){A a={1}; A b=a+true;return 0;}", FALSE);
  check_program("struct A alias A { i32 x; A operator +(A b){return b;} } i64 main(){A a={1}; A b=1+a;return 0;}", FALSE);
  check_program("struct A alias A { i32 x; A operator +(A b){return b;} } i64 main(){A a={1}; A b=a-a;return 0;}", FALSE);
  check_program("struct A alias A { i32 x; A operator +(A b){return b;} } i64 main(){A a={1};a+=a;return 0;}", TRUE);
  check_program("struct A alias A { i32 x; A operator +(A b){return b;} } struct B alias B {i32 x;} i64 main(){A a={1}; B b=a+a;return 0;}", FALSE);
  check_program("struct A alias A { i32 x; A operator +(A b){return b;} } i64 main(){A a={1}; (a+a).x=2;return 0;}", FALSE);
  check_program("struct A alias A { i32 x; A operator +(A b){return b;} } i64 main(){A a={1};i32* p=&(a+a).x;return 0;}", FALSE);
  check_program("struct A alias A {i32 operator; i32 method(){return operator;}} i64 main(){A a={1};return a.method();}", TRUE);
}

static void fundamental_custom_comparisons(void) {
  struct Parser parser;
  parser_init(&parser, "alias bool Truth;\nstruct Key alias Key {\n  i32 value;\n  Truth operator ==(Key rhs) @expression { value == rhs.value; }\n  bool operator !=(Key rhs) @expression { value != rhs.value; }\n  bool operator <(Key rhs) @expression { value < rhs.value; }\n  bool operator <=(Key rhs) @expression { value <= rhs.value; }\n  bool operator >(Key rhs) @expression { value > rhs.value; }\n  bool operator >=(Key rhs) @expression { value >= rhs.value; }\n  Key operator +(Key rhs) { Key result={value+rhs.value}; return result; }\n}\nalias Key KeyAlias;\nstruct Holder alias Holder { Key key; }\nstruct Threshold alias Threshold {\n  i32 value;\n  bool operator <(i32 rhs) { value+=1; return value<rhs; }\n}\nKey key(i32 n) { Key k={n}; return k; }\ni32 check() {\n  Key a={2}; KeyAlias b={5}; Key c={2};\n  if (!(a==c) || a==b || a!=c || !(a!=b)) return 1;\n  if (!(a<b) || b<a || !(a<=c) || b<=a) return 2;\n  if (!(b>a) || a>b || !(a>=c) || a>=b) return 3;\n  Holder h={{2}};\n  Key[2] keys={{2},{5}};\n  if (!(h.key==keys[0]) || !(keys[1]>h.key)) return 4;\n  if (!(a+c<key(5)) || !(key(5)==b)) return 5;\n  Threshold t={2};\n  if (!(t<4) || t.value!=2) return 6;\n  bool q=key(2)==a;\n  if (!q) return 7;\n  if (!all(vec2(1)==vec2(1))) return 8;\n  return 42;\n}\nconst VERIFIED=check();\nglobal i32 effects=0;\nKey once(i32 n) { effects=effects*10+n; return key(n); }\ni64 main() {\n  if (VERIFIED!=42 || check()!=42) return 1;\n  if (!(once(1)<once(2)) || effects!=12) return 2;\n  if (false && once(3)==once(4)) return 3;\n  if (effects!=12) return 4;\n  print(42); return 0;\n}\n");
  struct CompilerArena storage = {0};
  struct Ast* program = parse_program(&parser);
  assert(semantic_analyze(program, &storage));
  assert(program->function.program->globals->var_decl.value->comptime.bits == 42);
  int operators=0;
  for (struct Ast* f=program; f; f=f->function.next) {
    if (!f->function.method_name || strncmp(f->function.method_name,"$operator_",10)) continue;
    if (strcmp(f->function.method_name,"$operator_add")==0) continue;
    assert(f->function.return_type==TYPE_BOOL && !f->function.return_shape);
    assert(f->function.is_internal && f->function.parameter_count==2);
    assert(f->function.parameters[0].type==TYPE_STRUCT && !f->function.parameters[0].array_length);
    operators++;
  }
  assert(operators==7);
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
  check_program("struct A alias A {i32 x; bool operator ==(A b){return x==b.x;}} i64 main(){A a={1};return a!=a;}", FALSE);
  check_program("struct A alias A {i32 x; bool operator <(A b){return x<b.x;}} i64 main(){A a={1};return 1<a;}", FALSE);
  check_program("struct A alias A {i32 x; bool operator ==(A b){return x==b.x;}} struct B alias B {i32 x;} i64 main(){A a={1}; B b={1};if(a==b)return 1;return 0;}", FALSE);
  check_program("struct A alias A {i32 x; bool operator ==(A b){return x==b.x;} bool operator ==(i32 b){return x==b;}} i64 main(){return 0;}", TRUE);
  check_program("struct A alias A {i32 x; bool operator ==(A b){return x==b.x;}} i64 main(){A a={1}; i32 n=a==a; return n;}", FALSE);
  check_program("struct A alias A {i32 x; bool operator ==(A b){return x==b.x;}} i64 main(){A a={1};if(a==a)return 0;return 1;}", TRUE);
}

static void fundamental_operator_overloads(void) {
  struct Parser parser;
  parser_init(&parser, "alias simd f32[2] V2;\nalias V2 VectorAlias;\nstruct Matrix alias Matrix {\n  V2[2] columns;\n  Matrix operator *(f32 rhs) {\n    Matrix r={{columns[0]*rhs,columns[1]*rhs}};\n    return r;\n  }\n  V2 operator *(V2 rhs) @expression {\n    columns[0]*rhs.x+columns[1]*rhs.y;\n  }\n  Matrix operator *(Matrix rhs) {\n    Matrix r={{columns[0]*rhs.columns[0].x+columns[1]*rhs.columns[0].y,\n               columns[0]*rhs.columns[1].x+columns[1]*rhs.columns[1].y}};\n    return r;\n  }\n}\nstruct Key alias Key {\n  i32 value;\n  i32 operator +(i32 rhs) @expression { value+rhs; }\n  i32 operator +(i64 rhs) @expression { value+100+(i32)rhs; }\n  bool operator ==(Key rhs) @expression { value==rhs.value; }\n  bool operator ==(i32 rhs) @expression { value==rhs; }\n}\nstruct Other alias Other {\n  i32 value;\n  i32 operator +(i64 rhs) @expression { value+200+(i32)rhs; }\n  i32 operator +(i32 rhs) @expression { value+300+rhs; }\n}\nalias Matrix MatAlias;\nMatrix make() { Matrix m={{V2(1,2),V2(3,4)}}; return m; }\ni32 verify() {\n  Matrix m=make();\n  MatAlias scaled=m*2.0;\n  if (scaled.columns[1].y!=8 || m.columns[1].y!=4) return 1;\n  VectorAlias v=V2(2,3);\n  V2 transformed=m*v;\n  if (transformed.x!=11 || transformed.y!=16) return 2;\n  Matrix combined=m*m;\n  if (combined.columns[0].x!=7 || combined.columns[0].y!=10 ||\n      combined.columns[1].x!=15 || combined.columns[1].y!=22) return 3;\n  V2 chain=make()*2.0*V2(2,3);\n  if (chain.x!=22 || chain.y!=32) return 4;\n  Key k={7}; Key same={7};\n  if (k+(i32)3!=10 || k+(i64)3!=110 || !(k==same) || !(k==(i32)7)) return 5;\n  Other o={7};\n  if (o+(i32)3!=310 || o+(i64)3!=210) return 6;\n  return 42;\n}\nconst VERIFIED=verify();\nglobal i32 effects=0;\nMatrix left() { effects=effects*10+1; return make(); }\nV2 right() { effects=effects*10+2; return V2(2,3); }\ni64 main() {\n  if (VERIFIED!=42 || verify()!=42) return 1;\n  V2 r=left()*right();\n  if (effects!=12 || r.x!=11 || r.y!=16) return 2;\n  print(42); return 0;\n}\n");
  struct CompilerArena storage = {0};
  struct Ast* program = parse_program(&parser);
  assert(semantic_analyze(program, &storage));
  assert(program->function.program->globals->var_decl.value->comptime.bits == 42);
  int operators = 0;
  for (struct Ast* f = program; f; f = f->function.next) {
    if (!f->function.method_name || strncmp(f->function.method_name, "$operator_", 10)) continue;
    assert(f->function.is_internal && f->function_link_name);
    assert(f->function.parameter_count == 2);
    assert(f->function.parameters[0].type == TYPE_STRUCT && !f->function.parameters[0].array_length);
    for (struct Ast* g = f->function.next; g; g = g->function.next)
      if (g->function_link_name) assert(strcmp(f->function_link_name, g->function_link_name) != 0);
    operators++;
  }
  assert(operators == 9);
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
  check_program("struct A alias A {i32 x; i32 operator +(i32 r){return r;} i32 operator +(i32 r){return r+1;}} i64 main(){return 0;}", FALSE);
  check_program("struct A alias A {i32 x; i32 operator +(i32 r){return r;} i64 operator +(i32 r){return r;}} i64 main(){return 0;}", FALSE);
  check_program("alias i32 I; struct A alias A {i32 x; i32 operator +(I r){return r;} i32 operator +(i32 r){return r;}} i64 main(){return 0;}", FALSE);
  check_program("alias simd f32[2] V; struct A alias A {i32 x; i32 operator *(V r){return x;} i32 operator *(simd f32[2] r){return x;}} i64 main(){return 0;}", FALSE);
  check_program("struct A alias A {i32 x; i32 operator +(i32 r){return r;} i32 operator +(i64 r){return (i32)r;}} i64 main(){A a={0};return a+(i16)1;}", FALSE);
  check_program("struct A alias A {i32 x; i32 operator +(i64 r){return (i32)r;} i32 operator +(i32 r){return r;}} i64 main(){A a={0};return a+(i16)1;}", FALSE);
  check_program("struct A alias A {i32 x; i32 operator +(i32 r){return r;} i32 operator +(i64 r){return (i32)r;}} i64 main(){A a={0};return a+true;}", FALSE);
  check_program("struct A alias A {i32 x; i32 method(i32 r){return r;} i32 method(i64 r){return (i32)r;}} i64 main(){return 0;}", FALSE);
  check_program("struct A alias A {i32 x; i32 operator +(i32 r){return x+r;} i32 operator +(bool r){return x+2;}} i64 main(){A a={1};return a+(i16)2;}", TRUE);
  check_program("struct A alias A {i32 x; i32 operator +(i32 r){return x+r;} i32 operator +(bool r){return x+2;}} i64 main(){A a={1};return a+true;}", TRUE);
}

static void fundamental_unary_operators(void) {
  struct Parser parser;
  parser_init(&parser, "alias bool Truth;\nstruct Pair alias Pair {\n  i32 x, y;\n  Pair operator -() {\n    Pair r={-x,-y}; x=99; return r;\n  }\n  Pair operator -(Pair rhs) { Pair r={x-rhs.x,y-rhs.y}; return r; }\n  Pair operator +(Pair rhs) { Pair r={x+rhs.x,y+rhs.y}; return r; }\n  Truth operator !() @expression { x==0 && y==0; }\n  Pair operator ~() { Pair r={~x,~y}; return r; }\n}\nalias Pair P;\nstruct Holder alias Holder { P value; }\nstruct Counter alias Counter { i32 value; i32 operator -() @expression { -value; } }\nP make(i32 n) { P r={n,n+1}; return r; }\ni32 measure(P p) {return p.x+p.y;}\ni32 verify() {\n  P a={2,3}; P b=-a;\n  if (b.x!=-2 || b.y!=-3 || a.x!=2) return 1;\n  P c=a-b;\n  if (c.x!=4 || c.y!=6) return 2;\n  P d=-(-a);\n  if (d.x!=2 || d.y!=3) return 3;\n  P e=~a;\n  if (e.x!=~(i32)2 || e.y!=~(i32)3) return 4;\n  P zero={0,0};\n  if (!(!zero) || !a) return 5;\n  Holder h={{5,6}};\n  P[2] arr={{1,2},{3,4}};\n  if ((-h.value).x!=-5 || (-arr[1]).y!=-4) return 6;\n  if (measure(-make(3))!=-7 || (-(a+b)).x!=0 || ((-a)+a).y!=0) return 7;\n  Counter count={8};\n  if (-count!=-8 || -(-count)!=8) return 8;\n  i32 n=5; bool ok=true;\n  if (-n!=-5 || ~n!=~(i32)5 || !ok) return 9;\n  mask[4] active={true,false,true,false};\n  if (any((!active)&active) || !all((!active)|active)) return 10;\n  return 42;\n}\nconst VERIFIED=verify();\nglobal i32 effects=0;\nP once() { effects++; return make(4); }\ni64 main(){\n  if(VERIFIED!=42 || verify()!=42)return 1;\n  P r=-once();\n  if(effects!=1 || r.x!=-4 || r.y!=-5)return 2;\n  if(false && !once())return 3;\n  if(effects!=1)return 4;\n  print(42);return 0;\n}\n");
  struct CompilerArena storage = {0};
  struct Ast* program = parse_program(&parser);
  assert(semantic_analyze(program, &storage));
  assert(program->function.program->globals->var_decl.value->comptime.bits == 42);
  int unary = 0, binary = 0;
  for (struct Ast* f = program; f; f = f->function.next) {
    if (!f->function.method_name || strncmp(f->function.method_name, "$operator_", 10)) continue;
    assert(f->function.is_internal);
    assert(f->function.parameters[0].type == TYPE_STRUCT && !f->function.parameters[0].array_length);
    if (f->function.parameter_count == 1) unary++;
    else { assert(f->function.parameter_count == 2); binary++; }
  }
  assert(unary == 4 && binary == 2);
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
  check_program("struct A alias A {i32 x; A operator -(){A a={x};return a;} A operator -(){A a={x};return a;}} i64 main(){return 0;}", FALSE);
  check_program("struct A alias A {i32 x; A operator -(){A a={x};return a;} i32 operator -(){return x;}} i64 main(){return 0;}", FALSE);
  check_program("struct A alias A {i32 x; A operator -(A rhs){return rhs;}} i64 main(){A a={1}; A b=-a;return 0;}", FALSE);
  check_program("struct A alias A {i32 x; A operator -(){A a={x};return a;}} i64 main(){A a={1}; A b=a-a;return 0;}", FALSE);
  check_program("struct A alias A {i32 x; i32 operator ~(){return x;}} i64 main(){A a={1};if(!a)return 1;return 0;}", FALSE);
  check_program("struct A alias A {i32 x; A operator -(){A a={x};return a;}} i64 main(){A a={1};(-a).x=2;return 0;}", FALSE);
  check_program("struct A alias A {i32 x; A operator -(){A a={x};return a;}} i64 main(){A a={1};i32* p=&(-a).x;return 0;}", FALSE);
}

static void fundamental_index_operators(void) {
  struct Parser parser;
  parser_init(&parser, "alias simd f32[2] V2;\nstruct Matrix2 alias Matrix2 {\n  V2[2] columns;\n  V2 operator [](usize index) { return columns[index]; }\n}\nstruct Pair alias Pair {\n  i32 x, y;\n  i32 operator [](i32 index) @expression { x+index; }\n  i32 operator [](u64 index) @expression { y+(i32)index; }\n}\nstruct Table alias Table {\n  Pair[2] entries;\n  Pair operator [](usize index) { Pair copy=entries[index]; copy.x+=1; return copy; }\n}\nstruct Matrices alias Matrices { Matrix2 value; Matrix2 operator [](usize i){return value;} }\nstruct Holder alias Holder { Matrix2 matrix; Table table; }\nalias Matrix2 M;\nM make() { M m={{V2(1,2),V2(3,4)}}; return m; }\ni32 verify() {\n  M m=make();\n  V2 v=m[1];\n  if(v.x!=3.0 || v.y!=4.0 || m[0][1]!=2.0) return 1;\n  if(make()[1].y!=4.0) return 2;\n  Table table={{{10,20},{30,40}}};\n  if(table[1].x!=31 || table[0][(i32)2]!=13 || table[1][(u64)3]!=43) return 3;\n  Pair p=table[0];\n  if(p.x!=11 || table.entries[0].x!=10) return 4;\n  Holder holder={m,table};\n  if(holder.matrix[1][0]!=3.0 || holder.table[0].y!=20) return 5;\n  M[2] arr={m,m};\n  if(arr[1][0].x!=1.0) return 6;\n  // Native indexing must coexist in the same compilation unit.\n  i32[2][3] grid={{1,2,3},{4,5,6}};\n  if(grid[1][2]!=6)return 7;\n  soa Pair[3] columns;\n  columns.x[1]=15;\n  if(columns[1][(i32)2]!=17)return 8;\n  aosoa_components(4) Pair[5] split;\n  split.x[4]=17;\n  if(split[4][(i32)3]!=20 || split.blocks[1].x[0]!=17)return 9;\n  Matrices ms={m};\n  if(ms[0].columns[1].x!=3.0 || ms[0][1][1]!=4.0)return 10;\n  V2[2] copied=ms[0].columns;\n  if(copied[1].y!=4.0)return 11;\n  return 42;\n}\nconst VERIFIED=verify();\nglobal i32 effects=0;\nM once() { effects=effects*10+1; return make(); }\nusize index_once() { effects=effects*10+2; return 1; }\ni64 main() {\n  if(VERIFIED!=42 || verify()!=42)return 1;\n  f32 x=once()[index_once()][0];\n  if(effects!=12 || x!=3.0)return 2;\n  M m=make();\n  V2 a=m[0]+m[1];\n  if(a.x!=4.0 || a.y!=6.0)return 3;\n  M* ptr=&m;\n  if((*ptr)[1].y!=4.0)return 4;\n  view aosoa_components(4) Pair[] view_pairs;\n  align(32) u8[128] raw=0;\n  if(!layout_bind(&view_pairs,raw,size(raw),5))return 5;\n  view_pairs.x[4]=15;\n  if(view_pairs[4][(i32)2]!=17 || view_pairs.blocks[1].x[0]!=15)return 6;\n  print(42);return 0;\n}\n");
  struct CompilerArena storage = {0};
  struct Ast* program = parse_program(&parser);
  assert(semantic_analyze(program, &storage));
  assert(program->function.program->globals->var_decl.value->comptime.bits == 42);
  int index_ops = 0;
  for (struct Ast* f = program; f; f = f->function.next) {
    if (!f->function.method_name || strcmp(f->function.method_name, "$operator_index")) continue;
    assert(f->function.is_internal && f->function.parameter_count == 2);
    assert(f->function.parameters[0].type == TYPE_STRUCT && !f->function.parameters[0].array_length);
    assert(type_is_integer(f->function.parameters[1].type));
    index_ops++;
  }
  assert(index_ops == 5);
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
  check_program("struct A alias A {i32 x; i32 operator [](usize i){return x+(i32)i;}} i64 main(){A a={1};a[0]=3;return 0;}", FALSE);
  check_program("struct A alias A {i32 x; i32 operator [](usize i){return x+(i32)i;}} i64 main(){A a={1};a[0]+=3;return 0;}", FALSE);
  check_program("struct A alias A {i32 x; i32 operator [](usize i){return x+(i32)i;}} i64 main(){A a={1};i32* p=&a[0];return 0;}", FALSE);
  check_program("struct A alias A {i32 x; i32 operator [](usize i){return x+(i32)i;}} i64 main(){A a={1};i32 b=a[1.5];return 0;}", FALSE);
  check_program("struct A alias A {i32 x; i32 operator [](usize i){return x+(i32)i;}} i64 main(){A a={1};i32 b=*a;return 0;}", FALSE);
  check_program("struct A alias A {i32 x; i32 operator [](usize i){return x+(i32)i;}} i64 main(){A a={1};i32 b=a->x;return 0;}", FALSE);
  check_program("struct A alias A {i32 x; i32 operator [](usize i){return x+(i32)i;}} i64 main(){A a={1};bool b=a[0];return 0;}", FALSE);
  check_program("struct A alias A {vec2 v; vec2 operator [](usize i){return v;}} i64 main(){A a={vec2(1)};a[0][0]=3;return 0;}", FALSE);
  check_program("struct A alias A {vec2 v; vec2 operator [](usize i){return v;}} i64 main(){A a={vec2(1)};a[0].x=3;return 0;}", FALSE);
  check_program("struct B alias B {i32 x;} struct A alias A {B v; B operator [](usize i){return v;}} i64 main(){A a={{1}};a[0].x=3;return 0;}", FALSE);
  check_program("struct B alias B {i32 x;} struct A alias A {B v; B operator [](usize i){return v;}} i64 main(){A a={{1}};i32* p=&a[0].x;return 0;}", FALSE);
  check_program("alias usize Index; struct A alias A {i32 x; i32 operator [](usize i){return x;} i32 operator [](Index i){return x;}} i64 main(){return 0;}", FALSE);
  check_program("struct A alias A {i32 x; i32 operator [](i32 i){return x;} i32 operator [](i64 i){return x;}} i64 main(){A a={1};i16 i=1;i32 x=a[i];return 0;}", FALSE);
  check_program("struct A alias A {i32 x; i32 operator [](usize i){return x;}} struct B alias B {i32 x;} i64 main(){B b={1};i32 x=b[0];return 0;}", FALSE);
}

static void fundamental_writable_index(void) {
  struct Parser parser;
  parser_init(&parser, "alias simd f32[4] V4;\nstruct Matrix alias Matrix {\n  V4[4] columns;\n  V4* operator [](usize i) { return &columns[i]; }\n}\nstruct Entry alias Entry { i32 value; }\nstruct Table alias Table {\n  Entry[2] entries;\n  Entry* operator [](usize i) { return &entries[i]; }\n}\nstruct Holder alias Holder { Matrix matrix; Table table; }\nstruct Scalars alias Scalars {\n  i32[4] items;\n  i32* operator [](usize i) { return &items[i]; }\n}\nglobal i32 effects=0;\nMatrix* receiver(Matrix* m) { effects=effects*10+1; return m; }\nusize idx() { effects=effects*10+2; return 2; }\nf32 rhs() { effects=effects*10+3; return 5.0; }\ni64 main() {\n  Matrix m={{V4(0),V4(0),V4(0),V4(0)}};\n  m[2]=V4(1);\n  m[2][1]=5.0;\n  m[2].x+=10.0;\n  V4* p=&m[2];\n  if(p[0].x!=11.0 || m.columns[2].y!=5.0)return 1;\n  m[2]+=V4(1);\n  if(m[2].x!=12.0 || m[2][1]!=6.0)return 2;\n  (*receiver(&m))[idx()][1]=rhs();\n  if(effects!=123 || m[2].y!=5.0)return 3;\n  Table t={{{1},{2}}};\n  t[1].value++;\n  Entry e=t[1];\n  if(e.value!=3)return 4;\n  t[0]=e;\n  Entry* ep=&t[0];\n  ep->value+=2;\n  if(t[0].value!=5)return 5;\n  Holder h={m,t};\n  h.matrix[0]=V4(9);\n  if(h.matrix[0].w!=9.0)return 6;\n  Scalars s={{1,2,3,4}};\n  s[1]++;\n  s[2]*=4;\n  i32* ip=&s[2];\n  if(s[1]!=3 || *ip!=12)return 7;\n  print(42);return 0;\n}\n");
  struct CompilerArena storage = {0};
  struct Ast* program = parse_program(&parser);
  assert(semantic_analyze(program, &storage));
  int ops=0, lowered=0;
  for (struct Ast* f=program; f; f=f->function.next) {
    if (f->function.method_name && !strcmp(f->function.method_name, "$operator_index")) {
      assert(f->function.return_shape == ARRAY_RAW_POINTER);
      assert(f->function.parameters[0].array_length == ARRAY_RAW_POINTER);
      ops++;
    }
    if (strcmp(f->function.name, "main")) continue;
    struct Ast* body=f->function.body;
    for (int i=0;i<body->block.count;i++) {
      struct Ast* s=body->block.statements[i];
      if (s->kind != AST_INDEX_ASSIGN || s->index_assign.base->kind != AST_CALL) continue;
      struct Ast* call=s->index_assign.base;
      assert(s->index_assign.explicit_deref && s->index_assign.offset->kind == AST_INT && s->index_assign.offset->integer_magnitude == 0);
      assert(call->call.signature->function.return_shape == ARRAY_RAW_POINTER);
      assert(call->call.args[0]->kind == AST_UNARY && call->call.args[0]->unary.op == UN_ADDRESS_OF);
      lowered++;
    }
  }
  assert(ops==3 && lowered>=5);
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
  check_program("struct A alias A {i32 x; i32* operator [](usize i){return &x;}} A make(){A a={1};return a;} i64 main(){i32 x=make()[0];return 0;}", FALSE);
  check_program("struct A alias A {i32 x; i32* operator [](usize i){return &x;}} const A a={1}; i64 main(){i32 x=a[0];return 0;}", FALSE);
  check_program("struct A alias A {i32 x; i32* operator [](usize i){return &x;}} i64 main(){A a={1};a[0]=true;return 0;}", FALSE);
  check_program("struct A alias A {i32 x; i32* operator [](usize i){return &x;}} i64 main(){A a={1};i32 x=a[1.5];return 0;}", FALSE);
  check_program("struct A alias A {i32 x; i32* operator [](usize i){return &x;}} i64 main(){soa A[3] a; a[0][0]=1;return 0;}", FALSE);
  check_program("struct A alias A {i32 x; i32* operator [](usize i){return &x;}} i64 main(){aosoa_components(4) A[5] a; i32 x=a[0][0];return 0;}", FALSE);
  check_program("struct A alias A {i32 x; i32* operator [](usize i){return &x;}} i32 work(){A a={1};return a[0];} const R=work();i64 main(){return 0;}", FALSE);
  check_program("struct A alias A {i32 x; i32* operator [](usize i){return &x;} i32 operator [](i32 i){return x;}} i64 main(){return 0;}", FALSE);
  check_program("struct A alias A {i32 x; i32* operator [](usize i){return &x;} i32* operator [](i32 i){return &x;}} i64 main(){return 0;}", FALSE);
}

static void fundamental_compound_operators(void) {
  struct Parser parser;
  parser_init(&parser, "alias simd f32[2] V2;\nstruct Number alias Number {\n  i32 value;\n  Number operator +(Number rhs) { Number r={value+rhs.value}; return r; }\n  Number operator +(i32 rhs) { Number r={value+rhs}; return r; }\n  Number operator -(i32 rhs) { Number r={value-rhs}; return r; }\n  Number operator *(i32 rhs) { Number r={value*rhs}; return r; }\n  Number operator /(i32 rhs) { Number r={value/rhs}; return r; }\n}\nstruct Matrix alias Matrix {\n  V2[2] columns;\n  Matrix operator *(f32 rhs) { Matrix r={{columns[0]*rhs,columns[1]*rhs}}; return r; }\n  Matrix operator *(Matrix rhs) { Matrix r={{columns[0]*rhs.columns[0].x+columns[1]*rhs.columns[0].y,columns[0]*rhs.columns[1].x+columns[1]*rhs.columns[1].y}}; return r; }\n  V2 operator *(V2 rhs) @expression { columns[0]*rhs.x+columns[1]*rhs.y; }\n}\nstruct Holder alias Holder { Number n; }\nstruct Table alias Table { Number[2] items; Number* operator [](usize i) { return &items[i]; } }\ni32 verify() {\n  Number n={10}; Number other={5}; n+=other; n+=2; n-=3; n*=3; n/=2;\n  if(n.value!=21 || other.value!=5)return 1;\n  n+=n;\n  if(n.value!=42)return 2;\n  Holder h={n}; h.n-=2; if(h.n.value!=40)return 3;\n  Number[2] arr={n,other}; usize i=1; arr[i]+=7;\n  if(arr[0].value!=42 || arr[1].value!=12)return 4;\n  Matrix m={{V2(1,2),V2(3,4)}}; m*=2.0; m*=m;\n  if(m.columns[0].x!=28 || m.columns[1].y!=88)return 5;\n  return 42;\n}\nconst VERIFIED=verify();\nglobal i32 effects=0;\nTable* receiver(Table* t) { effects=effects*10+1; return t; }\nusize index() { effects=effects*10+2; return 1; }\ni32 rhs(Number* p) { effects=effects*10+3; p->value=100; return 5; }\ni64 main() {\n  if(VERIFIED!=42 || verify()!=42)return 1;\n  Table t={{{10},{20}}};\n  (*receiver(&t))[index()]+=rhs(&t.items[1]);\n  if(effects!=123 || t[1].value!=25 || t[0].value!=10)return 2;\n  Number* p=&t.items[0]; (*p)*=3;\n  if(p->value!=30)return 3;\n  Holder h={{10}}; Holder* hp=&h; hp->n+=2;\n  if(h.n.value!=12)return 4;\n  print(42); return 0;\n}\n");
  struct CompilerArena storage = {0};
  struct Ast* program = parse_program(&parser);
  assert(semantic_analyze(program, &storage));
  assert(program->function.program->globals->var_decl.value->comptime.bits == 42);
  int selected = 0;
  for (struct Ast* f=program; f; f=f->function.next) {
    if (strcmp(f->function.name,"main") && strcmp(f->function.name,"verify")) continue;
    struct Ast* body=f->function.body;
    for (int i=0;i<body->block.count;i++) {
      struct Ast* s=body->block.statements[i];
      struct Ast* sig=s->kind==AST_ASSIGN?s->assign.custom_update:
        s->kind==AST_FIELD_ASSIGN?s->field_assign.custom_update:
        s->kind==AST_INDEX_ASSIGN?s->index_assign.custom_update:NULL;
      if (!sig) continue;
      assert(sig->function.method_name && sig->function.return_type==TYPE_STRUCT && !sig->function.return_shape);
      assert(sig->function.parameter_count==2);
      selected++;
    }
  }
  assert(selected==13);
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
  check_program("struct A alias A {i32 x; A operator +(i32 r){A a={x+r};return a;}} i64 main(){A a={1};a*=2;return 0;}", FALSE);
  check_program("struct A alias A {i32 x; A operator +(i32 r){A a={x+r};return a;}} i64 main(){A a={1};a+=true;return 0;}", FALSE);
  check_program("struct A alias A {i32 x; A operator +(i32 r){A a={x+r};return a;}} i64 main(){const A a={1};a+=1;return 0;}", FALSE);
  check_program("struct A alias A {i32 x; A operator +(i32 r){A a={x+r};return a;}} i64 main(){A a={1};a++;return 0;}", FALSE);
  check_program("struct A alias A {i32 x; A operator +(i32 r){A a={x+r};return a;}} i64 main(){soa A[3] a; a[0]+=1;return 0;}", FALSE);
  check_program("struct A alias A {i32 x; A operator +(i32 r){A a={x+r};return a;}} i64 main(){aosoa_components(4) A[3] a; a[0]+=1;return 0;}", FALSE);
  check_program("struct A alias A {i32 x; i32 operator +(i32 r){return x+r;}} i64 main(){A a={1};a+=2;return 0;}", FALSE);
  check_program("struct A alias A {i32 x; A operator +(i32 r){A a={r};return a;} A operator +(i64 r){A a={(i32)r};return a;}} i64 main(){A a={1};a+=(i16)2;return 0;}", FALSE);
}

static void fundamental_symmetric_operators(void) {
  struct Parser parser;
  parser_init(&parser, "alias simd f32[2] V2;\nstruct Matrix alias Matrix {\n  V2[2] columns;\n  Matrix operator *(f32 rhs) @symmetric {\n    Matrix r={{columns[0]*rhs,columns[1]*rhs}}; return r;\n  }\n  V2 operator *(V2 rhs) @expression { columns[0]*rhs.x+columns[1]*rhs.y; }\n  Matrix operator *(Matrix rhs) {\n    Matrix r={{columns[0]*rhs.columns[0].x+columns[1]*rhs.columns[0].y,columns[0]*rhs.columns[1].x+columns[1]*rhs.columns[1].y}}; return r;\n  }\n}\nstruct Number alias Number {\n  i32 value;\n  Number operator +(i32 rhs) @symmetric { Number n={value+rhs}; return n; }\n  Number operator +(i64 rhs) { Number n={value+(i32)rhs+100}; return n; }\n  Number operator *(i32 rhs) @symmetric { Number n={value*rhs}; return n; }\n}\nalias Number N;\nstruct Holder alias Holder { Number n; }\ni32 ct_scalar(i32[1] state) { state[0]=state[0]*10+1; return 2; }\nNumber ct_record(i32[1] state) { state[0]=state[0]*10+2; Number n={5}; return n; }\ni32 verify() {\n  Matrix m={{V2(1,2),V2(3,4)}};\n  Matrix a=2.0*m; Matrix b=m*2.0;\n  if(a.columns[0].y!=4 || a.columns[1].x!=6 || b.columns[1].y!=8)return 1;\n  Matrix c=3.0*(2.0*m); if(c.columns[0].x!=6)return 2;\n  V2 v=m*V2(2,3); if(v.x!=11 || v.y!=16)return 3;\n  N n={10}; N k=2+n; if(k.value!=12)return 4;\n  k=n+(i64)2; if(k.value!=112)return 5;\n  Holder h={n}; k=3*h.n; if(k.value!=30)return 6;\n  N[2] items={n,k}; k=2*items[1]; if(k.value!=60)return 7;\n  k=(2+3)*n; if(k.value!=50)return 8;\n  i32[1] state=0; N ordered=ct_scalar(state)*ct_record(state);\n  if(ordered.value!=10 || state[0]!=12)return 9;\n  return 42;\n}\nconst VERIFIED=verify();\nglobal i32 effects=0;\ni32 scalar(){ effects=effects*10+1; return 2; }\nNumber record(){ effects=effects*10+2; Number n={5}; return n; }\ni64 main(){\n  if(VERIFIED!=42 || verify()!=42)return 1;\n  Number n=scalar()*record();\n  if(n.value!=10 || effects!=12)return 2;\n  effects=0;\n  n=record()*scalar();\n  if(n.value!=10 || effects!=21)return 3;\n  print(42); return 0;\n}\n");
  struct CompilerArena storage = {0};
  struct Ast* program = parse_program(&parser);
  assert(semantic_analyze(program, &storage));
  assert(program->function.program->globals->var_decl.value->comptime.bits == 42);
  int reversed = 0;
  for (struct Ast* f=program; f; f=f->function.next) {
    if (strcmp(f->function.name,"main")) continue;
    struct Ast* body=f->function.body;
    for (int i=0;i<body->block.count;i++) {
      struct Ast* s=body->block.statements[i];
      if (s->kind!=AST_STRUCT_VAR_DECL || !s->struct_var.value) continue;
      struct Ast* call=s->struct_var.value;
      if (call->kind!=AST_CALL || !call->call.reverse_operator) continue;
      assert(call->call.signature->function.symmetric);
      assert(!strcmp(call->call.args[0]->call.callee,"record"));
      assert(!strcmp(call->call.args[1]->call.callee,"scalar"));
      reversed++;
    }
  }
  assert(reversed==1);
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
  check_program("struct A alias A {i32 x; A operator +(i32 r) @symmetric {A a={x+r};return a;} A operator +(i64 r){A a={x+(i32)r};return a;}} i64 main(){A a={1}; A b=(i64)2+a;return 0;}", FALSE);
  check_program("struct A alias A {i32 x; A operator +(i32 r) @symmetric {A a={x+r};return a;} A operator +(i64 r){A a={x+(i32)r};return a;}} i64 main(){A a={1}; A b=true+a;return 0;}", FALSE);
  check_program("struct A alias A {i32 x; A operator +(i32 r) @symmetric {A a={x+r};return a;} A operator +(i64 r){A a={x+(i32)r};return a;}} i64 main(){A a={1}; A b=2-a;return 0;}", FALSE);
  check_program("struct A alias A {i32 x; A operator *(i32 r){A a={x*r};return a;}} i64 main(){A a={1};A b=2*a;return 0;}", FALSE);
  check_program("struct A alias A {i32 x; A operator *(i32 r) @symmetric {A a={x*r};return a;} A operator *(i64 r) @symmetric {A a={x*(i32)r};return a;}} i64 main(){A a={1};A b=(i16)2*a;return 0;}", FALSE);
}

static void fundamental_designated_index(void) {
  struct Parser parser;
  parser_init(&parser, "alias simd f32[2] V2;\nstruct Matrix alias Matrix {\n  u32 marker;\n  @index V2[2] columns;\n  Matrix operator *(f32 s) { Matrix m={marker,{columns[0]*s,columns[1]*s}}; return m; }\n}\nstruct Grid alias Grid { @index i32[2][3] rows; }\nstruct Entry alias Entry { i32 value; }\nstruct Table alias Table { @index Entry[2] items; }\nstruct Holder alias Holder { Table table; }\nMatrix make_matrix() { Matrix m={7,{V2(1,2),V2(3,4)}}; return m; }\ni32 verify() {\n  Matrix m=make_matrix();\n  m[0]=V2(5,6); m[1].x+=2.0; m[0][1]=9.0;\n  m[1]+=V2(1); m*=2.0;\n  if(m.marker!=7 || m.columns[0].y!=18 || m[1].x!=12 || m[1].y!=10) return 1;\n  Grid g={0}; g[1][2]=42; g[0]=g[1];\n  i32[3] row=g[0]; if(row[2]!=42) return 2;\n  Holder h={{{{1},{2}}}}; h.table[1].value+=40;\n  if(h.table[1].value!=42) return 3;\n  if(make_matrix()[1].y!=4) return 4;\n  return 42;\n}\nconst VERIFIED=verify();\nglobal i32 effects=0;\nTable* receiver(Table* t){effects=effects*10+1;return t;}\nusize index(){effects=effects*10+2;return 1;}\ni32 rhs(){effects=effects*10+3;return 40;}\nvoid fill(i32[3] row){row[0]=42;}\ni64 main(){\n  if(VERIFIED!=42 || verify()!=42) return 1;\n  Table t={{{1},{2}}};\n  (*receiver(&t))[index()].value+=rhs();\n  if(effects!=123 || t[1].value!=42)return 2;\n  Entry* e=&t[0]; e->value=42; if(t.items[0].value!=42)return 3;\n  Grid g={0}; fill(g[1]); if(g[1][0]!=42)return 4;\n  Matrix m=make_matrix(); V2* c=&m[0]; *c=V2(42); if(m[0].x!=42)return 5;\n  print(42);return 0;\n}\n");
  struct CompilerArena storage = {0};
  struct Ast* program = parse_program(&parser);
  assert(semantic_analyze(program, &storage));
  struct Ast* verified=program->function.program->globals;
  assert(verified->var_decl.value->comptime.bits == 42);
  int forwarded=0;
  for (struct Ast* f=program;f;f=f->function.next) {
    if(strcmp(f->function.name,"verify")) continue;
    for(int i=0;i<f->function.body->block.count;i++) {
      struct Ast* s=f->function.body->block.statements[i];
      if(s->kind==AST_INDEX_ASSIGN && s->index_assign.base->kind==AST_FIELD &&
         !strcmp(s->index_assign.base->field.field,"columns")) forwarded++;
    }
  }
  assert(forwarded>=2);
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
  check_program("struct A alias A { @index i32[2] items; } i64 main(){A a={0};print(a[2]);return 0;}", FALSE);
  check_program("struct A alias A { @index i32[2] items; } i64 main(){A a={0};a[-1]=1;return 0;}", FALSE);
  check_program("struct A alias A { @index i32[2] items; } i64 main(){A a={0};print(a[true]);return 0;}", FALSE);
  check_program("struct A alias A { @index i32[2] items; } i64 main(){A a={0};a[0]=true;return 0;}", FALSE);
  check_program("struct A alias A { @index i32[2] items; } A make(){A a={0};return a;} i64 main(){i32* p=&make()[0];return 0;}", FALSE);
  check_program("struct A alias A {@index i32[2] items; i32 operator [](usize i){return items[i];}} i64 main(){return 0;}", FALSE);
  check_program("struct A alias A {i32[2] items;} i64 main(){A a={0};print(a[0]);return 0;}", FALSE);
  check_program("struct A alias A { @index i32[2] items; } i64 main(){A a={0};a[1]=42;print(a[1]);return 0;}", TRUE);
  check_program("struct A alias A {@index i32*[2] ptrs;} i64 main(){i32 x=1;A a={null};a[0]=&x;*a[0]+=1;return 0;}", TRUE);
  check_program("struct A alias A {@index i32[2] items;} alias A B; i64 main(){B a={0};a[1]++;return 0;}", TRUE);
  check_program("struct A alias A {@index i32[2] items;} i64 main(){A a={0};A* p=&a;(*p)[0]=42;return 0;}", TRUE);
}

static void fundamental_index_setter(void) {
  struct Parser parser;
  parser_init(&parser, "struct Table alias Table {\n  i32[4] items;\n  i32 writes;\n  i32 operator [](usize index) { return items[index]; }\n  void operator []=(usize index, i32 value) {\n    items[index] = value + 1;\n    writes++;\n  }\n}\nstruct Container alias Container { Table table; }\nglobal i32 order = 0;\nusize receiver_index() { order = order * 10 + 1; return 0; }\nusize element_index() { order = order * 10 + 2; return 1; }\ni32 value() { order = order * 10 + 3; return 40; }\nvoid assign(Table* t) { (*t)[0] = 9; }\ni64 main() {\n  Container initial = {{0, 0}};\n  Container[2] containers = initial;\n  containers[receiver_index()].table[element_index()] = value();\n  if (order != 123) return 1;\n  if (containers[0].table[1] != 41 || containers[0].table.writes != 1) return 2;\n  assign(&containers[0].table);\n  if (containers[0].table[0] != 10 || containers[0].table.writes != 2) return 3;\n  print(containers[0].table[1] + 1);\n  return 0;\n}\n");
  struct CompilerArena storage = {0};
  struct Ast* program = parse_program(&parser);
  assert(semantic_analyze(program, &storage));
  int lowered = 0;
  for (struct Ast* f=program;f;f=f->function.next) {
    if (strcmp(f->function.name,"main") && strcmp(f->function.name,"assign")) continue;
    for(int i=0;i<f->function.body->block.count;i++) {
      struct Ast* s=f->function.body->block.statements[i];
      if(s->kind==AST_CALL && strstr(s->call.callee,"$operator_index_set")) {
        assert(s->call.arg_count==3 && s->call.args[0]->kind==AST_UNARY);
        assert(s->call.args[0]->unary.op==UN_ADDRESS_OF);
        assert(s->call.signature->function.return_type==TYPE_VOID);
        assert(s->call.signature->function.parameters[0].array_length==ARRAY_RAW_POINTER);
        lowered++;
      }
    }
  }
  assert(lowered==2);
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
  check_program("struct A alias A { i32[2] items; i32 operator [](usize i){return items[i];} void operator []=(usize i,i32 v){items[i]=v;} } i64 main(){A a={0};a[0]+=1;return 0;}", FALSE);
  check_program("struct A alias A { i32[2] items; i32 operator [](usize i){return items[i];} void operator []=(usize i,i32 v){items[i]=v;} } i64 main(){A a={0};a[0]++;return 0;}", FALSE);
  check_program("struct A alias A { i32[2] items; i32 operator [](usize i){return items[i];} void operator []=(usize i,i32 v){items[i]=v;} } i64 main(){A a={0};i32* p=&a[0];return 0;}", FALSE);
  check_program("struct A alias A { i32[2] items; i32 operator [](usize i){return items[i];} void operator []=(usize i,i32 v){items[i]=v;} } i64 main(){A a={0};a[0]=true;return 0;}", FALSE);
  check_program("struct A alias A { i32[2] items; i32 operator [](usize i){return items[i];} void operator []=(usize i,i32 v){items[i]=v;} } i64 main(){A a={0};a[true]=1;return 0;}", FALSE);
  check_program("struct A alias A { i32[2] items; i32 operator [](usize i){return items[i];} void operator []=(usize i,i32 v){items[i]=v;} } A make(){A a={0};return a;} i64 main(){make()[0]=1;return 0;}", FALSE);
  check_program("struct A alias A { i32[2] items; i32 operator [](usize i){return items[i];} void operator []=(usize i,i32 v){items[i]=v;} } i64 main(){const A a={0};a[0]=1;return 0;}", FALSE);
  check_program("struct A alias A { i32[2] items; i32 operator [](usize i){return items[i];} void operator []=(usize i,i32 v){items[i]=v;} } i32 verify(){A a={0};a[0]=1;return a[0];} const V=verify(); i64 main(){return 0;}", FALSE);
  check_program("struct A alias A {@index i32[2] items; void operator []=(usize i,i32 v){items[i]=v;}} i64 main(){return 0;}", FALSE);
  check_program("struct A alias A {i32[2] items; i32* operator [](usize i){return &items[i];} void operator []=(usize i,i32 v){items[i]=v;}} i64 main(){return 0;}", FALSE);
  check_program("struct A alias A {i32[2] items; void operator []=(usize i,i32 v){items[i]=v;} i32* operator [](usize i){return &items[i];}} i64 main(){return 0;}", FALSE);
  check_program("struct A alias A {i32[2] items; void operator []=(usize i,i32 v){items[i]=v;} void operator []=(i32 i,i32 v){items[i]=v;}} i64 main(){return 0;}", FALSE);
  check_program("struct A alias A {i32[2] items; void operator []=(usize i,i32 v){items[i]=v;}} i64 main(){A a={0};print(a[0]);return 0;}", FALSE);
  check_program("struct A alias A {i32 x; void operator []=(usize i,i32 v){x=v;}} i64 main(){soa A[4] a; a[0][0]=1;return 0;}", FALSE);
  check_program("struct A alias A { i32[2] items; i32 operator [](usize i){return items[i];} void operator []=(usize i,i32 v){items[i]=v;} } i64 main(){A a={0};a[0]=42;print(a[0]);return 0;}", TRUE);
  check_program("struct A alias A {i32 x; void operator []=(usize i,i32 v){x=v;}} i64 main(){A a={0};a[0]=42;return 0;}", TRUE);
  check_program("struct A alias A { i32[2] items; i32 operator [](usize i){return items[i];} void operator []=(usize i,i32 v){items[i]=v;} } struct B alias B {vec3 p; f32 x;} i64 main(){aosoa_components(4) B[8] b; b.p.x[5]=1.0; b.blocks[0].p.x[1]=2.0; b[0].p.y=3.0; soa B[8] s; s.x[1]=4.0; view aosoa_components(4) B[] v; v.p.x[0]=5.0; A a={0}; a[0]=42;return 0;}", TRUE);
  check_program("struct A alias A { i32[2] items; i32 operator [](usize i){return items[i];} void operator []=(usize i,i32 v){items[i]=v;} } struct B alias B {@index i32[2] x;} i64 main(){B b={0}; b[1]=42; A a={0}; a[0]=1;return 0;}", TRUE);
  check_program("struct V alias V {i32 x;} struct A alias A {V[2] items; void operator []=(usize i,V v){items[i]=v;}} i64 main(){V v={42}; A a={v}; a[0]=v;return 0;}", TRUE);
}

static void fundamental_array_iteration(void) {
  struct Parser parser;
  parser_init(&parser, "struct Item alias Item { i32 value; vec2 position; }\ni32 verify() {\n  i32[4] values = {1, 2, 3, 4};\n  i32 total = 0;\n  for (value, index : values) {\n    if (index == 1) continue;\n    defer total += 1;\n    total += value;\n    index = 100;\n    value = 0;\n  }\n  if (total != 11 || values[0] != 1) return 0;\n  i32[2] inner = {5, 6};\n  search: for (v : values) {\n    for (w : inner) {\n      total += v + w;\n      if (w == 6) escape search;\n    }\n  }\n  if (total != 24) return 0;\n  Item initial = {7, vec2(1, 2)};\n  Item[2] items = initial;\n  for (item : items) {\n    total += item.value;\n    item.value = 0;\n  }\n  if (total != 38 || items[1].value != 7) return 0;\n  vec2[2] vectors = vec2(2, 3);\n  for (v : vectors) total += (i32)v.y;\n  return total;\n}\nconst VERIFIED = verify();\nvoid update(i32[4] values) {\n  for (*value, index : values) {\n    *value += (i32)index;\n  }\n}\ni64 main() {\n  if (VERIFIED != 44 || verify() != 44) return 1;\n  i32[4] values = {1, 2, 3, 4};\n  update(values);\n  if (values[0] != 1 || values[1] != 3 || values[2] != 5 || values[3] != 7) return 2;\n  Item initial = {7, vec2(1, 2)};\n  Item[2] items = initial;\n  for (*item : items) item->value += 2;\n  if (items[0].value != 9 || items[1].value != 9) return 3;\n  print(42);\n  return 0;\n}\n");
  struct CompilerArena storage = {0};
  struct Ast* program = parse_program(&parser);
  assert(semantic_analyze(program, &storage));
  struct Ast* verified = program->function.program->globals;
  assert(verified->var_decl.value->comptime.bits == 44);
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
  check_program("i64 main(){i32 x=0;for(v:x){print(v);}return 0;}", FALSE);
  check_program("i64 main(){i32[2] a=0;for(a:a){print(a);}return 0;}", FALSE);
  check_program("i64 main(){i32[2] a=0;for(v,v:a){print(v);}return 0;}", FALSE);
  check_program("i64 main(){i32[2] a=0;for(v,a:a){print(v);}return 0;}", FALSE);
  check_program("i64 main(){i32[2] a=0;for(v:a){print(v);}print(v);return 0;}", FALSE);
  check_program("i64 main(){i32[2][2] a=0;for(v:a){print(v[0]);}return 0;}", TRUE);
  check_program("i64 main(){i32*[2] a=null;for(v:a){print(1);}return 0;}", FALSE);
  check_program("i64 main(){const i32[2] a={1,2};for(*v:a){*v=3;}return 0;}", FALSE);
  check_program("i32 f(){i32[2] a=0;for(*v:a){*v=3;}return 1;}const A=f();i64 main(){return 0;}", FALSE);
  check_program("void f(i32[] a){for(v:a){print(v);}}i64 main(){return 0;}", FALSE);
  check_program("i64 main(){i32[2] a=0;view i32[] v={a,2};for(x:v){print(x);}return 0;}", TRUE);
  check_program("i64 main(){i32[2] a={1,2}; for(v:a) print(v); return 0;}", TRUE);
  check_program("i64 main(){const i32[2] a={1,2};for(v:a){print(v);}return 0;}", TRUE);
  check_program("i64 main(){i32[2] a=0;@unroll(2) for(v,i:a){if(i==1) break; print(v);}return 0;}", TRUE);
  check_program("i64 main(){i32[2] a=0; i32 v=5;for(v:a){print(v);}print(v);return 0;}", TRUE);
}

static void fundamental_extended_iteration(void) {
  struct Parser parser;
  parser_init(&parser, "struct Grid alias Grid {\n  i32 marker;\n  @index i32[2][3] cells;\n}\nstruct Outer alias Outer { Grid grid; i32[2] extra; }\ni32 verify() {\n  Grid grid = {9, {{1,2,3},{4,5,6}}};\n  Outer outer = {grid, {7,8}};\n  i32 total = 0;\n  for (row, index : outer.grid.cells) {\n    for (v : row) total += v;\n    row[0] = 99;\n    index = 99;\n  }\n  if (outer.grid.cells[0][0] != 1 || total != 21) return 0;\n  for (row : outer.grid) total += row[1];\n  for (v : outer.extra) total += v;\n  i32[2][2][2] volume = 1;\n  for (plane : volume) {\n    for (row : plane) {\n      for (v : row) total += v;\n    }\n  }\n  if (total != 51) return 0;\n  return total;\n}\nconst VERIFIED = verify();\ni64 main() {\n  if (VERIFIED != 51 || verify() != 51) return 1;\n  Grid grid = {9, {{1,2,3},{4,5,6}}};\n  for (*row, index : grid) {\n    (*row)[1] += (i32)index + 10;\n  }\n  if (grid.cells[0][1] != 12 || grid.cells[1][1] != 16) return 2;\n  Outer outer = {grid, {7,8}};\n  for (*v : outer.extra) *v += 10;\n  if (outer.extra[0] != 17 || outer.extra[1] != 18) return 3;\n  print(42);\n  return 0;\n}\n");
  struct CompilerArena storage = {0};
  struct Ast* program = parse_program(&parser);
  assert(semantic_analyze(program, &storage));
  struct Ast* verified = program->function.program->globals;
  assert(verified->var_decl.value->comptime.bits == 51);
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
  check_program("i64 main(){i32[2][2][2] a=0;for(*p:a){print(1);}return 0;}", FALSE);
  check_program("struct S alias S {i32[2] a;} i64 main(){S s={0};for(s:s.a){print(s);}return 0;}", FALSE);
  check_program("struct S alias S {i32 a;} i64 main(){S s={0};for(v:s.a){print(v);}return 0;}", FALSE);
  check_program("struct S alias S {i32[2] a;} i64 main(){S s={0};for(v,s:s.a){print(v);}return 0;}", FALSE);
  check_program("struct S alias S {i32[2] a;} i64 main(){const S s={0};for(*v:s.a){*v=3;}return 0;}", FALSE);
  check_program("struct S alias S {i32*[2] a;} i64 main(){S s={null};for(v:s.a){print(1);}return 0;}", FALSE);
  check_program("struct S alias S {i32 a;} i64 main(){soa S[2] s;for(v:s.a){print(v);}return 0;}", FALSE);
  check_program("i64 main(){i32[2][2] a=0;for(v:a){print(v[2]);}return 0;}", FALSE);
  check_program("struct S alias S {@index i32[2] a;} i64 main(){S s={0};for(*v:s){*v=3;}return 0;}", TRUE);
  check_program("struct S alias S {i32[2] a;} i64 main(){S s={0};for(v:s.a){print(v);}return 0;}", TRUE);
  check_program("i64 main(){i32[2][2] a=0;for(*r:a){(*r)[0]=2;}return 0;}", TRUE);
  check_program("struct S alias S {i32[2] a;} i64 main(){S s={0};outer: for(v:s.a){defer print(v);escape outer;}return 0;}", TRUE);
}

static void fundamental_view_iteration(void) {
  struct Parser parser;
  parser_init(&parser, "struct P alias P { vec3 position; i32 n; }\nstruct E alias E { P p; u32 flags; }\nstruct System alias System { view aosoa_components(4) E[] entities; }\ni32 fixed_sum() {\n  P init = {vec3(1,2,3), 7};\n  soa P[5] a = init;\n  aosoa(4) P[5] b = init;\n  aosoa_components(4) P[5] c = init;\n  i32 sum = 0;\n  for (v : a) sum += v.n;\n  for (v : b) sum += (i32)v.position.x;\n  for (v, i : c) { sum += v.n + (i32)i; v.n = 0; i = 100; }\n  if (c[4].n != 7) return 0;\n  return sum;\n}\nconst VERIFIED = fixed_sum();\nvoid update(view P[] particles) {\n  for (*p, i : particles) { p->n += (i32)i; }\n}\ni64 main() {\n  if (VERIFIED != 85 || fixed_sum() != 85) return 1;\n  i32[5] nums = {1,2,3,4,5};\n  view i32[] values = {nums, 5};\n  i32 total = 0;\n  for (*v, i : values) { *v += (i32)i; }\n  for (v, i : values) { total += v; if (i == 2) values.length = 3; }\n  if (total != 9 || nums[4] != 9) return 2;\n  view i32[] empty;\n  for (v : empty) return 3;\n  P initial = {vec3(1,2,3), 7}; P[5] records = initial;\n  view P[] aos; if (!layout_bind(&aos,records,size(records),5)) return 4;\n  update(aos);\n  align(32) u8[1024] m1=0; align(32) u8[1024] m2=0; align(32) u8[1024] m3=0;\n  view soa P[] soa_v; view aosoa(4) P[] blocked; view aosoa_components(4) P[] components;\n  if (!layout_bind(&soa_v,m1,size(m1),5)||!layout_bind(&blocked,m2,size(m2),5)||!layout_bind(&components,m3,size(m3),5)) return 5;\n  if (!layout_copy(soa_v,aos)||!layout_copy(blocked,aos)||!layout_copy(components,aos)) return 6;\n  total=0;\n  for (p : soa_v) total += p.n;\n  for (p : blocked) total += p.n;\n  components.blocks[1].n[1]=999;\n  for (p, i : components) { total += p.n; components[i].n += 1; p.n=0; }\n  if (total != 135 || components[4].n != 12 || components.blocks[1].n[1] != 999) return 7;\n  view aosoa_components(4) E[] empty_e; System system = {empty_e};\n  align(32) u8[1024] m4=0;\n  if (!layout_bind(&system.entities,m4,size(m4),5)) return 8;\n  E entity = {initial, 3};\n  for (usize i=0;i<5;i++) system.entities[i]=entity;\n  total=0;\n  search: for (e, i : system.entities) {\n    defer total += 1;\n    if (i == 1) continue;\n    total += e.p.n;\n    if (i == 2) escape search;\n  }\n  if (total != 17) return 9;\n  print(42); return 0;\n}\n");
  struct CompilerArena storage = {0};
  struct Ast* program = parse_program(&parser);
  assert(semantic_analyze(program, &storage));
  struct Ast* verified = program->function.program->globals;
  assert(verified->var_decl.value->comptime.bits == 85);
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
  check_program("struct P alias P {i32 n;} i64 main(){view soa P[] v;for(*p:v){p->n=3;}return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} i64 main(){view aosoa(4) P[] v;for(*p:v){p->n=3;}return 0;}", FALSE);
  check_program("struct P alias P {vec3 p;} i64 main(){view aosoa_components(4) P[] v;for(*p:v){print(1);}return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} i64 main(){soa P[5] v;for(*p:v){print(1);}return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} i64 main(){aosoa(4) P[5] v;for(*p:v){print(1);}return 0;}", FALSE);
  check_program("struct P alias P {vec3 p;} i64 main(){aosoa_components(4) P[5] v;for(*p:v){print(1);}return 0;}", FALSE);
  check_program("struct P alias P {i32 n;} i64 main(){view soa P[] v;for(p:v.n){print(p);}return 0;}", FALSE);
  check_program("i64 main(){view i32[] v;for(x,v:v){print(x);}return 0;}", FALSE);
  check_program("i32 f(){view i32[] v;for(x:v){return x;}return 0;}const A=f();i64 main(){return 0;}", FALSE);
  check_program("i64 main(){view i32[] v;for(x:v){print(x);}print(x);return 0;}", FALSE);
  check_program("i64 main(){view vec3[] v;for(*x:v){*x=vec3(1);}return 0;}", TRUE);
  check_program("struct P alias P {i32 n;} struct E alias E {P p;} i64 main(){aosoa_components(4) E[5] v;for(x,i:v){v[i].p.n=x.p.n+1;}return 0;}", TRUE);
  check_program("struct S alias S {view i32[] v;} i64 main(){view i32[] empty;S s={empty};for(*x:s.v){*x=42;}return 0;}", TRUE);
  check_program("void f(view i32[] v){for(x:v){for(y:v){print(x+y);}}}i64 main(){return 0;}", TRUE);
}

static void fundamental_simd_iteration(void) {
  struct Parser parser;
  parser_init(&parser, "alias simd i32[8] Int8;\nstruct Payload alias Payload {\n  Int8 values;\n  mask[8] active;\n}\ni32 verify() {\n  Int8 values = {1,2,3,4,5,6,7,8};\n  mask[8] active = tail_mask(8, 5);\n  Payload p = {values, active};\n  i32 total = 0;\n  for (v, lane : p.values) {\n    if (p.active[lane]) total += v;\n    v = 100;\n    lane = 100;\n  }\n  if (total != 15 || p.values[0] != 1) return 0;\n  for (enabled, lane : p.active) {\n    if (enabled) total += (i32)lane;\n    enabled = false;\n  }\n  if (total != 25 || !p.active[0]) return 0;\n  simd f64[3] xyz = {1.0, 2.0, 3.0};\n  for (x : xyz) total += (i32)x;\n  simd u8[64] wide = (simd u8[64])1;\n  for (v : wide) total += (i32)v;\n  mask[64] empty = tail_mask(64, 0);\n  for (enabled : empty) if (enabled) return 0;\n  const mask[4] sparse = {true, false, true, false};\n  for (enabled, lane : sparse) if (enabled) total += (i32)lane;\n  Int8 live = values;\n  outer: for (v, lane : live) {\n    defer total += 1;\n    if (lane == 0) { live[1] = 20; continue; }\n    total += v;\n    if (lane == 1) escape outer;\n  }\n  return total;\n}\nconst VERIFIED = verify();\ni32 sum_lanes(Int8 values) {\n  i32 sum = 0;\n  for (v : values) sum += v;\n  return sum;\n}\ni64 main() {\n  if (VERIFIED != 119 || verify() != 119) return 1;\n  Int8 values = Int8(2);\n  if (sum_lanes(values) != 16) return 2;\n  mask[8] enabled = values > 1;\n  for (active, lane : enabled) {\n    if (!active) return 3;\n    values[lane] = 3;\n  }\n  if (sum_lanes(values) != 24) return 4;\n  print(42);\n  return 0;\n}\n");
  struct CompilerArena storage = {0};
  struct Ast* program = parse_program(&parser);
  assert(semantic_analyze(program, &storage));
  struct Ast* verified = program->function.program->globals;
  assert(verified->var_decl.value->comptime.bits == 119);
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
  check_program("i64 main(){vec3 v=vec3(1);for(*x:v){*x=2.0;}return 0;}", FALSE);
  check_program("i64 main(){mask[8] v=tail_mask(8,4);for(*x:v){*x=false;}return 0;}", FALSE);
  check_program("struct S alias S {vec3 v;} i64 main(){S s={vec3(1)};for(*x:s.v){*x=2.0;}return 0;}", FALSE);
  check_program("i64 main(){vec3 v=vec3(1);for(v:v){print(v);}return 0;}", FALSE);
  check_program("i64 main(){mask[4] v=tail_mask(4,2);for(x,v:v){print(1);}return 0;}", FALSE);
  check_program("i64 main(){vec3 v=vec3(1);for(x:v){print(x);}print(x);return 0;}", FALSE);
  check_program("i64 main(){vec3* v=null;for(x:v){print(1);}return 0;}", FALSE);
  check_program("i32 f(){vec3 v=vec3(1);for(*x:v){*x=2.0;}return 1;}const A=f();i64 main(){return 0;}", FALSE);
  check_program("i64 main(){const vec2 v=vec2(1,2);for(x:v){print(x);}return 0;}", TRUE);
  check_program("void f(mask[8] m){for(active,i:m){if(active)print(i);}}i64 main(){return 0;}", TRUE);
  check_program("i64 main(){vec3 a=vec3(1);mask[3] m=a>0.0;for(x:a){for(active:m){if(active)print(x);}}return 0;}", TRUE);
  check_program("i64 main(){vec4 v=vec4(1);@unroll(4) for(x,i:v){if(i==2)break;print(x);}return 0;}", TRUE);
}

static void fundamental_type_info(void) {
  struct Parser parser;
  struct CompilerArena storage = {0};
  parser_init(&parser, "alias simd f32[3] Position;\nalias i32[16] Row;\nalias Row* RowPointer;\nalias i32*[4] PointerArray;\nstruct Pair alias Pair { i32 x, y; }\nstruct Other alias Other { i32 x, y; }\nalias Pair PairAlias;\nunion Number alias Number { i32 i; f32 f; }\nenum State : u8 { IDLE, ACTIVE }\nenum OtherState : u8 { IDLE, ACTIVE }\nalias State StateAlias;\n\nbool verify() {\n  if (!is_integer(i32) || !is_integer(usize) || is_integer(bool) || is_integer(State)) return false;\n  if (!is_float(f32) || is_float(f32[4]) || is_integer(i32*)) return false;\n  if (!is_bool(bool) || is_bool(mask[4]) || !is_simd(Position) || is_simd(mask[4])) return false;\n  if (!is_mask(mask[8]) || is_mask(simd i32[8])) return false;\n  if (lane_count(Position) != 3 || lane_count(mask[64]) != 64) return false;\n  if (!is_pointer(RowPointer) || !is_pointer(void*) || is_pointer(PointerArray)) return false;\n  if (!is_array(PointerArray) || !is_array(i32[2][3]) || is_array(RowPointer)) return false;\n  if (!is_struct(Pair) || is_struct(Pair*) || is_struct(Number) || !is_union(Number)) return false;\n  if (!is_enum(State) || is_enum(u8) || field_count(Pair) != 2 || field_count(Number) != 2) return false;\n  if (!same_type(Position, simd f32[3]) || !same_type(vec3, Position)) return false;\n  if (!same_type(Row, i32[16]) || !same_type(RowPointer, i32[16]*)) return false;\n  if (!same_type(PointerArray, i32*[4]) || same_type(i32[4]*, i32*[4])) return false;\n  if (same_type(i32[2][3], i32[3][2]) || same_type(i32*, i32**)) return false;\n  if (!same_type(PairAlias, struct Pair) || same_type(Pair, Other)) return false;\n  if (!same_type(StateAlias, State) || same_type(State, OtherState) || same_type(State, u8)) return false;\n  if (!same_type(void, void) || is_integer(void)) return false;\n  return true;\n}\nconst VERIFIED = verify();\nconst SELECTED = lane_count(Position);\nglobal bool INTEGER = is_integer(i32);\nglobal usize LANES = lane_count(mask[8]);\ni64 main() {\n  if (!VERIFIED || !verify() || SELECTED != 3 || !INTEGER || LANES != 8) return 1;\n  print(42);\n  return 0;\n}\n");
  struct Ast* program = parse_program(&parser);
  assert(semantic_analyze(program, &storage));
  struct Ast* verified = program->function.program->globals;
  assert(verified->var_decl.value->kind == AST_COMPTIME_VALUE);
  assert(verified->var_decl.value->comptime.type == TYPE_BOOL);
  assert(verified->var_decl.value->comptime.bits == 1);
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
  parser_init(&parser, "alias simd f32[3] V; bool choose(){return same_type(V, simd f32[3]);} @comptime if (choose() && lane_count(V)==3){const PICK=7;} else {const PICK=0;} i64 main(){return PICK-7;}");
  int conditions = 0;
  parser.condition = matrix_condition; parser.condition_context = &conditions;
  program = parse_program(&parser);
  assert(semantic_analyze(program, &storage));
  assert(conditions == 1);
  assert(program->function.program->globals->var_decl.value->comptime.bits == 7);
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
  check_program("i64 main(){i32 value=1;bool b=is_integer(value);return 0;}", FALSE);
  check_program("i64 main(){bool b=is_integer(Unknown);return 0;}", FALSE);
  check_program("i64 main(){usize n=lane_count(i32);return 0;}", FALSE);
  check_program("i64 main(){usize n=lane_count(vec3*);return 0;}", FALSE);
  check_program("i64 main(){usize n=field_count(i32);return 0;}", FALSE);
  check_program("struct S alias S {i32 x;} i64 main(){usize n=field_count(S*);return 0;}", FALSE);
  check_program("union U {i32 x;} i64 main(){bool b=is_struct(struct U);return 0;}", FALSE);
  check_program("i64 main(){bool b=same_type(i32,Missing);return 0;}", FALSE);
  check_program("i64 main(){i32 n=is_float(f32);return 0;}", FALSE);
  check_program("i64 main(){u8 n=lane_count(vec3);return 0;}", FALSE);
  check_program("i64 main(){i32[lane_count(vec4)] a=0;return a[3];}", TRUE);
  check_program("struct S alias S {i32 x; const ZERO={0};} i64 main(){return (i64)field_count(S)-1;}", TRUE);
}

static void fundamental_distinct_types(void) {
  struct Parser parser;
  struct CompilerArena storage = {0};
  parser_init(&parser, "typedef u32 TextureID;\ntypedef u32 MeshID;\ntypedef i16 Delta;\nalias TextureID TextureAlias;\nalias u32 RawID;\nstruct Resource alias Resource { TextureID texture; MeshID mesh; }\n\nTextureID identity(TextureID id) { return id; }\ni32 classify(TextureID id) { return 1; }\ni32 classify(MeshID id) { return 2; }\ni32 classify(u32 id) { return 3; }\n\nbool verify() {\n  TextureID a = (TextureID)42;\n  TextureAlias b = identity(a);\n  MeshID m = (MeshID)42;\n  Delta d = (Delta)-7;\n  Resource r = {b, m};\n  TextureID[2] ids = {a, b};\n  if (!is_distinct(TextureID) || is_distinct(u32) || is_distinct(TextureID*) || is_integer(TextureID) || is_enum(TextureID)) return false;\n  if (!same_type(TextureID, TextureAlias) || same_type(TextureID, MeshID) || same_type(TextureID, RawID)) return false;\n  if (same_type(TextureID*, MeshID*) || same_type(TextureID[2], MeshID[2])) return false;\n  if (a != b || r.texture != ids[1] || (u32)r.mesh != 42 || (i64)d != -7) return false;\n  if (classify(a) != 1 || classify(m) != 2 || classify((u32)42) != 3) return false;\n  return true;\n}\nconst VERIFIED = verify();\nconst TextureID INVALID = (TextureID)0;\nglobal MeshID GLOBAL_ID = @comptime ((MeshID)12);\ni64 main() {\n  if (!VERIFIED || !verify()) return 1;\n  if (size(TextureID) != size(u32) || alignment(TextureID) != alignment(u32)) return 2;\n  if (size(TextureID[2]) != size(u32[2])) return 3;\n  TextureID id = INVALID;\n  TextureID* ptr = &id;\n  *ptr = (TextureID)9;\n  if ((u32)id != 9 || (u32)GLOBAL_ID != 12) return 4;\n  print(42);\n  return 0;\n}\n");
  struct Ast* program = parse_program(&parser);
  assert(semantic_analyze(program, &storage));
  struct Ast* verified = program->function.program->globals;
  assert(verified->var_decl.value->kind == AST_COMPTIME_VALUE);
  assert(verified->var_decl.value->comptime.type == TYPE_BOOL);
  assert(verified->var_decl.value->comptime.bits == 1);
  compiler_arena_dispose(&storage);
  parser_dispose(&parser);
  check_program("typedef u32 A; i64 main(){A a=1;return 0;}", FALSE);
  check_program("typedef u32 A; i64 main(){u32 raw=1;A a=raw;return 0;}", FALSE);
  check_program("typedef u32 A; i64 main(){A a=(A)1;u32 raw=a;return 0;}", FALSE);
  check_program("typedef u32 A; typedef u32 B; i64 main(){A a=(A)1;B b=a;return 0;}", FALSE);
  check_program("typedef u32 A; typedef u32 B; i64 main(){A a=(A)1;B b=(B)a;return 0;}", FALSE);
  check_program("typedef u32 A; typedef u32 B; i64 main(){A a=(A)1;B b=(B)1;bool eq=a==b;return 0;}", FALSE);
  check_program("typedef u32 A; i64 main(){A a=(A)1;bool eq=a==1;return 0;}", FALSE);
  check_program("typedef u32 A; i64 main(){A a=(A)1;A b=a+a;return 0;}", FALSE);
  check_program("typedef u32 A; i64 main(){A a=(A)1;a+=1;return 0;}", FALSE);
  check_program("typedef u32 A; i64 main(){A a=(A)1;a++;return 0;}", FALSE);
  check_program("typedef u32 A; i64 main(){A a=(A)1;bool b=a<a;return 0;}", FALSE);
  check_program("typedef u32 A; typedef u32 B; i64 main(){A a=(A)1;B* p=&a;return 0;}", FALSE);
  check_program("typedef u32 A; i64 main(){A a=(A)1;f32 f=(f32)a;return 0;}", FALSE);
  check_program("typedef u32 A; i64 main(){A a=(A)1;switch(a){default: return 0;}return 0;}", FALSE);
  check_program("typedef u32 A; alias A B; i32 f(A a){return 1;} i32 f(B b){return 2;} i64 main(){return 0;}", FALSE);
  check_program("typedef u32 A; i64 main(){simd u32[4] v={1,1,1,1};A a=(A)v;return 0;}", FALSE);
  check_program("typedef u32 A; i64 main(){A a=(A)1;simd u32[4] v=(simd u32[4])a;return 0;}", FALSE);
  check_program("alias u32 Raw; typedef Raw ID; i64 main(){ID a=(ID)1;ID b=a;return (i64)b-1;}", TRUE);
}

int main(int argc, char** argv) {
  if (argc > 1 && strcmp(argv[1], "fundamental_distinct_types") == 0) { fundamental_distinct_types(); return 0; }
  if (argc > 1 && strcmp(argv[1], "fundamental_type_info") == 0) { fundamental_type_info(); return 0; }
  if (argc > 1 && strcmp(argv[1], "fundamental_simd_iteration") == 0) { fundamental_simd_iteration(); return 0; }
  if (argc > 1 && strcmp(argv[1], "fundamental_view_iteration") == 0) { fundamental_view_iteration(); return 0; }
  if (argc > 1 && strcmp(argv[1], "fundamental_extended_iteration") == 0) { fundamental_extended_iteration(); return 0; }
  if (argc > 1 && strcmp(argv[1], "fundamental_array_iteration") == 0) { fundamental_array_iteration(); return 0; }
  if (argc > 1 && strcmp(argv[1], "fundamental_index_setter") == 0) { fundamental_index_setter(); return 0; }
  if (argc > 1 && strcmp(argv[1], "fundamental_designated_index") == 0) { fundamental_designated_index(); return 0; }
  if (argc > 1 && strcmp(argv[1], "fundamental_symmetric_operators") == 0) { fundamental_symmetric_operators(); return 0; }
  if (argc > 1 && strcmp(argv[1], "fundamental_compound_operators") == 0) { fundamental_compound_operators(); return 0; }
  if (argc > 1 && strcmp(argv[1], "fundamental_writable_index") == 0) { fundamental_writable_index(); return 0; }
  if (argc > 1 && strcmp(argv[1], "fundamental_index_operators") == 0) { fundamental_index_operators(); return 0; }
  if (argc > 1 && strcmp(argv[1], "fundamental_unary_operators") == 0) { fundamental_unary_operators(); return 0; }
  if (argc > 1 && strcmp(argv[1], "fundamental_operator_overloads") == 0) { fundamental_operator_overloads(); return 0; }
  if (argc > 1 && strcmp(argv[1], "fundamental_custom_comparisons") == 0) { fundamental_custom_comparisons(); return 0; }
  if (argc > 1 && strcmp(argv[1], "fundamental_custom_operators") == 0) { fundamental_custom_operators(); return 0; }
  if (argc > 1 && strcmp(argv[1], "fundamental_overloads") == 0) { fundamental_overloads(); return 0; }
  if (argc > 1 && strcmp(argv[1], "fundamental_switch_expr") == 0) { fundamental_switch_expr(); return 0; }
  if (argc > 1 && strcmp(argv[1], "fundamental_do_while") == 0) { fundamental_do_while(); return 0; }
  if (argc > 1 && strcmp(argv[1], "fundamental_enum_switch") == 0) { fundamental_enum_switch(); return 0; }
  if (argc > 1 && strcmp(argv[1], "fundamental_fallthrough") == 0) { fundamental_fallthrough(); return 0; }
  if (argc > 1 && strcmp(argv[1], "fundamental_switch_ranges") == 0) { fundamental_switch_ranges(); return 0; }
  if (argc > 1 && strcmp(argv[1], "fundamental_switch_values") == 0) { fundamental_switch_values(); return 0; }
  if (argc > 1 && strcmp(argv[1], "fundamental_defer") == 0) { fundamental_defer(); return 0; }
  if (argc > 1 && strcmp(argv[1], "fundamental_labeled_escapes") == 0) { fundamental_labeled_escapes(); return 0; }
  if (argc > 1 && strcmp(argv[1], "fundamental_embedded_views") == 0) { fundamental_embedded_views(); return 0; }
  if (argc > 1 && strcmp(argv[1], "fundamental_temporary_aggregates") == 0) { fundamental_temporary_aggregates(); return 0; }
  if (argc > 1 && strcmp(argv[1], "fundamental_aggregate_alignment") == 0) { fundamental_aggregate_alignment(); return 0; }
  if (argc > 1 && strcmp(argv[1], "fundamental_uninitialized") == 0) { fundamental_uninitialized(); return 0; }
  if (argc > 1 && strcmp(argv[1], "fundamental_type_aliases") == 0) { fundamental_type_aliases(); return 0; }
  if (argc > 1 && strcmp(argv[1], "fundamental_array_pointers") == 0) { fundamental_array_pointers(); return 0; }
  if (argc > 1 && strcmp(argv[1], "fundamental_multidim_arrays") == 0) { fundamental_multidim_arrays(); return 0; }
  if (argc > 1 && strcmp(argv[1], "fundamental_pointer_arrays") == 0) { fundamental_pointer_arrays(); return 0; }
  if (argc > 1 && strcmp(argv[1], "fundamental_array_fields") == 0) { fundamental_array_fields(); return 0; }
  if (argc > 1 && strcmp(argv[1], "fundamental_updates") == 0) { fundamental_updates(); return 0; }
  if (argc > 1 && strcmp(argv[1], "compacted_vector_memory") == 0) { compacted_vector_memory(); return 0; }
  if (argc > 1 && strcmp(argv[1], "vector_compaction") == 0) { vector_compaction(); return 0; }
  if (argc > 1 && strcmp(argv[1], "masked_indexed_vector_memory") == 0) { masked_indexed_vector_memory(); return 0; }
  if (argc > 1 && strcmp(argv[1], "indexed_vector_memory") == 0) { indexed_vector_memory(); return 0; }
  if (argc > 1 && strcmp(argv[1], "masked_vector_memory") == 0) { masked_vector_memory(); return 0; }
  if (argc > 1 && strcmp(argv[1], "tail_masks") == 0) { tail_masks(); return 0; }
  if (argc > 1 && strcmp(argv[1], "view_layout_copy") == 0) { view_layout_copy(); return 0; }
  if (argc > 1 && strcmp(argv[1], "view_pointer_parameters") == 0) { view_pointer_parameters(); return 0; }
  if (argc > 1 && strcmp(argv[1], "view_returns") == 0) { view_returns(); return 0; }
  if (argc > 1 && strcmp(argv[1], "view_parameters") == 0) { view_parameters(); return 0; }
  if (argc > 1 && strcmp(argv[1], "recursive_component_view_records") == 0) { recursive_component_view_records(); return 0; }
  if (argc > 1 && strcmp(argv[1], "recursive_component_view_vectors") == 0) { recursive_component_view_vectors(); return 0; }
  if (argc > 1 && strcmp(argv[1], "recursive_component_view_logical") == 0) { recursive_component_view_logical(); return 0; }
  if (argc > 1 && strcmp(argv[1], "recursive_component_view") == 0) { recursive_component_view(); return 0; }
  if (argc > 1 && strcmp(argv[1], "component_view_records") == 0) { component_view_records(); return 0; }
  if (argc > 1 && strcmp(argv[1], "component_view_vectors") == 0) { component_view_vectors(); return 0; }
  if (argc > 1 && strcmp(argv[1], "component_view_logical") == 0) { component_view_logical(); return 0; }
  if (argc > 1 && strcmp(argv[1], "component_view_storage") == 0) { component_view_storage(); return 0; }
  if (argc > 1 && strcmp(argv[1], "aosoa_view_blocks") == 0) { aosoa_view_blocks(); return 0; }
  if (argc > 1 && strcmp(argv[1], "native_aosoa_view") == 0) { native_aosoa_view(); return 0; }
  if (argc > 1 && strcmp(argv[1], "soa_view_records") == 0) { soa_view_records(); return 0; }
  if (argc > 1 && strcmp(argv[1], "native_soa_view") == 0) { native_soa_view(); return 0; }
  if (argc > 1 && strcmp(argv[1], "view_binding") == 0) { view_binding(); return 0; }
  if (argc > 1 && strcmp(argv[1], "view_layout_queries") == 0) { view_layout_queries(); return 0; }
  if (argc > 1 && strcmp(argv[1], "native_views") == 0) { native_views(); return 0; }
  if (argc > 1 && strcmp(argv[1], "aosoa_recursive_assignments") == 0) { aosoa_recursive_assignments(); return 0; }
  if (argc > 1 && strcmp(argv[1], "aosoa_recursive_conversion") == 0) { aosoa_recursive_conversion(); return 0; }
  if (argc > 1 && strcmp(argv[1], "aosoa_recursive_initialization") == 0) { aosoa_recursive_initialization(); return 0; }
  if (argc > 1 && strcmp(argv[1], "aosoa_recursive_records") == 0) { aosoa_recursive_records(); return 0; }
  if (argc > 1 && strcmp(argv[1], "aosoa_recursive_vectors") == 0) { aosoa_recursive_vectors(); return 0; }
  if (argc > 1 && strcmp(argv[1], "aosoa_recursive_logical") == 0) { aosoa_recursive_logical(); return 0; }
  if (argc > 1 && strcmp(argv[1], "aosoa_recursive_storage") == 0) { aosoa_recursive_storage(); return 0; }
  if (argc > 1 && strcmp(argv[1], "aosoa_component_assignments") == 0) { aosoa_component_assignments(); return 0; }
  if (argc > 1 && strcmp(argv[1], "aosoa_component_conversion") == 0) { aosoa_component_conversion(); return 0; }
  if (argc > 1 && strcmp(argv[1], "aosoa_component_initialization") == 0) { aosoa_component_initialization(); return 0; }
  if (argc > 1 && strcmp(argv[1], "aosoa_component_records") == 0) { aosoa_component_records(); return 0; }
  if (argc > 1 && strcmp(argv[1], "aosoa_component_vectors") == 0) { aosoa_component_vectors(); return 0; }
  if (argc > 1 && strcmp(argv[1], "aosoa_component_logical") == 0) { aosoa_component_logical(); return 0; }
  if (argc > 1 && strcmp(argv[1], "aosoa_components") == 0) { aosoa_components(); return 0; }
  if (argc > 1 && strcmp(argv[1], "aosoa_assignments") == 0) { aosoa_assignments(); return 0; }
  if (argc > 1 && strcmp(argv[1], "aosoa_conversion") == 0) { aosoa_conversion(); return 0; }
  if (argc > 1 && strcmp(argv[1], "aosoa_initialization") == 0) { aosoa_initialization(); return 0; }
  if (argc > 1 && strcmp(argv[1], "aosoa_records") == 0) { aosoa_records(); return 0; }
  if (argc > 1 && strcmp(argv[1], "aosoa_logical") == 0) { aosoa_logical(); return 0; }
  if (argc > 1 && strcmp(argv[1], "aosoa_storage") == 0) { aosoa_storage(); return 0; }
  if (argc > 1 && strcmp(argv[1], "soa_assignments") == 0) { soa_assignments(); return 0; }
  if (argc > 1 && strcmp(argv[1], "soa_conversion") == 0) { soa_conversion(); return 0; }
  if (argc > 1 && strcmp(argv[1], "soa_initialization") == 0) { soa_initialization(); return 0; }
  if (argc > 1 && strcmp(argv[1], "soa_records") == 0) { soa_records(); return 0; }
  if (argc > 1 && strcmp(argv[1], "soa_views") == 0) { soa_views(); return 0; }
  if (argc > 1 && strcmp(argv[1], "soa_storage") == 0) { soa_storage(); return 0; }
  if (argc == 3 && strcmp(argv[1], "soa_fixture") == 0) {
    FILE* f = fopen(argv[2], "rb"); assert(f);
    char source[16384]; size_t n = fread(source, 1, sizeof(source)-1, f);
    assert(!ferror(f) && feof(f)); fclose(f); source[n] = 0;
    check_program(source, TRUE); return 0;
  }
  if (argc == 3 && strcmp(argv[1], "alias_header") == 0) { verified_source_file(argv[2]); return 0; }
  if (argc == 3 && strcmp(argv[1], "math_library") == 0) { math_library_file(argv[2]); return 0; }
  if (argc > 1 && strcmp(argv[1], "matrix_perspective") == 0) { matrix_perspective(); return 0; }
  if (argc > 1 && strcmp(argv[1], "matrix_camera") == 0) { matrix_camera(); return 0; }
  if (argc > 1 && strcmp(argv[1], "matrix_rotation") == 0) { matrix_rotation(); return 0; }
  if (argc > 1 && strcmp(argv[1], "matrix_transform") == 0) { matrix_transform(); return 0; }
  if (argc > 1 && strcmp(argv[1], "matrix_try_inverse") == 0) { matrix_try_inverse(); return 0; }
  if (argc > 1 && strcmp(argv[1], "matrix_inverse") == 0) { matrix_inverse(); return 0; }
  if (argc > 1 && strcmp(argv[1], "matrix_determinant") == 0) { matrix_determinant(); return 0; }
  if (argc > 1 && strcmp(argv[1], "matrix_transpose") == 0) { matrix_transpose(); return 0; }
  if (argc > 1 && strcmp(argv[1], "matrix_temporaries") == 0) { matrix_temporaries(); return 0; }
  if (argc > 1 && strcmp(argv[1], "matrix_composition") == 0) { matrix_composition(); return 0; }
  if (argc > 1 && strcmp(argv[1], "matrix_products") == 0) { matrix_products(); return 0; }
  if (argc > 1 && strcmp(argv[1], "matrix_arithmetic") == 0) { matrix_arithmetic(); return 0; }
  if (argc > 1 && strcmp(argv[1], "matrix_indexing") == 0) { matrix_indexing(); return 0; }
  if (argc > 1 && strcmp(argv[1], "matrix_constructors") == 0) { matrix_constructors(); return 0; }
  if (argc > 1 && strcmp(argv[1], "matrices") == 0) { matrix_types(); return 0; }
  if (argc > 1 && strcmp(argv[1], "real_math") == 0) { vector_real_math(); return 0; }
  if (argc > 1 && strcmp(argv[1], "limits") == 0) { vector_limits(); return 0; }
  if (argc > 1 && strcmp(argv[1], "surface_math") == 0) { vector_surface_math(); return 0; }
  if (argc > 1 && strcmp(argv[1], "geometry") == 0) { vector_geometry(); return 0; }
  if (argc > 1 && strcmp(argv[1], "constructors") == 0) { vector_constructors(); return 0; }
  if (argc > 1 && strcmp(argv[1], "temporaries") == 0) { vector_temporaries(); return 0; }
  if (argc > 1 && strcmp(argv[1], "swizzles") == 0) { vector_swizzles(); return 0; }
  if (argc > 1 && strcmp(argv[1], "components") == 0) { named_components(); return 0; }
  if (argc > 1 && strcmp(argv[1], "compound") == 0) { vector_compound(); return 0; }
  if (argc > 1 && strcmp(argv[1], "broadcast") == 0) { scalar_broadcast(); return 0; }
  if (argc > 1 && strcmp(argv[1], "game_aliases") == 0) { game_aliases(); return 0; }
  if (argc > 1 && strcmp(argv[1], "simd_three") == 0) { simd_three(); return 0; }
  if (argc > 1 && strcmp(argv[1], "simd") == 0) { simd_keyword(); return 0; }
  if (argc > 1 && strcmp(argv[1], "switch") == 0) { switch_cases(); return 0; }
  if (argc > 1 && strcmp(argv[1], "bindings") == 0) {
    binding_cache();
    return 0;
  }
  if (argc > 1 && strcmp(argv[1], "--benchmark-bindings") == 0) {
    unsigned rounds=argc>2?(unsigned)strtoul(argv[2],NULL,10):20;
    if (!rounds || rounds>10000) return 1;
    binding_benchmark(rounds,argc>3 && strcmp(argv[3],"wide")==0);
    return 0;
  }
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
