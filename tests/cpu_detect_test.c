#include "../include/cpu_features.h"
#include <stdio.h>

#define CHECK(condition) do { if (!(condition)) { \
  fprintf(stderr, "CPU feature test failed: %s at line %d\n", #condition, __LINE__); return 1; \
} } while (0)

int main(void) {
  struct CpuX86State s = {0};
  for (uint32_t f = 0; f < CPU_FEATURE_COUNT; ++f)
    CHECK(!cpu_x86_supports(s, f));
  s.leaf1_edx = (1u << 25) | (1u << 26);
  s.leaf1_ecx = (1u << 0) | (1u << 9) | (1u << 12) | (1u << 19) |
    (1u << 20) | (1u << 26) | (1u << 28) | (1u << 29);
  s.leaf7_ebx = (1u << 5) | (1u << 16) | (1u << 17) | (1u << 21) |
    (1u << 28) | (1u << 30) | (1u << 31);
  s.leaf7_ecx = (1u << 1) | (1u << 6) | (1u << 11) | (1u << 12) | (1u << 14);
  s.leaf7_edx = 1u << 23;
  s.leaf7_1_eax = 1u << 5;
  s.xcr0 = 0xe6;
  // CPU advertises all features but the OS has not enabled XSAVE.
  for (uint32_t f = CPU_FEATURE_AVX; f < CPU_FEATURE_NEON; ++f)
    CHECK(!cpu_x86_supports(s, f));
  for (uint32_t f = CPU_FEATURE_SSE; f <= CPU_FEATURE_SSE42; ++f)
    CHECK(cpu_x86_supports(s, f));
  s.leaf1_ecx |= 1u << 27;
  s.xcr0 = 2;
  CHECK(!cpu_x86_supports(s, CPU_FEATURE_AVX));
  s.xcr0 = 6;
  for (uint32_t f = CPU_FEATURE_AVX; f <= CPU_FEATURE_F16C; ++f)
    CHECK(cpu_x86_supports(s, f));
  for (uint32_t f = CPU_FEATURE_AVX512F; f < CPU_FEATURE_NEON; ++f)
    CHECK(!cpu_x86_supports(s, f));
  s.xcr0 = 0x66; // Missing high ZMM registers.
  CHECK(!cpu_x86_supports(s, CPU_FEATURE_AVX512F));
  s.xcr0 = 0xe6;
  for (uint32_t f = CPU_FEATURE_SSE; f < CPU_FEATURE_NEON; ++f)
    CHECK(cpu_x86_supports(s, f));
  s.leaf7_ebx &= ~(1u << 16);
  for (uint32_t f = CPU_FEATURE_AVX512F; f < CPU_FEATURE_NEON; ++f)
    CHECK(!cpu_x86_supports(s, f));
  CHECK(cpu_x86_supports(s, CPU_FEATURE_AVX2));
  s.leaf7_ebx = 0; // Missing leaf 7.
  CHECK(!cpu_x86_supports(s, CPU_FEATURE_AVX2));
  CHECK(cpu_x86_supports(s, CPU_FEATURE_AVX));
  s.leaf1_ecx &= ~(1u << 28);
  CHECK(!cpu_x86_supports(s, CPU_FEATURE_FMA));
  CHECK(!cpu_x86_supports(s, CPU_FEATURE_F16C));
  CHECK(!rt_cpu_supports(255));
#if defined(__x86_64__) || defined(_M_X64)
  CHECK(rt_cpu_supports(CPU_FEATURE_SSE2));
  CHECK(!rt_cpu_supports(CPU_FEATURE_NEON));
#if (defined(__GNUC__) || defined(__clang__)) && !defined(_MSC_VER)
  __builtin_cpu_init();
  CHECK(!!__builtin_cpu_supports("avx") == rt_cpu_supports(CPU_FEATURE_AVX));
  CHECK(!!__builtin_cpu_supports("avx2") == rt_cpu_supports(CPU_FEATURE_AVX2));
  CHECK(!!__builtin_cpu_supports("fma") == rt_cpu_supports(CPU_FEATURE_FMA));
  CHECK(!!__builtin_cpu_supports("avx512f") == rt_cpu_supports(CPU_FEATURE_AVX512F));
#endif
#endif
  return 0;
}
