#include <stdint.h>
int32_t storage_private_probe(void) { return 9; }
int32_t storage_c_probe(void) { return storage_private_probe(); }
