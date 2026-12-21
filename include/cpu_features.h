#pragma once
#include <stdint.h>

// Stable IDs shared by the compiler and the generated program's runtime.
#define ULTIMA_CPU_FEATURES(X) \
  X(SSE) X(SSE2) X(SSE3) X(SSSE3) X(SSE41) X(SSE42) \
  X(AVX) X(AVX2) X(FMA) X(F16C) X(AVX512F) X(AVX512CD) \
  X(AVX512BW) X(AVX512DQ) X(AVX512VL) X(AVX512IFMA) \
  X(AVX512VBMI) X(AVX512VBMI2) X(AVX512VNNI) X(AVX512BITALG) \
  X(AVX512VPOPCNTDQ) X(AVX512BF16) X(AVX512FP16) \
  X(NEON) X(DOTPROD) X(FULLFP16) X(FP16FML) X(BF16) X(I8MM) X(SVE) X(SVE2)

enum UltimaCpuFeature {
#define CPU_ID(name) CPU_FEATURE_##name,
  ULTIMA_CPU_FEATURES(CPU_ID)
#undef CPU_ID
  CPU_FEATURE_COUNT
};

struct CpuX86State {
  uint32_t leaf1_ecx, leaf1_edx;
  uint32_t leaf7_ebx, leaf7_ecx, leaf7_edx, leaf7_1_eax;
  uint64_t xcr0;
};

static inline int cpu_bit(uint32_t value, unsigned bit) {
  return (value >> bit) & 1u;
}

// Pure decoder so missing CPUID leaves and disabled OS state can be tested
// without executing an unsupported instruction on the test machine.
static inline int cpu_x86_supports(struct CpuX86State s, uint32_t feature) {
  int avx = cpu_bit(s.leaf1_ecx, 26) && cpu_bit(s.leaf1_ecx, 27) &&
            cpu_bit(s.leaf1_ecx, 28) && (s.xcr0 & 6) == 6;
  int avx512 = avx && cpu_bit(s.leaf7_ebx, 16) && (s.xcr0 & 0xe6) == 0xe6;
  switch (feature) {
    case CPU_FEATURE_SSE: return cpu_bit(s.leaf1_edx, 25);
    case CPU_FEATURE_SSE2: return cpu_bit(s.leaf1_edx, 26);
    case CPU_FEATURE_SSE3: return cpu_bit(s.leaf1_ecx, 0);
    case CPU_FEATURE_SSSE3: return cpu_bit(s.leaf1_ecx, 9);
    case CPU_FEATURE_SSE41: return cpu_bit(s.leaf1_ecx, 19);
    case CPU_FEATURE_SSE42: return cpu_bit(s.leaf1_ecx, 20);
    case CPU_FEATURE_AVX: return avx;
    case CPU_FEATURE_AVX2: return avx && cpu_bit(s.leaf7_ebx, 5);
    case CPU_FEATURE_FMA: return avx && cpu_bit(s.leaf1_ecx, 12);
    case CPU_FEATURE_F16C: return avx && cpu_bit(s.leaf1_ecx, 29);
    case CPU_FEATURE_AVX512F: return avx512;
    case CPU_FEATURE_AVX512CD: return avx512 && cpu_bit(s.leaf7_ebx, 28);
    case CPU_FEATURE_AVX512BW: return avx512 && cpu_bit(s.leaf7_ebx, 30);
    case CPU_FEATURE_AVX512DQ: return avx512 && cpu_bit(s.leaf7_ebx, 17);
    case CPU_FEATURE_AVX512VL: return avx512 && cpu_bit(s.leaf7_ebx, 31);
    case CPU_FEATURE_AVX512IFMA: return avx512 && cpu_bit(s.leaf7_ebx, 21);
    case CPU_FEATURE_AVX512VBMI: return avx512 && cpu_bit(s.leaf7_ecx, 1);
    case CPU_FEATURE_AVX512VBMI2: return avx512 && cpu_bit(s.leaf7_ecx, 6);
    case CPU_FEATURE_AVX512VNNI: return avx512 && cpu_bit(s.leaf7_ecx, 11);
    case CPU_FEATURE_AVX512BITALG: return avx512 && cpu_bit(s.leaf7_ecx, 12);
    case CPU_FEATURE_AVX512VPOPCNTDQ: return avx512 && cpu_bit(s.leaf7_ecx, 14);
    case CPU_FEATURE_AVX512BF16: return avx512 && cpu_bit(s.leaf7_1_eax, 5);
    case CPU_FEATURE_AVX512FP16: return avx512 && cpu_bit(s.leaf7_edx, 23);
    default: return 0;
  }
}

int32_t rt_cpu_supports(uint32_t feature);
