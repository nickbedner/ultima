#include <stdint.h>
#include <stddef.h>
union data { uint8_t first; uint64_t wide; uint8_t bytes[13]; };
struct envelope { uint8_t tag; union data payload; uint8_t tail; };
uint64_t c_union_size(void) { return sizeof(union data); }
uint64_t c_union_align(void) { return _Alignof(union data); }
uint64_t c_envelope_size(void) { return sizeof(struct envelope); }
uint64_t c_envelope_offset(void) { return offsetof(struct envelope, payload); }
void c_union_write(union data* d) { d->bytes[0] = 7; d->bytes[12] = 99; }
