#ifndef ULTIMA_MATRIX_INVERSE_H
#define ULTIMA_MATRIX_INVERSE_H

// Column-major adjugate schedules. OP declares a rounded binary temporary;
// NEG declares its sign-flipped operand; STORE writes an adjugate lane.
// Reuse common minors and preserve identical evaluator/backend ordering.
#define ULTIMA_ADJ2(OP, NEG, STORE) \
  STORE(0, v[3]) \
  NEG(a0, v[1]) \
  STORE(1, a0) \
  NEG(a1, v[2]) \
  STORE(2, a1) \
  STORE(3, v[0])

#define ULTIMA_ADJ3(OP, NEG, STORE) \
  OP(a0, MUL, v[4], v[8]) \
  OP(a1, MUL, v[7], v[5]) \
  OP(a2, SUB, a0, a1) \
  STORE(0, a2) \
  OP(a3, MUL, v[1], v[8]) \
  OP(a4, MUL, v[7], v[2]) \
  OP(a5, SUB, a3, a4) \
  NEG(a6, a5) \
  STORE(1, a6) \
  OP(a7, MUL, v[1], v[5]) \
  OP(a8, MUL, v[4], v[2]) \
  OP(a9, SUB, a7, a8) \
  STORE(2, a9) \
  OP(a10, MUL, v[3], v[8]) \
  OP(a11, MUL, v[6], v[5]) \
  OP(a12, SUB, a10, a11) \
  NEG(a13, a12) \
  STORE(3, a13) \
  OP(a14, MUL, v[0], v[8]) \
  OP(a15, MUL, v[6], v[2]) \
  OP(a16, SUB, a14, a15) \
  STORE(4, a16) \
  OP(a17, MUL, v[0], v[5]) \
  OP(a18, MUL, v[3], v[2]) \
  OP(a19, SUB, a17, a18) \
  NEG(a20, a19) \
  STORE(5, a20) \
  OP(a21, MUL, v[3], v[7]) \
  OP(a22, MUL, v[6], v[4]) \
  OP(a23, SUB, a21, a22) \
  STORE(6, a23) \
  OP(a24, MUL, v[0], v[7]) \
  OP(a25, MUL, v[6], v[1]) \
  OP(a26, SUB, a24, a25) \
  NEG(a27, a26) \
  STORE(7, a27) \
  OP(a28, MUL, v[0], v[4]) \
  OP(a29, MUL, v[3], v[1]) \
  OP(a30, SUB, a28, a29) \
  STORE(8, a30)

