# Compiler distribution

The production compiler (`Ultima`) and multi-unit driver (`UltimaBuild`) can
be built in relocatable mode using `-DULTIMA_PORTABLE_TOOLCHAIN=ON` at CMake
configure time. Ordinary development builds retain their configured paths.
This option is the basis of the standalone distribution, not an installer.

The distribution uses this directory layout (add `.exe` on Windows):

```text
ultima/
  bin/
    Ultima
    UltimaBuild
    clang
  lib/
    ultima/
      ultima-runtime.obj
      src/runtime.c
      include/ultima_base.h
      include/cpu_features.h
    clang/                 # Clang resource directory, with version subdirectory
```

The compiler and driver resolve the paths from the running executable, not
from the shell's current directory or the path used to invoke the program.
They do not fall back to paths on the build machine in portable mode. The
existing `UltimaBuild --compiler` override remains available. Native object
emission and checking do not require invoking Clang unless the selected
compilation mode needs it. The runtime source is retained for
`--runtime-source`; normal executable linking uses the runtime object.

The portable build is staged by the UltimaToolchain CMake install component.
The dependency bundler then adds LLVM shared libraries, Clang resources and
LLD; the archive builder verifies extraction and runs native compiler smoke
tests. See [compiler installation](compiler-installation.md) for the complete
release workflow and system SDK requirements. The portable option alone does
not create a complete archive or publish a release. The VS Code extension
is independent of compiler releases.
