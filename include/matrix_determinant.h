#ifndef ULTIMA_MATRIX_DETERMINANT_H
#define ULTIMA_MATRIX_DETERMINANT_H

// Fixed-size column-major determinant schedules. OP declares a temporary
// and evaluates one rounded floating-point operation; FINISH consumes it.
// The 4x4 schedule expands along the first two rows using paired 2x2 minors.
#define ULTIMA_DET2(OP, FINISH) \
  OP(t0, MUL, v[0], v[3]) \
  OP(t1, MUL, v[2], v[1]) \
  OP(t2, SUB, t0, t1) \
  FINISH(t2)

#define ULTIMA_DET3(OP, FINISH) \
  OP(t0, MUL, v[4], v[8]) \
  OP(t1, MUL, v[7], v[5]) \
  OP(t2, SUB, t0, t1) \
  OP(t3, MUL, v[0], t2) \
  OP(t4, MUL, v[1], v[8]) \
  OP(t5, MUL, v[7], v[2]) \
  OP(t6, SUB, t4, t5) \
  OP(t7, MUL, v[3], t6) \
  OP(t8, MUL, v[1], v[5]) \
  OP(t9, MUL, v[4], v[2]) \
  OP(t10, SUB, t8, t9) \
  OP(t11, MUL, v[6], t10) \
  OP(t12, SUB, t3, t7) \
  OP(t13, ADD, t12, t11) \
  FINISH(t13)

#define ULTIMA_DET4(OP, FINISH) \
  OP(t0, MUL, v[0], v[5]) \
  OP(t1, MUL, v[4], v[1]) \
  OP(t2, SUB, t0, t1) \
  OP(t3, MUL, v[10], v[15]) \
  OP(t4, MUL, v[14], v[11]) \
  OP(t5, SUB, t3, t4) \
  OP(t6, MUL, t2, t5) \
  OP(t7, MUL, v[0], v[9]) \
  OP(t8, MUL, v[8], v[1]) \
  OP(t9, SUB, t7, t8) \
  OP(t10, MUL, v[6], v[15]) \
  OP(t11, MUL, v[14], v[7]) \
  OP(t12, SUB, t10, t11) \
  OP(t13, MUL, t9, t12) \
  OP(t14, MUL, v[0], v[13]) \
  OP(t15, MUL, v[12], v[1]) \
  OP(t16, SUB, t14, t15) \
  OP(t17, MUL, v[6], v[11]) \
  OP(t18, MUL, v[10], v[7]) \
  OP(t19, SUB, t17, t18) \
  OP(t20, MUL, t16, t19) \
  OP(t21, MUL, v[4], v[9]) \
  OP(t22, MUL, v[8], v[5]) \
  OP(t23, SUB, t21, t22) \
  OP(t24, MUL, v[2], v[15]) \
  OP(t25, MUL, v[14], v[3]) \
  OP(t26, SUB, t24, t25) \
  OP(t27, MUL, t23, t26) \
  OP(t28, MUL, v[4], v[13]) \
  OP(t29, MUL, v[12], v[5]) \
  OP(t30, SUB, t28, t29) \
  OP(t31, MUL, v[2], v[11]) \
  OP(t32, MUL, v[10], v[3]) \
  OP(t33, SUB, t31, t32) \
  OP(t34, MUL, t30, t33) \
  OP(t35, MUL, v[8], v[13]) \
  OP(t36, MUL, v[12], v[9]) \
  OP(t37, SUB, t35, t36) \
  OP(t38, MUL, v[2], v[7]) \
  OP(t39, MUL, v[6], v[3]) \
  OP(t40, SUB, t38, t39) \
  OP(t41, MUL, t37, t40) \
  OP(t42, SUB, t6, t13) \
  OP(t43, ADD, t42, t20) \
  OP(t44, ADD, t43, t27) \
  OP(t45, SUB, t44, t34) \
  OP(t46, ADD, t45, t41) \
  FINISH(t46)

#endif
