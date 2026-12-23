#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "parser.h"

static void small_lists(void) {
  struct Parser p;
  struct CompilerArenaStats nodes = {0}, builders = {0};
  parser_init(&p, "i64 main() { return 0; }");
  p.nodes.stats = &nodes;
  p.builders.stats = &builders;
  struct Ast* fn = parse_program(&p);
  assert(fn->function.body->block.count == 1);
  assert(nodes.allocations == 4 && nodes.requested_bytes == 4 * sizeof(struct Ast));
  assert(!fn->function.parameters && !fn->function.next && !fn->function.cpu_features);
  assert(!fn->alignment_expr && !fn->storage_next && !fn->explicit_alignment);
  assert(!builders.allocations && !builders.blocks);
  parser_dispose(&p);
  assert(!nodes.live_bytes && !builders.live_bytes);

  // Empty lists remain NULL; nested small lists do not map scratch pages.
  parser_init(&p, "callback u32 C(u32, u32); struct S alias S { u32 x,y; const X={1,2}; } "
    "enum E : u32 { A,B,C } u32 f(u32 x) { return x; } void empty() {} "
    "i64 main() { S s={1,2}; u32[2] a={3,4}; f(f(5)); return 0; }");
  p.builders.stats = &builders;
  fn = parse_program(&p);
  struct AstProgram* program = fn->function.program;
  struct Ast* signature = program->callbacks->signature;
  assert(signature->function.parameter_count == 2);
  assert(!signature->function.parameters[0].name && !signature->function.parameters[1].length_expr);
  assert(program->struct_defs->field_count == 2 && program->struct_defs->constant_count == 1);
  assert(fn->function.next->function.body->block.count == 0);
  assert(!fn->function.next->function.body->block.statements);
  struct Ast* body = fn->function.next->function.next->function.body;
  assert(body->block.statements[1]->array_decl.values[1]->int_value == 4);
  assert(body->block.statements[2]->call.args[0]->call.args[0]->int_value == 5);
  assert(!builders.allocations && !builders.blocks);
  parser_dispose(&p);
}

static void spilled_lists(void) {
  struct Parser p;
  struct CompilerArenaStats nodes = {0}, builders = {0};
  const char* text =
    "callback u32 CB(u32,u32,u32,u32,u32,u32,u32,u32,u32); "
    "enum E : u32 { A,B,C,D,E0,F,G,H,I } "
    "struct S alias S { u32 a,b,c,d,e,f,g,h,i; const A={0}; const B={1}; const C={2}; const D={3}; const E={4}; } "
    "u32 f(u32 a,u32 b,u32 c,u32 d,u32 e,u32 f,u32 g,u32 h,u32 i) { return i; } "
    "i64 main() { S s={0,1,2,3,4,5,6,7,8}; "
    "u32[9] a={0,1,2,3,4,5,6,7,8}; "
    "f(0,1,2,3,4,5,6,7,f(0,1,2,3,4,5,6,7,8)); "
    "{ f(0); f(1); f(2); f(3); f(4); f(5); f(6); f(7); f(8); } "
    "f(0); f(1); f(2); f(3); f(4); return 0; }";
  parser_init(&p, text);
  p.nodes.stats = &nodes;
  p.builders.stats = &builders;
  struct Ast* fn = parse_program(&p);
  struct AstProgram* program = fn->function.program;
  struct StructDef* s = program->struct_defs;
  assert(s->field_count == 9 && !strcmp(s->fields[8].name,"i"));
  assert(s->constant_count == 5 && s->constants[4].value->struct_literal.values[0]->int_value == 4);
  assert(program->callbacks->signature->function.parameter_count == 9);
  for (int i = 0; i < 9; ++i) {
    struct Parameter* param = &program->callbacks->signature->function.parameters[i];
    assert(!param->name && !param->length_expr && !param->struct_name && !param->struct_tagged);
  }
  assert(program->enums->member_count == 9 && program->enums->members[8].bits == 8);
  assert(fn->function.parameter_count == 9 && !strcmp(fn->function.parameters[8].name,"i"));
  struct Ast* body = fn->function.next->function.body;
  assert(body->block.count == 10);
  assert(body->block.statements[0]->struct_var.values[8]->int_value == 8);
  assert(body->block.statements[1]->array_decl.values[8]->int_value == 8);
  struct Ast* call = body->block.statements[2];
  assert(call->call.arg_count == 9 && call->call.args[8]->call.arg_count == 9);
  assert(call->call.args[8]->call.args[8]->int_value == 8 && !call->call.receiver && !call->call.assembly);
  struct Ast* nested = body->block.statements[3];
  assert(nested->block.count == 9 && nested->block.statements[8]->call.args[0]->int_value == 8);
  assert(nodes.allocations > 64 && nodes.requested_bytes == nodes.allocations * sizeof(struct Ast));
  assert(builders.allocations && builders.blocks && builders.rewinds);
  parser_dispose(&p);
  assert(!nodes.live_bytes && !builders.live_bytes);
}

