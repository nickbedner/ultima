#pragma once
#include "ultima_base.h"
#include <string.h>

static inline b8 target_name_char(char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
         (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
}

static inline b8 target_cpu_valid(const char* cpu) {
  if (!*cpu || *cpu == '-') return FALSE;
  for (; *cpu; cpu++) if (!target_name_char(*cpu)) return FALSE;
  return TRUE;
}

static inline b8 target_features_valid(const char* features) {
  for (;;) {
    if (*features != '+' && *features != '-') return FALSE;
    features++;
    if (!target_name_char(*features) || *features == '-') return FALSE;
    while (target_name_char(*features)) features++;
    if (!*features) return TRUE;
    if (*features++ != ',') return FALSE;
  }
}

// These are instruction-set profiles, not arbitrary LLVM tuning knobs.
static inline b8 target_feature_in_list(const char* name, size_t length, const char* const* list) {
  for (; *list; list++)
    if (strlen(*list) == length && strncmp(name, *list, length) == 0) return TRUE;
  return FALSE;
}

// Return the first unsupported flag, or NULL. Syntax must already be validated.
static inline const char* target_unsupported_feature(const char* features, b8 x64, b8 arm64) {
  const char* const x86_simd[] = {
    "sse", "sse2", "sse3", "ssse3", "sse4.1", "sse4.2", "avx", "avx2", "fma", "f16c",
    "avx512f", "avx512cd", "avx512bw", "avx512dq", "avx512vl", "avx512ifma", "avx512vbmi",
    "avx512vbmi2", "avx512vnni", "avx512bitalg", "avx512vpopcntdq", "avx512bf16", "avx512fp16", NULL
  };
  const char* const arm_simd[] = {"neon", "dotprod", "fullfp16", "fp16fml", "bf16", "i8mm", "sve", "sve2", NULL};
  for (const char* flag = features; *flag;) {
    const char* name = flag + 1;
    size_t length = strcspn(name, ",");
    b8 supported = x64 ? target_feature_in_list(name, length, x86_simd) :
                   arm64 ? target_feature_in_list(name, length, arm_simd) : FALSE;
    // Disabling mandatory baseline features can invalidate the native ABI.
    b8 baseline = (x64 && ((length == 3 && strncmp(name, "sse", 3) == 0) ||
                           (length == 4 && strncmp(name, "sse2", 4) == 0))) ||
                  (arm64 && length == 4 && strncmp(name, "neon", 4) == 0);
    if (!supported || (*flag == '-' && baseline)) {
      return flag;
    }
    flag = name + length;
    if (*flag) flag++;
  }
  return NULL;
}
