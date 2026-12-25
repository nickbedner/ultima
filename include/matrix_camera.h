#ifndef ULTIMA_MATRIX_CAMERA_H
#define ULTIMA_MATRIX_CAMERA_H

// a-b is the camera's Z direction (eye-target for RH, target-eye for LH).
// e = eye, u = up. Rows are right, corrected up, and camera Z.
// Shared rounded operation order for compile-time and LLVM evaluation.
#define ULTIMA_CAMERA(OP, ROOT, NEG, STORE) \
  OP(dx, SUB, ax, bx) \
  OP(dy, SUB, ay, by) \
  OP(dz, SUB, az, bz) \
  OP(fsqx, MUL, dx, dx) \
  OP(fsqy, MUL, dy, dy) \
  OP(fsqz, MUL, dz, dz) \
  OP(fsqxy, ADD, fsqx, fsqy) \
  OP(fsq, ADD, fsqxy, fsqz) \
  ROOT(flen, fsq) \
  OP(fx, DIV, dx, flen) \
  OP(fy, DIV, dy, flen) \
  OP(fz, DIV, dz, flen) \
  OP(sxl, MUL, uy, fz) \
  OP(sxr, MUL, uz, fy) \
  OP(sx, SUB, sxl, sxr) \
  OP(syl, MUL, uz, fx) \
  OP(syr, MUL, ux, fz) \
  OP(sy, SUB, syl, syr) \
  OP(szl, MUL, ux, fy) \
  OP(szr, MUL, uy, fx) \
  OP(sz, SUB, szl, szr) \
  OP(rsqx, MUL, sx, sx) \
  OP(rsqy, MUL, sy, sy) \
  OP(rsqz, MUL, sz, sz) \
  OP(rsqxy, ADD, rsqx, rsqy) \
  OP(rsq, ADD, rsqxy, rsqz) \
  ROOT(rlen, rsq) \
  OP(rx, DIV, sx, rlen) \
  OP(ry, DIV, sy, rlen) \
  OP(rz, DIV, sz, rlen) \
  OP(txl, MUL, fy, rz) \
  OP(txr, MUL, fz, ry) \
  OP(tx, SUB, txl, txr) \
  OP(tyl, MUL, fz, rx) \
  OP(tyr, MUL, fx, rz) \
  OP(ty, SUB, tyl, tyr) \
  OP(tzl, MUL, fx, ry) \
  OP(tzr, MUL, fy, rx) \
  OP(tz, SUB, tzl, tzr) \
  OP(rdotx, MUL, rx, ex) \
  OP(rdoty, MUL, ry, ey) \
  OP(rdotz, MUL, rz, ez) \
  OP(rdotxy, ADD, rdotx, rdoty) \
  OP(rdot, ADD, rdotxy, rdotz) \
  NEG(roffset, rdot) \
  OP(tdotx, MUL, tx, ex) \
  OP(tdoty, MUL, ty, ey) \
  OP(tdotz, MUL, tz, ez) \
  OP(tdotxy, ADD, tdotx, tdoty) \
  OP(tdot, ADD, tdotxy, tdotz) \
  NEG(toffset, tdot) \
  OP(fdotx, MUL, fx, ex) \
  OP(fdoty, MUL, fy, ey) \
  OP(fdotz, MUL, fz, ez) \
  OP(fdotxy, ADD, fdotx, fdoty) \
  OP(fdot, ADD, fdotxy, fdotz) \
  NEG(foffset, fdot) \
  STORE(0, rx) \
  STORE(1, tx) \
  STORE(2, fx) \
  STORE(4, ry) \
  STORE(5, ty) \
  STORE(6, fy) \
  STORE(8, rz) \
  STORE(9, tz) \
  STORE(10, fz) \
  STORE(12, roffset) \
  STORE(13, toffset) \
  STORE(14, foffset)

#endif
