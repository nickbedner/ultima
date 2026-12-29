cmake_minimum_required(VERSION 3.16)
project(Ultima VERSION 0.1.0 LANGUAGES C)
include(CTest)

set(CMAKE_C_STANDARD 23)
set(CMAKE_C_STANDARD_REQUIRED ON)

option(ULTIMA_PORTABLE_TOOLCHAIN "Resolve installed compiler and runtime paths relative to the executable" OFF)

# Explicit source membership: adding an unrelated C file must not silently
# change the compiler executable. The runtime and build driver are separate.
set(ultima_lexer_sources
        src/common/compiler_arena.c
        src/frontend/token.c
        src/common/diagnostic.c)
set(ultima_parser_sources
        src/common/compiler_strings.c
        src/frontend/parser.c
        src/frontend/parser_expressions.c
        src/frontend/parser_statements.c
        src/frontend/parser_functions.c
        src/frontend/parser_types.c
        src/frontend/parser_layouts.c
        src/frontend/parser_sources.c)
set(ultima_semantic_sources
        src/semantic/semantic.c
        src/semantic/semantic_symbols.c
        src/semantic/semantic_types.c
        src/semantic/semantic_access.c
        src/semantic/semantic_intrinsics.c
        src/semantic/semantic_calls.c
        src/semantic/semantic_expressions.c
        src/semantic/semantic_statements.c
        src/semantic/semantic_comptime.c)
set(ultima_compiler_sources
        src/main.c
        src/driver/compiler_driver.c
        src/backend/compiler_native.c
        src/backend/compiler_native_types.c
        src/backend/compiler_native_symbols.c
        src/backend/compiler_native_simd.c
        src/backend/compiler_native_intrinsics.c
        src/backend/compiler_native_access.c
        src/backend/compiler_native_aggregate.c
        src/backend/compiler_native_expressions.c
        src/backend/compiler_native_statements.c
        src/backend/compiler_native_optimize.c
        src/backend/compiler_native_emit.c
        src/backend/compiler_native_debug.c
        src/backend/compiler_debug.c
        src/driver/compiler_dependencies.c
        src/driver/compiler_profile.c
        src/driver/compiler_link.c
        src/driver/compiler_process.c
        src/driver/compiler_object_cache.c
        src/driver/compiler_pdb.c
        src/driver/compiler_thinlto.c
        ${ultima_lexer_sources}
        ${ultima_parser_sources}
        ${ultima_semantic_sources})
set(ultima_compiler_headers
        include/ast.h
        include/compiler_arena.h
        include/compiler_debug.h
        include/compiler_driver.h
        include/compiler_toolchain.h
        include/compiler_native.h
        src/backend/compiler_native_internal.h
        include/compiler_dependencies.h
        include/compiler_profile.h
        include/compiler_link.h
        include/compiler_process.h
        include/compiler_storage.h
        include/compiler_hash.h
        include/compiler_windows_args.h
        include/compiler_file_identity.h
        include/compiler_member_index.h
        include/compiler_member_index_types.h
        include/compiler_object_cache.h
        include/compiler_pdb.h
        include/compiler_source.h
        include/compiler_strings.h
        include/compiler_thinlto.h
        include/compiler_worker.h
        include/compiler_worker_ipc.h
        include/compiler_worker_live.h
        include/compiler_worker_pipe.h
        include/compiler_worker_wait.h
        include/cpu_features.h
        include/diagnostic.h
        include/integer.h
        include/numeric.h
        include/parser.h
        src/frontend/parser_internal.h
        include/parser_sources.h
        include/semantic.h
        src/semantic/semantic_internal.h
        include/target_options.h
        include/token.h
        include/type.h
        include/ultima_base.h)
set(ultima_runtime_source "${CMAKE_CURRENT_SOURCE_DIR}/src/runtime.c")
add_executable(Ultima ${ultima_compiler_sources} ${ultima_compiler_headers})

# Use the same native C driver and default flags as the old per-link source
# compilation. In particular, do not inherit compiler Release flags or CPU
# specialization: the runtime includes baseline CPU capability detection.
set(ultima_runtime_object "${CMAKE_CURRENT_BINARY_DIR}/ultima-runtime.obj")
add_custom_command(OUTPUT "${ultima_runtime_object}"
        COMMAND "${CMAKE_C_COMPILER}" -c "${ultima_runtime_source}"
                -o "${ultima_runtime_object}.tmp.obj"
        COMMAND ${CMAKE_COMMAND} -E rename "${ultima_runtime_object}.tmp.obj" "${ultima_runtime_object}"
        DEPENDS "${ultima_runtime_source}"
                "${CMAKE_CURRENT_SOURCE_DIR}/include/ultima_base.h"
                "${CMAKE_CURRENT_SOURCE_DIR}/include/cpu_features.h"
                "${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt"
                "${CMAKE_C_COMPILER}"
        COMMENT "Compiling shared Ultima program runtime"
        VERBATIM)
