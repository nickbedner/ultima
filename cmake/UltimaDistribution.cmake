# Keep build-tree tools working with their original RPATH. Only the installed
# compiler uses the package-relative lookup; the bundle builder handles the
# redistributable libraries and Clang's own load commands separately.
if(APPLE)
  set_target_properties(Ultima UltimaBuild PROPERTIES
    INSTALL_RPATH "@loader_path/../lib" INSTALL_RPATH_USE_LINK_PATH FALSE)
elseif(UNIX)
  set_target_properties(Ultima UltimaBuild PROPERTIES
    INSTALL_RPATH "$ORIGIN/../lib" INSTALL_RPATH_USE_LINK_PATH FALSE)
endif()

# Prefer the Clang belonging to the selected LLVM package (Apple Clang may
# otherwise have a different LLVM version). Allow explicit native override.
set(ultima_distribution_clang "${LLVM_TOOLS_BINARY_DIR}/clang${CMAKE_EXECUTABLE_SUFFIX}")
if(NOT EXISTS "${ultima_distribution_clang}")
  set(ultima_distribution_clang "${CMAKE_C_COMPILER}")
endif()
set(ULTIMA_DISTRIBUTION_CLANG "${ultima_distribution_clang}" CACHE FILEPATH
  "Clang executable matching the LLVM-C library for distribution")
get_filename_component(ultima_distribution_tools "${ULTIMA_DISTRIBUTION_CLANG}" DIRECTORY)
if(IS_DIRECTORY "${LLVM_TOOLS_BINARY_DIR}")
  set(ultima_distribution_tools "${LLVM_TOOLS_BINARY_DIR}")
endif()
# Internal build metadata, never installed. Preserve the exact configuration's
# compiler and DLL/shared-library locations without searching the host PATH.
if(ultima_llvm_static)
  # The archive is provenance metadata, not a runtime dependency to ship.
  set(ultima_distribution_llvm "static:$<TARGET_FILE:LLVMCore>")
else()
  set(ultima_distribution_llvm "$<TARGET_FILE:LLVM-C>")
endif()
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/ultima-distribution-$<CONFIG>.txt"
  CONTENT "$<TARGET_FILE:Ultima>\n$<TARGET_FILE:UltimaBuild>\n${ULTIMA_DISTRIBUTION_CLANG}\n${ultima_distribution_llvm}\n${ultima_distribution_tools}\n${LLVM_PACKAGE_VERSION}\n")
unset(ultima_distribution_clang)
unset(ultima_distribution_tools)
unset(ultima_distribution_llvm)
