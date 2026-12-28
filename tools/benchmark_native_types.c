// Measure native type lowering only, not LLVM instruction generation or linking.
#include "compiler_native_internal.h"
#include <time.h>

int main(int argc, char** argv) {
  const enum TypeKind scalars[] = {TYPE_I32, TYPE_U32, TYPE_I64, TYPE_U64,
    TYPE_I8, TYPE_U8, TYPE_I16, TYPE_U16, TYPE_R32, TYPE_R64, TYPE_BOOL, TYPE_STR};
  enum TypeKind types[12];
  int mode = argc > 1 ? atoi(argv[1]) : 0;
  unsigned iterations = argc > 2 ? (unsigned)strtoul(argv[2], NULL, 10) : 1000000;
  if (mode < 0 || mode > 2 || !iterations)
    return 1;
  struct Codegen cg = {0};
  cg.context = LLVMContextCreate();
  cg.i1 = LLVMInt1TypeInContext(cg.context);
  cg.i32 = LLVMInt32TypeInContext(cg.context);
  cg.i64 = LLVMInt64TypeInContext(cg.context);
  for (unsigned i = 0; i < 12; i++) {
    types[i] = scalars[i];
    if (mode == 1 && i < 8)
      types[i] = i % 2 ? type_enum(i + 2, scalars[i]) : type_distinct(i, scalars[i]);
    if (mode == 2)
      types[i] = i < 10 ? type_vector(scalars[i], 4) : type_mask(i == 10 ? 8 : 16);
  }
  LLVMTypeRef expected[12];
  for (unsigned i = 0; i < 12; i++) {
    expected[i] = codegen_type(&cg, types[i]);
    if (!expected[i]) return 1;
  }
  clock_t start = clock();
  for (unsigned i = 0; i < iterations; i++) {
    for (unsigned j = 0; j < 12; j++) {
      if (codegen_type(&cg, types[j]) != expected[j])
        return 1;
    }
  }
  double elapsed = (double)(clock() - start) * 1000.0 / CLOCKS_PER_SEC;
  printf("mode=%d calls=%llu cpu_ms=%.3f\n", mode, (unsigned long long)iterations * 12, elapsed);
  LLVMContextDispose(cg.context);
  return 0;
}
