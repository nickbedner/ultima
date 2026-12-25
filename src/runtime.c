#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "../include/ultima_base.h"

// Stable scalar C ABI for the portable real-math lowering. No target-specific
// vector library or fast-math semantics are required.
#define RT_REAL_UNARY(name) \
  r32 rt_math_##name##_f32(r32 x) { return name##f(x); } \
  r64 rt_math_##name##_f64(r64 x) { return name(x); }
#define RT_REAL_BINARY(name) \
  r32 rt_math_##name##_f32(r32 x, r32 y) { return name##f(x, y); } \
  r64 rt_math_##name##_f64(r64 x, r64 y) { return name(x, y); }
RT_REAL_UNARY(sin)
RT_REAL_UNARY(cos)
RT_REAL_UNARY(tan)
RT_REAL_UNARY(asin)
RT_REAL_UNARY(acos)
RT_REAL_UNARY(atan)
RT_REAL_UNARY(exp)
RT_REAL_UNARY(exp2)
RT_REAL_UNARY(log)
RT_REAL_UNARY(log2)
RT_REAL_BINARY(atan2)
RT_REAL_BINARY(pow)
#undef RT_REAL_UNARY
#undef RT_REAL_BINARY

void rt_print_i32(i32 value) {
  printf("%" PRId32 "\n", value);
}

void rt_print_i64(i64 value) {
  printf("%" PRId64 "\n", value);
}

void rt_print_u64(u64 value) {
  printf("%" PRIu64 "\n", value);
}

void rt_print_r32(r32 value) {
  printf("%.9g\n", (double)value);
}

void rt_print_r64(r64 value) {
  printf("%.17g\n", value);
}

void rt_print_char(i32 value) {
  putchar((unsigned char)value);
  putchar('\n');
}

void rt_print_str(const char* value) {
  puts(value);
}

void rt_print_bool(i32 value) {
  puts(value ? "true" : "false");
}

// Called from generated code when a signed division or remainder is invalid.
// Exit before execution reaches LLVM sdiv/srem, which otherwise has undefined behavior.
void rt_arithmetic_error(i32 reason) {
  if (reason == 1)
    fputs("runtime error: division by zero\n", stderr);
  else if (reason == 2)
    fputs("runtime error: signed division overflow\n", stderr);
  else if (reason == 4)
    fputs("runtime error: shift count out of range\n", stderr);
  else if (reason == 5)
    fputs("runtime error: unmatched value in exhaustive enum switch\n", stderr);
  else
    fputs("runtime error: floating-point cast out of range\n", stderr);
  exit(1);
}

// Never return: generated bounds checks end in unreachable after this call.
void rt_bounds_error(i64 index, i64 length) {
  fprintf(stderr, "runtime error: array index out of bounds (index %" PRId64 ", length %" PRId64 ")\n",
          index, length);
  exit(1);
}

#include "../include/cpu_features.h"

#if defined(__x86_64__) || defined(_M_X64)
#if defined(_MSC_VER)
#include <intrin.h>
#else
#include <cpuid.h>
#endif

static void cpu_cpuid(uint32_t leaf, uint32_t subleaf, uint32_t out[4]) {
#if defined(_MSC_VER)
  int regs[4];
  __cpuidex(regs, (int)leaf, (int)subleaf);
  for (int i = 0; i < 4; i++) out[i] = (uint32_t)regs[i];
#else
  __cpuid_count(leaf, subleaf, out[0], out[1], out[2], out[3]);
#endif
}

static uint64_t cpu_xgetbv(void) {
#if defined(_MSC_VER) && !defined(__clang__)
  return _xgetbv(0);
#else
  uint32_t lo, hi;
  __asm__ volatile("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0));
  return ((uint64_t)hi << 32) | lo;
#endif
}

int32_t rt_cpu_supports(uint32_t feature) {
  if (feature >= CPU_FEATURE_NEON) return 0;
  struct CpuX86State s = {0};
  uint32_t regs[4];
  cpu_cpuid(0, 0, regs);
  uint32_t max_leaf = regs[0];
  if (max_leaf >= 1) {
    cpu_cpuid(1, 0, regs);
    s.leaf1_ecx = regs[2]; s.leaf1_edx = regs[3];
    // XGETBV itself is only legal after OSXSAVE has been enabled.
    if (cpu_bit(s.leaf1_ecx, 26) && cpu_bit(s.leaf1_ecx, 27)) s.xcr0 = cpu_xgetbv();
  }
  if (max_leaf >= 7) {
    cpu_cpuid(7, 0, regs);
    uint32_t max_subleaf = regs[0];
    s.leaf7_ebx = regs[1]; s.leaf7_ecx = regs[2]; s.leaf7_edx = regs[3];
    if (max_subleaf >= 1) {
      cpu_cpuid(7, 1, regs);
      s.leaf7_1_eax = regs[0];
    }
  }
  return cpu_x86_supports(s, feature);
}
#elif defined(__aarch64__) || defined(_M_ARM64)
#if defined(__linux__)
#include <sys/auxv.h>
#include <asm/hwcap.h>
#endif
int32_t rt_cpu_supports(uint32_t feature) {
#if defined(__linux__)
  unsigned long hw = getauxval(AT_HWCAP);
  unsigned long hw2 = getauxval(AT_HWCAP2);
  switch (feature) {
#ifdef HWCAP_ASIMD
    case CPU_FEATURE_NEON: return !!(hw & HWCAP_ASIMD);
#endif
#ifdef HWCAP_ASIMDDP
    case CPU_FEATURE_DOTPROD: return !!(hw & HWCAP_ASIMDDP);
#endif
#if defined(HWCAP_FPHP) && defined(HWCAP_ASIMDHP)
    case CPU_FEATURE_FULLFP16: return (hw & (HWCAP_FPHP | HWCAP_ASIMDHP)) == (HWCAP_FPHP | HWCAP_ASIMDHP);
#endif
#ifdef HWCAP_ASIMDFHM
    case CPU_FEATURE_FP16FML: return !!(hw & HWCAP_ASIMDFHM);
#endif
#ifdef HWCAP2_BF16
    case CPU_FEATURE_BF16: return !!(hw2 & HWCAP2_BF16);
#endif
#ifdef HWCAP2_I8MM
    case CPU_FEATURE_I8MM: return !!(hw2 & HWCAP2_I8MM);
#endif
#ifdef HWCAP_SVE
    case CPU_FEATURE_SVE: return !!(hw & HWCAP_SVE);
#endif
#if defined(HWCAP_SVE) && defined(HWCAP2_SVE2)
    case CPU_FEATURE_SVE2: return !!(hw & HWCAP_SVE) && !!(hw2 & HWCAP2_SVE2);
#endif
    default: return 0;
  }
#elif defined(_WIN32) || defined(__APPLE__)
  // Advanced SIMD is baseline on these native ARM64 platforms.
  return feature == CPU_FEATURE_NEON;
#else
  (void)feature;
  return 0;
#endif
}
#else
int32_t rt_cpu_supports(uint32_t feature) {
  (void)feature;
  return 0;
}
#endif
