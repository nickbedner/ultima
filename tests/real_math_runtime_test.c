#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "failed: %s\n", #x); return 1; } } while (0)
#define DECL_UNARY(name) float rt_math_##name##_f32(float); double rt_math_##name##_f64(double);
#define DECL_BINARY(name) float rt_math_##name##_f32(float,float); double rt_math_##name##_f64(double,double);
DECL_UNARY(sin)
DECL_UNARY(cos)
DECL_UNARY(tan)
DECL_UNARY(asin)
DECL_UNARY(acos)
DECL_UNARY(atan)
DECL_BINARY(atan2)
DECL_UNARY(exp)
DECL_UNARY(exp2)
DECL_UNARY(log)
DECL_UNARY(log2)
DECL_BINARY(pow)

int main(void) {
  volatile float f = 0.5f, fy = 1.25f;
  volatile double d = 0.5, dy = 1.25;
  CHECK(fabsf(rt_math_sin_f32(f) - sinf(f)) < 1e-6f);
  CHECK(fabs(rt_math_sin_f64(d) - sin(d)) < 1e-13);
  CHECK(fabsf(rt_math_cos_f32(f) - cosf(f)) < 1e-6f);
  CHECK(fabs(rt_math_cos_f64(d) - cos(d)) < 1e-13);
  CHECK(fabsf(rt_math_tan_f32(f) - tanf(f)) < 1e-6f);
  CHECK(fabs(rt_math_tan_f64(d) - tan(d)) < 1e-13);
  CHECK(fabsf(rt_math_asin_f32(f) - asinf(f)) < 1e-6f);
  CHECK(fabs(rt_math_asin_f64(d) - asin(d)) < 1e-13);
  CHECK(fabsf(rt_math_acos_f32(f) - acosf(f)) < 1e-6f);
  CHECK(fabs(rt_math_acos_f64(d) - acos(d)) < 1e-13);
  CHECK(fabsf(rt_math_atan_f32(f) - atanf(f)) < 1e-6f);
  CHECK(fabs(rt_math_atan_f64(d) - atan(d)) < 1e-13);
  CHECK(fabsf(rt_math_atan2_f32(f, fy) - atan2f(f, fy)) < 1e-6f);
  CHECK(fabs(rt_math_atan2_f64(d, dy) - atan2(d, dy)) < 1e-13);
  CHECK(fabsf(rt_math_exp_f32(f) - expf(f)) < 1e-6f);
  CHECK(fabs(rt_math_exp_f64(d) - exp(d)) < 1e-13);
  CHECK(fabsf(rt_math_exp2_f32(f) - exp2f(f)) < 1e-6f);
  CHECK(fabs(rt_math_exp2_f64(d) - exp2(d)) < 1e-13);
  CHECK(fabsf(rt_math_log_f32(f) - logf(f)) < 1e-6f);
  CHECK(fabs(rt_math_log_f64(d) - log(d)) < 1e-13);
  CHECK(fabsf(rt_math_log2_f32(f) - log2f(f)) < 1e-6f);
  CHECK(fabs(rt_math_log2_f64(d) - log2(d)) < 1e-13);
  CHECK(fabsf(rt_math_pow_f32(f, fy) - powf(f, fy)) < 1e-6f);
  CHECK(fabs(rt_math_pow_f64(d, dy) - pow(d, dy)) < 1e-13);
  CHECK(signbit(rt_math_sin_f32(-0.0f)));
  CHECK(signbit(rt_math_atan2_f64(-0.0, -1.0)));
  CHECK(isnan(rt_math_log_f64(-1.0)));
  CHECK(isinf(rt_math_log2_f32(0.0f)) && signbit(rt_math_log2_f32(0.0f)));
  CHECK(rt_math_pow_f64(2.0, 3.0) == 8.0);
  return 0;
}
