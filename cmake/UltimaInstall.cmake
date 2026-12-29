# The portable driver uses these fixed paths relative to bin/. Keep the
# package layout independent of host-specific GNUInstallDirs defaults.
# LLVM dependencies are assembled separately by tools/bundle_compiler_dependencies.py.
get_filename_component(ultima_install_source "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)

install(TARGETS Ultima UltimaBuild
        RUNTIME DESTINATION bin COMPONENT UltimaToolchain)
install(FILES "${ultima_runtime_object}"
        DESTINATION lib/ultima COMPONENT UltimaToolchain)
install(FILES "${ultima_install_source}/src/runtime.c"
        DESTINATION lib/ultima/src COMPONENT UltimaToolchain)
install(FILES
        "${ultima_install_source}/include/ultima_base.h"
        "${ultima_install_source}/include/cpu_features.h"
        DESTINATION lib/ultima/include COMPONENT UltimaToolchain)

# Preserve the source library's layout, including native interoperability
# sources and compatibility headers. Do not install build or editor files.
install(FILES
        "${ultima_install_source}/lib/camera_math.hult"
        "${ultima_install_source}/lib/math.hult"
        "${ultima_install_source}/lib/math_canonical.hult"
        "${ultima_install_source}/lib/math_legacy.hult"
        "${ultima_install_source}/lib/matrix_algorithms.hult"
        "${ultima_install_source}/lib/matrix_camera.hult"
        "${ultima_install_source}/lib/matrix_compat.hult"
        "${ultima_install_source}/lib/matrix_math.hult"
        "${ultima_install_source}/lib/matrix_types.hult"
        "${ultima_install_source}/lib/memory.c"
        "${ultima_install_source}/lib/memory.h"
        "${ultima_install_source}/lib/thread.c"
        "${ultima_install_source}/lib/thread.h"
        "${ultima_install_source}/lib/thread.hult"
        "${ultima_install_source}/lib/vector_aliases.hult"
        "${ultima_install_source}/lib/vector_geometry.hult"
        "${ultima_install_source}/lib/vector_math.hult"
        DESTINATION lib/ultima/lib COMPONENT UltimaToolchain)
install(FILES "${ultima_install_source}/LICENSE"
        DESTINATION . COMPONENT UltimaToolchain)
install(FILES "${ultima_install_source}/docs/compiler-installation.md"
        DESTINATION share/doc/ultima COMPONENT UltimaToolchain)
install(FILES "${ultima_install_source}/examples/release_hello.ult"
        DESTINATION share/doc/ultima RENAME hello.ult COMPONENT UltimaToolchain)
unset(ultima_install_source)
