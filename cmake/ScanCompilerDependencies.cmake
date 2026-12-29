# Native dependency scan. Invoked in script mode by the bundle builder.
cmake_minimum_required(VERSION 3.21)
include("${scan_input}")
if(WIN32)
  set(pre_excludes "^api-ms-win-" "^ext-ms-win-")
elseif(APPLE)
  # Modern macOS system libraries may exist only in the dyld shared cache.
  set(pre_excludes "^/usr/lib/" "^/System/Library/")
else()
  set(pre_excludes "^linux-vdso")
endif()
if(scan_objdump)
  set(CMAKE_GET_RUNTIME_DEPENDENCIES_TOOL objdump)
  set(CMAKE_GET_RUNTIME_DEPENDENCIES_COMMAND "${scan_objdump}")
endif()
file(GET_RUNTIME_DEPENDENCIES
  EXECUTABLES ${scan_executables}
  LIBRARIES ${scan_libraries}
  DIRECTORIES ${scan_directories}
  PRE_EXCLUDE_REGEXES ${pre_excludes}
  RESOLVED_DEPENDENCIES_VAR resolved
  UNRESOLVED_DEPENDENCIES_VAR unresolved
  CONFLICTING_DEPENDENCIES_PREFIX conflicts)
if(unresolved OR conflicts_FILENAMES)
  message(FATAL_ERROR "Unresolved dependencies: ${unresolved}; conflicting names: ${conflicts_FILENAMES}")
endif()
list(SORT resolved)
string(REPLACE ";" "\n" lines "${resolved}")
file(WRITE "${scan_output}" "${lines}\n")