static char* generate(unsigned functions, size_t* bytes, int large) {
  size_t capacity = (size_t)functions * 512 + 128;
  char* text = malloc(capacity);
  assert(text);
  size_t used = (size_t)snprintf(text, capacity, "u32 id(u32 x) { return x; }\n");
  for (unsigned i = 0; i < functions; ++i) {
    int n = snprintf(text + used, capacity - used,
      large ? "u32 fn_%u(u32 a,u32 b,u32 c,u32 d,u32 e,u32 f,u32 g,u32 h,u32 i) { u32[12] v={0,1,2,3,4,5,6,7,8,9,10,11}; return id(id(a+b+c+d+e+f+g+h+i+v[11])); }\n" :
              "u32 fn_%u(u32 x) { u32 a = id(id(x+1)); return a*2+3; }\n", i);
    assert(n > 0 && (size_t)n < capacity - used);
    used += (size_t)n;
  }
  *bytes = used;
  return text;
}

static void many_nodes(void) {
  size_t bytes;
  char* text = generate(2000, &bytes, 0);
  struct Parser p;
  struct CompilerArenaStats nodes = {0};
  parser_init(&p, text);
  p.nodes.stats = &nodes;
  struct Ast* root = parse_program(&p);
  struct Ast* fn = root->function.next;
  for (unsigned i = 0; i < 2000; ++i, fn = fn->function.next) {
    char name[32];
    snprintf(name, sizeof(name), "fn_%u", i);
    assert(fn && !strcmp(fn->function.name,name));
    assert(fn->function.body->block.count == 2);
    assert(fn->function.parameters[0].type == TYPE_U32);
    assert(fn->function.body->block.statements[0]->var_decl.value->call.args[0]->kind == AST_CALL);
  }
  assert(!fn && nodes.blocks > 1 && nodes.allocations > 20000);
  assert(nodes.requested_bytes == nodes.allocations * sizeof(struct Ast));
  parser_dispose(&p);
  assert(!nodes.live_bytes);
  free(text);
}

static void benchmark(unsigned iterations, int large) {
  size_t bytes;
  char* text = generate(2000, &bytes, large);
  unsigned long long checksum = 0;
  clock_t start = clock();
  for (unsigned i = 0; i < iterations; ++i) {
    struct Parser p;
    parser_init(&p,text);
    struct Ast* root = parse_program(&p);
    for (struct Ast* fn = root; fn; fn = fn->function.next)
      checksum += (unsigned)fn->function.body->block.count;
    parser_dispose(&p);
  }
  double seconds = (double)(clock()-start)/CLOCKS_PER_SEC;
  printf("bytes=%zu iterations=%u checksum=%llu seconds=%.6f MiB/s=%.2f\n",bytes,iterations,checksum,seconds,
    seconds > 0 ? (double)bytes*iterations/(1024.0*1024.0*seconds) : 0.0);
  free(text);
}

int main(int argc, char** argv) {
  if (argc >= 2 && !strcmp(argv[1], "--benchmark")) {
    unsigned iterations = argc >= 3 ? (unsigned)strtoul(argv[2], NULL, 10) : 30;
    benchmark(iterations, argc >= 4 && !strcmp(argv[3], "large"));
    return 0;
  }
  small_lists();
  spilled_lists();
  many_nodes();
  puts("Parser storage and nested list tests passed");
  return 0;
}
