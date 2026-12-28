#include "compiler_native_internal.h"
#include "compiler_thinlto.h"
#include <llvm-c/BitWriter.h>

static inline b8 emit_object_file(LLVMTargetMachineRef tm, LLVMModuleRef mod, char* obj_path) {
  char* error = NULL;
  if (LLVMTargetMachineEmitToFile(tm, mod, obj_path, LLVMObjectFile, &error)) {
    fprintf(stderr, "Emit error: %s\n", error);
    LLVMDisposeMessage(error);
    return FALSE;
  }
  return TRUE;
}

b8 native_emit(struct NativeCompilation* native, struct CompilerArena* driver,
               const char* clang_path, char* obj_path) {
  struct TargetOptions target_options = native->options;
  LLVMModuleRef mod = native->layout->mod;
  if (target_options.pgo) {
    LLVMMemoryBufferRef bitcode = LLVMWriteBitcodeToMemoryBuffer(mod);
    b8 written = bitcode && compiler_pgo_write(driver, clang_path, LLVMGetTarget(mod),
      LLVMGetBufferStart(bitcode), LLVMGetBufferSize(bitcode), obj_path,
      target_options.optimization == OPT_O3 ? "-O3" : "-O2", target_options.profile,
      target_options.lto ? (target_options.thin_lto ? "-flto=thin" : "-flto=full") : NULL);
    if (bitcode) LLVMDisposeMemoryBuffer(bitcode);
    if (!written) fprintf(stderr, "Cannot emit PGO object: %s\n", obj_path);
    return written;
  }
  if (target_options.lto) {
    b8 written;
    if (target_options.thin_lto) {
      LLVMMemoryBufferRef bitcode = LLVMWriteBitcodeToMemoryBuffer(mod);
      written = bitcode && compiler_thinlto_write(driver, clang_path, LLVMGetTarget(mod),
        LLVMGetBufferStart(bitcode), LLVMGetBufferSize(bitcode), obj_path);
      if (bitcode) LLVMDisposeMemoryBuffer(bitcode);
    } else written = LLVMWriteBitcodeToFile(mod, obj_path) == 0;
    if (!written)
      fprintf(stderr, "Cannot write %sLTO bitcode: %s\n", target_options.thin_lto ? "Thin" : "", obj_path);
    return written;
  }
  return emit_object_file(native->layout->target_machine, mod, obj_path);
}
