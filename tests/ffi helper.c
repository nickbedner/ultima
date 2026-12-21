#include <stdint.h>
#include <stddef.h>

struct ffi_pair { int32_t x; int32_t y; };

int32_t ffi_sum(const int32_t* values) {
  return values[0] + values[1] + values[2];
}
void ffi_set(struct ffi_pair* p, int32_t x) { p->x = x; }
int32_t* ffi_second(int32_t* values) { return values + 1; }
void ffi_rebind(int32_t** p, int32_t* value) { *p = value; }
double ffi_mixed(float a, double b, uint64_t c) { return a + b + (double)c; }
uint64_t ffi_wide(uint64_t value) { return value; }
