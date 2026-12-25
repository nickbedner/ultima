#ifndef ULTIMA_MATRIX_PERSPECTIVE_H
#define ULTIMA_MATRIX_PERSPECTIVE_H

// Shared rounded arithmetic schedule for vertical FOV, positive aspect and
// positive near/far distances. A and B map positive forward distance d to
// NDC z = A + B/d. Handedness changes only the camera-space z coefficient.
#define ULTIMA_PERSPECTIVE_XY(OP, TAN, STORE) \
  OP(half_angle, MUL, fov, half) \
  TAN(tangent, half_angle) \
  OP(y_scale, DIV, one, tangent) \
  OP(x_scale, DIV, y_scale, aspect) \
  STORE(0, x_scale) \
  STORE(5, y_scale)

#define ULTIMA_PERSPECTIVE_FINITE(OP, STORE, SIGN) \
  OP(span, SUB, far_plane, near_plane) \
  OP(near_ratio, DIV, near_plane, span) \
  OP(depth_offset, MUL, delta, near_ratio) \
  OP(depth_scale, ADD, far_depth, depth_offset) \
  OP(far_ratio, DIV, far_plane, span) \
  OP(near_scaled, MUL, neg_delta, near_plane) \
  OP(depth_bias, MUL, near_scaled, far_ratio) \
  SIGN(signed_scale, depth_scale) \
  STORE(10, signed_scale) \
  STORE(14, depth_bias)

#endif
