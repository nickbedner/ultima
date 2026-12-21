#include <stdint.h>
typedef int32_t (*operation)(int32_t, int32_t);
int32_t native_add(int32_t a, int32_t b) { return a + b; }
int32_t invoke(operation op, int32_t a, int32_t b) { return op(a, b); }
operation get_native(void) { return native_add; }