add_custom_target(ultima_runtime DEPENDS "${ultima_runtime_object}")
add_dependencies(Ultima ultima_runtime)

# The native build driver launches separate compiler processes and does not
# link LLVM itself. Keep its runtime and C driver settings in sync with Ultima.
add_executable(UltimaBuild src/driver/driver_build.c src/common/compiler_arena.c src/driver/compiler_object_cache.c src/driver/compiler_pdb.c)
target_link_libraries(UltimaBuild PRIVATE ${CMAKE_DL_LIBS})
target_include_directories(UltimaBuild PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
if(NOT ULTIMA_PORTABLE_TOOLCHAIN)
target_compile_definitions(UltimaBuild PRIVATE
        ULTIMA_COMPILER_PATH="$<TARGET_FILE:Ultima>"
        ULTIMA_CLANG_PATH="${CMAKE_C_COMPILER}"
        ULTIMA_RUNTIME_PATH="${ultima_runtime_source}"
        ULTIMA_RUNTIME_OBJECT_PATH="${ultima_runtime_object}")
endif()
add_dependencies(UltimaBuild Ultima)
if(ULTIMA_PORTABLE_TOOLCHAIN)
        target_compile_definitions(Ultima PRIVATE ULTIMA_PORTABLE_TOOLCHAIN=1)
        target_compile_definitions(UltimaBuild PRIVATE ULTIMA_PORTABLE_TOOLCHAIN=1)
endif()


# Invalidate token caches automatically if the lexer or token definitions change.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/src/frontend/token.c" "${CMAKE_CURRENT_SOURCE_DIR}/include/token.h")
file(SHA256 "${CMAKE_CURRENT_SOURCE_DIR}/src/frontend/token.c" ultima_lexer_source_hash)
file(SHA256 "${CMAKE_CURRENT_SOURCE_DIR}/include/token.h" ultima_lexer_header_hash)
string(SHA256 ultima_lexer_version "${ultima_lexer_source_hash}${ultima_lexer_header_hash}")

# Only token.c consumes the fingerprint. Keep the definition off all other
# objects, including the unversioned lexer shared by frontend tests.
set_property(SOURCE src/frontend/token.c APPEND PROPERTY COMPILE_DEFINITIONS
        "$<$<STREQUAL:$<TARGET_PROPERTY:NAME>,Ultima>:ULTIMA_LEXER_VERSION=\"${ultima_lexer_version}\">")

if(NOT ULTIMA_PORTABLE_TOOLCHAIN)
target_compile_definitions(Ultima PRIVATE
        ULTIMA_RUNTIME_PATH="${ultima_runtime_source}"
        ULTIMA_RUNTIME_OBJECT_PATH="${ultima_runtime_object}"
        ULTIMA_CLANG_PATH="${CMAKE_C_COMPILER}")
endif()

# ---------------------------------------
# LLVM configuration
# ---------------------------------------
# Allow user override, otherwise default to LLVM-dev
if(NOT DEFINED LLVM_DIR)
        set(LLVM_DIR "C:/LLVM-dev/lib/cmake/llvm" CACHE PATH "Path to LLVMConfig.cmake")
endif()

find_package(LLVM REQUIRED CONFIG)

# Portable builds prefer an exported shared C API. Some Unix SDKs export
# only static component libraries; link the native backend and its declared
# transitive dependencies with the C++ driver in that case.
set(ultima_llvm_static FALSE)
if(ULTIMA_PORTABLE_TOOLCHAIN)
        if(UNIX AND NOT TARGET LLVM-C AND TARGET LLVM)
                get_target_property(ultima_llvm_kind LLVM TYPE)
                if(ultima_llvm_kind STREQUAL "SHARED_LIBRARY")
                        add_library(LLVM-C ALIAS LLVM)
                endif()
        endif()
        if(TARGET LLVM-C)
                get_target_property(ultima_llvm_kind LLVM-C TYPE)
                if(NOT ultima_llvm_kind STREQUAL "SHARED_LIBRARY")
                        message(FATAL_ERROR "LLVM-C must be a shared library for portable builds")
                endif()
        elseif(UNIX AND TARGET LLVMCore AND COMMAND llvm_map_components_to_libnames)
                llvm_map_components_to_libnames(ultima_llvm_components core native passes bitwriter)
                if(NOT ultima_llvm_components)
                        message(FATAL_ERROR "LLVM SDK has no native component libraries")
                endif()
                foreach(component IN LISTS ultima_llvm_components)
                        if(NOT TARGET "${component}")
                                message(FATAL_ERROR "Missing LLVM SDK component: ${component}")
                        endif()
                        get_target_property(component_kind "${component}" TYPE)
                        if(NOT component_kind STREQUAL "STATIC_LIBRARY")
                                message(FATAL_ERROR "Expected static LLVM SDK component: ${component}")
                        endif()
                endforeach()
                get_target_property(core_kind LLVMCore TYPE)
                if(NOT core_kind STREQUAL "STATIC_LIBRARY")
                        message(FATAL_ERROR "Expected static LLVMCore SDK component")
                endif()
                enable_language(CXX)
                set_property(TARGET Ultima PROPERTY LINKER_LANGUAGE CXX)
                set(ultima_llvm_static TRUE)
                message(STATUS "Portable toolchain: statically linked native LLVM components")
                if(BUILD_TESTING)
                        # Bootstrap/test targets still use the shared LLVM-C API.
                        message(FATAL_ERROR "Static LLVM distribution requires BUILD_TESTING=OFF; use a shared LLVM SDK for the native regression build")
                endif()
        else()
                message(FATAL_ERROR "Portable toolchain requires shared LLVM or Unix static native LLVM components")
        endif()
endif()

target_include_directories(Ultima PRIVATE
        ${LLVM_INCLUDE_DIRS}
        ${CMAKE_CURRENT_SOURCE_DIR}/include)

target_compile_definitions(Ultima PRIVATE ${LLVM_DEFINITIONS})
if(ultima_llvm_static)
        target_link_libraries(Ultima PRIVATE ${ultima_llvm_components} ${CMAKE_DL_LIBS})
else()
        target_link_libraries(Ultima PRIVATE LLVM-C ${CMAKE_DL_LIBS})
endif()
if(UNIX)
        target_link_libraries(Ultima PRIVATE m)
endif()

message(STATUS "Found LLVM ${LLVM_PACKAGE_VERSION}")
message(STATUS "Using LLVMConfig.cmake in: ${LLVM_DIR}")

if(ULTIMA_PORTABLE_TOOLCHAIN)
        include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/UltimaInstall.cmake")
        include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/UltimaDistribution.cmake")
endif()

# ---------------------------------------
# Windows: copy LLVM-C.dll next to Ultima.exe
# ---------------------------------------
if(WIN32)
        add_custom_command(TARGET Ultima POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
        $<TARGET_FILE:LLVM-C>
        $<TARGET_FILE_DIR:Ultima>)
endif()

# Opt-in compilation benchmark; never part of ALL or the correctness suite.
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
        set(ULTIMA_BENCHMARK_BASELINE "" CACHE FILEPATH "Optional previous Ultima executable for interleaved benchmarks")
        set(ultima_benchmark_args --output "${CMAKE_BINARY_DIR}/compile-baseline-$<CONFIG>.json")
        if(ULTIMA_BENCHMARK_BASELINE)
                set(ultima_benchmark_args --baseline "${ULTIMA_BENCHMARK_BASELINE}"
                        --output "${CMAKE_BINARY_DIR}/compile-comparison-$<CONFIG>.json")
        endif()
        add_custom_target(ultima_compile_benchmark
                COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/benchmark_pipeline.py"
                        "$<TARGET_FILE:Ultima>" ${ultima_benchmark_args}
                DEPENDS Ultima
                WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
                COMMENT "Measuring Ultima compilation pipeline (no timing assertions)"
                USES_TERMINAL VERBATIM)
endif()

# ---------------------------------------
# Automated tests (enabled with BUILD_TESTING)
# ---------------------------------------
if(BUILD_TESTING)
        # Use includes rather than subdirectories: targets, test working directories,
        # and shared helper functions retain the original root directory scope.
        include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/tests/TestSetup.cmake")
        include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/tests/TestFundamentalsAndLayouts.cmake")
        include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/tests/TestLanguageBasics.cmake")
        include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/tests/TestMemoryAndTypes.cmake")
        include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/tests/TestInteropAndDeclarations.cmake")
        include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/tests/TestComptimeAndIncludes.cmake")
        include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/tests/TestEnumsUnionsAndConcurrency.cmake")
        include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/tests/TestSimdAndMath.cmake")
        include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/tests/TestSimdAndComptimeExtended.cmake")
        include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/tests/TestAssembly.cmake")
        include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/tests/TestOptimization.cmake")
        include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/tests/TestCompilerUtilities.cmake")
        include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/tests/TestBuildAndDebug.cmake")
        include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/tests/TestBootstrap.cmake")
        include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/tests/TestTargets.cmake")
        # Compile databases are supported by Ninja and Makefile generators.
        if(Python3_Interpreter_FOUND AND CMAKE_EXPORT_COMPILE_COMMANDS
                AND CMAKE_GENERATOR MATCHES "Ninja|Makefiles")
                add_test(NAME lexer_build_definition_scope
                        COMMAND "${Python3_EXECUTABLE}"
                                "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_lexer_build_scope.py"
                                "${CMAKE_CURRENT_SOURCE_DIR}"
                                "${CMAKE_CURRENT_BINARY_DIR}/compile_commands.json")
        endif()
endif()
