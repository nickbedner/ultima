#ifndef ULTIMA_MATRIX_ROTATION_H
#define ULTIMA_MATRIX_ROTATION_H

// Right-handed Rodrigues rotation with a caller-provided unit axis.
// Shared rounded arithmetic schedule for compile-time and LLVM evaluation.
#define ULTIMA_ROTATION(OP, STORE) \
  OP(t, SUB, one, co) \
  OP(tx, MUL, t, x) \
  OP(sx, MUL, si, x) \
  OP(dx, MUL, tx, x) \
  OP(rxx, ADD, co, dx) \
  OP(ty, MUL, t, y) \
  OP(sy, MUL, si, y) \
  OP(dy, MUL, ty, y) \
  OP(ryy, ADD, co, dy) \
  OP(tz, MUL, t, z) \
  OP(sz, MUL, si, z) \
  OP(dz, MUL, tz, z) \
  OP(rzz, ADD, co, dz) \
  OP(pxy, MUL, tx, y) \
  OP(rxy, SUB, pxy, sz) \
  OP(ryx, ADD, pxy, sz) \
  OP(pxz, MUL, tx, z) \
  OP(rxz, ADD, pxz, sy) \
  OP(rzx, SUB, pxz, sy) \
  OP(pyz, MUL, ty, z) \
  OP(ryz, SUB, pyz, sx) \
  OP(rzy, ADD, pyz, sx) \
  STORE(0, rxx) \
  STORE(1, ryx) \
  STORE(2, rzx) \
  STORE(4, rxy) \
  STORE(5, ryy) \
  STORE(6, rzy) \
  STORE(8, rxz) \
  STORE(9, ryz) \
  STORE(10, rzz)

#endif