#define ULTIMA_ADJ4(OP, NEG, STORE) \
  OP(a0, MUL, v[10], v[15]) \
  OP(a1, MUL, v[14], v[11]) \
  OP(a2, SUB, a0, a1) \
  OP(a3, MUL, v[5], a2) \
  OP(a4, MUL, v[6], v[15]) \
  OP(a5, MUL, v[14], v[7]) \
  OP(a6, SUB, a4, a5) \
  OP(a7, MUL, v[9], a6) \
  OP(a8, MUL, v[6], v[11]) \
  OP(a9, MUL, v[10], v[7]) \
  OP(a10, SUB, a8, a9) \
  OP(a11, MUL, v[13], a10) \
  OP(a12, SUB, a3, a7) \
  OP(a13, ADD, a12, a11) \
  STORE(0, a13) \
  OP(a14, MUL, v[1], a2) \
  OP(a15, MUL, v[2], v[15]) \
  OP(a16, MUL, v[14], v[3]) \
  OP(a17, SUB, a15, a16) \
  OP(a18, MUL, v[9], a17) \
  OP(a19, MUL, v[2], v[11]) \
  OP(a20, MUL, v[10], v[3]) \
  OP(a21, SUB, a19, a20) \
  OP(a22, MUL, v[13], a21) \
  OP(a23, SUB, a14, a18) \
  OP(a24, ADD, a23, a22) \
  NEG(a25, a24) \
  STORE(1, a25) \
  OP(a26, MUL, v[1], a6) \
  OP(a27, MUL, v[5], a17) \
  OP(a28, MUL, v[2], v[7]) \
  OP(a29, MUL, v[6], v[3]) \
  OP(a30, SUB, a28, a29) \
  OP(a31, MUL, v[13], a30) \
  OP(a32, SUB, a26, a27) \
  OP(a33, ADD, a32, a31) \
  STORE(2, a33) \
  OP(a34, MUL, v[1], a10) \
  OP(a35, MUL, v[5], a21) \
  OP(a36, MUL, v[9], a30) \
  OP(a37, SUB, a34, a35) \
  OP(a38, ADD, a37, a36) \
  NEG(a39, a38) \
  STORE(3, a39) \
  OP(a40, MUL, v[4], a2) \
  OP(a41, MUL, v[8], a6) \
  OP(a42, MUL, v[12], a10) \
  OP(a43, SUB, a40, a41) \
  OP(a44, ADD, a43, a42) \
  NEG(a45, a44) \
  STORE(4, a45) \
  OP(a46, MUL, v[0], a2) \
  OP(a47, MUL, v[8], a17) \
  OP(a48, MUL, v[12], a21) \
  OP(a49, SUB, a46, a47) \
  OP(a50, ADD, a49, a48) \
  STORE(5, a50) \
  OP(a51, MUL, v[0], a6) \
  OP(a52, MUL, v[4], a17) \
  OP(a53, MUL, v[12], a30) \
  OP(a54, SUB, a51, a52) \
  OP(a55, ADD, a54, a53) \
  NEG(a56, a55) \
  STORE(6, a56) \
  OP(a57, MUL, v[0], a10) \
  OP(a58, MUL, v[4], a21) \
  OP(a59, MUL, v[8], a30) \
  OP(a60, SUB, a57, a58) \
  OP(a61, ADD, a60, a59) \
  STORE(7, a61) \
  OP(a62, MUL, v[9], v[15]) \
  OP(a63, MUL, v[13], v[11]) \
  OP(a64, SUB, a62, a63) \
  OP(a65, MUL, v[4], a64) \
  OP(a66, MUL, v[5], v[15]) \
  OP(a67, MUL, v[13], v[7]) \
  OP(a68, SUB, a66, a67) \
  OP(a69, MUL, v[8], a68) \
  OP(a70, MUL, v[5], v[11]) \
  OP(a71, MUL, v[9], v[7]) \
  OP(a72, SUB, a70, a71) \
  OP(a73, MUL, v[12], a72) \
  OP(a74, SUB, a65, a69) \
  OP(a75, ADD, a74, a73) \
  STORE(8, a75) \
  OP(a76, MUL, v[0], a64) \
  OP(a77, MUL, v[1], v[15]) \
  OP(a78, MUL, v[13], v[3]) \
  OP(a79, SUB, a77, a78) \
  OP(a80, MUL, v[8], a79) \
  OP(a81, MUL, v[1], v[11]) \
  OP(a82, MUL, v[9], v[3]) \
  OP(a83, SUB, a81, a82) \
  OP(a84, MUL, v[12], a83) \
  OP(a85, SUB, a76, a80) \
  OP(a86, ADD, a85, a84) \
  NEG(a87, a86) \
  STORE(9, a87) \
  OP(a88, MUL, v[0], a68) \
  OP(a89, MUL, v[4], a79) \
  OP(a90, MUL, v[1], v[7]) \
  OP(a91, MUL, v[5], v[3]) \
  OP(a92, SUB, a90, a91) \
  OP(a93, MUL, v[12], a92) \
  OP(a94, SUB, a88, a89) \
  OP(a95, ADD, a94, a93) \
  STORE(10, a95) \
  OP(a96, MUL, v[0], a72) \
  OP(a97, MUL, v[4], a83) \
  OP(a98, MUL, v[8], a92) \
  OP(a99, SUB, a96, a97) \
  OP(a100, ADD, a99, a98) \
  NEG(a101, a100) \
  STORE(11, a101) \
  OP(a102, MUL, v[9], v[14]) \
  OP(a103, MUL, v[13], v[10]) \
  OP(a104, SUB, a102, a103) \
  OP(a105, MUL, v[4], a104) \
  OP(a106, MUL, v[5], v[14]) \
  OP(a107, MUL, v[13], v[6]) \
  OP(a108, SUB, a106, a107) \
  OP(a109, MUL, v[8], a108) \
  OP(a110, MUL, v[5], v[10]) \
  OP(a111, MUL, v[9], v[6]) \
  OP(a112, SUB, a110, a111) \
  OP(a113, MUL, v[12], a112) \
  OP(a114, SUB, a105, a109) \
  OP(a115, ADD, a114, a113) \
  NEG(a116, a115) \
  STORE(12, a116) \
  OP(a117, MUL, v[0], a104) \
  OP(a118, MUL, v[1], v[14]) \
  OP(a119, MUL, v[13], v[2]) \
  OP(a120, SUB, a118, a119) \
  OP(a121, MUL, v[8], a120) \
  OP(a122, MUL, v[1], v[10]) \
  OP(a123, MUL, v[9], v[2]) \
  OP(a124, SUB, a122, a123) \
  OP(a125, MUL, v[12], a124) \
  OP(a126, SUB, a117, a121) \
  OP(a127, ADD, a126, a125) \
  STORE(13, a127) \
  OP(a128, MUL, v[0], a108) \
  OP(a129, MUL, v[4], a120) \
  OP(a130, MUL, v[1], v[6]) \
  OP(a131, MUL, v[5], v[2]) \
  OP(a132, SUB, a130, a131) \
  OP(a133, MUL, v[12], a132) \
  OP(a134, SUB, a128, a129) \
  OP(a135, ADD, a134, a133) \
  NEG(a136, a135) \
  STORE(14, a136) \
  OP(a137, MUL, v[0], a112) \
  OP(a138, MUL, v[4], a124) \
  OP(a139, MUL, v[8], a132) \
  OP(a140, SUB, a137, a138) \
  OP(a141, ADD, a140, a139) \
  STORE(15, a141)

#endif
