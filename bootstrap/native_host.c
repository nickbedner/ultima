// LLVM's native initializer helpers are inline functions, not dynamic exports.
// All target selection, module setup and emission policy live in Ultima.
#include <stdint.h>
#include <llvm-c/Target.h>

int32_t boot_host_native_target_init(void) {
    // The standalone compiler is serial; initialize once per process.
    static int32_t initialized;
    if (initialized) return 1;
    if (LLVMInitializeNativeTarget() || LLVMInitializeNativeAsmPrinter()) return 0;
    initialized = 1;
    return 1;
}
