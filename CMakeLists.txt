cmake_minimum_required(VERSION 3.16)
project(Ultima VERSION 0.1.0 LANGUAGES C)
include(CTest)

set(CMAKE_C_STANDARD 23)
set(CMAKE_C_STANDARD_REQUIRED ON)

file(GLOB_RECURSE ultima_SRC
        include/*.h
        src/*.c)

# The runtime is linked into generated programs, not the compiler itself.
set(ultima_runtime_source "${CMAKE_CURRENT_SOURCE_DIR}/src/runtime.c")
list(REMOVE_ITEM ultima_SRC "${ultima_runtime_source}"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/driver_build.c")
add_executable(Ultima ${ultima_SRC})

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
add_executable(UltimaBuild src/driver_build.c src/compiler_arena.c src/compiler_object_cache.c src/compiler_pdb.c)
target_link_libraries(UltimaBuild PRIVATE ${CMAKE_DL_LIBS})
target_include_directories(UltimaBuild PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_compile_definitions(UltimaBuild PRIVATE
        ULTIMA_COMPILER_PATH="$<TARGET_FILE:Ultima>"
        ULTIMA_CLANG_PATH="${CMAKE_C_COMPILER}"
        ULTIMA_RUNTIME_PATH="${ultima_runtime_source}"
        ULTIMA_RUNTIME_OBJECT_PATH="${ultima_runtime_object}")
add_dependencies(UltimaBuild Ultima)


# Invalidate token caches automatically if the lexer or token definitions change.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/src/token.c" "${CMAKE_CURRENT_SOURCE_DIR}/include/token.h")
file(SHA256 "${CMAKE_CURRENT_SOURCE_DIR}/src/token.c" ultima_lexer_source_hash)
file(SHA256 "${CMAKE_CURRENT_SOURCE_DIR}/include/token.h" ultima_lexer_header_hash)
string(SHA256 ultima_lexer_version "${ultima_lexer_source_hash}${ultima_lexer_header_hash}")

target_compile_definitions(Ultima PRIVATE
        ULTIMA_LEXER_VERSION="${ultima_lexer_version}"
        ULTIMA_RUNTIME_PATH="${ultima_runtime_source}"
        ULTIMA_RUNTIME_OBJECT_PATH="${ultima_runtime_object}"
        ULTIMA_CLANG_PATH="${CMAKE_C_COMPILER}")

# ---------------------------------------
# LLVM configuration
# ---------------------------------------
# Allow user override, otherwise default to LLVM-dev
if(NOT DEFINED LLVM_DIR)
        set(LLVM_DIR "C:/LLVM-dev/lib/cmake/llvm" CACHE PATH "Path to LLVMConfig.cmake")
endif()

find_package(LLVM REQUIRED CONFIG)

target_include_directories(Ultima PRIVATE
        ${LLVM_INCLUDE_DIRS}
        ${CMAKE_CURRENT_SOURCE_DIR}/include)

target_compile_definitions(Ultima PRIVATE ${LLVM_DEFINITIONS})
target_link_libraries(Ultima PRIVATE LLVM-C ${CMAKE_DL_LIBS})
if(UNIX)
        target_link_libraries(Ultima PRIVATE m)
endif()

message(STATUS "Found LLVM ${LLVM_PACKAGE_VERSION}")
message(STATUS "Using LLVMConfig.cmake in: ${LLVM_DIR}")

# ---------------------------------------
# Windows: copy LLVM-C.dll next to Ultima.exe
# ---------------------------------------
if(WIN32)
        add_custom_command(TARGET Ultima POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
        $<TARGET_FILE:LLVM-C>
        $<TARGET_FILE_DIR:Ultima>)
endif()

# ---------------------------------------
# Automated tests (enabled with BUILD_TESTING)
# ---------------------------------------
if(BUILD_TESTING)
        add_executable(ultima_lexer_test
                tests/lexer_test.c
                src/compiler_arena.c
                src/token.c
                src/diagnostic.c)

        add_executable(ultima_parser_types_test
                tests/parser_types_test.c
                src/parser.c src/compiler_arena.c src/compiler_strings.c
                src/token.c
                src/diagnostic.c)

        add_executable(ultima_large_literals_test
                tests/large_literals_test.c
                src/parser.c src/compiler_arena.c src/compiler_strings.c
                src/token.c
                src/diagnostic.c)

        add_executable(ultima_bool_parser_test
                tests/bool_parser_test.c
                src/parser.c src/compiler_arena.c src/compiler_strings.c
                src/token.c
                src/diagnostic.c)

        add_executable(ultima_if_parser_test
                tests/if_parser_test.c
                src/parser.c src/compiler_arena.c src/compiler_strings.c
                src/token.c
                src/diagnostic.c)

        add_executable(ultima_assignment_parser_test
                tests/assignment_parser_test.c
                src/parser.c src/compiler_arena.c src/compiler_strings.c
                src/token.c
                src/diagnostic.c)

        add_executable(ultima_while_parser_test
                tests/while_parser_test.c
                src/parser.c src/compiler_arena.c src/compiler_strings.c
                src/token.c
                src/diagnostic.c)

        add_executable(ultima_loop_control_parser_test
                tests/loop_control_parser_test.c
                src/parser.c src/compiler_arena.c src/compiler_strings.c
                src/token.c
                src/diagnostic.c)

        add_executable(ultima_for_parser_test
                tests/for_parser_test.c
                src/parser.c src/compiler_arena.c src/compiler_strings.c
                src/token.c
                src/diagnostic.c)

        add_executable(ultima_functions_parser_test
                tests/functions_parser_test.c
                src/parser.c src/compiler_arena.c src/compiler_strings.c
                src/token.c
                src/diagnostic.c)

        add_executable(ultima_updates_parser_test
                tests/updates_parser_test.c
                src/parser.c src/compiler_arena.c src/compiler_strings.c
                src/token.c
                src/diagnostic.c)

        # Void function parser and semantic checks.
        add_executable(ultima_void_parser_test
                tests/void_parser_test.c src/parser.c src/compiler_arena.c src/compiler_strings.c src/token.c src/diagnostic.c)
        add_executable(ultima_void_semantic_test
                tests/void_semantic_test.c src/semantic.c src/parser.c src/compiler_arena.c src/compiler_strings.c
                src/token.c src/diagnostic.c)

        # Logical expression parser checks (no LLVM dependency).
        add_executable(ultima_logical_parser_test
                tests/logical_parser_test.c
                src/parser.c src/compiler_arena.c src/compiler_strings.c
                src/token.c
                src/diagnostic.c)

        # Arithmetic expression parser checks.
        add_executable(ultima_arithmetic_parser_test
                tests/arithmetic_parser_test.c
                src/parser.c src/compiler_arena.c src/compiler_strings.c
                src/token.c
                src/diagnostic.c)

        # Semantic checking is independently testable without LLVM.
        add_executable(ultima_semantic_test
                tests/semantic_test.c
                src/semantic.c
                src/parser.c src/compiler_arena.c src/compiler_strings.c
                src/token.c
                src/diagnostic.c)

        foreach(test_target IN ITEMS
                ultima_void_parser_test
                ultima_void_semantic_test
                ultima_logical_parser_test
                ultima_arithmetic_parser_test
                ultima_semantic_test
                ultima_functions_parser_test
                ultima_updates_parser_test
                ultima_lexer_test
                ultima_parser_types_test
                ultima_large_literals_test
                ultima_bool_parser_test
                ultima_if_parser_test
                ultima_assignment_parser_test
                ultima_while_parser_test
                ultima_loop_control_parser_test
                ultima_for_parser_test)
                target_include_directories(${test_target} PRIVATE
                        ${CMAKE_CURRENT_SOURCE_DIR}/include)
                # Release normally defines NDEBUG, which disables assert().
                # Keep the parser checks active in Release + Tests builds.
                target_compile_options(${test_target} PRIVATE -UNDEBUG)
        endforeach()

        add_test(NAME void_parser COMMAND $<TARGET_FILE:ultima_void_parser_test>)
        add_test(NAME void_semantic COMMAND $<TARGET_FILE:ultima_void_semantic_test>)
        add_test(NAME logical_parser COMMAND $<TARGET_FILE:ultima_logical_parser_test>)
        add_test(NAME arithmetic_parser COMMAND $<TARGET_FILE:ultima_arithmetic_parser_test>)
        add_test(NAME semantic COMMAND $<TARGET_FILE:ultima_semantic_test>)
        add_test(NAME functions_parser COMMAND $<TARGET_FILE:ultima_functions_parser_test>)
        add_test(NAME updates_parser COMMAND $<TARGET_FILE:ultima_updates_parser_test>)
        add_test(NAME lexer COMMAND $<TARGET_FILE:ultima_lexer_test>)
        add_test(NAME parser_types COMMAND $<TARGET_FILE:ultima_parser_types_test>)
        add_test(NAME large_literals COMMAND $<TARGET_FILE:ultima_large_literals_test>)
        add_test(NAME bool_parser COMMAND $<TARGET_FILE:ultima_bool_parser_test>)
        add_test(NAME if_parser COMMAND $<TARGET_FILE:ultima_if_parser_test>)
        add_test(NAME assignment_parser COMMAND $<TARGET_FILE:ultima_assignment_parser_test>)
        add_test(NAME while_parser COMMAND $<TARGET_FILE:ultima_while_parser_test>)
        add_test(NAME loop_control_parser COMMAND $<TARGET_FILE:ultima_loop_control_parser_test>)
        add_test(NAME for_parser COMMAND $<TARGET_FILE:ultima_for_parser_test>)

        function(ultima_add_run_test name source expected)
                add_test(NAME ${name}
                        COMMAND ${CMAKE_COMMAND}
                        "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                        "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/${source}"
                        "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/${expected}"
                        "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/${name}"
                        "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        endfunction()

        function(ultima_add_error_test name source expected_message)
                add_test(NAME ${name}
                        COMMAND ${CMAKE_COMMAND}
                        "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                        "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/${source}"
                        "-DEXPECTED_ERROR=${expected_message}"
                        "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/${name}"
                        "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        endfunction()

        add_test(NAME soa_storage_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> soa_storage)
        add_test(NAME soa_views_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> soa_views)
        add_test(NAME soa_records_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> soa_records)
        add_test(NAME soa_initialization_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> soa_initialization)
        add_test(NAME soa_conversion_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> soa_conversion)
        add_test(NAME soa_assignments_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> soa_assignments)
        add_test(NAME native_views_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> native_views)
        add_test(NAME native_soa_view_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> native_soa_view)
        add_test(NAME soa_view_records_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> soa_view_records)
        add_test(NAME native_aosoa_view_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> native_aosoa_view)
        add_test(NAME aosoa_view_blocks_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> aosoa_view_blocks)
        add_test(NAME component_view_storage_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> component_view_storage)
        add_test(NAME component_view_logical_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> component_view_logical)
        add_test(NAME component_view_vectors_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> component_view_vectors)
        add_test(NAME component_view_records_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> component_view_records)
        foreach(fixture view_component_records view_component_records_upper view_component_records_negative view_component_records_unbound view_component_records_bad_length)
          add_test(NAME ${fixture}_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/${fixture}.ult")
        endforeach()
        foreach(fixture view_component_vectors view_component_vectors_upper view_component_vectors_negative view_component_vectors_unbound view_component_vectors_bad_length)
          add_test(NAME ${fixture}_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/${fixture}.ult")
        endforeach()
        foreach(fixture view_component_logical view_component_logical_upper view_component_logical_negative view_component_logical_unbound view_component_logical_bad_length)
          add_test(NAME ${fixture}_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/${fixture}.ult")
        endforeach()
        foreach(fixture view_components view_components_upper view_components_lane view_components_unbound)
          add_test(NAME ${fixture}_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/${fixture}.ult")
        endforeach()
        ultima_add_error_test(reject_view_components_width examples/view_components_bad_width.ult "aosoa view block width must be a power of two")
        add_test(NAME recursive_component_view_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> recursive_component_view)
        add_test(NAME recursive_component_view_logical_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> recursive_component_view_logical)
        add_test(NAME masked_indexed_vector_memory_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> masked_indexed_vector_memory)
        foreach(fixture indexed_masked indexed_masked_gather_bounds indexed_masked_scatter_bounds indexed_masked_negative indexed_masked_wide_offset)
          add_test(NAME vector_memory_${fixture}_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/vector_memory/${fixture}.ult")
        endforeach()
        add_test(NAME vm_masked_indexed_vector_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/vm_masked_indexed_vector.ult")
        add_test(NAME indexed_vector_memory_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> indexed_vector_memory)
        foreach(fixture indexed indexed_gather_bounds indexed_scatter_bounds indexed_negative indexed_wide_offset)
          add_test(NAME vector_memory_${fixture}_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/vector_memory/${fixture}.ult")
        endforeach()
        add_test(NAME masked_vector_memory_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> masked_vector_memory)
        foreach(fixture masked masked_load_bounds masked_store_bounds)
          add_test(NAME vector_memory_${fixture}_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/vector_memory/${fixture}.ult")
        endforeach()
        add_test(NAME vm_masked_vector_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/vm_masked_vector.ult")
        add_test(NAME fundamental_defer_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> fundamental_defer)
        add_test(NAME fundamental_defer_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/fundamental_defer.ult")
        add_test(NAME fundamental_labeled_escapes_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> fundamental_labeled_escapes)
        add_test(NAME fundamental_labeled_escapes_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/fundamental_labeled_escapes.ult")
        add_test(NAME fundamental_embedded_views_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> fundamental_embedded_views)
        add_test(NAME fundamental_embedded_views_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/fundamental_embedded_views.ult")
        add_test(NAME fundamental_temporary_aggregates_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> fundamental_temporary_aggregates)
        add_test(NAME fundamental_temporary_aggregates_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/fundamental_temporary_aggregates.ult")
        add_test(NAME fundamental_aggregate_alignment_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> fundamental_aggregate_alignment)
        add_test(NAME fundamental_aggregate_alignment_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/fundamental_aggregate_alignment.ult")
        add_test(NAME fundamental_uninitialized_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> fundamental_uninitialized)
        add_test(NAME fundamental_uninitialized_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/fundamental_uninitialized.ult")
        add_test(NAME fundamental_type_aliases_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> fundamental_type_aliases)
        add_test(NAME fundamental_type_aliases_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/fundamental_type_aliases.ult")
        add_test(NAME fundamental_alias_header_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> alias_header "${CMAKE_CURRENT_SOURCE_DIR}/examples/fundamental_alias_header.ult")
        add_test(NAME fundamental_array_pointers_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> fundamental_array_pointers)
        add_test(NAME fundamental_array_pointers_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/fundamental_array_pointers.ult")
        add_test(NAME fundamental_array_pointer_bounds_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/fundamental_array_pointer_bounds.ult")
        add_test(NAME fundamental_multidim_arrays_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> fundamental_multidim_arrays)
        add_test(NAME fundamental_multidim_arrays_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/fundamental_multidim_arrays.ult")
        add_test(NAME fundamental_multidim_bounds_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/fundamental_multidim_bounds.ult")
        add_test(NAME fundamental_pointer_arrays_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> fundamental_pointer_arrays)
        add_test(NAME fundamental_pointer_arrays_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/fundamental_pointer_arrays.ult")
        add_test(NAME fundamental_pointer_array_bounds_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/fundamental_pointer_array_bounds.ult")
        add_test(NAME fundamental_array_fields_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> fundamental_array_fields)
        add_test(NAME fundamental_array_fields_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/fundamental_array_fields.ult")
        add_test(NAME fundamental_array_field_bounds_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/fundamental_array_field_bounds.ult")
        add_test(NAME fundamental_updates_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> fundamental_updates)
        add_test(NAME fundamental_updates_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/fundamental_updates.ult")
        add_test(NAME compacted_vector_memory_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> compacted_vector_memory)
        foreach(fixture compacted compress_bounds expand_bounds)
          add_test(NAME vector_memory_${fixture}_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/vector_memory/${fixture}.ult")
        endforeach()
        add_test(NAME vm_compacted_vector_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/vm_compacted_vector.ult")
        add_test(NAME vector_compaction_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> vector_compaction)
        add_test(NAME vector_compaction_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/vector_masks/compaction.ult")
        add_test(NAME tail_masks_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> tail_masks)
        add_test(NAME tail_masks_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/vector_masks/tail.ult")
        add_test(NAME view_layout_copy_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> view_layout_copy)
        foreach(fixture view_layout_copy view_layout_copy_scalar)
          add_test(NAME ${fixture}_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/${fixture}.ult")
        endforeach()
        add_test(NAME view_pointer_parameters_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> view_pointer_parameters)
        foreach(fixture view_pointer_parameters view_pointer_parameters_upper)
          add_test(NAME ${fixture}_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/${fixture}.ult")
        endforeach()
        add_test(NAME view_returns_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> view_returns)
        foreach(fixture view_returns view_returns_upper view_returns_unbound)
          add_test(NAME ${fixture}_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/${fixture}.ult")
        endforeach()
        add_test(NAME view_parameters_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> view_parameters)
        foreach(fixture view_parameters view_parameters_upper view_parameters_unbound view_parameters_bad_length)
          add_test(NAME ${fixture}_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/${fixture}.ult")
        endforeach()
        add_test(NAME recursive_component_view_records_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> recursive_component_view_records)
        foreach(fixture view_components_nested_records view_components_nested_records_upper view_components_nested_records_negative view_components_nested_records_unbound view_components_nested_records_bad_length)
          add_test(NAME ${fixture}_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/${fixture}.ult")
        endforeach()
        add_test(NAME recursive_component_view_vectors_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> recursive_component_view_vectors)
        foreach(fixture view_components_nested_vectors view_components_nested_vectors_upper view_components_nested_vectors_negative view_components_nested_vectors_unbound view_components_nested_vectors_bad_length)
          add_test(NAME ${fixture}_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/${fixture}.ult")
        endforeach()
        foreach(fixture view_components_nested_logical view_components_nested_logical_upper view_components_nested_logical_negative view_components_nested_logical_unbound view_components_nested_logical_bad_length)
          add_test(NAME ${fixture}_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/${fixture}.ult")
        endforeach()
        foreach(fixture view_components_nested view_components_nested_upper view_components_nested_negative view_components_nested_unbound view_components_nested_lane view_components_nested_bad_length)
          add_test(NAME ${fixture}_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/${fixture}.ult")
        endforeach()
        foreach(fixture view_aosoa_blocks view_aosoa_block_upper view_aosoa_block_negative view_aosoa_block_empty view_aosoa_block_unbound view_aosoa_block_bad_length view_aosoa_block_lane)
          add_test(NAME ${fixture}_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/${fixture}.ult")
        endforeach()
        ultima_add_error_test(reject_view_aosoa_bad_width examples/view_aosoa_bad_width.ult "aosoa view block width must be a power of two")
        foreach(fixture view_aosoa view_aosoa_upper view_aosoa_negative view_aosoa_unbound view_aosoa_bad_length view_aosoa_pages)
          add_test(NAME ${fixture}_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/${fixture}.ult")
        endforeach()
        foreach(fixture view_soa_records view_soa_record_upper view_soa_record_negative view_soa_record_unbound view_soa_record_bad_length)
          add_test(NAME ${fixture}_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/${fixture}.ult")
        endforeach()
        foreach(fixture view_soa view_soa_upper view_soa_bad_length view_soa_negative view_soa_unbound)
          add_test(NAME ${fixture}_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/${fixture}.ult")
        endforeach()
        add_test(NAME view_binding_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> view_binding)
        add_test(NAME view_bind_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/view_bind.ult")
        add_test(NAME view_layout_queries_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> view_layout_queries)
        add_test(NAME view_layout_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/view_layout.ult")
        foreach(fixture view_contiguous view_upper view_negative view_null view_misaligned view_extent_overflow view_pages)
          add_test(NAME ${fixture}_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/${fixture}.ult")
        endforeach()
        add_test(NAME aosoa_recursive_assignments_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> aosoa_recursive_assignments)
        add_test(NAME aosoa_recursive_conversion_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> aosoa_recursive_conversion)
        add_test(NAME aosoa_recursive_initialization_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> aosoa_recursive_initialization)
        add_test(NAME aosoa_recursive_records_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> aosoa_recursive_records)
        add_test(NAME aosoa_recursive_vectors_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> aosoa_recursive_vectors)
        add_test(NAME aosoa_recursive_logical_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> aosoa_recursive_logical)
        add_test(NAME aosoa_recursive_storage_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> aosoa_recursive_storage)
        add_test(NAME aosoa_component_assignments_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> aosoa_component_assignments)
        add_test(NAME aosoa_component_conversion_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> aosoa_component_conversion)
        add_test(NAME aosoa_component_initialization_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> aosoa_component_initialization)
        add_test(NAME aosoa_component_records_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> aosoa_component_records)
        add_test(NAME aosoa_component_vectors_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> aosoa_component_vectors)
        add_test(NAME aosoa_component_logical_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> aosoa_component_logical)
        add_test(NAME aosoa_components_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> aosoa_components)
        add_test(NAME aosoa_storage_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> aosoa_storage)
        add_test(NAME aosoa_logical_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> aosoa_logical)
        add_test(NAME aosoa_records_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> aosoa_records)
        add_test(NAME aosoa_assignments_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> aosoa_assignments)
        add_test(NAME aosoa_conversion_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> aosoa_conversion)
        add_test(NAME aosoa_initialization_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> aosoa_initialization)
        foreach(fixture aosoa aosoa_block_upper aosoa_lane_upper aosoa_logical aosoa_logical_upper aosoa_logical_negative aosoa_records aosoa_record_upper aosoa_record_scatter_negative aosoa_initialization aosoa_conversion aosoa_assignments aosoa_components aosoa_component_upper aosoa_component_logical aosoa_component_logical_upper aosoa_component_logical_negative aosoa_component_vectors aosoa_component_vector_upper aosoa_component_vector_negative aosoa_component_records aosoa_component_record_upper aosoa_component_record_negative aosoa_component_initialization aosoa_component_conversion aosoa_component_assignments aosoa_recursive_storage aosoa_recursive_upper aosoa_recursive_logical aosoa_recursive_logical_upper aosoa_recursive_logical_negative aosoa_recursive_vectors aosoa_recursive_vectors_upper aosoa_recursive_vectors_negative aosoa_recursive_records aosoa_recursive_records_upper aosoa_recursive_records_negative aosoa_recursive_initialization aosoa_recursive_conversion aosoa_recursive_assignments)
                add_test(NAME ${fixture}_fixture_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture
                        "${CMAKE_CURRENT_SOURCE_DIR}/examples/aggregates/${fixture}.ult")
        endforeach()
        foreach(fixture soa_records soa_record_upper soa_record_scatter_negative soa_initialization soa_conversion soa_assignments)
                add_test(NAME ${fixture}_fixture_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture
                        "${CMAKE_CURRENT_SOURCE_DIR}/examples/aggregates/${fixture}.ult")
        endforeach()
        add_test(NAME soa_views_fixture_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture
                "${CMAKE_CURRENT_SOURCE_DIR}/examples/aggregates/soa_views.ult")
        add_test(NAME soa_view_upper_fixture_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture
                "${CMAKE_CURRENT_SOURCE_DIR}/examples/aggregates/soa_view_upper.ult")
        add_test(NAME soa_fixture_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture
                "${CMAKE_CURRENT_SOURCE_DIR}/examples/aggregates/soa.ult")
        add_test(NAME matrix_arithmetic_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> matrix_arithmetic)
        add_test(NAME matrix_products_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> matrix_products)
        add_test(NAME matrix_composition_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> matrix_composition)
        add_test(NAME matrix_temporaries_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> matrix_temporaries)
        add_test(NAME matrix_transpose_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> matrix_transpose)
        add_test(NAME matrix_determinant_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> matrix_determinant)
        add_test(NAME matrix_inverse_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> matrix_inverse)
        add_test(NAME matrix_try_inverse_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> matrix_try_inverse)
        add_test(NAME matrix_transform_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> matrix_transform)
        add_test(NAME matrix_rotation_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> matrix_rotation)
        add_test(NAME matrix_camera_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> matrix_camera)
        add_test(NAME matrix_perspective_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> matrix_perspective)
        add_test(NAME math_library_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> math_library
                "${CMAKE_CURRENT_SOURCE_DIR}/examples/vectors/matrix_orthographic.ult")
        add_test(NAME matrix_indexing_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> matrix_indexing)
        add_test(NAME matrix_constructors_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> matrix_constructors)
        add_test(NAME matrix_types_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> matrices)
        add_test(NAME simd_real_math_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> real_math)
        add_test(NAME simd_limits_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> limits)
        add_test(NAME simd_surface_math_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> surface_math)
        add_test(NAME simd_geometry_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> geometry)
        add_test(NAME simd_constructors_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> constructors)
        add_test(NAME simd_temporaries_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> temporaries)
        add_test(NAME simd_swizzles_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> swizzles)
        add_test(NAME simd_components_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> components)
        add_test(NAME simd_compound_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> compound)
        add_test(NAME simd_broadcast_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> broadcast)
        add_test(NAME game_vector_aliases_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> game_aliases)
        add_test(NAME library_vector_aliases_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> alias_header "${CMAKE_CURRENT_SOURCE_DIR}/examples/library_vector_aliases.ult")
        add_test(NAME library_matrix_types_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> alias_header "${CMAKE_CURRENT_SOURCE_DIR}/examples/library_matrix_types.ult")
        add_test(NAME library_matrix_algorithms_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> alias_header "${CMAKE_CURRENT_SOURCE_DIR}/examples/library_matrix_algorithms.ult")
        add_test(NAME library_matrix_rotation_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> alias_header "${CMAKE_CURRENT_SOURCE_DIR}/examples/library_matrix_rotation.ult")
        add_test(NAME simd_three_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> simd_three)
        add_test(NAME simd_keyword_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> simd)
        add_test(NAME fundamental_distinct_types_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> fundamental_distinct_types)
        add_test(NAME fundamental_distinct_types_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/fundamental_distinct_types.ult")
        add_test(NAME fundamental_type_info_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> fundamental_type_info)
        add_test(NAME fundamental_type_info_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/fundamental_type_info.ult")
        add_test(NAME fundamental_simd_iteration_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> fundamental_simd_iteration)
        add_test(NAME fundamental_simd_iteration_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/fundamental_simd_iteration.ult")
        add_test(NAME fundamental_view_iteration_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> fundamental_view_iteration)
        foreach(fixture fundamental_view_iteration fundamental_view_iteration_bad_length)
          add_test(NAME ${fixture}_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/${fixture}.ult")
        endforeach()
        add_test(NAME fundamental_extended_iteration_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> fundamental_extended_iteration)
        add_test(NAME fundamental_extended_iteration_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/fundamental_extended_iteration.ult")
        add_test(NAME fundamental_array_iteration_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> fundamental_array_iteration)
        add_test(NAME fundamental_array_iteration_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/fundamental_array_iteration.ult")
        add_test(NAME fundamental_index_setter_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> fundamental_index_setter)
        add_test(NAME fundamental_index_setter_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/fundamental_index_setter.ult")
        add_test(NAME fundamental_designated_index_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> fundamental_designated_index)
        add_test(NAME fundamental_designated_index_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/fundamental_designated_index.ult")
        add_test(NAME fundamental_symmetric_operators_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> fundamental_symmetric_operators)
        add_test(NAME fundamental_symmetric_operators_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/fundamental_symmetric_operators.ult")
        add_test(NAME fundamental_compound_operators_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> fundamental_compound_operators)
        add_test(NAME fundamental_compound_operators_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/fundamental_compound_operators.ult")
        add_test(NAME fundamental_writable_index_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> fundamental_writable_index)
        add_test(NAME fundamental_writable_index_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/fundamental_writable_index.ult")
        add_test(NAME fundamental_index_operators_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> fundamental_index_operators)
        add_test(NAME fundamental_index_operators_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/fundamental_index_operators.ult")
        add_test(NAME fundamental_unary_operators_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> fundamental_unary_operators)
        add_test(NAME fundamental_unary_operators_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/fundamental_unary_operators.ult")
        add_test(NAME fundamental_operator_overloads_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> fundamental_operator_overloads)
        add_test(NAME fundamental_operator_overloads_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/fundamental_operator_overloads.ult")
        add_test(NAME fundamental_custom_comparisons_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> fundamental_custom_comparisons)
        add_test(NAME fundamental_custom_comparisons_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/fundamental_custom_comparisons.ult")
        add_test(NAME fundamental_custom_operators_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> fundamental_custom_operators)
        add_test(NAME fundamental_custom_operators_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/fundamental_custom_operators.ult")
        add_test(NAME fundamental_overloads_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> fundamental_overloads)
        add_test(NAME fundamental_overloads_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/fundamental_overloads.ult")
        add_test(NAME fundamental_switch_expr_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> fundamental_switch_expr)
        add_test(NAME fundamental_switch_expr_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/fundamental_switch_expr.ult")
        add_test(NAME fundamental_do_while_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> fundamental_do_while)
        add_test(NAME fundamental_do_while_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/fundamental_do_while.ult")
        add_test(NAME fundamental_enum_switch_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> fundamental_enum_switch)
        add_test(NAME fundamental_enum_switch_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/fundamental_enum_switch.ult")
        add_test(NAME fundamental_switch_expr_unmatched_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/fundamental_switch_expr_unmatched.ult")
        add_test(NAME fundamental_enum_switch_unmatched_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/fundamental_enum_switch_unmatched.ult")
        add_test(NAME fundamental_fallthrough_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> fundamental_fallthrough)
        add_test(NAME fundamental_fallthrough_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/fundamental_fallthrough.ult")
        add_test(NAME fundamental_switch_ranges_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> fundamental_switch_ranges)
        add_test(NAME fundamental_switch_ranges_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/fundamental_switch_ranges.ult")
        add_test(NAME fundamental_switch_values_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> fundamental_switch_values)
        add_test(NAME fundamental_switch_values_frontend COMMAND $<TARGET_FILE:ultima_semantic_test> soa_fixture "${CMAKE_CURRENT_SOURCE_DIR}/examples/fundamental_switch_values.ult")
        add_test(NAME switch_semantic COMMAND $<TARGET_FILE:ultima_semantic_test> switch)
        ultima_add_error_test(reject_fundamental_switch_values_trailing examples/fundamental_switch_values_trailing.ult "Expected expression")
        ultima_add_error_test(reject_fundamental_switch_values_default examples/fundamental_switch_values_default.ult "Expected ':' after switch label")
        ultima_add_error_test(reject_fundamental_switch_ranges_overlap examples/fundamental_switch_ranges_overlap.ult "overlapping switch case ranges or values")
        ultima_add_error_test(reject_fundamental_switch_ranges_reverse examples/fundamental_switch_ranges_reverse.ult "switch case range lower endpoint exceeds upper endpoint")
        ultima_add_error_test(reject_fundamental_switch_ranges_missing examples/fundamental_switch_ranges_missing.ult "Expected expression")
        ultima_add_error_test(reject_fundamental_switch_ranges_chained examples/fundamental_switch_ranges_chained.ult "Expected ':' after switch label")
        ultima_add_error_test(reject_fundamental_fallthrough_final examples/fundamental_fallthrough_final.ult "fallthrough must be the final direct statement of a non-final switch case")
        ultima_add_error_test(reject_fundamental_fallthrough_middle examples/fundamental_fallthrough_middle.ult "fallthrough must be the final direct statement of a non-final switch case")
        ultima_add_error_test(reject_fundamental_fallthrough_outside examples/fundamental_fallthrough_outside.ult "fallthrough must be the final direct statement of a non-final switch case")
        ultima_add_error_test(reject_fundamental_fallthrough_nested examples/fundamental_fallthrough_nested.ult "fallthrough must be the final direct statement of a non-final switch case")
        ultima_add_error_test(reject_fundamental_fallthrough_conditional examples/fundamental_fallthrough_conditional.ult "fallthrough must be the final direct statement of a non-final switch case")
        ultima_add_error_test(reject_fundamental_fallthrough_deferred examples/fundamental_fallthrough_deferred.ult "fallthrough must be the final direct statement of a non-final switch case")
        ultima_add_run_test(program_fundamental_distinct_types examples/fundamental_distinct_types.ult tests/expected/fundamental_distinct_types.txt)
        ultima_add_run_test(program_fundamental_type_info examples/fundamental_type_info.ult tests/expected/fundamental_type_info.txt)
        ultima_add_run_test(program_fundamental_simd_iteration examples/fundamental_simd_iteration.ult tests/expected/fundamental_simd_iteration.txt)
        ultima_add_run_test(program_fundamental_view_iteration examples/fundamental_view_iteration.ult tests/expected/fundamental_view_iteration.txt)
        ultima_add_run_test(program_fundamental_extended_iteration examples/fundamental_extended_iteration.ult tests/expected/fundamental_extended_iteration.txt)
        ultima_add_run_test(program_fundamental_array_iteration examples/fundamental_array_iteration.ult tests/expected/fundamental_array_iteration.txt)
        ultima_add_run_test(program_fundamental_index_setter examples/fundamental_index_setter.ult tests/expected/fundamental_index_setter.txt)
        ultima_add_error_test(reject_fundamental_index_setter_bad_return examples/fundamental_index_setter_bad_return.ult "custom indexing setter requires void return type")
        ultima_add_error_test(reject_fundamental_index_setter_bad_arity examples/fundamental_index_setter_bad_arity.ult "custom indexing setter requires an integer index and one value parameter")
        ultima_add_error_test(reject_fundamental_index_setter_bad_index examples/fundamental_index_setter_bad_index.ult "custom indexing setter requires an integer index and one value parameter")
        ultima_add_run_test(program_fundamental_designated_index examples/fundamental_designated_index.ult tests/expected/fundamental_designated_index.txt)
        ultima_add_error_test(reject_fundamental_index_bad_scalar examples/fundamental_index_bad_scalar.ult "@index requires an inline array field")
        ultima_add_error_test(reject_fundamental_index_bad_duplicate examples/fundamental_index_bad_duplicate.ult "struct may designate only one @index field")
        ultima_add_error_test(reject_fundamental_index_bad_comma examples/fundamental_index_bad_comma.ult "@index must designate a single named field")
        ultima_add_error_test(reject_fundamental_index_bad_union examples/fundamental_index_bad_union.ult "@index requires an ordinary struct")
        ultima_add_run_test(program_fundamental_symmetric_operators examples/fundamental_symmetric_operators.ult tests/expected/fundamental_symmetric_operators.txt)
        ultima_add_error_test(reject_fundamental_symmetric_bad_operator examples/fundamental_symmetric_bad_operator.ult "@symmetric requires a custom + or * operator with a numeric scalar parameter")
        ultima_add_error_test(reject_fundamental_symmetric_bad_parameter examples/fundamental_symmetric_bad_parameter.ult "@symmetric requires a custom + or * operator with a numeric scalar parameter")
        ultima_add_error_test(reject_fundamental_symmetric_bad_function examples/fundamental_symmetric_bad_function.ult "@symmetric requires a custom + or * operator with a numeric scalar parameter")
        ultima_add_run_test(program_fundamental_compound_operators examples/fundamental_compound_operators.ult tests/expected/fundamental_compound_operators.txt)
        ultima_add_run_test(program_fundamental_writable_index examples/fundamental_writable_index.ult tests/expected/fundamental_writable_index.txt)
        ultima_add_run_test(program_fundamental_index_operators examples/fundamental_index_operators.ult tests/expected/fundamental_index_operators.txt)
        ultima_add_error_test(reject_fundamental_index_bad_type examples/fundamental_index_bad_type.ult "custom indexing operator requires an integer index parameter")
        ultima_add_error_test(reject_fundamental_index_bad_arity examples/fundamental_index_bad_arity.ult "custom binary operator requires one value parameter")
        ultima_add_error_test(reject_fundamental_index_bad_bracket examples/fundamental_index_bad_bracket.ult "Expected ']' in custom indexing operator")
        ultima_add_run_test(program_fundamental_unary_operators examples/fundamental_unary_operators.ult tests/expected/fundamental_unary_operators.txt)
        ultima_add_run_test(program_fundamental_operator_overloads examples/fundamental_operator_overloads.ult tests/expected/fundamental_operator_overloads.txt)
        ultima_add_run_test(program_fundamental_custom_comparisons examples/fundamental_custom_comparisons.ult tests/expected/fundamental_custom_comparisons.txt)
        ultima_add_error_test(reject_fundamental_unary_bad_return examples/fundamental_unary_bad_return.ult "custom logical not operator requires bool return type")
        ultima_add_error_test(reject_fundamental_unary_bad_arity examples/fundamental_unary_bad_arity.ult "custom unary operator requires no explicit parameters")
        ultima_add_error_test(reject_fundamental_unary_bad_binary_arity examples/fundamental_unary_bad_binary_arity.ult "custom binary operator requires one value parameter")
        ultima_add_error_test(reject_fundamental_custom_comparison_bad_return examples/fundamental_custom_comparison_bad_return.ult "custom comparison operator requires bool return type")
        ultima_add_error_test(reject_fundamental_custom_comparison_mask_return examples/fundamental_custom_comparison_mask_return.ult "custom comparison operator requires bool return type")
        ultima_add_run_test(program_fundamental_custom_operators examples/fundamental_custom_operators.ult tests/expected/fundamental_custom_operators.txt)
        ultima_add_run_test(program_fundamental_overloads examples/fundamental_overloads.ult tests/expected/fundamental_overloads.txt)
        ultima_add_error_test(reject_fundamental_overloads_ambiguous examples/fundamental_overloads_ambiguous.ult "ambiguous overload: f")
        ultima_add_error_test(reject_fundamental_overloads_no_match examples/fundamental_overloads_no_match.ult "no matching overload: f")
        ultima_add_error_test(reject_fundamental_overloads_alias_duplicate examples/fundamental_overloads_alias_duplicate.ult "duplicate function: f")
        ultima_add_run_test(program_fundamental_switch_expr examples/fundamental_switch_expr.ult tests/expected/fundamental_switch_expr.txt)
        ultima_add_error_test(reject_fundamental_switch_expr_missing_semi examples/fundamental_switch_expr_missing_semi.ult "Expected ';' after switch expression value")
        ultima_add_error_test(reject_fundamental_switch_expr_fallthrough examples/fundamental_switch_expr_fallthrough.ult "unknown identifier: fallthrough")
        ultima_add_run_test(program_fundamental_do_while examples/fundamental_do_while.ult tests/expected/fundamental_do_while.txt)
        ultima_add_error_test(reject_fundamental_do_while_missing_semi examples/fundamental_do_while_missing_semi.ult "Expected ';' after do-while condition")
        ultima_add_error_test(reject_fundamental_do_while_missing_while examples/fundamental_do_while_missing_while.ult "Expected while after do body")
        ultima_add_run_test(program_fundamental_enum_switch examples/fundamental_enum_switch.ult tests/expected/fundamental_enum_switch.txt)
        ultima_add_error_test(reject_fundamental_enum_switch_missing examples/fundamental_enum_switch_missing.ult "missing return")
        ultima_add_run_test(program_fundamental_fallthrough examples/fundamental_fallthrough.ult tests/expected/fundamental_fallthrough.txt)
        ultima_add_run_test(program_fundamental_switch_ranges examples/fundamental_switch_ranges.ult tests/expected/fundamental_switch_ranges.txt)
        ultima_add_run_test(program_fundamental_switch_values examples/fundamental_switch_values.ult tests/expected/fundamental_switch_values.txt)
        ultima_add_run_test(switch_runtime examples/switch_basic.ult tests/expected/switch_basic.txt)
        ultima_add_error_test(switch_duplicate_default examples/switch_duplicate_default.ult "Duplicate default case")
        ultima_add_error_test(switch_continue_outside_loop examples/switch_continue_error.ult "continue outside loop")

        add_test(NAME semantic_check_valid
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/semantic_shadow_calls.ult"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/semantic_check_valid"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_semantic_check.cmake")
        add_test(NAME semantic_check_invalid
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/semantic_unreachable_bad_type.ult"
                "-DEXPECTED_ERROR=cannot implicitly convert bool to integer"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/semantic_check_invalid"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_semantic_check.cmake")

        ultima_add_run_test(program_semantic_unreachable_valid
                examples/semantic_unreachable_valid.ult tests/expected/semantic_unreachable_valid.txt)
        ultima_add_run_test(program_semantic_shadow_calls
                examples/semantic_shadow_calls.ult tests/expected/semantic_shadow_calls.txt)
        ultima_add_error_test(reject_semantic_unreachable_unknown
                examples/semantic_unreachable_unknown.ult "unknown identifier: does_not_exist")
        ultima_add_error_test(reject_semantic_unreachable_bad_type
                examples/semantic_unreachable_bad_type.ult "cannot implicitly convert bool to integer")
        ultima_add_error_test(reject_semantic_unreachable_bad_condition
                examples/semantic_unreachable_bad_condition.ult "cannot implicitly convert integer to bool")
        ultima_add_error_test(reject_semantic_unreachable_bad_call
                examples/semantic_unreachable_bad_call.ult "wrong number of arguments to twice")
        ultima_add_error_test(reject_semantic_unreachable_bad_update
                examples/semantic_unreachable_bad_update.ult "update requires integer variable: flag")
        ultima_add_error_test(reject_semantic_missing_return_branch
                examples/semantic_missing_return_branch.ult "missing return in function: maybe")
        ultima_add_error_test(reject_semantic_for_scope_error
                examples/semantic_for_scope_error.ult "unknown identifier: i")

        ultima_add_run_test(program_types
                examples/types.ult tests/expected/types.txt)
        ultima_add_run_test(program_precedence
                examples/precedence.ult tests/expected/precedence.txt)
        ultima_add_run_test(program_bool_comparisons
                examples/bool_comparisons.ult tests/expected/bool_comparisons.txt)
        ultima_add_run_test(program_if_else
                examples/if_else.ult tests/expected/if_else.txt)
        ultima_add_run_test(program_if_returns
                examples/if_returns.ult tests/expected/if_returns.txt)
        ultima_add_run_test(program_if_partial_return
                examples/if_partial_return.ult tests/expected/if_partial_return.txt)
        ultima_add_run_test(program_assignment
                examples/assignment.ult tests/expected/assignment.txt)
        ultima_add_run_test(program_assignment_branches
                examples/assignment_branches.ult tests/expected/assignment_branches.txt)
        ultima_add_run_test(program_assignment_shadowing
                examples/assignment_shadowing.ult tests/expected/assignment_shadowing.txt)
        ultima_add_run_test(program_while_basic
                examples/while_basic.ult tests/expected/while_basic.txt)
        ultima_add_run_test(program_while_zero
                examples/while_zero.ult tests/expected/while_zero.txt)
        ultima_add_run_test(program_while_nested
                examples/while_nested.ult tests/expected/while_nested.txt)
        ultima_add_run_test(program_while_return
                examples/while_return.ult tests/expected/while_return.txt)
        ultima_add_run_test(program_while_shadow
                examples/while_shadow.ult tests/expected/while_shadow.txt)
        ultima_add_run_test(program_while_bool
                examples/while_bool.ult tests/expected/while_bool.txt)
        ultima_add_run_test(program_while_many_iterations
                examples/while_many_iterations.ult tests/expected/while_many_iterations.txt)

        ultima_add_error_test(reject_narrowing_literal
                examples/narrowing_error.ult "integer literal does not fit in i32")
        ultima_add_error_test(reject_narrowing_variable
                examples/narrowing_variable_error.ult "cannot implicitly convert i64 to i32")
        ultima_add_error_test(reject_oversized_literal
                examples/overflow_literal_error.ult "integer literal does not fit in i64")
        ultima_add_error_test(reject_invalid_character
                examples/invalid_character_error.ult "Unexpected character")
        ultima_add_error_test(reject_trailing_tokens
                examples/trailing_tokens_error.ult "Unexpected token after function")

        ultima_add_error_test(reject_integer_to_bool
                examples/bool_integer_error.ult "cannot implicitly convert integer to bool")
        ultima_add_error_test(reject_bool_arithmetic
                examples/bool_arithmetic_error.ult "cannot implicitly convert bool to integer")
        ultima_add_error_test(reject_bool_relational
                examples/bool_relational_error.ult "ordered comparison requires integers")
        ultima_add_error_test(reject_mixed_equality
                examples/bool_mixed_equality_error.ult "incompatible types in equality comparison")
        ultima_add_error_test(reject_bool_to_int
                examples/bool_to_int_error.ult "cannot implicitly convert bool to integer")

        ultima_add_error_test(reject_if_nonbool
                examples/if_nonbool_error.ult "cannot implicitly convert integer to bool")
        ultima_add_error_test(reject_if_scope
                examples/if_scope_error.ult "unknown identifier: hidden")
        ultima_add_run_test(program_if_single_statement
                examples/if_single_statement.ult tests/expected/if_single_statement.txt)
        ultima_add_error_test(reject_assignment_unknown
                examples/assignment_unknown_error.ult "unknown identifier: missing")
        ultima_add_error_test(reject_assignment_narrowing
                examples/assignment_narrowing_error.ult "cannot implicitly convert i64 to i32")
        ultima_add_error_test(reject_assignment_literal_narrowing
                examples/assignment_literal_narrowing_error.ult "integer literal does not fit in i32")
        ultima_add_error_test(reject_assignment_bool
                examples/assignment_bool_error.ult "cannot implicitly convert integer to bool")
        ultima_add_error_test(reject_assignment_out_of_scope
                examples/assignment_out_of_scope_error.ult "unknown identifier: hidden")
        ultima_add_error_test(reject_assignment_duplicate
                examples/assignment_duplicate_error.ult "duplicate variable: value")

        ultima_add_error_test(reject_while_nonbool
                examples/while_nonbool_error.ult "cannot implicitly convert bool and integer: counter")
        ultima_add_run_test(program_while_single_statement
                examples/while_single_statement.ult tests/expected/while_single_statement.txt)
        ultima_add_error_test(reject_while_scope
                examples/while_scope_error.ult "unknown identifier: hidden")

        # Loop exits and single-statement control flow.
        ultima_add_run_test(program_break_continue
                examples/break_continue.ult tests/expected/break_continue.txt)
        ultima_add_run_test(program_nested_loop_control
                examples/nested_loop_control.ult tests/expected/nested_loop_control.txt)
        ultima_add_run_test(program_unbraced_if
                examples/unbraced_if.ult tests/expected/unbraced_if.txt)
        ultima_add_run_test(program_unbraced_while
                examples/unbraced_while.ult tests/expected/unbraced_while.txt)
        ultima_add_run_test(program_break_immediately
                examples/break_immediately.ult tests/expected/break_immediately.txt)
        ultima_add_run_test(program_break_nested_if
                examples/break_nested_if.ult tests/expected/break_nested_if.txt)
        ultima_add_run_test(program_continue_nested_if
                examples/continue_nested_if.ult tests/expected/continue_nested_if.txt)

        ultima_add_run_test(program_if_both_branches_loop_exit
                examples/if_both_branches_loop_exit.ult tests/expected/if_both_branches_loop_exit.txt)
        ultima_add_run_test(program_unbraced_shadowing
                examples/unbraced_shadowing.ult tests/expected/unbraced_shadowing.txt)

        ultima_add_error_test(reject_break_outside_loop
                examples/break_outside_error.ult "break outside loop")
        ultima_add_error_test(reject_continue_outside_loop
                examples/continue_outside_error.ult "continue outside loop")
        ultima_add_error_test(reject_break_missing_semicolon
                examples/break_semicolon_error.ult "Expected ';' after break")
        ultima_add_error_test(reject_continue_missing_semicolon
                examples/continue_semicolon_error.ult "Expected ';' after continue")
        ultima_add_error_test(reject_if_unbraced_scope
                examples/if_scope_unbraced_error.ult "unknown identifier: hidden")
        ultima_add_error_test(reject_while_unbraced_scope
                examples/while_scope_unbraced_error.ult "unknown identifier: hidden")

        # Classic three-clause for loops (braced and unbraced bodies).
        ultima_add_run_test(program_for_basic
                examples/for_basic.ult tests/expected/for_basic.txt)
        ultima_add_run_test(program_for_single_statement
                examples/for_single_statement.ult tests/expected/for_single_statement.txt)
        ultima_add_run_test(program_for_continue
                examples/for_continue.ult tests/expected/for_continue.txt)
        ultima_add_run_test(program_for_break
                examples/for_break.ult tests/expected/for_break.txt)
        ultima_add_run_test(program_for_nested_unbraced
                examples/for_nested_unbraced.ult tests/expected/for_nested_unbraced.txt)
        ultima_add_run_test(program_for_infinite_break
                examples/for_infinite_break.ult tests/expected/for_infinite_break.txt)
        ultima_add_run_test(program_for_existing_variable
                examples/for_existing_variable.ult tests/expected/for_existing_variable.txt)
        ultima_add_run_test(program_for_no_increment
                examples/for_no_increment.ult tests/expected/for_no_increment.txt)
        ultima_add_run_test(program_for_no_initializer
                examples/for_no_initializer.ult tests/expected/for_no_initializer.txt)
        ultima_add_run_test(program_for_scope_shadow
                examples/for_scope_shadow.ult tests/expected/for_scope_shadow.txt)
        ultima_add_run_test(program_for_early_return
                examples/for_early_return.ult tests/expected/for_early_return.txt)
        ultima_add_run_test(program_for_bool
                examples/for_bool.ult tests/expected/for_bool.txt)
        ultima_add_run_test(program_for_continue_nested
                examples/for_continue_nested.ult tests/expected/for_continue_nested.txt)
        ultima_add_run_test(program_for_body_declaration
                examples/for_body_declaration.ult tests/expected/for_body_declaration.txt)
        ultima_add_run_test(program_for_zero
                examples/for_zero.ult tests/expected/for_zero.txt)
        ultima_add_run_test(program_for_continue_unbraced
                examples/for_continue_unbraced.ult tests/expected/for_continue_unbraced.txt)

        ultima_add_error_test(reject_for_init_scope_error
                examples/for_init_scope_error.ult "unknown identifier: i")
        ultima_add_error_test(reject_for_body_scope_error
                examples/for_body_scope_error.ult "unknown identifier: temp")
        ultima_add_error_test(reject_for_nonbool_error
                examples/for_nonbool_error.ult "cannot implicitly convert bool and integer")
        ultima_add_error_test(reject_for_missing_condition_semicolon_error
                examples/for_missing_condition_semicolon_error.ult "Expected ';' after for condition")
        ultima_add_error_test(reject_for_increment_syntax_error
                examples/for_increment_syntax_error.ult "Expected '=' in for increment")
        ultima_add_error_test(reject_for_missing_rparen_error
                examples/for_missing_rparen_error.ult "Expected ')' after for clauses")
        ultima_add_error_test(reject_for_initializer_call_error
                examples/for_initializer_call_error.ult "Expected declaration or assignment in for initializer")
        ultima_add_error_test(reject_for_increment_unknown_error
                examples/for_increment_unknown_error.ult "unknown identifier: missing")

        # Integer updates and unary negation.
        ultima_add_run_test(program_updates_basic
                examples/updates_basic.ult tests/expected/updates_basic.txt)
        ultima_add_run_test(program_updates_for_single
                examples/updates_for_single.ult tests/expected/updates_for_single.txt)
        ultima_add_run_test(program_updates_for_decrement
                examples/updates_for_decrement.ult tests/expected/updates_for_decrement.txt)
        ultima_add_run_test(program_updates_for_continue
                examples/updates_for_continue.ult tests/expected/updates_for_continue.txt)
        ultima_add_run_test(program_updates_i64
                examples/updates_i64.ult tests/expected/updates_i64.txt)
        ultima_add_run_test(program_updates_nested
                examples/updates_nested.ult tests/expected/updates_nested.txt)
        ultima_add_run_test(program_updates_while_unbraced
                examples/updates_while_unbraced.ult tests/expected/updates_while_unbraced.txt)
        ultima_add_run_test(program_updates_self_reference
                examples/updates_self_reference.ult tests/expected/updates_self_reference.txt)
        ultima_add_run_test(program_updates_negative
                examples/updates_negative.ult tests/expected/updates_negative.txt)
        ultima_add_run_test(program_updates_for_initializer
                examples/updates_for_initializer.ult tests/expected/updates_for_initializer.txt)
        ultima_add_error_test(reject_updates_bool_increment_error
                examples/updates_bool_increment_error.ult "update requires integer variable: flag")
        ultima_add_error_test(reject_updates_bool_compound_error
                examples/updates_bool_compound_error.ult "update requires integer variable: flag")
        ultima_add_error_test(reject_updates_unknown_error
                examples/updates_unknown_error.ult "unknown identifier: missing")
        ultima_add_error_test(reject_updates_narrow_literal_error
                examples/updates_narrow_literal_error.ult "integer literal does not fit in i32")
        ultima_add_error_test(reject_updates_narrow_variable_error
                examples/updates_narrow_variable_error.ult "cannot implicitly convert i64 to i32")
        ultima_add_error_test(reject_updates_missing_semicolon_error
                examples/updates_missing_semicolon_error.ult "Expected ';' after assignment")
        ultima_add_error_test(reject_updates_prefix_error
                examples/updates_prefix_error.ult "Unknown statement")
        ultima_add_error_test(reject_updates_value_expression_error
                examples/updates_value_expression_error.ult "Expected ')'")
        ultima_add_error_test(reject_updates_unary_bool_error
                examples/updates_unary_bool_error.ult "unary negation requires integer")
        ultima_add_error_test(reject_updates_bad_for_increment_error
                examples/updates_bad_for_increment_error.ult "Expected ')' after for clauses")

        # Function declarations, calls, parameters, and recursion.
        ultima_add_run_test(program_functions_basic
                examples/functions_basic.ult tests/expected/functions_basic.txt)
        ultima_add_run_test(program_functions_forward
                examples/functions_forward.ult tests/expected/functions_forward.txt)
        ultima_add_run_test(program_functions_recursion
                examples/functions_recursion.ult tests/expected/functions_recursion.txt)
        ultima_add_run_test(program_functions_nested
                examples/functions_nested.ult tests/expected/functions_nested.txt)
        ultima_add_run_test(program_functions_bool
                examples/functions_bool.ult tests/expected/functions_bool.txt)
        ultima_add_run_test(program_functions_widen
                examples/functions_widen.ult tests/expected/functions_widen.txt)
        ultima_add_run_test(program_functions_zero_args
                examples/functions_zero_args.ult tests/expected/functions_zero_args.txt)
        ultima_add_run_test(program_functions_parameter_mutation
                examples/functions_parameter_mutation.ult tests/expected/functions_parameter_mutation.txt)
        ultima_add_error_test(reject_functions_print_expression
                examples/functions_print_expression.ult "print cannot be used as an expression")
        ultima_add_error_test(reject_functions_wrong_arity
                examples/functions_wrong_arity.ult "wrong number of arguments to add")
        ultima_add_error_test(reject_functions_wrong_type
                examples/functions_wrong_type.ult "cannot implicitly convert bool to integer")
        ultima_add_error_test(reject_functions_duplicate
                examples/functions_duplicate.ult "duplicate function: f")
        ultima_add_error_test(reject_functions_unknown
                examples/functions_unknown.ult "unknown function: no_such_function")
        ultima_add_error_test(reject_functions_duplicate_parameter
                examples/functions_duplicate_parameter.ult "Duplicate parameter name")
        ultima_add_error_test(reject_functions_parameter_scope
                examples/functions_parameter_scope.ult "duplicate variable: x")
        ultima_add_error_test(reject_functions_missing_return
                examples/functions_missing_return.ult "missing return in function: f")
        ultima_add_error_test(reject_functions_bad_return_type
                examples/functions_bad_return_type.ult "cannot implicitly convert integer to bool")
        ultima_add_error_test(reject_functions_missing_main
                examples/functions_missing_main.ult "missing main function")
        ultima_add_error_test(reject_functions_bad_main_signature
                examples/functions_bad_main_signature.ult "main must be i64 main()")
        ultima_add_error_test(reject_functions_print_arity
                examples/functions_print_arity.ult "print expects one argument")
        ultima_add_error_test(reject_functions_narrow_arg
                examples/functions_narrow_arg.ult "cannot implicitly convert i64 to i32")
        ultima_add_error_test(reject_functions_return_narrow
                examples/functions_return_narrow.ult "cannot implicitly convert i64 to i32")
        ultima_add_error_test(reject_functions_shadow_print
                examples/functions_shadow_print.ult "duplicate function: print")
        ultima_add_error_test(reject_functions_empty_args_wrong
                examples/functions_empty_args_wrong.ult "wrong number of arguments to add")

        # Source positions and diagnostic rendering.
        add_executable(ultima_locations_test
                tests/locations_test.c
                src/parser.c src/compiler_arena.c src/compiler_strings.c
                src/token.c
                src/diagnostic.c)
        target_include_directories(ultima_locations_test PRIVATE
                ${CMAKE_CURRENT_SOURCE_DIR}/include)
        target_compile_options(ultima_locations_test PRIVATE -UNDEBUG)
        add_test(NAME source_locations COMMAND $<TARGET_FILE:ultima_locations_test>)

        function(ultima_add_diagnostic_test name source expected_file)
          add_test(NAME ${name}
            COMMAND ${CMAKE_COMMAND}
              -DULTIMA_COMPILER=$<TARGET_FILE:Ultima>
              -DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/${source}
              -DEXPECTED=${CMAKE_CURRENT_SOURCE_DIR}/${expected_file}
              -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/${name}
              -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/run_diagnostic_check.cmake)
        endfunction()

        ultima_add_diagnostic_test(diagnostic_type_error
          examples/diagnostic_type_error.ult tests/expected/diagnostic_type_error.txt)
        ultima_add_diagnostic_test(diagnostic_unknown_identifier
          examples/diagnostic_unknown_identifier.ult tests/expected/diagnostic_unknown_identifier.txt)
        ultima_add_diagnostic_test(diagnostic_parse_error
          examples/diagnostic_parse_error.ult tests/expected/diagnostic_parse_error.txt)
        ultima_add_diagnostic_test(diagnostic_invalid_character
          examples/diagnostic_invalid_character.ult tests/expected/diagnostic_invalid_character.txt)
        ultima_add_diagnostic_test(diagnostic_crlf
          examples/diagnostic_crlf.ult tests/expected/diagnostic_crlf.txt)

        # Optional VS Code diagnostics test: no npm packages or VS Code host required.
        find_program(ULTIMA_NODE_EXECUTABLE NAMES node)
        if(ULTIMA_NODE_EXECUTABLE)
          add_test(NAME vscode_debugger
            COMMAND "${ULTIMA_NODE_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/vscode_debugger_test.js")
          add_test(NAME vscode_diagnostics
            COMMAND "${ULTIMA_NODE_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/vscode_diagnostics_test.js"
              "$<TARGET_FILE:Ultima>")
          add_test(NAME json_diagnostics
            COMMAND "${ULTIMA_NODE_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/json_diagnostics_test.js"
              "$<TARGET_FILE:Ultima>")
          add_test(NAME vscode_logical_formatter
            COMMAND "${ULTIMA_NODE_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/formatter_updates_test.js")
        endif()

        # Logical expressions and short-circuit evaluation.
        ultima_add_run_test(program_logical_basic
                examples/logical_basic.ult tests/expected/logical_basic.txt)
        ultima_add_run_test(program_logical_short_circuit
                examples/logical_short_circuit.ult tests/expected/logical_short_circuit.txt)
        ultima_add_run_test(program_logical_nested
                examples/logical_nested.ult tests/expected/logical_nested.txt)
        ultima_add_run_test(program_logical_control
                examples/logical_control.ult tests/expected/logical_control.txt)
        ultima_add_run_test(program_logical_functions
                examples/logical_functions.ult tests/expected/logical_functions.txt)
        ultima_add_run_test(program_logical_precedence
                examples/logical_precedence.ult tests/expected/logical_precedence.txt)
        ultima_add_run_test(program_logical_wide
                examples/logical_wide.ult tests/expected/logical_wide.txt)
        ultima_add_run_test(program_logical_assignment
                examples/logical_assignment.ult tests/expected/logical_assignment.txt)
        ultima_add_error_test(reject_logical_and_left_int
                examples/logical_and_left_int.ult "logical operators require bool")
        ultima_add_error_test(reject_logical_and_right_int
                examples/logical_and_right_int.ult "logical operators require bool")
        ultima_add_error_test(reject_logical_or_int
                examples/logical_or_int.ult "logical operators require bool")
        ultima_add_error_test(reject_logical_not_int
                examples/logical_not_int.ult "logical not requires bool")
        ultima_add_error_test(reject_logical_bool_to_int
                examples/logical_bool_to_int.ult "cannot implicitly convert bool to integer")
        ultima_add_error_test(reject_logical_skip_invalid_rhs
                examples/logical_skip_invalid_rhs.ult "unknown function: no_such_function")
        ultima_add_error_test(reject_logical_single_ampersand
                examples/logical_single_ampersand.ult "bitwise operators require integers")
        ultima_add_error_test(reject_logical_single_pipe
                examples/logical_single_pipe.ult "bitwise operators require integers")
        ultima_add_error_test(reject_logical_missing_rhs
                examples/logical_missing_rhs.ult "Expected expression")

        # Signed arithmetic and checked division.
        function(ultima_add_arithmetic_runtime_error_test name source expected_message)
          add_test(NAME ${name}
            COMMAND ${CMAKE_COMMAND}
              "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
              "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/${source}"
              "-DEXPECTED_ERROR=${expected_message}"
              "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/${name}"
              "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
              -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_arithmetic_runtime_error.cmake")
        endfunction()

        ultima_add_arithmetic_runtime_error_test(runtime_fundamental_switch_expr_unmatched examples/fundamental_switch_expr_unmatched.ult "unmatched value in exhaustive enum switch")
        ultima_add_arithmetic_runtime_error_test(runtime_fundamental_enum_switch_unmatched examples/fundamental_enum_switch_unmatched.ult "unmatched value in exhaustive enum switch")
        ultima_add_run_test(program_arithmetic_basic examples/arithmetic_basic.ult tests/expected/arithmetic_basic.txt)
        ultima_add_run_test(program_arithmetic_updates examples/arithmetic_updates.ult tests/expected/arithmetic_updates.txt)
        ultima_add_run_test(program_arithmetic_for examples/arithmetic_for.ult tests/expected/arithmetic_for.txt)
        ultima_add_run_test(program_arithmetic_functions examples/arithmetic_functions.ult tests/expected/arithmetic_functions.txt)
        ultima_add_run_test(program_arithmetic_wide examples/arithmetic_wide.ult tests/expected/arithmetic_wide.txt)
        ultima_add_run_test(program_arithmetic_precedence examples/arithmetic_precedence.ult tests/expected/arithmetic_precedence.txt)
        ultima_add_run_test(program_arithmetic_short_circuit examples/arithmetic_short_circuit.ult tests/expected/arithmetic_short_circuit.txt)
        ultima_add_run_test(program_arithmetic_while examples/arithmetic_while.ult tests/expected/arithmetic_while.txt)
        ultima_add_run_test(program_arithmetic_unary examples/arithmetic_unary.ult tests/expected/arithmetic_unary.txt)

        ultima_add_error_test(reject_arithmetic_zero_literal examples/arithmetic_zero_literal_error.ult "division by zero")
        ultima_add_error_test(reject_arithmetic_mod_zero_literal examples/arithmetic_mod_zero_literal_error.ult "division by zero")
        ultima_add_error_test(reject_arithmetic_update_zero examples/arithmetic_update_zero_error.ult "division by zero")
        ultima_add_error_test(reject_arithmetic_mod_update_zero examples/arithmetic_mod_update_zero_error.ult "division by zero")
        ultima_add_error_test(reject_arithmetic_bool_div examples/arithmetic_bool_div_error.ult "arithmetic requires integers")
        ultima_add_error_test(reject_arithmetic_bool_mod examples/arithmetic_bool_mod_error.ult "arithmetic requires integers")
        ultima_add_error_test(reject_arithmetic_bool_update examples/arithmetic_bool_update_error.ult "update requires integer variable")
        ultima_add_error_test(reject_arithmetic_missing_operand examples/arithmetic_missing_operand_error.ult "Expected expression")
        ultima_add_error_test(reject_arithmetic_update_narrowing examples/arithmetic_update_narrowing_error.ult "cannot implicitly convert i64 to i32")

        ultima_add_arithmetic_runtime_error_test(runtime_arithmetic_zero_expression examples/arithmetic_zero_expr_error.ult "division by zero")
        ultima_add_arithmetic_runtime_error_test(runtime_arithmetic_dynamic_zero_div examples/arithmetic_dynamic_zero_div.ult "division by zero")
        ultima_add_arithmetic_runtime_error_test(runtime_arithmetic_dynamic_zero_rem examples/arithmetic_dynamic_zero_rem.ult "division by zero")
        ultima_add_arithmetic_runtime_error_test(runtime_arithmetic_dynamic_zero_assign_div examples/arithmetic_dynamic_zero_assign_div.ult "division by zero")
        ultima_add_arithmetic_runtime_error_test(runtime_arithmetic_dynamic_zero_assign_mod examples/arithmetic_dynamic_zero_assign_mod.ult "division by zero")
        ultima_add_arithmetic_runtime_error_test(runtime_arithmetic_dynamic_zero_nested examples/arithmetic_dynamic_zero_nested.ult "division by zero")
        ultima_add_arithmetic_runtime_error_test(runtime_arithmetic_overflow_i32_div examples/arithmetic_overflow_i32_div.ult "signed division overflow")
        ultima_add_arithmetic_runtime_error_test(runtime_arithmetic_overflow_i32_rem examples/arithmetic_overflow_i32_rem.ult "signed division overflow")
        ultima_add_arithmetic_runtime_error_test(runtime_arithmetic_overflow_i64_div examples/arithmetic_overflow_i64_div.ult "signed division overflow")
        ultima_add_arithmetic_runtime_error_test(runtime_arithmetic_overflow_i64_assign examples/arithmetic_overflow_i64_assign.ult "signed division overflow")

        if(ULTIMA_NODE_EXECUTABLE)
          add_test(NAME vscode_arithmetic_formatter
            COMMAND "${ULTIMA_NODE_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/arithmetic_formatter_test.js")
        endif()

        # Void functions and bare returns.
        ultima_add_run_test(program_void_basic examples/void_basic.ult tests/expected/void_basic.txt)
        ultima_add_run_test(program_void_early_return examples/void_early_return.ult tests/expected/void_early_return.txt)
        ultima_add_run_test(program_void_forward examples/void_forward.ult tests/expected/void_forward.txt)
        ultima_add_run_test(program_void_recursion examples/void_recursion.ult tests/expected/void_recursion.txt)
        ultima_add_run_test(program_void_empty examples/void_empty.ult tests/expected/void_empty.txt)
        ultima_add_run_test(program_void_both_branches_return examples/void_both_branches_return.ult tests/expected/void_both_branches_return.txt)
        ultima_add_run_test(program_void_ignore_value examples/void_ignore_value.ult tests/expected/void_ignore_value.txt)
        ultima_add_run_test(program_void_unbraced_if examples/void_unbraced_if.ult tests/expected/void_unbraced_if.txt)
        ultima_add_run_test(program_void_unbraced_while examples/void_unbraced_while.ult tests/expected/void_unbraced_while.txt)
        ultima_add_run_test(program_void_call_chain examples/void_call_chain.ult tests/expected/void_call_chain.txt)
        ultima_add_run_test(program_void_typed_args examples/void_typed_args.ult tests/expected/void_typed_args.txt)
        ultima_add_run_test(program_void_return_in_for examples/void_return_in_for.ult tests/expected/void_return_in_for.txt)
        ultima_add_run_test(program_void_partial_return examples/void_partial_return.ult tests/expected/void_partial_return.txt)
        ultima_add_run_test(program_void_nested_value_call examples/void_nested_value_call.ult tests/expected/void_nested_value_call.txt)
        ultima_add_run_test(program_void_in_conditional_loop examples/void_in_conditional_loop.ult tests/expected/void_in_conditional_loop.txt)
        ultima_add_error_test(reject_void_main_invalid examples/void_main_invalid.ult "main must be i64 main()")
        ultima_add_error_test(reject_void_in_initializer examples/void_in_initializer.ult "void function cannot be used as a value")
        ultima_add_error_test(reject_void_return_value examples/void_return_value.ult "void function cannot return a value")
        ultima_add_error_test(reject_void_nonvoid_bare_return examples/void_nonvoid_bare_return.ult "non-void function must return a value")
        ultima_add_error_test(reject_void_parameter examples/void_parameter.ult "void is not allowed for parameters")
        ultima_add_error_test(reject_void_local examples/void_local.ult "void is not allowed for variables")
        ultima_add_error_test(reject_void_as_argument examples/void_as_argument.ult "void function cannot be used as a value")
        ultima_add_error_test(reject_void_print_argument examples/void_print_argument.ult "void function cannot be used as a value")
        ultima_add_error_test(reject_void_if_condition examples/void_if_condition.ult "void function cannot be used as a value")
        ultima_add_error_test(reject_void_addition examples/void_addition.ult "void function cannot be used as a value")
        ultima_add_error_test(reject_void_logical examples/void_logical.ult "void function cannot be used as a value")
        ultima_add_error_test(reject_void_comparison examples/void_comparison.ult "void function cannot be used as a value")
        ultima_add_error_test(reject_void_return_from_nonvoid examples/void_return_from_nonvoid.ult "void function cannot be used as a value")
        ultima_add_error_test(reject_void_bool_initializer examples/void_bool_initializer.ult "void function cannot be used as a value")
        ultima_add_error_test(reject_void_return_unreachable_value examples/void_return_unreachable_value.ult "void function cannot return a value")
        ultima_add_error_test(reject_void_missing_semicolon examples/void_missing_semicolon.ult "Expected ';'")

        # Integer widths, signedness, conversions and arithmetic.
        add_executable(ultima_integer_types_parser_test
                tests/integer_types_parser_test.c
                src/parser.c src/compiler_arena.c src/compiler_strings.c
                src/token.c
                src/diagnostic.c)
        target_include_directories(ultima_integer_types_parser_test PRIVATE include)
        target_compile_options(ultima_integer_types_parser_test PRIVATE
                $<$<C_COMPILER_ID:MSVC>:/UNDEBUG>
                $<$<NOT:$<C_COMPILER_ID:MSVC>>:-UNDEBUG>)
        add_test(NAME integer_types_parser COMMAND $<TARGET_FILE:ultima_integer_types_parser_test>)

        ultima_add_run_test(program_integer_large_divisor
                examples/integer_large_divisor.ult tests/expected/integer_large_divisor.txt)
        ultima_add_run_test(program_integer_types_basic examples/integer_types_basic.ult tests/expected/integer_types_basic.txt)
        ultima_add_run_test(program_integer_signed_boundaries examples/integer_signed_boundaries.ult tests/expected/integer_signed_boundaries.txt)
        ultima_add_run_test(program_integer_unsigned_wrap examples/integer_unsigned_wrap.ult tests/expected/integer_unsigned_wrap.txt)
        ultima_add_run_test(program_integer_widen examples/integer_widen.ult tests/expected/integer_widen.txt)
        ultima_add_run_test(program_integer_comparisons examples/integer_comparisons.ult tests/expected/integer_comparisons.txt)
        ultima_add_run_test(program_integer_unsigned_division examples/integer_unsigned_division.ult tests/expected/integer_unsigned_division.txt)
        ultima_add_run_test(program_integer_unbraced_loops examples/integer_unbraced_loops.ult tests/expected/integer_unbraced_loops.txt)
        ultima_add_run_test(program_integer_negative_expression examples/integer_negative_expression.ult tests/expected/integer_negative_expression.txt)
        ultima_add_run_test(program_integer_literal_context examples/integer_literal_context.ult tests/expected/integer_literal_context.txt)

        ultima_add_error_test(reject_integer_bad_i8_high examples/integer_bad_i8_high.ult "integer literal does not fit in i8")
        ultima_add_error_test(reject_integer_bad_i8_low examples/integer_bad_i8_low.ult "integer literal does not fit in i8")
        ultima_add_error_test(reject_integer_bad_u8_high examples/integer_bad_u8_high.ult "integer literal does not fit in u8")
        ultima_add_error_test(reject_integer_bad_u16_high examples/integer_bad_u16_high.ult "integer literal does not fit in u16")
        ultima_add_error_test(reject_integer_bad_u32_high examples/integer_bad_u32_high.ult "integer literal does not fit in u32")
        ultima_add_error_test(reject_integer_bad_u8_negative examples/integer_bad_u8_negative.ult "integer literal does not fit in u8")
        ultima_add_error_test(reject_integer_bad_u64_overflow examples/integer_bad_u64_overflow.ult "Integer literal exceeds u64 range")
        ultima_add_error_test(reject_integer_bad_i64_overflow examples/integer_bad_i64_overflow.ult "integer literal does not fit in i64")
        ultima_add_error_test(reject_integer_bad_negative_i64 examples/integer_bad_negative_i64.ult "Negative integer literal exceeds i64 range")
        ultima_add_error_test(reject_integer_bad_unsigned_to_small_signed examples/integer_bad_unsigned_to_small_signed.ult "cannot implicitly convert u8 to i8")
        ultima_add_error_test(reject_integer_bad_signed_to_unsigned examples/integer_bad_signed_to_unsigned.ult "cannot implicitly convert i8 to u16")
        ultima_add_error_test(reject_integer_bad_unsigned_narrowing examples/integer_bad_unsigned_narrowing.ult "cannot implicitly convert u32 to u16")
        ultima_add_error_test(reject_integer_bad_unsigned_to_signed examples/integer_bad_unsigned_to_signed.ult "cannot implicitly convert u32 to i32")
        ultima_add_error_test(reject_integer_bad_signed_unsigned_common examples/integer_bad_signed_unsigned_common.ult "no safe common integer type")
        ultima_add_error_test(reject_integer_bad_signed_unsigned_add examples/integer_bad_signed_unsigned_add.ult "no safe common integer type")
        ultima_add_error_test(reject_integer_bad_negate_unsigned examples/integer_bad_negate_unsigned.ult "unary negation requires integer of signed type")
        ultima_add_error_test(reject_integer_bad_return_type examples/integer_bad_return_type.ult "cannot implicitly convert i32 to u8")
        ultima_add_error_test(reject_integer_bad_argument_type examples/integer_bad_argument_type.ult "cannot implicitly convert i32 to u8")
        ultima_add_error_test(reject_integer_bad_narrow_compound examples/integer_bad_narrow_compound.ult "cannot implicitly convert i32 to u8")
        ultima_add_error_test(reject_integer_bad_unsigned_literal_compare_negative examples/integer_bad_unsigned_literal_compare_negative.ult "no safe common integer type")

        ultima_add_arithmetic_runtime_error_test(runtime_integer_unsigned_division_zero
                examples/integer_runtime_zero_unsigned.ult "division by zero")
        ultima_add_arithmetic_runtime_error_test(runtime_integer_signed_i8_overflow
                examples/integer_runtime_overflow_i8.ult "signed division overflow")

        # Floating-point syntax, semantic analysis and native execution.
        add_executable(ultima_float_parser_test
                tests/float_parser_test.c src/parser.c src/compiler_arena.c src/compiler_strings.c src/token.c src/diagnostic.c)
        add_executable(ultima_float_semantic_test
                tests/float_semantic_test.c src/semantic.c src/parser.c src/compiler_arena.c src/compiler_strings.c
                src/token.c src/diagnostic.c)
        foreach(test_target IN ITEMS ultima_float_parser_test ultima_float_semantic_test)
                target_include_directories(${test_target} PRIVATE include)
                target_compile_options(${test_target} PRIVATE
                        $<$<C_COMPILER_ID:MSVC>:/UNDEBUG>
                        $<$<NOT:$<C_COMPILER_ID:MSVC>>:-UNDEBUG>)
        endforeach()
        add_test(NAME float_parser COMMAND $<TARGET_FILE:ultima_float_parser_test>)
        add_test(NAME float_semantic COMMAND $<TARGET_FILE:ultima_float_semantic_test>)
        if(ULTIMA_NODE_EXECUTABLE)
          add_test(NAME vscode_float_formatter
            COMMAND "${ULTIMA_NODE_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/float_formatter_test.js")
        endif()

        ultima_add_run_test(program_float_basic examples/float_basic.ult tests/expected/float_basic.txt)
        ultima_add_run_test(program_float_large_literal_comparison
                examples/float_large_literal_comparison.ult
                tests/expected/float_large_literal_comparison.txt)
        ultima_add_run_test(program_float_literals examples/float_literals.ult tests/expected/float_literals.txt)
        ultima_add_run_test(program_float_arithmetic examples/float_arithmetic.ult tests/expected/float_arithmetic.txt)
        ultima_add_run_test(program_float_comparisons examples/float_comparisons.ult tests/expected/float_comparisons.txt)
        ultima_add_run_test(program_float_updates examples/float_updates.ult tests/expected/float_updates.txt)
        ultima_add_run_test(program_float_for examples/float_for.ult tests/expected/float_for.txt)
        ultima_add_run_test(program_float_numeric examples/float_numeric.ult tests/expected/float_numeric.txt)
        ultima_add_run_test(program_float_calls examples/float_calls.ult tests/expected/float_calls.txt)
        ultima_add_run_test(program_float_logic examples/float_logic.ult tests/expected/float_logic.txt)
        ultima_add_run_test(program_float_short_circuit examples/float_short_circuit.ult tests/expected/float_short_circuit.txt)
        ultima_add_run_test(program_float_widen examples/float_widen.ult tests/expected/float_widen.txt)
        ultima_add_run_test(program_float_negative_zero examples/float_negative_zero.ult tests/expected/float_negative_zero.txt)
        ultima_add_run_test(program_float_r32_boundary examples/float_r32_boundary.ult tests/expected/float_r32_boundary.txt)
        ultima_add_run_test(program_float_int_compare examples/float_int_compare.ult tests/expected/float_int_compare.txt)

        ultima_add_error_test(reject_float_to_integer examples/float_to_integer.ult "cannot implicitly convert floating-point to i32")
        ultima_add_error_test(reject_float_to_bool examples/float_to_bool.ult "cannot implicitly convert floating-point to bool")
        ultima_add_error_test(reject_float_narrow examples/float_narrow.ult "cannot implicitly convert r64 to r32")
        ultima_add_error_test(reject_float_i32_to_r32 examples/float_i32_to_r32.ult "cannot implicitly convert i32 to r32")
        ultima_add_error_test(reject_float_i64_to_r64 examples/float_i64_to_r64.ult "cannot implicitly convert i64 to r64")
        ultima_add_error_test(reject_float_u64_to_r64 examples/float_u64_to_r64.ult "cannot implicitly convert u64 to r64")
        ultima_add_error_test(reject_float_modulo examples/float_modulo.ult "remainder requires integer operands")
        ultima_add_error_test(reject_float_mod_assign examples/float_mod_assign.ult "remainder requires integer operands")
        ultima_add_error_test(reject_float_if_condition examples/float_if_condition.ult "cannot implicitly convert floating-point to bool")
        ultima_add_error_test(reject_float_overflow examples/float_overflow.ult "Floating-point literal is invalid or out of range")
        ultima_add_error_test(reject_float_r32_overflow examples/float_r32_overflow.ult "floating-point literal does not fit in r32")
        ultima_add_error_test(reject_float_inexact_int_r32 examples/float_inexact_int_r32.ult "integer literal is not exactly representable in r32")
        ultima_add_error_test(reject_float_inexact_int_r64 examples/float_inexact_int_r64.ult "integer literal is not exactly representable in r64")
        ultima_add_error_test(reject_float_add_bool examples/float_add_bool.ult "cannot implicitly convert bool")
        ultima_add_error_test(reject_float_bad_exponent examples/float_bad_exponent.ult "Invalid floating-point exponent")
        ultima_add_error_test(reject_float_return_integer examples/float_return_integer.ult "cannot implicitly convert r32 to i32")
        ultima_add_error_test(reject_float_bad_equality examples/float_bad_equality.ult "incompatible types in equality comparison")
        ultima_add_error_test(reject_float_r64_to_r32_arg examples/float_r64_to_r32_arg.ult "cannot implicitly convert r64 to r32")
        ultima_add_error_test(reject_float_mixed_int_r32_var examples/float_mixed_int_r32_var.ult "no safe common integer type")
        ultima_add_error_test(reject_float_unsupported_dot examples/float_unsupported_dot.ult "Expected ';'")

        # Characters, UTF-8 strings, escaping and editor formatting.
        add_executable(ultima_text_parser_test
                tests/text_parser_test.c src/parser.c src/compiler_arena.c src/compiler_strings.c src/token.c src/diagnostic.c)
        add_executable(ultima_text_semantic_test
                tests/text_semantic_test.c src/semantic.c src/parser.c src/compiler_arena.c src/compiler_strings.c
                src/token.c src/diagnostic.c)
        foreach(test_target IN ITEMS ultima_text_parser_test ultima_text_semantic_test)
                target_include_directories(${test_target} PRIVATE include)
                target_compile_options(${test_target} PRIVATE
                        $<$<C_COMPILER_ID:MSVC>:/UNDEBUG>
                        $<$<NOT:$<C_COMPILER_ID:MSVC>>:-UNDEBUG>)
        endforeach()
        add_test(NAME text_parser COMMAND $<TARGET_FILE:ultima_text_parser_test>)
        add_test(NAME text_semantic COMMAND $<TARGET_FILE:ultima_text_semantic_test>)
        if(ULTIMA_NODE_EXECUTABLE)
          add_test(NAME vscode_text_formatter
            COMMAND "${ULTIMA_NODE_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/text_formatter_test.js")
        endif()

        ultima_add_run_test(program_text_basic examples/text_basic.ult tests/expected/text_basic.txt)
        ultima_add_run_test(program_text_escapes examples/text_escapes.ult tests/expected/text_escapes.txt)
        ultima_add_run_test(program_text_empty examples/text_empty.ult tests/expected/text_empty.txt)
        ultima_add_run_test(program_text_forward examples/text_forward.ult tests/expected/text_forward.txt)
        ultima_add_run_test(program_text_conditionals examples/text_conditionals.ult tests/expected/text_conditionals.txt)
        ultima_add_run_test(program_text_char_compare examples/text_char_compare.ult tests/expected/text_char_compare.txt)
        ultima_add_run_test(program_text_unicode examples/text_unicode.ult tests/expected/text_unicode.txt)
        ultima_add_run_test(program_text_shadow examples/text_shadow.ult tests/expected/text_shadow.txt)
        ultima_add_run_test(program_text_escaped_newline examples/text_escaped_newline.ult tests/expected/text_escaped_newline.txt)

        ultima_add_error_test(reject_text_bad_char_multi examples/text_bad_char_multi.ult "char literal must contain exactly one ASCII byte")
        ultima_add_error_test(reject_text_bad_char_empty examples/text_bad_char_empty.ult "char literal must contain exactly one ASCII byte")
        ultima_add_error_test(reject_text_bad_char_unicode examples/text_bad_char_unicode.ult "char literal must contain exactly one ASCII byte")
        ultima_add_error_test(reject_text_bad_escape examples/text_bad_escape.ult "Unsupported escape sequence")
        ultima_add_error_test(reject_text_bad_char_escape examples/text_bad_char_escape.ult "Unsupported escape sequence")
        ultima_add_error_test(reject_text_bad_unterminated examples/text_bad_unterminated.ult "Unterminated quoted literal")
        ultima_add_error_test(reject_text_bad_newline examples/text_bad_newline.ult "Unterminated quoted literal")
        ultima_add_error_test(reject_text_bad_embedded_nul examples/text_bad_embedded_nul.ult "String literal cannot contain NUL bytes")
        ultima_add_error_test(reject_text_bad_char_to_int examples/text_bad_char_to_int.ult "cannot implicitly convert char to i32")
        ultima_add_error_test(reject_text_bad_string_to_int examples/text_bad_string_to_int.ult "cannot implicitly convert str to i32")
        ultima_add_error_test(reject_text_bad_string_to_char examples/text_bad_string_to_char.ult "cannot implicitly convert str to char")
        ultima_add_error_test(reject_text_bad_char_to_str examples/text_bad_char_to_str.ult "cannot implicitly convert char to str")
        ultima_add_error_test(reject_text_bad_string_to_bool examples/text_bad_string_to_bool.ult "cannot implicitly convert str to bool")
        ultima_add_error_test(reject_text_bad_string_arithmetic examples/text_bad_string_arithmetic.ult "cannot implicitly convert numeric expression to str")
        ultima_add_error_test(reject_text_bad_char_arithmetic examples/text_bad_char_arithmetic.ult "cannot implicitly convert numeric expression to char")
        ultima_add_error_test(reject_text_bad_string_equality examples/text_bad_string_equality.ult "incompatible types in equality comparison")
        ultima_add_error_test(reject_text_bad_char_order examples/text_bad_char_order.ult "ordered comparison requires integers")
        ultima_add_error_test(reject_text_bad_str_condition examples/text_bad_str_condition.ult "cannot implicitly convert str to bool")
        ultima_add_error_test(reject_text_bad_char_condition examples/text_bad_char_condition.ult "cannot implicitly convert char to bool")
        ultima_add_error_test(reject_text_bad_str_update examples/text_bad_str_update.ult "update requires integer variable")
        ultima_add_error_test(reject_text_bad_char_increment examples/text_bad_char_increment.ult "update requires integer variable")
        ultima_add_error_test(reject_text_bad_str_argument examples/text_bad_str_argument.ult "cannot implicitly convert integer to str")
        ultima_add_error_test(reject_text_bad_char_argument examples/text_bad_char_argument.ult "cannot implicitly convert integer to char")
        ultima_add_error_test(reject_text_bad_str_return examples/text_bad_str_return.ult "cannot implicitly convert integer to str")
        ultima_add_error_test(reject_text_bad_char_return examples/text_bad_char_return.ult "cannot implicitly convert bool to char")

        # Fixed-size local arrays and checked indexed access.
        add_executable(ultima_arrays_parser_test
                tests/arrays_parser_test.c src/parser.c src/compiler_arena.c src/compiler_strings.c src/token.c src/diagnostic.c)
        add_executable(ultima_arrays_semantic_test
                tests/arrays_semantic_test.c src/semantic.c src/parser.c src/compiler_arena.c src/compiler_strings.c
                src/token.c src/diagnostic.c)
        foreach(test_target IN ITEMS ultima_arrays_parser_test ultima_arrays_semantic_test)
                target_include_directories(${test_target} PRIVATE include)
                target_compile_options(${test_target} PRIVATE
                        $<$<C_COMPILER_ID:MSVC>:/UNDEBUG>
                        $<$<NOT:$<C_COMPILER_ID:MSVC>>:-UNDEBUG>)
        endforeach()
        add_test(NAME arrays_parser COMMAND $<TARGET_FILE:ultima_arrays_parser_test>)
        add_test(NAME arrays_semantic COMMAND $<TARGET_FILE:ultima_arrays_semantic_test>)

        ultima_add_run_test(program_arrays_basic examples/arrays_basic.ult tests/expected/arrays_basic.txt)
        ultima_add_run_test(program_arrays_integers examples/arrays_integers.ult tests/expected/arrays_integers.txt)
        ultima_add_run_test(program_arrays_floats examples/arrays_floats.ult tests/expected/arrays_floats.txt)
        ultima_add_run_test(program_arrays_text examples/arrays_text.ult tests/expected/arrays_text.txt)
        ultima_add_run_test(program_arrays_bool examples/arrays_bool.ult tests/expected/arrays_bool.txt)
        ultima_add_run_test(program_arrays_functions examples/arrays_functions.ult tests/expected/arrays_functions.txt)
        ultima_add_run_test(program_arrays_nested examples/arrays_nested.ult tests/expected/arrays_nested.txt)
        ultima_add_run_test(program_arrays_scope examples/arrays_scope.ult tests/expected/arrays_scope.txt)
        ultima_add_run_test(program_arrays_while examples/arrays_while.ult tests/expected/arrays_while.txt)
        ultima_add_run_test(program_arrays_for examples/arrays_for.ult tests/expected/arrays_for.txt)
        ultima_add_run_test(program_arrays_short_circuit examples/arrays_short_circuit.ult tests/expected/arrays_short_circuit.txt)
        ultima_add_run_test(program_arrays_loop_init examples/arrays_loop_init.ult tests/expected/arrays_loop_init.txt)
        ultima_add_run_test(program_arrays_widen examples/arrays_widen.ult tests/expected/arrays_widen.txt)
        ultima_add_run_test(program_arrays_zero_index examples/arrays_zero_index.ult tests/expected/arrays_zero_index.txt)
        ultima_add_run_test(program_arrays_unbraced_if examples/arrays_unbraced_if.ult tests/expected/arrays_unbraced_if.txt)

        ultima_add_error_test(reject_arrays_zero_length examples/arrays_bad_zero_length.ult "Array length must be a positive representable integer")
        ultima_add_error_test(reject_arrays_unrepresentable_size examples/arrays_bad_large_length.ult "array object size exceeds native addressable range")
        ultima_add_error_test(reject_arrays_non_literal_length examples/arrays_bad_non_literal_length.ult "comptime currently requires")
        ultima_add_error_test(reject_arrays_float_length examples/arrays_bad_float_length.ult "Array length must be a positive representable integer")
        ultima_add_error_test(reject_arrays_missing_length examples/arrays_bad_missing_length.ult "Array length must be a positive integer expression")
        ultima_add_error_test(reject_arrays_short_initializers examples/arrays_bad_short_initializers.ult "Array initializer must have exactly the declared number of values")
        ultima_add_error_test(reject_arrays_long_initializers examples/arrays_bad_long_initializers.ult "Too many array initializer values")
        ultima_add_error_test(reject_arrays_missing_initializer examples/arrays_bad_missing_initializer.ult "Expected '=' before array initializer")
        ultima_add_error_test(reject_arrays_bad_scalar_fill examples/arrays_bad_wrong_initializer.ult "cannot implicitly convert bool to integer")
        ultima_add_error_test(reject_arrays_literal_oob examples/arrays_bad_literal_oob.ult "array index out of bounds")
        ultima_add_error_test(reject_arrays_literal_negative examples/arrays_bad_literal_negative.ult "array index out of bounds")
        ultima_add_error_test(reject_arrays_literal_u64_oob examples/arrays_bad_literal_u64_oob.ult "array index out of bounds")
        ultima_add_error_test(reject_arrays_float_index examples/arrays_bad_float_index.ult "array index must be an integer")
        ultima_add_error_test(reject_arrays_bool_index examples/arrays_bad_bool_index.ult "array index must be an integer")
        ultima_add_error_test(reject_arrays_string_index examples/arrays_bad_string_index.ult "array index must be an integer")
        ultima_add_error_test(reject_arrays_bad_element_type examples/arrays_bad_bad_element_type.ult "cannot implicitly convert bool to integer")
        ultima_add_error_test(reject_arrays_bad_assignment_type examples/arrays_bad_bad_assignment_type.ult "cannot implicitly convert str to i32")
        ultima_add_error_test(reject_arrays_whole_value examples/arrays_bad_whole_value.ult "array cannot be used as a value")
        ultima_add_error_test(reject_arrays_copy_length examples/arrays_bad_whole_assignment.ult "array copy requires matching known lengths")
        ultima_add_error_test(reject_arrays_index_scalar examples/arrays_bad_index_scalar.ult "indexing requires an array")
        ultima_add_error_test(reject_arrays_unknown_array examples/arrays_bad_unknown_array.ult "unknown identifier")
        ultima_add_error_test(reject_arrays_out_of_scope examples/arrays_bad_out_of_scope.ult "unknown identifier")
        ultima_add_error_test(reject_arrays_missing_bracket examples/arrays_bad_missing_bracket.ult "Expected ']' after array index")
        ultima_add_error_test(reject_arrays_missing_assignment examples/arrays_bad_missing_assignment.ult "Expected '=' after array index")
        ultima_add_error_test(reject_arrays_bool_from_int examples/arrays_bad_bool_from_int.ult "cannot implicitly convert integer to bool")
        ultima_add_error_test(reject_arrays_argument_too_small examples/arrays_bad_no_array_param.ult "array argument does not provide the required bounds")
        ultima_add_error_test(reject_arrays_legacy_declarator examples/arrays_bad_legacy_declarator.ult "Array length must follow the type")
        ultima_add_error_test(reject_arrays_missing_type_bracket examples/arrays_bad_missing_type_bracket.ult "Expected ']' after array length")

        ultima_add_arithmetic_runtime_error_test(runtime_arrays_runtime_upper examples/arrays_runtime_upper.ult "array index out of bounds")
        ultima_add_arithmetic_runtime_error_test(runtime_arrays_runtime_negative examples/arrays_runtime_negative.ult "array index out of bounds")
        ultima_add_arithmetic_runtime_error_test(runtime_arrays_runtime_u64 examples/arrays_runtime_u64.ult "array index out of bounds")
        ultima_add_arithmetic_runtime_error_test(runtime_arrays_runtime_nested examples/arrays_runtime_nested.ult "array index out of bounds")

        # Named structs, initializer validation and field access.
        add_executable(ultima_structs_parser_test
                tests/structs_parser_test.c src/parser.c src/compiler_arena.c src/compiler_strings.c src/token.c src/diagnostic.c)
        add_executable(ultima_structs_semantic_test
                tests/structs_semantic_test.c src/semantic.c src/parser.c src/compiler_arena.c src/compiler_strings.c
                src/token.c src/diagnostic.c)
        foreach(test_target IN ITEMS ultima_structs_parser_test ultima_structs_semantic_test)
                target_include_directories(${test_target} PRIVATE include)
                target_compile_options(${test_target} PRIVATE
                        $<$<C_COMPILER_ID:MSVC>:/UNDEBUG>
                        $<$<NOT:$<C_COMPILER_ID:MSVC>>:-UNDEBUG>)
        endforeach()
        add_test(NAME structs_parser COMMAND $<TARGET_FILE:ultima_structs_parser_test>)
        add_test(NAME structs_semantic COMMAND $<TARGET_FILE:ultima_structs_semantic_test>)

        ultima_add_run_test(program_structs_basic examples/structs_basic.ult tests/expected/structs_basic.txt)
        ultima_add_run_test(program_structs_scopes examples/structs_scopes.ult tests/expected/structs_scopes.txt)
        ultima_add_run_test(program_structs_loops examples/structs_loops.ult tests/expected/structs_loops.txt)
        ultima_add_run_test(program_structs_forward examples/structs_forward.ult tests/expected/structs_forward.txt)
        ultima_add_run_test(program_structs_comparisons examples/structs_comparisons.ult tests/expected/structs_comparisons.txt)
        ultima_add_run_test(program_structs_widen examples/structs_widen.ult tests/expected/structs_widen.txt)
        ultima_add_run_test(program_structs_unicode examples/structs_unicode.ult tests/expected/structs_unicode.txt)
        ultima_add_run_test(program_structs_fields_as_arguments examples/structs_fields_as_arguments.ult tests/expected/structs_fields_as_arguments.txt)
        ultima_add_run_test(program_structs_multiple examples/structs_multiple.ult tests/expected/structs_multiple.txt)
        ultima_add_run_test(program_structs_array_compat examples/structs_array_compat.ult tests/expected/structs_array_compat.txt)
        ultima_add_error_test(reject_structs_bad_unknown_type examples/structs_bad_unknown_type.ult "unknown struct type")
        ultima_add_error_test(reject_structs_bad_duplicate_struct examples/structs_bad_duplicate_struct.ult "duplicate struct")
        ultima_add_error_test(reject_structs_bad_duplicate_field examples/structs_bad_duplicate_field.ult "Duplicate struct field")
        ultima_add_error_test(reject_structs_bad_void_field examples/structs_bad_void_field.ult "struct field cannot be void")
        ultima_add_error_test(reject_structs_bad_array_field examples/structs_bad_array_field.ult "Array fields are not supported yet")
        ultima_add_error_test(reject_structs_bad_empty examples/structs_bad_empty.ult "Struct must declare at least one field")
        ultima_add_error_test(reject_structs_bad_short_init examples/structs_bad_short_init.ult "struct initializer field count mismatch")
        ultima_add_error_test(reject_structs_bad_long_init examples/structs_bad_long_init.ult "struct initializer field count mismatch")
        ultima_add_error_test(reject_structs_bad_init_type examples/structs_bad_init_type.ult "cannot implicitly convert bool to integer")
        ultima_add_error_test(reject_structs_bad_unknown_field examples/structs_bad_unknown_field.ult "unknown struct field")
        ultima_add_error_test(reject_structs_bad_unknown_field_assign examples/structs_bad_unknown_field_assign.ult "unknown struct field")
        ultima_add_error_test(reject_structs_bad_scalar_field examples/structs_bad_scalar_field.ult "field access requires a struct")
        ultima_add_error_test(reject_structs_bad_field_assignment_type examples/structs_bad_field_assignment_type.ult "cannot implicitly convert integer to str")
        ultima_add_error_test(reject_structs_bad_whole_value examples/structs_bad_whole_value.ult "struct cannot be used as a whole value")
        ultima_add_error_test(reject_structs_bad_whole_assignment examples/structs_bad_whole_assignment.ult "compound assignment requires numeric type")
        ultima_add_error_test(reject_structs_bad_scope examples/structs_bad_scope.ult "unknown identifier")
        ultima_add_error_test(reject_structs_bad_missing_field_name examples/structs_bad_missing_field_name.ult "Expected struct field name")
        ultima_add_error_test(reject_structs_bad_missing_dot_field examples/structs_bad_missing_dot_field.ult "Expected field name after '.'")
        ultima_add_error_test(reject_structs_bad_field_type_mismatch examples/structs_bad_field_type_mismatch.ult "cannot implicitly convert i32 to bool")
        ultima_add_error_test(reject_structs_bad_undeclared_struct_variable examples/structs_bad_undeclared_struct_variable.ult "unknown struct type")

        ultima_add_run_test(program_structs_tagged_only examples/structs_tagged_only.ult tests/expected/structs_tagged_only.txt)
        ultima_add_run_test(program_structs_alias_same examples/structs_alias_same.ult tests/expected/structs_alias_same.txt)
        ultima_add_run_test(program_structs_alias_distinct examples/structs_alias_distinct.ult tests/expected/structs_alias_distinct.txt)
        ultima_add_run_test(program_structs_alias_forward examples/structs_alias_forward.ult tests/expected/structs_alias_forward.txt)
        ultima_add_run_test(program_structs_tag_alias_namespace examples/structs_tag_alias_namespace.ult tests/expected/structs_tag_alias_namespace.txt)
        ultima_add_error_test(reject_structs_bad_bare_tag examples/structs_bad_bare_tag.ult "struct type requires 'struct PlainPoint' unless aliased")
        ultima_add_error_test(reject_structs_bad_bare_tag_distinct_alias examples/structs_bad_bare_tag_distinct_alias.ult "struct type requires 'struct PlainPoint' unless aliased")
        ultima_add_error_test(reject_structs_bad_unknown_alias examples/structs_bad_unknown_alias.ult "unknown struct type: Missing")
        ultima_add_error_test(reject_structs_bad_duplicate_alias examples/structs_bad_duplicate_alias.ult "duplicate struct alias")
        ultima_add_error_test(reject_structs_bad_missing_alias_name examples/structs_bad_missing_alias_name.ult "Expected alias name after 'alias'")
        ultima_add_error_test(reject_structs_bad_missing_alias_brace examples/structs_bad_missing_alias_brace.ult "Expected '{' after struct name or alias")
        ultima_add_error_test(reject_structs_bad_unknown_qualified_tag examples/structs_bad_unknown_qualified_tag.ult "unknown struct type: Point")
        ultima_add_error_test(reject_structs_bad_alias_function_collision examples/structs_bad_alias_function_collision.ult "duplicate function: make")

        ultima_add_run_test(program_struct_values_basic examples/struct_values_basic.ult tests/expected/struct_values_basic.txt)
        ultima_add_run_test(program_struct_values_tagged examples/struct_values_tagged.ult tests/expected/struct_values_tagged.txt)
        ultima_add_run_test(program_struct_values_forward examples/struct_values_forward.ult tests/expected/struct_values_forward.txt)
        ultima_add_run_test(program_struct_values_nested examples/struct_values_nested.ult tests/expected/struct_values_nested.txt)
        ultima_add_run_test(program_struct_values_if_return examples/struct_values_if_return.ult tests/expected/struct_values_if_return.txt)
        ultima_add_run_test(program_struct_values_swaps examples/struct_values_swaps.ult tests/expected/struct_values_swaps.txt)
        ultima_add_run_test(program_struct_values_scopes examples/struct_values_scopes.ult tests/expected/struct_values_scopes.txt)
        ultima_add_run_test(program_struct_values_ignore_return examples/struct_values_ignore_return.ult tests/expected/struct_values_ignore_return.txt)
        ultima_add_run_test(program_struct_values_string examples/struct_values_string.ult tests/expected/struct_values_string.txt)
        ultima_add_run_test(program_struct_values_loops examples/struct_values_loops.ult tests/expected/struct_values_loops.txt)
        ultima_add_run_test(program_struct_values_recursion examples/struct_values_recursion.ult tests/expected/struct_values_recursion.txt)
        ultima_add_error_test(reject_struct_values_bad_assignment_type examples/struct_values_bad_assignment_type.ult "incompatible struct types")
        ultima_add_error_test(reject_struct_values_bad_initializer_type examples/struct_values_bad_initializer_type.ult "incompatible struct types")
        ultima_add_error_test(reject_struct_values_bad_arg_type examples/struct_values_bad_arg_type.ult "incompatible struct types")
        ultima_add_error_test(reject_struct_values_bad_return_type examples/struct_values_bad_return_type.ult "incompatible struct types")
        ultima_add_error_test(reject_struct_values_bad_unknown_return examples/struct_values_bad_unknown_return.ult "unknown struct type: Missing")
        ultima_add_error_test(reject_struct_values_bad_unknown_parameter examples/struct_values_bad_unknown_parameter.ult "unknown struct type: Missing")
        ultima_add_error_test(reject_struct_values_bad_tag_as_alias examples/struct_values_bad_tag_as_alias.ult "struct type requires 'struct S' unless aliased")
        ultima_add_error_test(reject_struct_values_bad_param_bare_tag examples/struct_values_bad_param_bare_tag.ult "struct type requires 'struct S' unless aliased")
        ultima_add_error_test(reject_struct_values_bad_primitive examples/struct_values_bad_primitive.ult "expected struct value")
        ultima_add_error_test(reject_struct_values_bad_scalar_return examples/struct_values_bad_scalar_return.ult "expected struct value")
        ultima_add_error_test(reject_struct_values_bad_struct_to_int examples/struct_values_bad_struct_to_int.ult "struct cannot be used as a whole value")
        ultima_add_error_test(reject_struct_values_bad_compound examples/struct_values_bad_compound.ult "compound assignment requires numeric type")
        ultima_add_error_test(reject_struct_values_bad_arity examples/struct_values_bad_arity.ult "wrong number of arguments")
        ultima_add_error_test(reject_struct_values_bad_void_call examples/struct_values_bad_void_call.ult "expected struct value")
        ultima_add_error_test(reject_struct_values_bad_missing_return examples/struct_values_bad_missing_return.ult "missing return")
        ultima_add_error_test(reject_struct_values_bad_field_value_param examples/struct_values_bad_field_value_param.ult "expected struct value")

        ultima_add_error_test(reject_struct_values_bad_print_result examples/struct_values_bad_print_result.ult "struct cannot be used as a whole value")

        ultima_add_run_test(program_aggregates_nested_basic examples/aggregates_nested_basic.ult tests/expected/aggregates_nested_basic.txt)
        ultima_add_run_test(program_aggregates_array_basic examples/aggregates_array_basic.ult tests/expected/aggregates_array_basic.txt)
        ultima_add_run_test(program_aggregates_forward examples/aggregates_forward.ult tests/expected/aggregates_forward.txt)
        ultima_add_run_test(program_aggregates_tag_array examples/aggregates_tag_array.ult tests/expected/aggregates_tag_array.txt)
        ultima_add_run_test(program_aggregates_nested_copy examples/aggregates_nested_copy.ult tests/expected/aggregates_nested_copy.txt)
        ultima_add_run_test(program_aggregates_array_loop examples/aggregates_array_loop.ult tests/expected/aggregates_array_loop.txt)
        ultima_add_run_test(program_aggregates_nested_assignment examples/aggregates_nested_assignment.ult tests/expected/aggregates_nested_assignment.txt)
        ultima_add_run_test(program_aggregates_array_values examples/aggregates_array_values.ult tests/expected/aggregates_array_values.txt)
        ultima_add_run_test(program_aggregates_multi_level examples/aggregates_multi_level.ult tests/expected/aggregates_multi_level.txt)
        ultima_add_run_test(program_aggregates_array_nested examples/aggregates_array_nested.ult tests/expected/aggregates_array_nested.txt)
        ultima_add_run_test(program_aggregates_array_index_func examples/aggregates_array_index_func.ult tests/expected/aggregates_array_index_func.txt)
        ultima_add_run_test(program_aggregates_forward_alias examples/aggregates_forward_alias.ult tests/expected/aggregates_forward_alias.txt)
        ultima_add_run_test(program_aggregates_primitive_interop examples/aggregates_primitive_interop.ult tests/expected/aggregates_primitive_interop.txt)
        ultima_add_run_test(program_aggregates_scopes examples/aggregates_scopes.ult tests/expected/aggregates_scopes.txt)
        ultima_add_run_test(program_aggregates_array_select examples/aggregates_array_select.ult tests/expected/aggregates_array_select.txt)
        ultima_add_run_test(program_aggregates_field_in_nested_init examples/aggregates_field_in_nested_init.ult tests/expected/aggregates_field_in_nested_init.txt)
        ultima_add_error_test(reject_aggregates_bad_unknown_field_type examples/aggregates_bad_unknown_field_type.ult "unknown struct type: Missing")
        ultima_add_error_test(reject_aggregates_bad_missing_alias_field examples/aggregates_bad_missing_alias_field.ult "struct type requires 'struct PlainPoint' unless aliased")
        ultima_add_error_test(reject_aggregates_bad_recursive_direct examples/aggregates_bad_recursive_direct.ult "recursive struct value layout")
        ultima_add_error_test(reject_aggregates_bad_recursive_indirect examples/aggregates_bad_recursive_indirect.ult "recursive struct value layout")
        ultima_add_error_test(reject_aggregates_bad_nested_arity examples/aggregates_bad_nested_arity.ult "struct initializer field count mismatch")
        ultima_add_error_test(reject_aggregates_bad_nested_scalar examples/aggregates_bad_nested_scalar.ult "expected struct value")
        ultima_add_error_test(reject_aggregates_bad_nested_value_type examples/aggregates_bad_nested_value_type.ult "incompatible struct types")
        ultima_add_error_test(reject_aggregates_bad_array_count examples/aggregates_bad_array_count.ult "Array initializer must have exactly")
        ultima_add_error_test(reject_aggregates_bad_array_element_count examples/aggregates_bad_array_element_count.ult "struct initializer field count mismatch")
        ultima_add_error_test(reject_aggregates_bad_array_element_type examples/aggregates_bad_array_element_type.ult "expected struct value")
        ultima_add_error_test(reject_aggregates_bad_array_nominal examples/aggregates_bad_array_nominal.ult "incompatible struct types")
        ultima_add_error_test(reject_aggregates_bad_array_literal_index examples/aggregates_bad_array_literal_index.ult "array index out of bounds")
        ultima_add_error_test(reject_aggregates_bad_array_index_bool examples/aggregates_bad_array_index_bool.ult "array index must be an integer")
        ultima_add_error_test(reject_aggregates_bad_field examples/aggregates_bad_field.ult "unknown struct field")
        ultima_add_error_test(reject_aggregates_bad_nested_wrong_field examples/aggregates_bad_nested_wrong_field.ult "unknown struct field")
        ultima_add_error_test(reject_aggregates_bad_field_scalar examples/aggregates_bad_field_scalar.ult "field access requires a struct")
        ultima_add_error_test(reject_aggregates_bad_array_assign_mismatch examples/aggregates_bad_array_assign_mismatch.ult "incompatible struct types")
        ultima_add_error_test(reject_aggregates_bad_field_assign_mismatch examples/aggregates_bad_field_assign_mismatch.ult "incompatible struct types")
        ultima_add_error_test(reject_aggregates_bad_array_value examples/aggregates_bad_array_value.ult "array cannot be used as a value")
        ultima_add_error_test(reject_aggregates_bad_array_type_length examples/aggregates_bad_array_type_length.ult "Array length must be a positive representable integer")
        ultima_add_error_test(reject_aggregates_bad_legacy_array examples/aggregates_bad_legacy_array.ult "Array length must follow the type")

        ultima_add_run_test(program_aggregates_return_nested examples/aggregates_return_nested.ult tests/expected/aggregates_return_nested.txt)
        ultima_add_arithmetic_runtime_error_test(runtime_aggregates_upper examples/aggregates_runtime_upper.ult "array index out of bounds")
        ultima_add_arithmetic_runtime_error_test(runtime_aggregates_negative examples/aggregates_runtime_negative.ult "array index out of bounds")

        # Array copies, fills, borrowed parameters, and raw pointers.
        ultima_add_run_test(program_arrays_fill_large examples/arrays_fill_large.ult tests/expected/arrays_fill_large.txt)
        ultima_add_run_test(program_arrays_copy_values examples/arrays_copy_values.ult tests/expected/arrays_copy_values.txt)
        ultima_add_run_test(program_arrays_fill_once examples/arrays_fill_once.ult tests/expected/arrays_fill_once.txt)
        ultima_add_run_test(program_arrays_fill_text_float examples/arrays_fill_text_float.ult tests/expected/arrays_fill_text_float.txt)
        ultima_add_run_test(program_arrays_struct_copy_fill examples/arrays_struct_copy_fill.ult tests/expected/arrays_struct_copy_fill.txt)
        ultima_add_run_test(program_arrays_borrow_bounded examples/arrays_borrow_bounded.ult tests/expected/arrays_borrow_bounded.txt)
        ultima_add_run_test(program_arrays_borrow_unsized examples/arrays_borrow_unsized.ult tests/expected/arrays_borrow_unsized.txt)
        ultima_add_run_test(program_arrays_borrow_copy examples/arrays_borrow_copy.ult tests/expected/arrays_borrow_copy.txt)
        ultima_add_run_test(program_arrays_borrow_struct examples/arrays_borrow_struct.ult tests/expected/arrays_borrow_struct.txt)
        ultima_add_run_test(program_pointers_iterate examples/pointers_iterate.ult tests/expected/pointers_iterate.txt)
        ultima_add_run_test(program_pointers_offsets examples/pointers_offsets.ult tests/expected/pointers_offsets.txt)
        ultima_add_run_test(program_pointers_address examples/pointers_address.ult tests/expected/pointers_address.txt)
        ultima_add_run_test(program_pointers_struct examples/pointers_struct.ult tests/expected/pointers_struct.txt)
        ultima_add_error_test(reject_arrays_copy_element_mismatch examples/arrays_copy_element_mismatch.ult "incompatible array element types")
        ultima_add_error_test(reject_arrays_borrow_unknown_bound examples/arrays_borrow_unknown_bound.ult "array argument does not provide the required bounds")
        ultima_add_error_test(reject_arrays_borrow_raw_bound examples/arrays_borrow_raw_bound.ult "array argument does not provide the required bounds")
        ultima_add_error_test(reject_arrays_borrow_wrong_element examples/arrays_borrow_wrong_element.ult "incompatible pointer element types")
        ultima_add_error_test(reject_arrays_borrow_unknown_fill examples/arrays_borrow_unknown_fill.ult "cannot assign an array with unknown bounds")
        ultima_add_error_test(reject_arrays_borrow_literal_oob examples/arrays_borrow_literal_oob.ult "array index out of bounds")
        ultima_add_error_test(reject_arrays_borrow_movement examples/arrays_borrow_movement.ult "whole-array assignment requires '='")
        ultima_add_error_test(reject_pointers_bad_arithmetic examples/pointers_bad_arithmetic.ult "pointer offset must be an integer")
        ultima_add_error_test(reject_pointers_bad_scalar examples/pointers_bad_scalar.ult "expected an array or pointer")
        ultima_add_error_test(reject_pointers_bad_update examples/pointers_bad_update.ult "invalid pointer update")
        ultima_add_error_test(reject_pointers_bad_type examples/pointers_bad_type.ult "incompatible pointer element types")
        ultima_add_error_test(reject_pointers_bad_bounded_arithmetic examples/pointers_bad_bounded_arithmetic.ult "pointer arithmetic requires a raw pointer")
        ultima_add_error_test(reject_pointers_bad_address_value examples/pointers_bad_address_value.ult "address-of requires a pointer context")
        ultima_add_arithmetic_runtime_error_test(runtime_arrays_borrow_dynamic_oob examples/arrays_borrow_dynamic_oob.ult "array index out of bounds")

        # Recursive structs and raw pointer fields.
        ultima_add_run_test(program_pointer_fields_list examples/pointer_fields_list.ult tests/expected/pointer_fields_list.txt)
        ultima_add_run_test(program_pointer_fields_mutation examples/pointer_fields_mutation.ult tests/expected/pointer_fields_mutation.txt)
        ultima_add_run_test(program_pointer_fields_mutual examples/pointer_fields_mutual.ult tests/expected/pointer_fields_mutual.txt)
        ultima_add_run_test(program_pointer_fields_primitive examples/pointer_fields_primitive.ult tests/expected/pointer_fields_primitive.txt)
        ultima_add_run_test(program_pointer_fields_copy examples/pointer_fields_copy.ult tests/expected/pointer_fields_copy.txt)
        ultima_add_run_test(program_pointer_fields_array examples/pointer_fields_array.ult tests/expected/pointer_fields_array.txt)
        ultima_add_run_test(program_pointer_fields_equality examples/pointer_fields_equality.ult tests/expected/pointer_fields_equality.txt)
        ultima_add_run_test(program_pointer_fields_null_arg examples/pointer_fields_null_arg.ult tests/expected/pointer_fields_null_arg.txt)
        ultima_add_run_test(program_pointer_fields_nested_value examples/pointer_fields_nested_value.ult tests/expected/pointer_fields_nested_value.txt)
        ultima_add_run_test(program_pointer_fields_paren examples/pointer_fields_paren.ult tests/expected/pointer_fields_paren.txt)
        ultima_add_error_test(reject_pointer_fields_null_scalar examples/pointer_fields_null_scalar.ult "null requires a raw pointer context")
        ultima_add_error_test(reject_pointer_fields_wrong_type examples/pointer_fields_wrong_type.ult "incompatible pointer element types")
        ultima_add_error_test(reject_pointer_fields_wrong_assign examples/pointer_fields_wrong_assign.ult "incompatible pointer element types")
        ultima_add_error_test(reject_pointer_fields_bad_arrow examples/pointer_fields_bad_arrow.ult "arrow requires a raw struct pointer")
        ultima_add_error_test(reject_pointer_fields_array_arrow examples/pointer_fields_array_arrow.ult "arrow requires a raw struct pointer")
        ultima_add_error_test(reject_pointer_fields_bad_dot examples/pointer_fields_bad_dot.ult "field access requires a struct")
        ultima_add_error_test(reject_pointer_fields_bad_scalar_use examples/pointer_fields_bad_scalar_use.ult "pointer cannot be used as a scalar value")
        ultima_add_error_test(reject_pointer_fields_unknown examples/pointer_fields_unknown.ult "unknown struct type")
        ultima_add_error_test(reject_pointer_fields_unaliased examples/pointer_fields_unaliased.ult "requires 'struct Node' unless aliased")
        ultima_add_error_test(reject_pointer_fields_cycle examples/pointer_fields_cycle.ult "recursive struct value layout")
        ultima_add_error_test(reject_pointer_fields_bad_equality examples/pointer_fields_bad_equality.ult "incompatible pointer element types")
        ultima_add_error_test(reject_pointer_fields_integer_equality examples/pointer_fields_integer_equality.ult "pointer equality requires compatible raw pointers or null")
        ultima_add_error_test(reject_pointer_fields_null_bound examples/pointer_fields_null_bound.ult "null requires a raw pointer context")
        ultima_add_error_test(reject_pointer_fields_null_unsized examples/pointer_fields_null_unsized.ult "null requires a raw pointer context")
        ultima_add_error_test(reject_pointer_fields_address_pointer examples/pointer_fields_address_pointer.ult "incompatible pointer element types")

        # Multiple pointer indirections and pointer returns.
        ultima_add_run_test(program_indirection_basic examples/indirection_basic.ult tests/expected/indirection_basic.txt)
        ultima_add_run_test(program_indirection_rebind examples/indirection_rebind.ult tests/expected/indirection_rebind.txt)
        ultima_add_run_test(program_indirection_return_element examples/indirection_return_element.ult tests/expected/indirection_return_element.txt)
        ultima_add_run_test(program_indirection_return_double examples/indirection_return_double.ult tests/expected/indirection_return_double.txt)
        ultima_add_run_test(program_indirection_return_null examples/indirection_return_null.ult tests/expected/indirection_return_null.txt)
        ultima_add_run_test(program_indirection_struct_return examples/indirection_struct_return.ult tests/expected/indirection_struct_return.txt)
        ultima_add_run_test(program_indirection_struct_field examples/indirection_struct_field.ult tests/expected/indirection_struct_field.txt)
        ultima_add_run_test(program_indirection_arithmetic examples/indirection_arithmetic.ult tests/expected/indirection_arithmetic.txt)
        ultima_add_run_test(program_indirection_array_decay examples/indirection_array_decay.ult tests/expected/indirection_array_decay.txt)
        ultima_add_error_test(reject_indirection_bad_depth examples/indirection_bad_depth.ult "incompatible pointer element types")
        ultima_add_error_test(reject_indirection_bad_depth_reverse examples/indirection_bad_depth_reverse.ult "incompatible pointer element types")
        ultima_add_error_test(reject_indirection_bad_return examples/indirection_bad_return.ult "incompatible pointer element types")
        ultima_add_error_test(reject_indirection_bad_argument examples/indirection_bad_argument.ult "incompatible pointer element types")
        ultima_add_error_test(reject_indirection_bad_scalar examples/indirection_bad_scalar.ult "pointer cannot be used as a scalar value")
        ultima_add_error_test(reject_indirection_bad_compare examples/indirection_bad_compare.ult "incompatible pointer element types")
        ultima_add_error_test(reject_indirection_bad_main examples/indirection_bad_main.ult "main must be i64 main()")
        ultima_add_error_test(reject_indirection_bad_struct_return examples/indirection_bad_struct_return.ult "expected struct value")
        ultima_add_error_test(reject_indirection_bad_arrow examples/indirection_bad_arrow.ult "arrow requires a raw struct pointer")

        # Low-level memory type queries and explicit casts.
        ultima_add_run_test(program_memory_size_primitives examples/memory_size_primitives.ult tests/expected/memory_size_primitives.txt)
        ultima_add_run_test(program_memory_size_aggregate examples/memory_size_aggregate.ult tests/expected/memory_size_aggregate.txt)
        ultima_add_run_test(program_memory_size_pointer examples/memory_size_pointer.ult tests/expected/memory_size_pointer.txt)
        ultima_add_run_test(program_memory_cast_int examples/memory_cast_int.ult tests/expected/memory_cast_int.txt)
        ultima_add_run_test(program_memory_cast_float examples/memory_cast_float.ult tests/expected/memory_cast_float.txt)
        ultima_add_run_test(program_memory_void_roundtrip examples/memory_void_roundtrip.ult tests/expected/memory_void_roundtrip.txt)
        ultima_add_run_test(program_memory_void_double examples/memory_void_double.ult tests/expected/memory_void_double.txt)
        ultima_add_run_test(program_memory_void_struct examples/memory_void_struct.ult tests/expected/memory_void_struct.txt)
        ultima_add_run_test(program_memory_address_cast examples/memory_address_cast.ult tests/expected/memory_address_cast.txt)
        ultima_add_run_test(program_memory_cast_precedence examples/memory_cast_precedence.ult tests/expected/memory_cast_precedence.txt)
        ultima_add_error_test(reject_memory_void_missing_return examples/memory_void_missing_return.ult "missing return")
        ultima_add_error_test(reject_memory_void_bare_return examples/memory_void_bare_return.ult "non-void function must return a value")
        ultima_add_error_test(reject_memory_void_deref examples/memory_void_deref.ult "cannot dereference void pointer")
        ultima_add_error_test(reject_memory_void_index examples/memory_void_index.ult "cannot dereference void pointer")
        ultima_add_error_test(reject_memory_void_increment examples/memory_void_increment.ult "pointer arithmetic requires a complete pointed-to type")
        ultima_add_error_test(reject_memory_void_arithmetic examples/memory_void_arithmetic.ult "pointer arithmetic requires a complete pointed-to type")
        ultima_add_error_test(reject_memory_void_implicit examples/memory_void_implicit.ult "incompatible pointer element types")
        ultima_add_error_test(reject_memory_size_void examples/memory_size_void.ult "type query requires a complete object type")
        ultima_add_error_test(reject_memory_size_missing examples/memory_size_missing.ult "unknown struct type")
        ultima_add_error_test(reject_memory_cast_array examples/memory_cast_array.ult "cast target must be a numeric type or raw pointer")
        ultima_add_error_test(reject_memory_cast_bad_pointer examples/memory_cast_bad_pointer.ult "integer-to-pointer cast requires u64")
        ultima_add_error_test(reject_memory_cast_bad_numeric examples/memory_cast_bad_numeric.ult "numeric cast requires a numeric source")
        ultima_add_error_test(reject_memory_cast_pointer_scalar examples/memory_cast_pointer_scalar.ult "pointer cast requires a pointer or u64 target")
        ultima_add_arithmetic_runtime_error_test(runtime_memory_cast_float_overflow examples/memory_cast_float_overflow.ult "floating-point cast out of range")
        ultima_add_arithmetic_runtime_error_test(runtime_memory_cast_float_nan examples/memory_cast_float_nan.ult "floating-point cast out of range")
        ultima_add_arithmetic_runtime_error_test(runtime_memory_cast_float_u64_overflow examples/memory_cast_float_u64_overflow.ult "floating-point cast out of range")

        # Native-sized integers and bitwise operations.
        ultima_add_run_test(program_bitwise_native_size examples/bitwise_native_size.ult tests/expected/bitwise_native_size.txt)
        ultima_add_run_test(program_bitwise_native_pointer examples/bitwise_native_pointer.ult tests/expected/bitwise_native_pointer.txt)
        ultima_add_run_test(program_bitwise_masks examples/bitwise_masks.ult tests/expected/bitwise_masks.txt)
        ultima_add_run_test(program_bitwise_shifts examples/bitwise_shifts.ult tests/expected/bitwise_shifts.txt)
        ultima_add_run_test(program_bitwise_precedence examples/bitwise_precedence.ult tests/expected/bitwise_precedence.txt)
        ultima_add_run_test(program_bitwise_updates examples/bitwise_updates.ult tests/expected/bitwise_updates.txt)
        ultima_add_run_test(program_bitwise_alignment examples/bitwise_alignment.ult tests/expected/bitwise_alignment.txt)
        ultima_add_run_test(program_bitwise_widen examples/bitwise_widen.ult tests/expected/bitwise_widen.txt)
        ultima_add_run_test(program_bitwise_shift_dynamic examples/bitwise_shift_dynamic.ult tests/expected/bitwise_shift_dynamic.txt)
        ultima_add_run_test(program_bitwise_shift_short_circuit examples/bitwise_shift_short_circuit.ult tests/expected/bitwise_shift_short_circuit.txt)
        ultima_add_error_test(reject_bitwise_bool examples/bitwise_bool.ult "bitwise operators require integers")
        ultima_add_error_test(reject_bitwise_float examples/bitwise_float.ult "bitwise operators require integers")
        ultima_add_error_test(reject_bitwise_not_bool examples/bitwise_not_bool.ult "bitwise operators require integers")
        ultima_add_error_test(reject_bitwise_float_assignment examples/bitwise_float_assignment.ult "bitwise operators require integers")
        ultima_add_error_test(reject_bitwise_shift_float examples/bitwise_shift_float.ult "shift count requires integer type")
        ultima_add_error_test(reject_bitwise_shift_negative_literal examples/bitwise_shift_negative_literal.ult "shift count out of range")
        ultima_add_error_test(reject_bitwise_shift_width_literal examples/bitwise_shift_width_literal.ult "shift count out of range")
        ultima_add_error_test(reject_bitwise_shift_compound_literal examples/bitwise_shift_compound_literal.ult "shift count out of range")
        ultima_add_arithmetic_runtime_error_test(runtime_bitwise_shift_negative_runtime examples/bitwise_shift_negative_runtime.ult "shift count out of range")
        ultima_add_arithmetic_runtime_error_test(runtime_bitwise_shift_width_runtime examples/bitwise_shift_width_runtime.ult "shift count out of range")
        ultima_add_arithmetic_runtime_error_test(runtime_bitwise_shift_update_runtime examples/bitwise_shift_update_runtime.ult "shift count out of range")
        ultima_add_arithmetic_runtime_error_test(runtime_bitwise_shift_large_runtime examples/bitwise_shift_large_runtime.ult "shift count out of range")
        ultima_add_error_test(reject_bitwise_mixed_signedness examples/bitwise_mixed_signedness.ult "no safe common integer type")
        ultima_add_error_test(reject_bitwise_float_destination examples/bitwise_float_destination.ult "cannot implicitly convert i32 to r64")
        ultima_add_error_test(reject_bitwise_pointer_reject examples/bitwise_pointer_reject.ult "invalid pointer update")

        # External native function declarations and linking.
        add_library(ultima_ffi_fixture STATIC "tests/ffi helper.c")
        ultima_add_run_test(program_extern_libc examples/extern_libc.ult tests/expected/extern_libc.txt)
        ultima_add_run_test(program_extern_forward examples/extern_forward.ult tests/expected/extern_forward.txt)
        ultima_add_run_test(program_extern_memset examples/extern_memset.ult tests/expected/extern_memset.txt)
        add_test(NAME program_extern_c_source
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/extern_c_source.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/extern_c_source.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/program_extern_c_source"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/ffi helper.c"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        add_test(NAME program_extern_static_library
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/extern_static_library.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/extern_static_library.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/program_extern_static_library"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=$<TARGET_FILE:ultima_ffi_fixture>"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        if(WIN32)
        add_test(NAME program_extern_system_windows
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/extern_system_windows.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/extern_system_windows.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/program_extern_system_windows"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_LIBRARY=kernel32"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        else()
        add_test(NAME program_extern_system_unix
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/extern_system_unix.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/extern_system_unix.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/program_extern_system_unix"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_LIBRARY=m"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        endif()
        ultima_add_error_test(reject_extern_main examples/extern_main.ult "main cannot be external")
        ultima_add_error_test(reject_extern_duplicate examples/extern_duplicate.ult "duplicate function: abs")
        ultima_add_error_test(reject_extern_definition_conflict examples/extern_definition_conflict.ult "duplicate function: abs")
        ultima_add_error_test(reject_extern_body examples/extern_body.ult "Expected ';' after external function declaration")
        ultima_add_error_test(reject_extern_missing_semicolon examples/extern_missing_semicolon.ult "Expected ';' after external function declaration")
        ultima_add_error_test(reject_extern_wrong_args examples/extern_wrong_args.ult "wrong number of arguments")
        ultima_add_error_test(reject_extern_wrong_type examples/extern_wrong_type.ult "cannot implicitly convert bool to integer")
        ultima_add_error_test(reject_extern_narrow_parameter examples/extern_narrow_parameter.ult "unsupported external parameter type")
        ultima_add_error_test(reject_extern_narrow_return examples/extern_narrow_return.ult "unsupported external return type")
        ultima_add_error_test(reject_extern_struct_parameter examples/extern_struct_parameter.ult "unsupported external parameter type")
        ultima_add_error_test(reject_extern_struct_return examples/extern_struct_return.ult "unsupported external return type")
        ultima_add_error_test(reject_extern_str_return examples/extern_str_return.ult "unsupported external return type")
        ultima_add_error_test(reject_extern_reserved_runtime examples/extern_reserved_runtime.ult "reserved runtime function name")
        ultima_add_error_test(reject_extern_unresolved examples/extern_unresolved.ult "link failed")
        ultima_add_error_test(reject_extern_small_array examples/extern_small_array.ult "array argument does not provide the required bounds")
        add_test(NAME extern_check_unresolved
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/extern_unresolved.ult"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/extern_check_unresolved"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_semantic_check.cmake")

        # Virtual memory library tests (explicitly linked, no compiler dependency).
        if(WIN32 OR CMAKE_SYSTEM_NAME STREQUAL "Linux")
                function(ultima_add_vm_test name)
                        set(vm_link_args)
                        if(WIN32)
                                list(APPEND vm_link_args "-DLINK_LIBRARY=kernel32")
                        endif()
                        add_test(NAME program_${name}
                                COMMAND ${CMAKE_COMMAND}
                                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/${name}.ult"
                                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/${name}.txt"
                                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/program_${name}"
                                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                                "-DLINK_FILE=${CMAKE_CURRENT_SOURCE_DIR}/lib/memory.c"
                                ${vm_link_args}
                                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
                endfunction()
                ultima_add_vm_test(vm_page_size)
                ultima_add_vm_test(vm_reserve_commit)
                ultima_add_vm_test(vm_incremental_commit)
                ultima_add_vm_test(view_pages)
                ultima_add_vm_test(vm_compacted_vector)
                ultima_add_vm_test(vm_masked_indexed_vector)
                ultima_add_vm_test(vm_masked_vector)
                ultima_add_vm_test(view_aosoa_pages)
                ultima_add_vm_test(vm_decommit_recommit)
                ultima_add_vm_test(vm_repeated_commit)
                ultima_add_vm_test(vm_invalid_arguments)
                ultima_add_vm_test(raw_memory_copy)
                ultima_add_vm_test(raw_memory_move_right)
                ultima_add_vm_test(raw_memory_move_left)
                ultima_add_vm_test(raw_memory_set_zero)
                ultima_add_vm_test(raw_memory_compare)
                ultima_add_vm_test(raw_memory_empty)
                ultima_add_vm_test(raw_memory_virtual)
                ultima_add_vm_test(vm_protect)
                ultima_add_vm_test(vm_guard_pages)
                ultima_add_vm_test(vm_protect_invalid)
                add_executable(ultima_virtual_memory_test tests/virtual_memory_test.c lib/memory.c)
                if(WIN32)
                        target_link_libraries(ultima_virtual_memory_test PRIVATE kernel32)
                endif()
                add_test(NAME virtual_memory_protection COMMAND ultima_virtual_memory_test)
                add_executable(ultima_memory_protect_test tests/memory_protect_test.c lib/memory.c)
                if(WIN32)
                        target_link_libraries(ultima_memory_protect_test PRIVATE kernel32)
                endif()
                add_test(NAME memory_protection_guard_pages COMMAND ultima_memory_protect_test)
        endif()

        # Pointer distances and ordering.
        ultima_add_run_test(program_difference_basic examples/difference_basic.ult tests/expected/difference_basic.txt)
        ultima_add_run_test(program_difference_order examples/difference_order.ult tests/expected/difference_order.txt)
        ultima_add_run_test(program_difference_struct examples/difference_struct.ult tests/expected/difference_struct.txt)
        ultima_add_run_test(program_difference_indirection examples/difference_indirection.ult tests/expected/difference_indirection.txt)
        ultima_add_run_test(program_difference_nested examples/difference_nested.ult tests/expected/difference_nested.txt)
        ultima_add_run_test(program_difference_void_order examples/difference_void_order.ult tests/expected/difference_void_order.txt)
        ultima_add_run_test(program_difference_side_effect examples/difference_side_effect.ult tests/expected/difference_side_effect.txt)
        ultima_add_error_test(reject_difference_bad_type examples/difference_bad_type.ult "incompatible pointer element types")
        ultima_add_error_test(reject_difference_bad_depth examples/difference_bad_depth.ult "incompatible pointer element types")
        ultima_add_error_test(reject_difference_bad_struct examples/difference_bad_struct.ult "incompatible pointer element types")
        ultima_add_error_test(reject_difference_bad_void examples/difference_bad_void.ult "pointer subtraction requires a complete pointed-to type")
        ultima_add_error_test(reject_difference_bad_null examples/difference_bad_null.ult "pointer subtraction or ordering requires compatible raw pointers")
        ultima_add_error_test(reject_difference_bad_order_null examples/difference_bad_order_null.ult "pointer subtraction or ordering requires compatible raw pointers")
        ultima_add_error_test(reject_difference_bad_order_type examples/difference_bad_order_type.ult "incompatible pointer element types")
        ultima_add_error_test(reject_difference_bad_order_integer examples/difference_bad_order_integer.ult "pointer subtraction or ordering requires compatible raw pointers")
        ultima_add_error_test(reject_difference_bad_scalar_pointer examples/difference_bad_scalar_pointer.ult "pointer subtraction or ordering requires compatible raw pointers")
        ultima_add_error_test(reject_difference_bad_unsigned examples/difference_bad_unsigned.ult "cannot implicitly convert")
        ultima_add_error_test(reject_difference_bad_array examples/difference_bad_array.ult "pointer subtraction or ordering requires compatible raw pointers")

        # Unevaluated expression layout queries.
        ultima_add_run_test(program_query_scalar examples/query_scalar.ult tests/expected/query_scalar.txt)
        ultima_add_run_test(program_query_arrays examples/query_arrays.ult tests/expected/query_arrays.txt)
        ultima_add_run_test(program_query_structs examples/query_structs.ult tests/expected/query_structs.txt)
        ultima_add_run_test(program_query_unevaluated examples/query_unevaluated.ult tests/expected/query_unevaluated.txt)
        ultima_add_run_test(program_query_borrowed examples/query_borrowed.ult tests/expected/query_borrowed.txt)
        ultima_add_run_test(program_query_shadow examples/query_shadow.ult tests/expected/query_shadow.txt)
        ultima_add_run_test(program_query_forward_alias examples/query_forward_alias.ult tests/expected/query_forward_alias.txt)
        ultima_add_run_test(program_query_external_unevaluated examples/query_external_unevaluated.ult tests/expected/query_external_unevaluated.txt)
        ultima_add_error_test(reject_query_bad_void_call examples/query_bad_void_call.ult "type query requires a complete object type")
        ultima_add_error_test(reject_query_bad_call examples/query_bad_call.ult "cannot implicitly convert bool")
        ultima_add_error_test(reject_query_bad_missing_call examples/query_bad_missing_call.ult "unknown function: missing")
        ultima_add_error_test(reject_query_bad_null examples/query_bad_null.ult "null requires a raw pointer context")
        ultima_add_error_test(reject_query_bad_void_pointer examples/query_bad_void_pointer.ult "cannot dereference void pointer")
        ultima_add_error_test(reject_query_bad_index examples/query_bad_index.ult "array index out of bounds")
        ultima_add_error_test(reject_query_bad_field examples/query_bad_field.ult "unknown struct field")
        ultima_add_error_test(reject_query_bad_arithmetic examples/query_bad_arithmetic.ult "arithmetic requires integers")
        ultima_add_error_test(reject_query_bad_print examples/query_bad_print.ult "print cannot be used as an expression")
        ultima_add_error_test(reject_query_bad_alias_length examples/query_bad_alias_length.ult "Array length must be a positive representable integer")
        ultima_add_error_test(reject_query_bad_tag examples/query_bad_tag.ult "struct type requires")
        ultima_add_error_test(reject_query_bad_unknown examples/query_bad_unknown.ult "unknown identifier: missing")

        # Explicit local alignment and field offsets.
        ultima_add_run_test(program_layout_local_align examples/layout_local_align.ult tests/expected/layout_local_align.txt)
        ultima_add_run_test(program_layout_field_offset examples/layout_field_offset.ult tests/expected/layout_field_offset.txt)
        ultima_add_run_test(program_layout_contextual_names examples/layout_contextual_names.ult tests/expected/layout_contextual_names.txt)
        ultima_add_run_test(program_layout_scope_align examples/layout_scope_align.ult tests/expected/layout_scope_align.txt)
        ultima_add_error_test(reject_layout_align_zero examples/layout_align_zero.ult "align requires a positive power-of-two integer")
        ultima_add_error_test(reject_layout_align_three examples/layout_align_three.ult "align requires a positive power-of-two integer")
        ultima_add_error_test(reject_layout_align_negative examples/layout_align_negative.ult "align requires a positive power-of-two integer")
        ultima_add_error_test(reject_layout_align_nonliteral examples/layout_align_nonliteral.ult "comptime currently requires")
        ultima_add_error_test(reject_layout_align_large examples/layout_align_large.ult "align requires a positive power-of-two integer")
        ultima_add_error_test(reject_layout_align_statement examples/layout_align_statement.ult "align requires a local declaration")
        ultima_add_error_test(reject_layout_offset_primitive examples/layout_offset_primitive.ult "offset requires a struct type")
        ultima_add_error_test(reject_layout_offset_missing examples/layout_offset_missing.ult "unknown struct field")
        ultima_add_error_test(reject_layout_old_sizeof examples/layout_old_sizeof.ult "unknown function: sizeof")
        ultima_add_error_test(reject_layout_old_alignof examples/layout_old_alignof.ult "unknown function: alignof")

        # Function attributes.
        ultima_add_run_test(program_attribute_values examples/attribute_values.ult tests/expected/attribute_values.txt)
        ultima_add_run_test(program_attribute_ordinary examples/attribute_ordinary.ult tests/expected/attribute_ordinary.txt)
        ultima_add_run_test(program_attribute_pointer examples/attribute_pointer.ult tests/expected/attribute_pointer.txt)
        ultima_add_run_test(program_attribute_struct examples/attribute_struct.ult tests/expected/attribute_struct.txt)
        ultima_add_run_test(program_attribute_external examples/attribute_external.ult tests/expected/attribute_external.txt)
        ultima_add_run_test(program_attribute_unevaluated examples/attribute_unevaluated.ult tests/expected/attribute_unevaluated.txt)
        ultima_add_run_test(program_attribute_nested examples/attribute_nested.ult tests/expected/attribute_nested.txt)
        ultima_add_error_test(reject_attribute_discard examples/attribute_discard.ult "cannot discard result of @nodiscard function: value")
        ultima_add_error_test(reject_attribute_forward_discard examples/attribute_forward_discard.ult "cannot discard result of @nodiscard function: value")
        ultima_add_error_test(reject_attribute_external_discard examples/attribute_external_discard.ult "cannot discard result of @nodiscard function: abs")
        ultima_add_error_test(reject_attribute_pointer_discard examples/attribute_pointer_discard.ult "cannot discard result of @nodiscard function: get")
        ultima_add_error_test(reject_attribute_struct_discard examples/attribute_struct_discard.ult "cannot discard result of @nodiscard function: make")
        ultima_add_error_test(reject_attribute_void examples/attribute_void.ult "@nodiscard requires a non-void return type")
        ultima_add_error_test(reject_attribute_external_void examples/attribute_external_void.ult "@nodiscard requires a non-void return type")
        ultima_add_error_test(reject_attribute_duplicate examples/attribute_duplicate.ult "Duplicate @nodiscard attribute")
        ultima_add_error_test(reject_attribute_unknown examples/attribute_unknown.ult "Unknown function attribute")
        ultima_add_error_test(reject_attribute_local examples/attribute_local.ult "Parse error")
        ultima_add_error_test(reject_attribute_branch examples/attribute_branch.ult "cannot discard result of @nodiscard function: value")
        ultima_add_error_test(reject_attribute_bad_arguments examples/attribute_bad_arguments.ult "wrong number of arguments to value")
        ultima_add_error_test(reject_attribute_for_initializer examples/attribute_for_initializer.ult "Expected declaration or assignment in for initializer")
        add_test(NAME attribute_check_discard
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/attribute_discard.ult"
                "-DEXPECTED_ERROR=cannot discard result of @nodiscard function: value"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/attribute_check_discard"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_semantic_check.cmake")

        # Expression functions.
        ultima_add_run_test(program_expression_square examples/expression_square.ult tests/expected/expression_square.txt)
        ultima_add_run_test(program_expression_statements examples/expression_statements.ult tests/expected/expression_statements.txt)
        ultima_add_run_test(program_expression_pointer examples/expression_pointer.ult tests/expected/expression_pointer.txt)
        ultima_add_run_test(program_expression_struct examples/expression_struct.ult tests/expected/expression_struct.txt)
        ultima_add_run_test(program_expression_attributes examples/expression_attributes.ult tests/expected/expression_attributes.txt)
        ultima_add_run_test(program_expression_once examples/expression_once.ult tests/expected/expression_once.txt)
        ultima_add_run_test(program_expression_operators examples/expression_operators.ult tests/expected/expression_operators.txt)
        ultima_add_run_test(program_expression_null examples/expression_null.ult tests/expected/expression_null.txt)
        ultima_add_run_test(program_expression_comments examples/expression_comments.ult tests/expected/expression_comments.txt)
        ultima_add_run_test(program_expression_main examples/expression_main.ult tests/expected/expression_main.txt)
        ultima_add_error_test(reject_expression_empty examples/expression_bad_empty.ult "@expression requires a final expression")
        ultima_add_error_test(reject_expression_semicolon examples/expression_bad_semicolon.ult "print cannot be used as an expression")
        ultima_add_error_test(reject_expression_return_only examples/expression_bad_return_only.ult "@expression requires a final expression")
        ultima_add_error_test(reject_expression_void examples/expression_bad_void.ult "@expression requires a non-void return type")
        ultima_add_error_test(reject_expression_external examples/expression_bad_external.ult "@expression requires a function body")
        ultima_add_error_test(reject_expression_duplicate examples/expression_bad_duplicate.ult "Duplicate @expression attribute")
        ultima_add_error_test(reject_expression_type examples/expression_bad_type.ult "cannot implicitly convert bool")
        ultima_add_error_test(reject_expression_unknown examples/expression_bad_unknown.ult "unknown identifier: missing")
        ultima_add_error_test(reject_expression_nodiscard examples/expression_bad_nodiscard.ult "cannot discard result of @nodiscard function: value")
        ultima_add_error_test(reject_expression_nested examples/expression_bad_nested.ult "Unknown statement")
        ultima_add_error_test(reject_expression_ordinary examples/expression_bad_ordinary.ult "Parse error")
        ultima_add_error_test(reject_expression_assignment examples/expression_bad_assignment.ult "Expected '}' after @expression result")

        # Struct members and postfix attributes.
        ultima_add_run_test(program_members_vec3 examples/members_vec3.ult tests/expected/members_vec3.txt)
        ultima_add_run_test(program_members_postfix examples/members_postfix.ult tests/expected/members_postfix.txt)
        ultima_add_run_test(program_members_mutate examples/members_mutate.ult tests/expected/members_mutate.txt)
        ultima_add_run_test(program_members_nominal_dispatch examples/members_nominal_dispatch.ult tests/expected/members_nominal_dispatch.txt)
        ultima_add_run_test(program_members_receiver_once examples/members_receiver_once.ult tests/expected/members_receiver_once.txt)
        ultima_add_run_test(program_members_pointer_result examples/members_pointer_result.ult tests/expected/members_pointer_result.txt)
        ultima_add_run_test(program_members_constant_copy examples/members_constant_copy.ult tests/expected/members_constant_copy.txt)
        ultima_add_run_test(program_members_nested examples/members_nested.ult tests/expected/members_nested.txt)
        ultima_add_run_test(program_members_group_pointer examples/members_group_pointer.ult tests/expected/members_group_pointer.txt)
        ultima_add_run_test(program_members_layout_field examples/members_layout_field.ult tests/expected/members_layout_field.txt)
        ultima_add_run_test(program_members_forward examples/members_forward.ult tests/expected/members_forward.txt)
        ultima_add_error_test(reject_members_discard examples/members_bad_discard.ult "cannot discard result of @nodiscard function: Pair.total")
        ultima_add_error_test(reject_members_wrong_arguments examples/members_bad_wrong_arguments.ult "wrong number of arguments")
        ultima_add_error_test(reject_members_unknown_method examples/members_bad_unknown_method.ult "unknown struct method")
        ultima_add_error_test(reject_members_scalar_method examples/members_bad_scalar_method.ult "method call requires an addressable struct instance")
        ultima_add_error_test(reject_members_duplicate_attribute examples/members_bad_duplicate_attribute.ult "Duplicate @expression attribute")
        ultima_add_error_test(reject_members_duplicate_field examples/members_bad_duplicate_field.ult "Duplicate struct field")
        ultima_add_error_test(reject_members_wrong_constant_type examples/members_bad_wrong_constant_type.ult "incompatible struct types")
        ultima_add_error_test(reject_members_constant_arity examples/members_bad_constant_arity.ult "struct initializer field count mismatch")
        ultima_add_error_test(reject_members_constant_dynamic examples/members_bad_constant_dynamic.ult "Struct constant requires literal values")
        ultima_add_error_test(reject_members_constant_duplicate examples/members_bad_constant_duplicate.ult "duplicate struct member")
        ultima_add_error_test(reject_members_constant_member_conflict examples/members_bad_constant_member_conflict.ult "duplicate struct member")
        ultima_add_error_test(reject_members_constant_write examples/members_bad_constant_write.ult "Parse error")
        ultima_add_error_test(reject_members_constant_member_write examples/members_bad_constant_member_write.ult "unknown identifier: A")
        ultima_add_error_test(reject_members_method_member_conflict examples/members_bad_method_member_conflict.ult "duplicate struct member")
        ultima_add_error_test(reject_members_method_duplicate examples/members_bad_method_duplicate.ult "duplicate function")
        ultima_add_error_test(reject_members_void_expression examples/members_bad_void_expression.ult "@expression requires a non-void return type")
        ultima_add_error_test(reject_members_external_expression examples/members_bad_external_expression.ult "@expression requires a function body")

        # Explicit storage duration and linkage.
        ultima_add_run_test(program_storage_globals examples/storage_globals.ult tests/expected/storage_globals.txt)
        ultima_add_run_test(program_storage_forward examples/storage_forward.ult tests/expected/storage_forward.txt)
        ultima_add_run_test(program_storage_persist examples/storage_persist.ult tests/expected/storage_persist.txt)
        ultima_add_run_test(program_storage_recursion examples/storage_recursion.ult tests/expected/storage_recursion.txt)
        ultima_add_run_test(program_storage_shadow examples/storage_shadow.ult tests/expected/storage_shadow.txt)
        ultima_add_run_test(program_storage_loop examples/storage_loop.ult tests/expected/storage_loop.txt)
        ultima_add_run_test(program_storage_arrays examples/storage_arrays.ult tests/expected/storage_arrays.txt)
        ultima_add_run_test(program_storage_structs examples/storage_structs.ult tests/expected/storage_structs.txt)
        ultima_add_run_test(program_storage_pointers examples/storage_pointers.ult tests/expected/storage_pointers.txt)
        ultima_add_run_test(program_storage_alignment examples/storage_alignment.ult tests/expected/storage_alignment.txt)
        ultima_add_run_test(program_storage_layout examples/storage_layout.ult tests/expected/storage_layout.txt)
        ultima_add_run_test(program_storage_strings examples/storage_strings.ult tests/expected/storage_strings.txt)
        ultima_add_run_test(program_storage_field_scope examples/storage_field_scope.ult tests/expected/storage_field_scope.txt)
        ultima_add_run_test(program_storage_attributes examples/storage_attributes.ult tests/expected/storage_attributes.txt)
        ultima_add_error_test(reject_storage_global_call examples/storage_bad_global_call.ult "initializers must be compile-time constants")
        ultima_add_error_test(reject_storage_persist_param examples/storage_bad_persist_param.ult "initializers must be compile-time constants")
        ultima_add_error_test(reject_storage_persist_address examples/storage_bad_persist_address.ult "initializers must be compile-time constants")
        ultima_add_error_test(reject_storage_global_read examples/storage_bad_global_read.ult "initializers must be compile-time constants")
        ultima_add_error_test(reject_storage_duplicate examples/storage_bad_duplicate.ult "duplicate variable: n")
        ultima_add_error_test(reject_storage_local_global examples/storage_bad_local_global.ult "Unknown statement")
        ultima_add_error_test(reject_storage_internal_main examples/storage_bad_internal_main.ult "main cannot be internal")
        ultima_add_error_test(reject_storage_internal_extern examples/storage_bad_internal_extern.ult "internal requires a file-scope function definition")
        ultima_add_error_test(reject_storage_global_function examples/storage_bad_global_function.ult "duplicate file-scope name")
        ultima_add_error_test(reject_storage_persist_scope examples/storage_bad_persist_scope.ult "unknown identifier: n")
        ultima_add_error_test(reject_storage_persist_duplicate examples/storage_bad_persist_duplicate.ult "duplicate variable: n")
        ultima_add_error_test(reject_storage_global_duplicate_modifier examples/storage_bad_global_duplicate_modifier.ult "duplicate storage modifier")
        add_test(NAME program_storage_linkage
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/storage_linkage.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/storage_linkage.txt"
                "-DLINK_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/storage_linkage.c"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/program_storage_linkage"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")

        # Native function pointers.
        ultima_add_run_test(program_callback_basic examples/callback_basic.ult tests/expected/callback_basic.txt)
        ultima_add_run_test(program_callback_argument_return examples/callback_argument_return.ult tests/expected/callback_argument_return.txt)
        ultima_add_run_test(program_callback_table examples/callback_table.ult tests/expected/callback_table.txt)
        ultima_add_run_test(program_callback_null examples/callback_null.ult tests/expected/callback_null.txt)
        ultima_add_run_test(program_callback_storage examples/callback_storage.ult tests/expected/callback_storage.txt)
        ultima_add_run_test(program_callback_void_pointer examples/callback_void_pointer.ult tests/expected/callback_void_pointer.txt)
        ultima_add_run_test(program_callback_struct_pointer examples/callback_struct_pointer.ult tests/expected/callback_struct_pointer.txt)
        ultima_add_run_test(program_callback_method_field examples/callback_method_field.ult tests/expected/callback_method_field.txt)
        ultima_add_run_test(program_callback_layout examples/callback_layout.ult tests/expected/callback_layout.txt)
        ultima_add_run_test(program_callback_nodiscard examples/callback_nodiscard.ult tests/expected/callback_nodiscard.txt)
        ultima_add_run_test(program_callback_pointer_storage examples/callback_pointer_storage.ult tests/expected/callback_pointer_storage.txt)
        ultima_add_run_test(program_callback_unevaluated examples/callback_unevaluated.ult tests/expected/callback_unevaluated.txt)
        ultima_add_error_test(reject_callback_signature examples/callback_bad_signature.ult "incompatible callback signature")
        ultima_add_error_test(reject_callback_arity examples/callback_bad_arity.ult "wrong number of arguments")
        ultima_add_error_test(reject_callback_argument examples/callback_bad_argument.ult "cannot implicitly convert bool")
        ultima_add_error_test(reject_callback_nominal examples/callback_bad_nominal.ult "incompatible callback types")
        ultima_add_error_test(reject_callback_discard examples/callback_bad_discard.ult "cannot discard result of @nodiscard function")
        ultima_add_error_test(reject_callback_discard_erasure examples/callback_bad_discard_erasure.ult "incompatible callback signature")
        ultima_add_error_test(reject_callback_void_nodiscard examples/callback_bad_void_nodiscard.ult "@nodiscard requires a non-void return type")
        ultima_add_error_test(reject_callback_invalid_parameter examples/callback_bad_invalid_parameter.ult "unsupported callback parameter type")
        ultima_add_error_test(reject_callback_invalid_return examples/callback_bad_invalid_return.ult "unsupported callback return type")
        ultima_add_error_test(reject_callback_duplicate examples/callback_bad_duplicate.ult "Duplicate or reserved callback type name")
        ultima_add_error_test(reject_callback_integer examples/callback_bad_integer.ult "callback requires a compatible function")
        ultima_add_error_test(reject_callback_print examples/callback_bad_print.ult "cannot print a callback value")
        ultima_add_error_test(reject_callback_arithmetic examples/callback_bad_arithmetic.ult "update requires integer variable")
        ultima_add_error_test(reject_callback_ordering examples/callback_bad_ordering.ult "ordered comparison requires integers")
        ultima_add_error_test(reject_callback_expression examples/callback_bad_expression.ult "@expression requires a function body")
        add_test(NAME program_callback_ffi
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/callback_ffi.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/callback_ffi.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/program_callback_ffi"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/callback_ffi.c"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")

        # Native include-once headers and separate compilation.
        ultima_add_run_test(program_header_include_once examples/headers/include_once.ult tests/expected/header_include_once.txt)
        ultima_add_run_test(program_header_root_cycle examples/headers/root_cycle.ult tests/expected/header_root_cycle.txt)
        ultima_add_run_test(program_header_after_definition examples/headers/after_definition.ult tests/expected/header_after_definition.txt)
        ultima_add_error_test(reject_header_missing examples/headers/missing.ult "Cannot open included file")
        ultima_add_error_test(reject_header_mismatch examples/headers/mismatch.ult "incompatible function declaration")
        ultima_add_error_test(reject_header_contract_mismatch examples/headers/contract_mismatch.ult "incompatible function declaration")
        ultima_add_error_test(reject_header_discard examples/headers/discard.ult "cannot discard result of @nodiscard function")
        ultima_add_error_test(reject_header_duplicate_definition examples/headers/duplicate_definition.ult "duplicate function")
        ultima_add_error_test(reject_header_bad_expression_declaration examples/headers/bad_expression_declaration.ult "@expression requires a function body")
        ultima_add_error_test(reject_header_bad_internal_declaration examples/headers/bad_internal_declaration.ult "function declaration requires external linkage")
        foreach(mode IN ITEMS separate types editor semantic lexical)
                add_test(NAME header_${mode}
                        COMMAND ${CMAKE_COMMAND}
                        "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                        "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/examples/headers"
                        "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/header_${mode}"
                        "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                        "-DMODE=${mode}"
                        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_header_test.cmake")
        endforeach()

        # Compile-time scalar expressions.
        ultima_add_run_test(program_comptime_arithmetic examples/comptime/arithmetic.ult tests/expected/comptime_arithmetic.txt)
        ultima_add_run_test(program_comptime_widths examples/comptime/widths.ult tests/expected/comptime_widths.txt)
        ultima_add_run_test(program_comptime_bitwise examples/comptime/bitwise.ult tests/expected/comptime_bitwise.txt)
        ultima_add_run_test(program_comptime_logic examples/comptime/logic.ult tests/expected/comptime_logic.txt)
        ultima_add_run_test(program_comptime_storage examples/comptime/storage.ult tests/expected/comptime_storage.txt)
        ultima_add_run_test(program_comptime_nested examples/comptime/nested.ult tests/expected/comptime_nested.txt)
        ultima_add_run_test(program_comptime_header examples/comptime/header.ult tests/expected/comptime_header.txt)
        ultima_add_error_test(reject_comptime_variable examples/comptime/bad_variable.ult "comptime currently requires")
        ultima_add_error_test(reject_comptime_function examples/comptime/bad_function.ult "comptime requires a defined Ultima function")
        ultima_add_error_test(reject_comptime_float examples/comptime/bad_float.ult "floating-point cast out of range in comptime expression")
        ultima_add_error_test(reject_comptime_pointer examples/comptime/bad_pointer.ult "comptime cannot access runtime memory")
        ultima_add_run_test(program_comptime_layout_legacy examples/comptime/bad_layout.ult tests/expected/comptime_layout_legacy.txt)
        ultima_add_error_test(reject_comptime_zero examples/comptime/bad_zero.ult "division by zero in comptime expression")
        ultima_add_error_test(reject_comptime_overflow examples/comptime/bad_overflow.ult "signed division overflow in comptime expression")
        ultima_add_error_test(reject_comptime_shift examples/comptime/bad_shift.ult "shift count out of range in comptime expression")
        ultima_add_error_test(reject_comptime_negative_shift examples/comptime/bad_negative_shift.ult "shift count out of range in comptime expression")
        ultima_add_error_test(reject_comptime_type examples/comptime/bad_type.ult "cannot implicitly convert i32 to bool")
        ultima_add_error_test(reject_comptime_missing_parentheses examples/comptime/bad_missing_parentheses.ult "Use @comptime")
        add_test(NAME comptime_check_valid
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/comptime/storage.ult"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/comptime_check_valid"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_semantic_check.cmake")
        add_test(NAME comptime_check_invalid
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/comptime/bad_zero.ult"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/comptime_check_invalid"
                "-DEXPECTED_ERROR=division by zero in comptime expression"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_semantic_check.cmake")

        # Compile-time floating-point and scalar function execution.
        ultima_add_run_test(program_comptime_float_arithmetic examples/comptime/float_arithmetic.ult tests/expected/comptime_float_arithmetic.txt)
        ultima_add_run_test(program_comptime_float_casts examples/comptime/float_casts.ult tests/expected/comptime_float_casts.txt)
        ultima_add_run_test(program_comptime_float_compare examples/comptime/float_compare.ult tests/expected/comptime_float_compare.txt)
        ultima_add_run_test(program_comptime_float_rounding examples/comptime/float_rounding.ult tests/expected/comptime_float_rounding.txt)
        ultima_add_run_test(program_comptime_call_basic examples/comptime/call_basic.ult tests/expected/comptime_call_basic.txt)
        ultima_add_run_test(program_comptime_call_locals examples/comptime/call_locals.ult tests/expected/comptime_call_locals.txt)
        ultima_add_run_test(program_comptime_call_recursive examples/comptime/call_recursive.ult tests/expected/comptime_call_recursive.txt)
        ultima_add_run_test(program_comptime_call_short_circuit examples/comptime/call_short_circuit.ult tests/expected/comptime_call_short_circuit.txt)
        ultima_add_run_test(program_comptime_call_nested_explicit examples/comptime/call_nested_explicit.ult tests/expected/comptime_call_nested_explicit.txt)
        ultima_add_run_test(program_comptime_call_storage examples/comptime/call_storage.ult tests/expected/comptime_call_storage.txt)
        ultima_add_run_test(program_comptime_call_header examples/comptime/call_header.ult tests/expected/comptime_call_header.txt)
        ultima_add_run_test(program_comptime_call_scalar_types examples/comptime/call_scalar_types.ult tests/expected/comptime_call_scalar_types.txt)
        ultima_add_error_test(reject_comptime_call_runtime_arg examples/comptime/bad_call_runtime_arg.ult "comptime currently requires")
        ultima_add_error_test(reject_comptime_call_global examples/comptime/bad_call_global.ult "comptime currently requires")
        ultima_add_error_test(reject_comptime_call_persist examples/comptime/bad_call_persist.ult "comptime requires nonpersistent scalar locals")
        ultima_add_error_test(reject_comptime_call_pointer examples/comptime/bad_call_pointer.ult "comptime requires scalar function parameters")
        ultima_add_error_test(reject_comptime_call_declaration examples/comptime/bad_call_declaration.ult "comptime requires a defined Ultima function")
        ultima_add_error_test(reject_comptime_call_depth examples/comptime/bad_call_depth.ult "comptime call depth limit exceeded")
        ultima_add_error_test(reject_comptime_call_budget examples/comptime/bad_call_budget.ult "comptime evaluation step limit exceeded")
        ultima_add_error_test(reject_comptime_call_capture examples/comptime/bad_call_capture.ult "comptime currently requires")
        ultima_add_error_test(reject_comptime_call_type examples/comptime/bad_call_type.ult "cannot implicitly convert bool to integer")
        ultima_add_error_test(reject_comptime_call_wrong_arg examples/comptime/bad_call_wrong_arg.ult "cannot implicitly convert bool to integer")
        ultima_add_error_test(reject_comptime_float_nan_cast examples/comptime/bad_float_nan_cast.ult "floating-point cast out of range in comptime expression")
        ultima_add_error_test(reject_comptime_float_u64_cast examples/comptime/bad_float_u64_cast.ult "floating-point cast out of range in comptime expression")
        add_test(NAME comptime_check_call
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/comptime/call_basic.ult"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/comptime_check_call"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_semantic_check.cmake")

        # Named compile-time scalar constants.
        ultima_add_run_test(program_constants_types examples/constants/types.ult tests/expected/constants_types.txt)
        ultima_add_run_test(program_constants_calls examples/constants/calls.ult tests/expected/constants_calls.txt)
        ultima_add_run_test(program_constants_scope examples/constants/scope.ult tests/expected/constants_scope.txt)
        ultima_add_run_test(program_constants_storage examples/constants/storage.ult tests/expected/constants_storage.txt)
        ultima_add_run_test(program_constants_header examples/constants/header.ult tests/expected/constants_header.txt)
        ultima_add_run_test(program_constants_method examples/constants/method.ult tests/expected/constants_method.txt)
        ultima_add_run_test(program_constants_widen examples/constants/widen.ult tests/expected/constants_widen.txt)
        ultima_add_run_test(program_constants_local_eval examples/constants/local_eval.ult tests/expected/constants_local_eval.txt)
        ultima_add_run_test(program_constants_flow examples/constants/flow.ult tests/expected/constants_flow.txt)
        ultima_add_run_test(program_constants_tail examples/constants/tail.ult tests/expected/constants_tail.txt)
        ultima_add_error_test(reject_constants_assign examples/constants/bad_assign.ult "cannot modify constant")
        ultima_add_error_test(reject_constants_increment examples/constants/bad_increment.ult "cannot modify constant")
        ultima_add_error_test(reject_constants_compound examples/constants/bad_compound.ult "cannot modify constant")
        ultima_add_error_test(reject_constants_address examples/constants/bad_address.ult "constant has no address")
        ultima_add_error_test(reject_constants_runtime examples/constants/bad_runtime.ult "comptime currently requires")
        ultima_add_error_test(reject_constants_global examples/constants/bad_global.ult "comptime currently requires")
        ultima_add_error_test(reject_constants_parameter examples/constants/bad_parameter.ult "comptime currently requires")
        ultima_add_error_test(reject_constants_shadow_runtime examples/constants/bad_shadow_runtime.ult "comptime currently requires")
        ultima_add_error_test(reject_constants_duplicate examples/constants/bad_duplicate.ult "duplicate variable")
        ultima_add_error_test(reject_constants_local_duplicate examples/constants/bad_local_duplicate.ult "duplicate variable")
        ultima_add_error_test(reject_constants_scope examples/constants/bad_scope.ult "unknown identifier")
        ultima_add_error_test(reject_constants_forward examples/constants/bad_forward.ult "comptime currently requires")
        ultima_add_error_test(reject_constants_type examples/constants/bad_type.ult "cannot implicitly convert integer to bool")
        ultima_add_error_test(reject_constants_narrow examples/constants/bad_narrow.ult "integer literal does not fit")
        ultima_add_error_test(reject_constants_non_scalar examples/constants/bad_non_scalar.ult "comptime currently requires")
        ultima_add_error_test(reject_constants_divide examples/constants/bad_divide.ult "division by zero in comptime expression")
        ultima_add_error_test(reject_constants_storage_modifier examples/constants/bad_storage_modifier.ult "global or persist requires a variable declaration")
        ultima_add_error_test(reject_constants_function_collision examples/constants/bad_function_collision.ult "duplicate file-scope name")
        ultima_add_error_test(reject_constants_capture_in_call examples/constants/bad_capture_in_call.ult "comptime currently requires")
        add_test(NAME constants_check
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/constants/calls.ult"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/constants_check"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_semantic_check.cmake")

        # Compile-time assignments and loops.
        ultima_add_run_test(program_comptime_call_loop examples/comptime/call_loop.ult tests/expected/comptime_call_loop.txt)
        ultima_add_run_test(program_comptime_factorial examples/comptime/factorial.ult tests/expected/comptime_factorial.txt)
        ultima_add_run_test(program_comptime_loop_continue examples/comptime/loop_continue.ult tests/expected/comptime_loop_continue.txt)
        ultima_add_run_test(program_comptime_loop_nested examples/comptime/loop_nested.ult tests/expected/comptime_loop_nested.txt)
        ultima_add_run_test(program_comptime_loop_return examples/comptime/loop_return.ult tests/expected/comptime_loop_return.txt)
        ultima_add_run_test(program_comptime_loop_scope examples/comptime/loop_scope.ult tests/expected/comptime_loop_scope.txt)
        ultima_add_run_test(program_comptime_loop_optional_for examples/comptime/loop_optional_for.ult tests/expected/comptime_loop_optional_for.txt)
        ultima_add_run_test(program_comptime_loop_scalar_assignment examples/comptime/loop_scalar_assignment.ult tests/expected/comptime_loop_scalar_assignment.txt)
        ultima_add_run_test(program_comptime_loop_numeric_updates examples/comptime/loop_numeric_updates.ult tests/expected/comptime_loop_numeric_updates.txt)
        ultima_add_run_test(program_comptime_loop_bitwise_updates examples/comptime/loop_bitwise_updates.ult tests/expected/comptime_loop_bitwise_updates.txt)
        ultima_add_run_test(program_comptime_loop_float_updates examples/comptime/loop_float_updates.ult tests/expected/comptime_loop_float_updates.txt)
        ultima_add_run_test(program_comptime_loop_call_isolation examples/comptime/loop_call_isolation.ult tests/expected/comptime_loop_call_isolation.txt)
        ultima_add_run_test(program_comptime_loop_recursive examples/comptime/loop_recursive.ult tests/expected/comptime_loop_recursive.txt)
        ultima_add_run_test(program_comptime_loop_global_initializer examples/comptime/loop_global_initializer.ult tests/expected/comptime_loop_global_initializer.txt)
        ultima_add_run_test(program_comptime_loop_unexecuted examples/comptime/loop_unexecuted.ult tests/expected/comptime_loop_unexecuted.txt)
        ultima_add_error_test(reject_comptime_loop_budget examples/comptime/bad_loop_budget.ult "comptime evaluation step limit exceeded")
        ultima_add_error_test(reject_comptime_loop_while_budget examples/comptime/bad_loop_while_budget.ult "comptime evaluation step limit exceeded")
        ultima_add_error_test(reject_comptime_loop_global_write examples/comptime/bad_loop_global_write.ult "comptime assignment requires a mutable scalar frame local")
        ultima_add_error_test(reject_comptime_loop_global_update examples/comptime/bad_loop_global_update.ult "comptime assignment requires a mutable scalar frame local")
        ultima_add_error_test(reject_comptime_loop_const_write examples/comptime/bad_loop_const_write.ult "cannot modify constant")
        ultima_add_error_test(reject_comptime_loop_div_zero examples/comptime/bad_loop_div_zero.ult "division by zero in comptime expression")
        ultima_add_error_test(reject_comptime_loop_mod_zero examples/comptime/bad_loop_mod_zero.ult "division by zero in comptime expression")
        ultima_add_error_test(reject_comptime_loop_div_overflow examples/comptime/bad_loop_div_overflow.ult "signed division overflow in comptime expression")
        ultima_add_error_test(reject_comptime_loop_shift_count examples/comptime/bad_loop_shift_count.ult "shift count out of range in comptime expression")
        ultima_add_error_test(reject_comptime_loop_shift_negative examples/comptime/bad_loop_shift_negative.ult "shift count out of range in comptime expression")
        ultima_add_error_test(reject_comptime_loop_narrowing examples/comptime/bad_loop_narrowing.ult "cannot implicitly convert i32 to i8")
        ultima_add_error_test(reject_comptime_loop_runtime_capture examples/comptime/bad_loop_runtime_capture.ult "comptime currently requires")
        ultima_add_error_test(reject_comptime_loop_scope_escape examples/comptime/bad_loop_scope_escape.ult "comptime currently requires")
        ultima_add_error_test(reject_comptime_loop_nonbool examples/comptime/bad_loop_nonbool.ult "cannot implicitly convert bool and integer")
        add_test(NAME comptime_check_loop_budget
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/comptime/bad_loop_budget.ult"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/comptime_check_loop_budget"
                "-DEXPECTED_ERROR=comptime evaluation step limit exceeded"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_semantic_check.cmake")

        # Compile-time storage dimensions and alignment.
        ultima_add_run_test(program_dimension_global examples/dimensions/global.ult tests/expected/dimension_global.txt)
        ultima_add_run_test(program_dimension_calls examples/dimensions/calls.ult tests/expected/dimension_calls.txt)
        ultima_add_run_test(program_dimension_scope examples/dimensions/scope.ult tests/expected/dimension_scope.txt)
        ultima_add_run_test(program_dimension_structs examples/dimensions/structs.ult tests/expected/dimension_structs.txt)
        ultima_add_run_test(program_dimension_callbacks examples/dimensions/callbacks.ult tests/expected/dimension_callbacks.txt)
        ultima_add_run_test(program_dimension_queries examples/dimensions/queries.ult tests/expected/dimension_queries.txt)
        ultima_add_run_test(program_dimension_align examples/dimensions/align.ult tests/expected/dimension_align.txt)
        ultima_add_run_test(program_dimension_persist examples/dimensions/persist.ult tests/expected/dimension_persist.txt)
        ultima_add_run_test(program_dimension_copy_fill examples/dimensions/copy_fill.ult tests/expected/dimension_copy_fill.txt)
        ultima_add_run_test(program_dimension_header examples/dimensions/header.ult tests/expected/dimension_header.txt)
        ultima_add_run_test(program_dimension_nested examples/dimensions/nested.ult tests/expected/dimension_nested.txt)
        ultima_add_run_test(program_dimension_borrow_literal examples/dimensions/borrow_literal.ult tests/expected/dimension_borrow_literal.txt)
        ultima_add_error_test(reject_dimension_zero examples/dimensions/bad_zero.ult "Array length must be a positive representable integer")
        ultima_add_error_test(reject_dimension_negative examples/dimensions/bad_negative.ult "Array length must be a positive representable integer")
        ultima_add_error_test(reject_dimension_bool examples/dimensions/bad_bool.ult "Array length must be a positive representable integer")
        ultima_add_error_test(reject_dimension_float examples/dimensions/bad_float.ult "Array length must be a positive representable integer")
        ultima_add_error_test(reject_dimension_char examples/dimensions/bad_char.ult "Array length must be a positive representable integer")
        ultima_add_error_test(reject_dimension_too_large examples/dimensions/bad_too_large.ult "Array length must be a positive representable integer")
        ultima_add_error_test(reject_dimension_object_overflow examples/dimensions/bad_object_overflow.ult "array object size exceeds native addressable range")
        ultima_add_error_test(reject_dimension_division examples/dimensions/bad_division.ult "division by zero in comptime expression")
        ultima_add_error_test(reject_dimension_runtime examples/dimensions/bad_runtime.ult "comptime currently requires")
        ultima_add_error_test(reject_dimension_param_capture examples/dimensions/bad_param_capture.ult "comptime currently requires")
        ultima_add_error_test(reject_dimension_short_list examples/dimensions/bad_short_list.ult "Array initializer must have exactly")
        ultima_add_error_test(reject_dimension_long_list examples/dimensions/bad_long_list.ult "Array initializer must have exactly")
        ultima_add_error_test(reject_dimension_empty_list examples/dimensions/bad_empty_list.ult "Array initializer must have exactly")
        ultima_add_error_test(reject_dimension_copy_mismatch examples/dimensions/bad_copy_mismatch.ult "array copy requires matching known lengths")
        ultima_add_error_test(reject_dimension_align_runtime examples/dimensions/bad_align_runtime.ult "comptime currently requires")
        ultima_add_error_test(reject_dimension_align_non_power examples/dimensions/bad_align_non_power.ult "align requires a positive power-of-two integer")
        ultima_add_error_test(reject_dimension_align_zero examples/dimensions/bad_align_zero.ult "align requires a positive power-of-two integer")
        ultima_add_error_test(reject_dimension_align_negative examples/dimensions/bad_align_negative.ult "align requires a positive power-of-two integer")
        ultima_add_error_test(reject_dimension_align_large examples/dimensions/bad_align_large.ult "align requires a positive power-of-two integer")
        ultima_add_error_test(reject_dimension_align_float examples/dimensions/bad_align_float.ult "align requires a positive power-of-two integer")
        ultima_add_error_test(reject_dimension_align_bool examples/dimensions/bad_align_bool.ult "align requires a positive power-of-two integer")
        ultima_add_error_test(reject_dimension_query_zero examples/dimensions/bad_query_zero.ult "Array length must be a positive representable integer")
        ultima_add_error_test(reject_dimension_query_runtime examples/dimensions/bad_query_runtime.ult "comptime currently requires")
        ultima_add_error_test(reject_dimension_borrow_too_small examples/dimensions/bad_borrow_too_small.ult "array argument does not provide the required bounds")
        ultima_add_error_test(reject_dimension_budget examples/dimensions/bad_budget.ult "comptime evaluation step limit exceeded")
        ultima_add_arithmetic_runtime_error_test(runtime_dimension_oob examples/dimensions/dynamic_oob.ult "array index out of bounds")

        # Compile-time aggregate evaluation and native fixed array returns.
        ultima_add_run_test(program_aggregate_table examples/aggregates/table.ult tests/expected/aggregate_table.txt)
        ultima_add_run_test(program_aggregate_runtime_return examples/aggregates/runtime_return.ult tests/expected/aggregate_runtime_return.txt)
        ultima_add_run_test(program_aggregate_local_persist examples/aggregates/local_persist.ult tests/expected/aggregate_local_persist.txt)
        ultima_add_run_test(program_aggregate_array_copy examples/aggregates/array_copy.ult tests/expected/aggregate_array_copy.txt)
        ultima_add_run_test(program_aggregate_scalar_result examples/aggregates/scalar_result.ult tests/expected/aggregate_scalar_result.txt)
        ultima_add_run_test(program_aggregate_struct examples/aggregates/struct.ult tests/expected/aggregate_struct.txt)
        ultima_add_run_test(program_aggregate_nested examples/aggregates/nested.ult tests/expected/aggregate_nested.txt)
        ultima_add_run_test(program_aggregate_struct_array examples/aggregates/struct_array.ult tests/expected/aggregate_struct_array.txt)
        ultima_add_run_test(program_aggregate_types examples/aggregates/types.ult tests/expected/aggregate_types.txt)
        ultima_add_run_test(program_aggregate_fill examples/aggregates/fill.ult tests/expected/aggregate_fill.txt)
        ultima_add_run_test(program_aggregate_shadow examples/aggregates/shadow.ult tests/expected/aggregate_shadow.txt)
        ultima_add_run_test(program_aggregate_struct_parameter examples/aggregates/struct_parameter.ult tests/expected/aggregate_struct_parameter.txt)
        ultima_add_run_test(program_aggregate_header examples/aggregates/header.ult tests/expected/aggregate_header.txt)
        ultima_add_error_test(reject_aggregate_bounds examples/aggregates/bad_bounds.ult "array index out of bounds in comptime expression")
        ultima_add_error_test(reject_aggregate_negative examples/aggregates/bad_negative.ult "array index out of bounds in comptime expression")
        ultima_add_error_test(reject_aggregate_shape examples/aggregates/bad_shape.ult "array copy requires matching known lengths")
        ultima_add_error_test(reject_aggregate_type examples/aggregates/bad_type.ult "incompatible array element types")
        ultima_add_error_test(reject_aggregate_nominal examples/aggregates/bad_nominal.ult "incompatible struct types")
        ultima_add_error_test(reject_aggregate_global_read examples/aggregates/bad_global_read.ult "comptime aggregate requires an automatic frame local")
        ultima_add_error_test(reject_aggregate_global_write examples/aggregates/bad_global_write.ult "comptime aggregate requires an automatic frame local")
        ultima_add_error_test(reject_aggregate_pointer examples/aggregates/bad_pointer.ult "comptime aggregates cannot contain pointers")
        ultima_add_error_test(reject_aggregate_budget examples/aggregates/bad_budget.ult "comptime aggregate exceeds slot limit")
        ultima_add_error_test(reject_aggregate_capture examples/aggregates/bad_capture.ult "comptime currently requires constant expressions")
        ultima_add_error_test(reject_aggregate_external examples/aggregates/bad_external.ult "external functions cannot return fixed arrays")
        ultima_add_error_test(reject_aggregate_void examples/aggregates/bad_void.ult "void cannot be an array element")
        ultima_add_run_test(program_aggregate_return_bound examples/aggregates/bad_return_bound.ult tests/expected/aggregate_return_bound.txt)
        ultima_add_error_test(reject_aggregate_scalar_context examples/aggregates/bad_scalar_context.ult "pointer cannot be used as a scalar value")
        ultima_add_error_test(reject_aggregate_persist examples/aggregates/bad_persist.ult "comptime requires nonpersistent aggregate locals")

        add_test(NAME program_aggregate_separate
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/examples/aggregates"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/program_aggregate_separate"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_aggregate_separate.cmake")

        # Computed function signature dimensions.
        ultima_add_run_test(program_signature_table examples/signatures/table.ult tests/expected/signature_table.txt)
        ultima_add_run_test(program_signature_parameter examples/signatures/parameter.ult tests/expected/signature_parameter.txt)
        ultima_add_run_test(program_signature_function examples/signatures/function.ult tests/expected/signature_function.txt)
        ultima_add_run_test(program_signature_prototypes examples/signatures/prototypes.ult tests/expected/signature_prototypes.txt)
        ultima_add_run_test(program_signature_scope examples/signatures/scope.ult tests/expected/signature_scope.txt)
        ultima_add_run_test(program_signature_forward examples/signatures/forward.ult tests/expected/signature_forward.txt)
        ultima_add_run_test(program_signature_struct examples/signatures/struct.ult tests/expected/signature_struct.txt)
        ultima_add_run_test(program_signature_dependent examples/signatures/dependent.ult tests/expected/signature_dependent.txt)
        ultima_add_run_test(program_signature_global examples/signatures/global.ult tests/expected/signature_global.txt)
        ultima_add_run_test(program_signature_return_chain examples/signatures/return_chain.ult tests/expected/signature_return_chain.txt)
        ultima_add_error_test(reject_signature_small examples/signatures/bad_small.ult "array argument does not provide the required bounds")
        ultima_add_error_test(reject_signature_mismatch_return examples/signatures/bad_mismatch_return.ult "incompatible function declaration")
        ultima_add_error_test(reject_signature_mismatch_parameter examples/signatures/bad_mismatch_parameter.ult "incompatible function declaration")
        ultima_add_error_test(reject_signature_zero examples/signatures/bad_zero.ult "Array length must be a positive representable integer")
        ultima_add_error_test(reject_signature_negative examples/signatures/bad_negative.ult "Array length must be a positive representable integer")
        ultima_add_error_test(reject_signature_float examples/signatures/bad_float.ult "Array length must be a positive representable integer")
        ultima_add_error_test(reject_signature_runtime examples/signatures/bad_runtime.ult "comptime currently requires")
        ultima_add_error_test(reject_signature_parameter_capture examples/signatures/bad_parameter_capture.ult "comptime currently requires")
        ultima_add_error_test(reject_signature_overflow examples/signatures/bad_overflow.ult "array object size exceeds native addressable range")
        ultima_add_error_test(reject_signature_external examples/signatures/bad_external.ult "external functions cannot return fixed arrays")
        ultima_add_error_test(reject_signature_cycle examples/signatures/bad_cycle.ult "circular compile-time function signature")
        ultima_add_error_test(reject_signature_mutual_cycle examples/signatures/bad_mutual_cycle.ult "circular compile-time function signature")
        ultima_add_error_test(reject_signature_bad_index examples/signatures/bad_bad_index.ult "array index out of bounds")

        # Explicit compile-time expression modifier.
        ultima_add_run_test(program_comptime_attribute_precedence examples/comptime/attribute_precedence.ult tests/expected/comptime_attribute_precedence.txt)
        ultima_add_run_test(program_comptime_attribute_aggregate examples/comptime/attribute_aggregate.ult tests/expected/comptime_attribute_aggregate.txt)
        ultima_add_run_test(program_comptime_attribute_contexts examples/comptime/attribute_contexts.ult tests/expected/comptime_attribute_contexts.txt)
        ultima_add_error_test(reject_comptime_attribute_legacy examples/comptime/bad_attribute_legacy.ult "Use @comptime")
        ultima_add_error_test(reject_comptime_attribute_capture examples/comptime/bad_attribute_capture.ult "comptime currently requires")
        ultima_add_error_test(reject_comptime_attribute_missing examples/comptime/bad_attribute_missing.ult "Expected expression")
        ultima_add_error_test(reject_comptime_attribute_unknown examples/comptime/bad_attribute_unknown.ult "Expected 'comptime' after '@' in expression")
        ultima_add_error_test(reject_comptime_attribute_function examples/comptime/bad_attribute_function.ult "Unknown function attribute")

        # Compile-time target ABI layout queries.
        ultima_add_run_test(program_comptime_layout_scalar examples/comptime/layout_scalar.ult tests/expected/comptime_layout_scalar.txt)
        ultima_add_run_test(program_comptime_layout_padding examples/comptime/layout_padding.ult tests/expected/comptime_layout_padding.txt)
        ultima_add_run_test(program_comptime_layout_dimensions examples/comptime/layout_dimensions.ult tests/expected/comptime_layout_dimensions.txt)
        ultima_add_run_test(program_comptime_layout_unevaluated examples/comptime/layout_unevaluated.ult tests/expected/comptime_layout_unevaluated.txt)
        ultima_add_run_test(program_comptime_layout_frames examples/comptime/layout_frames.ult tests/expected/comptime_layout_frames.txt)
        ultima_add_run_test(program_comptime_layout_borrowed examples/comptime/layout_borrowed.ult tests/expected/comptime_layout_borrowed.txt)
        ultima_add_run_test(program_comptime_layout_signatures examples/comptime/layout_signatures.ult tests/expected/comptime_layout_signatures.txt)
        ultima_add_run_test(program_comptime_layout_explicit_alignment examples/comptime/layout_explicit_alignment.ult tests/expected/comptime_layout_explicit_alignment.txt)
        ultima_add_run_test(program_comptime_layout_header examples/comptime/layout_header.ult tests/expected/comptime_layout_header.txt)
        ultima_add_run_test(program_comptime_layout_forward_struct examples/comptime/layout_forward_struct.ult tests/expected/comptime_layout_forward_struct.txt)
        ultima_add_error_test(reject_comptime_layout_void examples/comptime/bad_layout_void.ult "type query requires a complete object type")
        ultima_add_error_test(reject_comptime_layout_bad_field examples/comptime/bad_layout_bad_field.ult "unknown struct field")
        ultima_add_error_test(reject_comptime_layout_invalid_operand examples/comptime/bad_layout_invalid_operand.ult "unknown function: missing")
        ultima_add_error_test(reject_comptime_layout_runtime_bound examples/comptime/bad_layout_runtime_bound.ult "comptime currently requires")
        ultima_add_error_test(reject_comptime_layout_invalid_bound examples/comptime/bad_layout_invalid_bound.ult "Array length must be a positive representable integer")
        ultima_add_error_test(reject_comptime_layout_huge_bound examples/comptime/bad_layout_huge_bound.ult "array object size exceeds native addressable range")
        ultima_add_error_test(reject_comptime_layout_bad_index examples/comptime/bad_layout_bad_index.ult "array index out of bounds")
        ultima_add_error_test(reject_comptime_layout_capture examples/comptime/bad_layout_capture.ult "comptime currently requires")
        ultima_add_error_test(reject_comptime_layout_cycle examples/comptime/bad_layout_cycle.ult "circular compile-time function signature")
        ultima_add_error_test(reject_comptime_layout_zero_alignment examples/comptime/bad_layout_zero_alignment.ult "align requires a positive power-of-two integer")
        add_test(NAME comptime_layout_check_valid
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/comptime/layout_dimensions.ult"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/comptime_layout_check_valid"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_semantic_check.cmake")
        add_test(NAME comptime_layout_check_invalid
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/comptime/bad_layout_void.ult"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/comptime_layout_check_invalid"
                "-DEXPECTED_ERROR=type query requires a complete object type"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_semantic_check.cmake")

        add_test(NAME program_comptime_layout_separate
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/examples/comptime/layout_separate"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/program_comptime_layout_separate"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_aggregate_separate.cmake")

        # Immutable aggregate constants.
        ultima_add_run_test(program_constant_aggregate_array examples/constants/aggregate_array.ult tests/expected/constant_aggregate_array.txt)
        ultima_add_run_test(program_constant_aggregate_struct examples/constants/aggregate_struct.ult tests/expected/constant_aggregate_struct.txt)
        ultima_add_run_test(program_constant_aggregate_generated examples/constants/aggregate_generated.ult tests/expected/constant_aggregate_generated.txt)
        ultima_add_run_test(program_constant_aggregate_nested examples/constants/aggregate_nested.ult tests/expected/constant_aggregate_nested.txt)
        ultima_add_run_test(program_constant_aggregate_local examples/constants/aggregate_local.ult tests/expected/constant_aggregate_local.txt)
        ultima_add_run_test(program_constant_aggregate_bounds examples/constants/aggregate_bounds.ult tests/expected/constant_aggregate_bounds.txt)
        ultima_add_run_test(program_constant_aggregate_scalar_fields examples/constants/aggregate_scalar_fields.ult tests/expected/constant_aggregate_scalar_fields.txt)
        ultima_add_run_test(program_constant_aggregate_tag examples/constants/aggregate_tag.ult tests/expected/constant_aggregate_tag.txt)
        ultima_add_run_test(program_constant_aggregate_header examples/constants/aggregate_header.ult tests/expected/constant_aggregate_header.txt)
        ultima_add_run_test(program_constant_aggregate_typed_fill examples/constants/aggregate_typed_fill.ult tests/expected/constant_aggregate_typed_fill.txt)
        ultima_add_error_test(reject_constant_aggregate_write examples/constants/bad_aggregate_write.ult "cannot modify constant")
        ultima_add_error_test(reject_constant_aggregate_whole examples/constants/bad_aggregate_whole.ult "cannot modify constant")
        ultima_add_error_test(reject_constant_aggregate_address examples/constants/bad_aggregate_address.ult "constant has no address")
        ultima_add_error_test(reject_constant_aggregate_decay examples/constants/bad_aggregate_decay.ult "constant cannot be borrowed")
        ultima_add_error_test(reject_constant_aggregate_cast examples/constants/bad_aggregate_cast.ult "constant cannot be borrowed")
        ultima_add_error_test(reject_constant_aggregate_integer_cast examples/constants/bad_aggregate_integer_cast.ult "constant cannot be borrowed")
        ultima_add_error_test(reject_constant_aggregate_copy_length examples/constants/bad_aggregate_copy_length.ult "array copy requires matching known lengths")
        ultima_add_error_test(reject_constant_aggregate_copy_type examples/constants/bad_aggregate_copy_type.ult "incompatible array element types")
        ultima_add_error_test(reject_constant_aggregate_capture_index examples/constants/bad_aggregate_capture_index.ult "comptime currently requires")
        ultima_add_error_test(reject_constant_aggregate_negative examples/constants/bad_aggregate_negative.ult "array index out of bounds")
        ultima_add_error_test(reject_constant_aggregate_bounds examples/constants/bad_aggregate_bounds.ult "array index out of bounds")
        ultima_add_error_test(reject_constant_aggregate_runtime_capture examples/constants/bad_aggregate_runtime_capture.ult "comptime")
        ultima_add_error_test(reject_constant_aggregate_const_copy_length examples/constants/bad_aggregate_const_copy_length.ult "array copy requires matching known lengths")
        ultima_add_error_test(reject_constant_aggregate_borrow examples/constants/bad_aggregate_borrow.ult "constant cannot be borrowed")
        ultima_add_error_test(reject_constant_aggregate_struct_write examples/constants/bad_aggregate_struct_write.ult "cannot modify constant")
        ultima_add_error_test(reject_constant_aggregate_nested_write examples/constants/bad_aggregate_nested_write.ult "cannot modify constant")
        ultima_add_error_test(reject_constant_aggregate_nested_address examples/constants/bad_aggregate_nested_address.ult "constant has no address")
        ultima_add_error_test(reject_constant_aggregate_receiver examples/constants/bad_aggregate_receiver.ult "constant cannot be a mutable method receiver")
        ultima_add_error_test(reject_constant_aggregate_ct_write examples/constants/bad_aggregate_ct_write.ult "cannot modify constant")
        ultima_add_error_test(reject_constant_aggregate_pointer_field examples/constants/bad_aggregate_pointer_field.ult "comptime aggregates cannot contain pointers")
        ultima_add_error_test(reject_constant_aggregate_slot_limit examples/constants/bad_aggregate_slot_limit.ult "comptime aggregate exceeds slot limit")
        ultima_add_error_test(reject_constant_aggregate_wrong_count examples/constants/bad_aggregate_wrong_count.ult "array copy requires matching known lengths")
        ultima_add_error_test(reject_constant_aggregate_nominal examples/constants/bad_aggregate_nominal.ult "incompatible struct types")
        ultima_add_error_test(reject_constant_aggregate_capture_aggregate examples/constants/bad_aggregate_capture_aggregate.ult "comptime aggregate requires an automatic frame local")

        ultima_add_run_test(program_constant_aggregate_storage examples/constants/aggregate_storage.ult tests/expected/constant_aggregate_storage.txt)
        add_test(NAME program_constant_aggregate_separate
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/examples/constants/aggregate_separate"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/program_constant_aggregate_separate"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_aggregate_separate.cmake")

        # Compile-time conditional compilation.
        ultima_add_run_test(program_conditional_literal examples/conditional/literal.ult tests/expected/conditional_literal.txt)
        ultima_add_run_test(program_conditional_function examples/conditional/function.ult tests/expected/conditional_function.txt)
        ultima_add_run_test(program_conditional_nested examples/conditional/nested.ult tests/expected/conditional_nested.txt)
        ultima_add_run_test(program_conditional_callbacks examples/conditional/callbacks.ult tests/expected/conditional_callbacks.txt)
        ultima_add_run_test(program_conditional_aggregate examples/conditional/aggregate.ult tests/expected/conditional_aggregate.txt)
        ultima_add_run_test(program_conditional_layout examples/conditional/layout.ult tests/expected/conditional_layout.txt)
        ultima_add_run_test(program_conditional_prototype examples/conditional/prototype.ult tests/expected/conditional_prototype.txt)
        ultima_add_run_test(program_conditional_bounds examples/conditional/bounds.ult tests/expected/conditional_bounds.txt)
        ultima_add_run_test(program_conditional_global examples/conditional/global.ult tests/expected/conditional_global.txt)
        ultima_add_run_test(program_conditional_headers examples/conditional/headers.ult tests/expected/conditional_headers.txt)
        ultima_add_run_test(program_conditional_local examples/conditional/local.ult tests/expected/conditional_local.txt)
        ultima_add_run_test(program_conditional_return examples/conditional/return.ult tests/expected/conditional_return.txt)
        ultima_add_run_test(program_conditional_ct_call examples/conditional/ct_call.ult tests/expected/conditional_ct_call.txt)
        ultima_add_run_test(program_conditional_loop examples/conditional/loop.ult tests/expected/conditional_loop.txt)
        ultima_add_run_test(program_conditional_expression examples/conditional/expression.ult tests/expected/conditional_expression.txt)
        ultima_add_run_test(program_conditional_target examples/conditional/target.ult tests/expected/conditional_target.txt)
        ultima_add_run_test(program_conditional_shadow examples/conditional/shadow.ult tests/expected/conditional_shadow.txt)
        ultima_add_run_test(program_conditional_local_layout examples/conditional/local_layout.ult tests/expected/conditional_local_layout.txt)
        ultima_add_error_test(reject_conditional_nonbool examples/conditional/bad_nonbool.ult "condition must be bool")
        ultima_add_error_test(reject_conditional_runtime_global examples/conditional/bad_runtime_global.ult "comptime currently requires")
        ultima_add_error_test(reject_conditional_runtime_local examples/conditional/bad_runtime_local.ult "comptime currently requires")
        ultima_add_error_test(reject_conditional_runtime_param examples/conditional/bad_runtime_param.ult "comptime currently requires")
        ultima_add_error_test(reject_conditional_forward examples/conditional/bad_forward.ult "comptime requires a defined Ultima function")
        ultima_add_error_test(reject_conditional_selected_include examples/conditional/bad_selected_include.ult "Cannot open included file")
        ultima_add_error_test(reject_conditional_selected_error examples/conditional/bad_selected_error.ult "comptime currently requires")
        ultima_add_error_test(reject_conditional_local_selected examples/conditional/bad_local_selected.ult "unknown identifier")
        ultima_add_error_test(reject_conditional_local_scope examples/conditional/bad_local_scope.ult "unknown identifier")
        ultima_add_error_test(reject_conditional_return_missing examples/conditional/bad_return_missing.ult "missing return")
        ultima_add_error_test(reject_conditional_unbalanced examples/conditional/bad_unbalanced.ult "Expected '}' for @comptime if branch")
        ultima_add_error_test(reject_conditional_unbraced examples/conditional/bad_unbraced.ult "Expected '{' for @comptime if branch")
        ultima_add_error_test(reject_conditional_budget examples/conditional/bad_budget.ult "comptime evaluation step limit exceeded")
        ultima_add_error_test(reject_conditional_division examples/conditional/bad_division.ult "division by zero in comptime expression")
        ultima_add_error_test(reject_conditional_header_does_not_close examples/conditional/bad_header_does_not_close.ult "Unexpected token after function")
        add_test(NAME conditional_check_only
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/conditional/layout.ult"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/conditional_check_only"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_semantic_check.cmake")

        add_test(NAME program_conditional_separate
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/examples/conditional/separate"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/program_conditional_separate"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_aggregate_separate.cmake")

        foreach(mode selected refresh failure alias collision write_error arguments unsupported absolute)
                add_test(NAME dependency_${mode}
                        COMMAND ${CMAKE_COMMAND}
                        "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                        "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/dependency_${mode}"
                        "-DMODE=${mode}"
                        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_dependency_test.cmake")
        endforeach()

        foreach(mode cold_warm context edit corrupt unavailable dependencies selected diagnostics identical empty)
                add_test(NAME header_cache_${mode}
                        COMMAND ${CMAKE_COMMAND}
                        "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                        "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/header_cache_${mode}"
                        "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                        "-DMODE=${mode}"
                        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_header_cache_test.cmake")
        endforeach()

        # Explicitly sized nominal enumerations.
        ultima_add_run_test(program_enum_basic examples/enums/basic.ult tests/expected/enum_basic.txt)
        ultima_add_run_test(program_enum_widths examples/enums/widths.ult tests/expected/enum_widths.txt)
        ultima_add_run_test(program_enum_casts examples/enums/casts.ult tests/expected/enum_casts.txt)
        ultima_add_run_test(program_enum_comptime examples/enums/comptime.ult tests/expected/enum_comptime.txt)
        ultima_add_run_test(program_enum_aggregates examples/enums/aggregates.ult tests/expected/enum_aggregates.txt)
        ultima_add_run_test(program_enum_pointers examples/enums/pointers.ult tests/expected/enum_pointers.txt)
        ultima_add_run_test(program_enum_expression examples/enums/expression.ult tests/expected/enum_expression.txt)
        ultima_add_run_test(program_enum_aliases examples/enums/aliases.ult tests/expected/enum_aliases.txt)
        ultima_add_error_test(reject_enum_integer_to_enum examples/enums/bad_integer_to_enum.ult "cannot implicitly convert integer to enum")
        ultima_add_error_test(reject_enum_enum_to_integer examples/enums/bad_enum_to_integer.ult "cannot implicitly convert enum to u8")
        ultima_add_error_test(reject_enum_distinct_types examples/enums/bad_distinct_types.ult "cannot implicitly convert enum to enum")
        ultima_add_error_test(reject_enum_distinct_comparison examples/enums/bad_distinct_comparison.ult "incompatible types in equality comparison")
        ultima_add_error_test(reject_enum_integer_comparison examples/enums/bad_integer_comparison.ult "incompatible types in equality comparison")
        ultima_add_error_test(reject_enum_ordered examples/enums/bad_ordered.ult "ordered comparison requires integers")
        ultima_add_error_test(reject_enum_arithmetic examples/enums/bad_arithmetic.ult "arithmetic requires integers")
        ultima_add_error_test(reject_enum_update examples/enums/bad_update.ult "update requires integer variable")
        ultima_add_error_test(reject_enum_bitwise examples/enums/bad_bitwise.ult "bitwise")
        ultima_add_error_test(reject_enum_float_cast examples/enums/bad_float_cast.ult "enum cast requires an integer")
        ultima_add_error_test(reject_enum_cross_cast examples/enums/bad_cross_cast.ult "enum cast requires an integer")
        ultima_add_error_test(reject_enum_unknown_member examples/enums/bad_unknown_member.ult "unknown enum member")
        ultima_add_error_test(reject_enum_member_assignment examples/enums/bad_member_assignment.ult "Expected")
        ultima_add_error_test(reject_enum_name_collision examples/enums/bad_name_collision.ult "variable name conflicts with enum type")
        ultima_add_error_test(reject_enum_index examples/enums/bad_index.ult "array index must be an integer")
        ultima_add_error_test(reject_enum_bound examples/enums/bad_bound.ult "Array length must be a positive representable integer")
        ultima_add_error_test(reject_enum_pointer_type examples/enums/bad_pointer_type.ult "incompatible")
        ultima_add_error_test(reject_enum_overflow examples/enums/bad_overflow.ult "Enum member value does not fit")
        ultima_add_error_test(reject_enum_negative_unsigned examples/enums/bad_negative_unsigned.ult "Enum member value does not fit")
        ultima_add_error_test(reject_enum_signed_overflow examples/enums/bad_signed_overflow.ult "Enum member value does not fit")
        ultima_add_error_test(reject_enum_auto_overflow examples/enums/bad_auto_overflow.ult "Implicit enum member value exceeds")
        ultima_add_error_test(reject_enum_signed_auto_overflow examples/enums/bad_signed_auto_overflow.ult "Implicit enum member value exceeds")
        ultima_add_error_test(reject_enum_duplicate_member examples/enums/bad_duplicate_member.ult "Duplicate enum member")
        ultima_add_error_test(reject_enum_duplicate_type examples/enums/bad_duplicate_type.ult "Duplicate or reserved enum name")
        ultima_add_error_test(reject_enum_noninteger examples/enums/bad_noninteger.ult "Enum underlying type must be an integer")
        ultima_add_error_test(reject_enum_empty examples/enums/bad_empty.ult "Enum must declare at least one member")
        ultima_add_error_test(reject_enum_missing_underlying examples/enums/bad_missing_underlying.ult "Expected ':'")
        ultima_add_error_test(reject_enum_struct_collision examples/enums/bad_struct_collision.ult "duplicate enum type")
        ultima_add_error_test(reject_enum_signature_mismatch examples/enums/bad_signature_mismatch.ult "incompatible function declaration")
        ultima_add_error_test(reject_enum_external examples/enums/bad_external.ult "unsupported external return type")
        add_test(NAME enum_separate
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/examples/enums"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/enum_separate"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_enum_separate.cmake")

        # Native untagged unions.
        ultima_add_run_test(program_union_overlay examples/unions/overlay.ult tests/expected/union_overlay.txt)
        ultima_add_run_test(program_union_layout examples/unions/layout.ult tests/expected/union_layout.txt)
        ultima_add_run_test(program_union_copy examples/unions/copy.ult tests/expected/union_copy.txt)
        ultima_add_run_test(program_union_array_return examples/unions/array_return.ult tests/expected/union_array_return.txt)
        ultima_add_run_test(program_union_nested examples/unions/nested.ult tests/expected/union_nested.txt)
        ultima_add_run_test(program_union_pointers examples/unions/pointers.ult tests/expected/union_pointers.txt)
        ultima_add_run_test(program_union_first_pointer examples/unions/first_pointer.ult tests/expected/union_first_pointer.txt)
        ultima_add_run_test(program_union_first_float examples/unions/first_float.ult tests/expected/union_first_float.txt)
        ultima_add_run_test(program_union_first_bool examples/unions/first_bool.ult tests/expected/union_first_bool.txt)
        ultima_add_run_test(program_union_enum examples/unions/enum.ult tests/expected/union_enum.txt)
        ultima_add_run_test(program_union_persist examples/unions/persist.ult tests/expected/union_persist.txt)
        ultima_add_run_test(program_union_conditional examples/unions/conditional.ult tests/expected/union_conditional.txt)
        ultima_add_run_test(program_union_tagged examples/unions/tagged.ult tests/expected/union_tagged.txt)
        ultima_add_run_test(program_union_nested_arrays examples/unions/nested_arrays.ult tests/expected/union_nested_arrays.txt)
        ultima_add_error_test(reject_union_empty examples/unions/bad_empty.ult "Struct must declare at least one field")
        ultima_add_error_test(reject_union_duplicate_member examples/unions/bad_duplicate_member.ult "Duplicate struct field name")
        ultima_add_error_test(reject_union_duplicate_tag examples/unions/bad_duplicate_tag.ult "duplicate struct")
        ultima_add_error_test(reject_union_recursive examples/unions/bad_recursive.ult "recursive struct value layout")
        ultima_add_error_test(reject_union_first_aggregate examples/unions/bad_first_aggregate.ult "union first member must be a scalar or pointer")
        ultima_add_error_test(reject_union_first_array examples/unions/bad_first_array.ult "union first member must be a scalar or pointer")
        ultima_add_error_test(reject_union_overflow examples/unions/bad_overflow.ult "union object size exceeds")
        ultima_add_error_test(reject_union_methods examples/unions/bad_methods.ult "Union methods are not supported yet")
        ultima_add_error_test(reject_union_member_const examples/unions/bad_member_const.ult "Union member constants are not supported yet")
        ultima_add_error_test(reject_union_tag_mismatch examples/unions/bad_tag_mismatch.ult "aggregate tag does not match declaration")
        ultima_add_error_test(reject_union_reverse_tag_mismatch examples/unions/bad_reverse_tag_mismatch.ult "aggregate tag does not match declaration")
        ultima_add_error_test(reject_union_alias_required examples/unions/bad_alias_required.ult "union type requires")
        ultima_add_error_test(reject_union_bad_count examples/unions/bad_bad_count.ult "union initializer must initialize exactly the first member")
        ultima_add_error_test(reject_union_empty_initializer examples/unions/bad_empty_initializer.ult "union initializer must initialize exactly the first member")
        ultima_add_error_test(reject_union_wrong_type examples/unions/bad_wrong_type.ult "cannot implicitly convert floating-point")
        ultima_add_error_test(reject_union_incompatible examples/unions/bad_incompatible.ult "incompatible struct types")
        ultima_add_error_test(reject_union_const examples/unions/bad_const.ult "comptime union values are not supported yet")
        ultima_add_error_test(reject_union_comptime examples/unions/bad_comptime.ult "comptime union values are not supported yet")
        ultima_add_error_test(reject_union_comptime_nested examples/unions/bad_comptime_nested.ult "comptime union values are not supported yet")
        ultima_add_error_test(reject_union_index examples/unions/bad_index.ult "array index out of bounds")
        ultima_add_error_test(reject_union_array_assignment examples/unions/bad_array_assignment.ult "whole-array field assignment is not supported yet")
        ultima_add_error_test(reject_union_borrow_bound examples/unions/bad_borrow_bound.ult "array argument does not provide the required bounds")
        add_test(NAME union_separate
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/examples/unions"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/union_separate"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_union_separate.cmake")

        ultima_add_arithmetic_runtime_error_test(runtime_union_oob examples/unions/dynamic_oob.ult "array index out of bounds")
        add_test(NAME union_c_abi
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/unions/abi.ult"
                "-DC_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/union_abi.c"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/union_c_abi"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_union_abi.cmake")

        # Native atomic operations.
        ultima_add_run_test(program_atomic_basic examples/atomics/basic.ult tests/expected/atomic_basic.txt)
        ultima_add_run_test(program_atomic_widths examples/atomics/widths.ult tests/expected/atomic_widths.txt)
        ultima_add_run_test(program_atomic_bitwise examples/atomics/bitwise.ult tests/expected/atomic_bitwise.txt)
        ultima_add_run_test(program_atomic_places examples/atomics/places.ult tests/expected/atomic_places.txt)
        ultima_add_run_test(program_atomic_orders examples/atomics/orders.ult tests/expected/atomic_orders.txt)
        ultima_add_error_test(reject_atomic_load_release examples/atomics/bad_load_release.ult "invalid atomic load memory order")
        ultima_add_error_test(reject_atomic_load_acq_rel examples/atomics/bad_load_acq_rel.ult "invalid atomic load memory order")
        ultima_add_error_test(reject_atomic_store_acquire examples/atomics/bad_store_acquire.ult "invalid atomic store memory order")
        ultima_add_error_test(reject_atomic_store_acq_rel examples/atomics/bad_store_acq_rel.ult "invalid atomic store memory order")
        ultima_add_error_test(reject_atomic_fence_relaxed examples/atomics/bad_fence_relaxed.ult "invalid atomic fence memory order")
        ultima_add_error_test(reject_atomic_cas_release examples/atomics/bad_cas_release.ult "invalid compare-exchange failure memory order")
        ultima_add_error_test(reject_atomic_cas_acq_rel examples/atomics/bad_cas_acq_rel.ult "invalid compare-exchange failure memory order")
        ultima_add_error_test(reject_atomic_cas_stronger examples/atomics/bad_cas_stronger.ult "invalid compare-exchange failure memory order")
        ultima_add_error_test(reject_atomic_cas_seq examples/atomics/bad_cas_seq.ult "invalid compare-exchange failure memory order")
        ultima_add_error_test(reject_atomic_dynamic_order examples/atomics/bad_dynamic_order.ult "atomic memory order must be a valid compile-time")
        ultima_add_error_test(reject_atomic_invalid_order examples/atomics/bad_invalid_order.ult "atomic memory order must be a valid compile-time")
        ultima_add_error_test(reject_atomic_integer_order examples/atomics/bad_integer_order.ult "cannot implicitly convert")
        ultima_add_error_test(reject_atomic_wrong_arity examples/atomics/bad_wrong_arity.ult "wrong number of arguments")
        ultima_add_error_test(reject_atomic_float examples/atomics/bad_float.ult "raw pointer to an integer scalar")
        ultima_add_error_test(reject_atomic_pointer_depth examples/atomics/bad_pointer_depth.ult "atomic arithmetic and bitwise operations require integer storage")
        ultima_add_error_test(reject_atomic_wrong_value examples/atomics/bad_wrong_value.ult "cannot implicitly convert")
        ultima_add_error_test(reject_atomic_constant examples/atomics/bad_constant.ult "constant has no address")
        ultima_add_error_test(reject_atomic_comptime examples/atomics/bad_comptime.ult "atomic operations cannot execute at compile time")
        ultima_add_error_test(reject_atomic_reserved examples/atomics/bad_reserved.ult "reserved atomic intrinsic name")
        ultima_add_error_test(reject_atomic_void examples/atomics/bad_void.ult "void")
        ultima_add_error_test(reject_atomic_function_name examples/atomics/bad_function_name.ult "reserved atomic intrinsic name")
        ultima_add_error_test(reject_atomic_enum_redefinition examples/atomics/bad_enum_redefinition.ult "Duplicate or reserved enum name")
        if(WIN32 OR UNIX)
                set(atomic_thread_link_args)
                if(UNIX)
                        list(APPEND atomic_thread_link_args "-DLINK_LIBRARY=pthread")
                endif()
                add_test(NAME program_atomic_threads
                        COMMAND ${CMAKE_COMMAND}
                        "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                        "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/atomics/threads.ult"
                        "-DLINK_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/atomic_threads.c"
                        ${atomic_thread_link_args}
                        "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/atomic_threads.txt"
                        "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/program_atomic_threads"
                        "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        endif()

        # Optional native threading library (not linked into the compiler or runtime).
        if(WIN32 OR CMAKE_SYSTEM_NAME STREQUAL "Linux" OR APPLE)
                set(thread_link_args)
                if(UNIX)
                        list(APPEND thread_link_args "-DLINK_LIBRARY=pthread")
                endif()
                foreach(name IN ITEMS join parallel identity exit detach reuse sleep self_join
                        mutex_parallel mutex_recursive mutex_timed mutex_timed_acquire condition_signal condition_broadcast condition_timeout sync_reuse sync_layout tls_native tls_keys tls_invalid once_parallel once_nested once_independent once_invalid pointer_atomics tls_destructor_parallel tls_destructor_exit tls_destructor_values tls_destructor_reuse tls_destructor_two_keys)
                        add_test(NAME program_thread_${name}
                                COMMAND ${CMAKE_COMMAND}
                                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/threads/${name}.ult"
                                "-DLINK_FILE=${CMAKE_CURRENT_SOURCE_DIR}/lib/thread.c"
                                ${thread_link_args}
                                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/thread_${name}.txt"
                                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/program_thread_${name}"
                                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
                endforeach()
        endif()
        ultima_add_error_test(reject_thread_discard examples/threads/bad_discard.ult "cannot discard result of @nodiscard function")
        ultima_add_error_test(reject_thread_entry examples/threads/bad_entry.ult "incompatible callback signature")

        ultima_add_error_test(reject_thread_sync_discard examples/threads/bad_sync_discard.ult "cannot discard result of @nodiscard function")

        ultima_add_run_test(program_thread_tls_no_library examples/threads/tls_no_library.ult tests/expected/thread_tls_no_library.txt)
        ultima_add_error_test(reject_thread_tls_address examples/threads/bad_tls_address.ult "TLS addresses are not constants")
        ultima_add_error_test(reject_thread_tls_address_tls examples/threads/bad_tls_address_tls.ult "TLS addresses are not constants")
        ultima_add_error_test(reject_thread_tls_dynamic_init examples/threads/bad_tls_dynamic_init.ult "initializers must be compile-time constants")
        ultima_add_error_test(reject_thread_tls_comptime examples/threads/bad_tls_comptime.ult "comptime currently requires constant expressions")
        ultima_add_error_test(reject_thread_tls_comptime_local examples/threads/bad_tls_comptime_local.ult "comptime requires nonpersistent scalar locals")
        ultima_add_error_test(reject_thread_tls_bad_stmt examples/threads/bad_tls_bad_stmt.ult "thread_local requires a variable declaration")
        ultima_add_error_test(reject_thread_tls_duplicate examples/threads/bad_tls_duplicate.ult "duplicate storage modifier")
        ultima_add_error_test(reject_thread_tls_discard examples/threads/bad_tls_discard.ult "cannot discard result of @nodiscard function")

        add_test(NAME program_thread_tls_separate
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/examples/threads/tls_separate"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/program_thread_tls_separate"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_aggregate_separate.cmake")

        ultima_add_error_test(reject_thread_once_discard examples/threads/bad_once_discard.ult "cannot discard result of @nodiscard function")
        ultima_add_error_test(reject_thread_once_entry examples/threads/bad_once_entry.ult "incompatible callback signature")
        ultima_add_error_test(reject_thread_once_entry_parameter examples/threads/bad_once_entry_parameter.ult "incompatible callback signature")

        ultima_add_run_test(program_atomic_pointer_basic examples/atomics/pointer_basic.ult tests/expected/atomic_pointer_basic.txt)
        ultima_add_run_test(program_atomic_pointer_aggregate examples/atomics/pointer_aggregate.ult tests/expected/atomic_pointer_aggregate.txt)
        ultima_add_run_test(program_atomic_pointer_depth examples/atomics/pointer_depth.ult tests/expected/atomic_pointer_depth.txt)
        ultima_add_run_test(program_atomic_pointer_layout examples/atomics/pointer_layout.ult tests/expected/atomic_pointer_layout.txt)
        ultima_add_error_test(reject_atomic_pointer_wrong_type examples/atomics/bad_pointer_wrong_type.ult "incompatible pointer element types")
        ultima_add_error_test(reject_atomic_pointer_wrong_depth examples/atomics/bad_pointer_wrong_depth.ult "incompatible pointer element types")
        ultima_add_error_test(reject_atomic_pointer_integer examples/atomics/bad_pointer_integer.ult "expected an array or pointer")
        ultima_add_error_test(reject_atomic_pointer_cas_expected examples/atomics/bad_pointer_cas_expected.ult "incompatible pointer element types")
        ultima_add_error_test(reject_atomic_pointer_cas_desired examples/atomics/bad_pointer_cas_desired.ult "incompatible pointer element types")
        ultima_add_error_test(reject_atomic_pointer_nominal examples/atomics/bad_pointer_nominal.ult "incompatible pointer element types")
        ultima_add_error_test(reject_atomic_pointer_bitwise examples/atomics/bad_pointer_bitwise.ult "atomic arithmetic and bitwise operations require integer storage")
        ultima_add_error_test(reject_atomic_pointer_order examples/atomics/bad_pointer_order.ult "invalid atomic load memory order")
        ultima_add_error_test(reject_atomic_pointer_result_type examples/atomics/bad_pointer_result_type.ult "incompatible pointer element types")

        ultima_add_error_test(reject_thread_tls_destructor_return examples/threads/bad_tls_destructor_return.ult "incompatible callback signature")
        ultima_add_error_test(reject_thread_tls_destructor_parameter examples/threads/bad_tls_destructor_parameter.ult "incompatible callback signature")
        ultima_add_error_test(reject_thread_tls_destructor_discard examples/threads/bad_tls_destructor_discard.ult "cannot discard result of @nodiscard function")

        # Native fixed-width vectors.
        ultima_add_run_test(program_vector_arithmetic examples/vectors/arithmetic.ult tests/expected/vector_arithmetic.txt)
        ultima_add_run_test(program_vector_integer examples/vectors/integer.ult tests/expected/vector_integer.txt)
        ultima_add_run_test(program_vector_layout examples/vectors/layout.ult tests/expected/vector_layout.txt)
        ultima_add_run_test(program_vector_storage examples/vectors/storage.ult tests/expected/vector_storage.txt)
        ultima_add_run_test(program_vector_wide examples/vectors/wide.ult tests/expected/vector_wide.txt)
        ultima_add_run_test(program_vector_union_member examples/vectors/union_member.ult tests/expected/vector_union_member.txt)
        ultima_add_run_test(program_simd_three examples/vectors/three.ult tests/expected/simd_three.txt)
        ultima_add_run_test(program_game_vector_aliases examples/vectors/game_aliases.ult tests/expected/game_aliases.txt)
        ultima_add_error_test(reject_game_vector_late_shadow examples/vectors/game_alias_late_shadow.ult "Declare a game-vector alias shadow before its first built-in type use")
        ultima_add_error_test(reject_game_vector_late_incompatible examples/vectors/game_alias_late_incompatible.ult "Declare a game-vector alias shadow before its first built-in type use")
        ultima_add_run_test(program_library_vector_aliases examples/library_vector_aliases.ult tests/expected/library_vector_aliases.txt)
        ultima_add_run_test(program_library_matrix_types examples/library_matrix_types.ult tests/expected/library_matrix_types.txt)
        ultima_add_run_test(program_library_matrix_algorithms examples/library_matrix_algorithms.ult tests/expected/library_matrix_algorithms.txt)
        ultima_add_run_test(program_library_matrix_rotation examples/library_matrix_rotation.ult tests/expected/library_matrix_rotation.txt)
        ultima_add_error_test(reject_simd_three_lane examples/vectors/three_bad_index.ult "out of bounds")
        ultima_add_error_test(reject_simd_three_load_bounds examples/vectors/three_bad_load.ult "vector memory operation exceeds known array bounds")
        ultima_add_error_test(reject_vector_count examples/vectors/bad_count.ult "Vector lane count must be 3 or a power of two")
        ultima_add_error_test(reject_vector_width examples/vectors/bad_width.ult "Vector lane count must be 3 or a power of two")
        ultima_add_error_test(reject_vector_element examples/vectors/bad_element.ult "Vector element must be a numeric scalar type")
        ultima_add_error_test(reject_vector_initializer examples/vectors/bad_initializer.ult "vector initializer must contain exactly")
        ultima_add_error_test(reject_vector_lanes examples/vectors/bad_lanes.ult "vector operands require identical")
        ultima_add_error_test(reject_vector_type examples/vectors/bad_type.ult "vector operands require identical")
        ultima_add_error_test(reject_vector_scalar examples/vectors/bad_scalar.ult "implicit vector broadcast requires a numeric scalar")
        ultima_add_run_test(program_matrix_arithmetic examples/vectors/matrix_arithmetic.ult tests/expected/matrix_arithmetic.txt)
        ultima_add_run_test(program_matrix_products examples/vectors/matrix_products.ult tests/expected/matrix_products.txt)
        ultima_add_run_test(program_matrix_composition examples/vectors/matrix_composition.ult tests/expected/matrix_composition.txt)
        ultima_add_run_test(program_matrix_temporaries examples/vectors/matrix_temporaries.ult tests/expected/matrix_temporaries.txt)
        ultima_add_run_test(program_matrix_transpose examples/vectors/matrix_transpose.ult tests/expected/matrix_transpose.txt)
        ultima_add_run_test(program_matrix_determinant examples/vectors/matrix_determinant.ult tests/expected/matrix_determinant.txt)
        ultima_add_run_test(program_matrix_inverse examples/vectors/matrix_inverse.ult tests/expected/matrix_inverse.txt)
        ultima_add_run_test(program_matrix_try_inverse examples/vectors/matrix_try_inverse.ult tests/expected/matrix_try_inverse.txt)
        ultima_add_run_test(program_matrix_transform examples/vectors/matrix_transform.ult tests/expected/matrix_transform.txt)
        ultima_add_run_test(program_matrix_rotation examples/vectors/matrix_rotation.ult tests/expected/matrix_rotation.txt)
        ultima_add_run_test(program_matrix_camera examples/vectors/matrix_camera.ult tests/expected/matrix_camera.txt)
        ultima_add_run_test(program_matrix_perspective examples/vectors/matrix_perspective.ult tests/expected/matrix_perspective.txt)
        ultima_add_run_test(program_view_contiguous examples/view_contiguous.ult tests/expected/view_contiguous.txt)
        ultima_add_run_test(program_view_soa examples/view_soa.ult tests/expected/view_soa.txt)
        ultima_add_run_test(program_view_soa_records examples/view_soa_records.ult tests/expected/view_soa_records.txt)
        ultima_add_run_test(program_view_aosoa examples/view_aosoa.ult tests/expected/view_aosoa.txt)
        ultima_add_run_test(program_view_aosoa_blocks examples/view_aosoa_blocks.ult tests/expected/view_aosoa_blocks.txt)
        ultima_add_run_test(program_view_components examples/view_components.ult tests/expected/view_components.txt)
        ultima_add_run_test(program_view_components_nested examples/view_components_nested.ult tests/expected/view_components_nested.txt)
        ultima_add_run_test(program_view_components_nested_logical examples/view_components_nested_logical.ult tests/expected/view_components_nested_logical.txt)
        ultima_add_run_test(program_view_layout_copy examples/view_layout_copy.ult tests/expected/view_layout_copy.txt)
        ultima_add_run_test(program_view_layout_copy_scalar examples/view_layout_copy_scalar.ult tests/expected/view_layout_copy.txt)
        ultima_add_run_test(program_view_pointer_parameters examples/view_pointer_parameters.ult tests/expected/view_pointer_parameters.txt)
        ultima_add_arithmetic_runtime_error_test(runtime_fundamental_view_iteration_bad_length examples/fundamental_view_iteration_bad_length.ult "array index out of bounds")
        ultima_add_arithmetic_runtime_error_test(runtime_view_pointer_parameters_upper examples/view_pointer_parameters_upper.ult "array index out of bounds")
        ultima_add_run_test(program_view_returns examples/view_returns.ult tests/expected/view_returns.txt)
        foreach(fixture view_returns_upper view_returns_unbound)
          ultima_add_arithmetic_runtime_error_test(runtime_${fixture} examples/${fixture}.ult "array index out of bounds")
        endforeach()
        ultima_add_run_test(program_view_parameters examples/view_parameters.ult tests/expected/view_parameters.txt)
        foreach(fixture view_parameters_upper view_parameters_unbound view_parameters_bad_length)
          ultima_add_arithmetic_runtime_error_test(runtime_${fixture} examples/${fixture}.ult "array index out of bounds")
        endforeach()
        ultima_add_run_test(program_view_components_nested_records examples/view_components_nested_records.ult tests/expected/view_components_nested_records.txt)
        foreach(fixture view_components_nested_records_upper view_components_nested_records_negative view_components_nested_records_unbound view_components_nested_records_bad_length)
          ultima_add_arithmetic_runtime_error_test(runtime_${fixture} examples/${fixture}.ult "array index out of bounds")
        endforeach()
        ultima_add_run_test(program_view_components_nested_vectors examples/view_components_nested_vectors.ult tests/expected/view_components_nested_vectors.txt)
        foreach(fixture view_components_nested_vectors_upper view_components_nested_vectors_negative view_components_nested_vectors_unbound view_components_nested_vectors_bad_length)
          ultima_add_arithmetic_runtime_error_test(runtime_${fixture} examples/${fixture}.ult "array index out of bounds")
        endforeach()
        foreach(fixture view_components_nested_logical_upper view_components_nested_logical_negative view_components_nested_logical_unbound view_components_nested_logical_bad_length)
          ultima_add_arithmetic_runtime_error_test(runtime_${fixture} examples/${fixture}.ult "array index out of bounds")
        endforeach()
        foreach(fixture view_components_nested_upper view_components_nested_negative view_components_nested_unbound view_components_nested_lane view_components_nested_bad_length)
          ultima_add_arithmetic_runtime_error_test(runtime_${fixture} examples/${fixture}.ult "array index out of bounds")
        endforeach()
        ultima_add_run_test(program_view_component_logical examples/view_component_logical.ult tests/expected/view_component_logical.txt)
        ultima_add_run_test(program_view_component_vectors examples/view_component_vectors.ult tests/expected/view_component_vectors.txt)
        ultima_add_run_test(program_view_component_records examples/view_component_records.ult tests/expected/view_component_records.txt)
        foreach(fixture view_component_records_upper view_component_records_negative view_component_records_unbound view_component_records_bad_length)
          ultima_add_arithmetic_runtime_error_test(runtime_${fixture} examples/${fixture}.ult "array index out of bounds")
        endforeach()
        foreach(fixture view_component_vectors_upper view_component_vectors_negative view_component_vectors_unbound view_component_vectors_bad_length)
          ultima_add_arithmetic_runtime_error_test(runtime_${fixture} examples/${fixture}.ult "array index out of bounds")
        endforeach()
        foreach(fixture view_component_logical_upper view_component_logical_negative view_component_logical_unbound view_component_logical_bad_length)
          ultima_add_arithmetic_runtime_error_test(runtime_${fixture} examples/${fixture}.ult "array index out of bounds")
        endforeach()
        foreach(fixture view_components_upper view_components_lane view_components_unbound)
          ultima_add_arithmetic_runtime_error_test(runtime_${fixture} examples/${fixture}.ult "array index out of bounds")
        endforeach()
        foreach(fixture view_aosoa_block_upper view_aosoa_block_negative view_aosoa_block_empty view_aosoa_block_unbound view_aosoa_block_bad_length view_aosoa_block_lane)
          ultima_add_arithmetic_runtime_error_test(runtime_${fixture} examples/${fixture}.ult "array index out of bounds")
        endforeach()
        foreach(fixture view_aosoa_upper view_aosoa_negative view_aosoa_unbound view_aosoa_bad_length)
          ultima_add_arithmetic_runtime_error_test(runtime_${fixture} examples/${fixture}.ult "array index out of bounds")
        endforeach()
        foreach(fixture view_soa_record_upper view_soa_record_negative view_soa_record_unbound view_soa_record_bad_length)
          ultima_add_arithmetic_runtime_error_test(runtime_${fixture} examples/${fixture}.ult "array index out of bounds")
        endforeach()
        foreach(fixture view_soa_upper view_soa_bad_length view_soa_negative view_soa_unbound)
          ultima_add_arithmetic_runtime_error_test(runtime_${fixture} examples/${fixture}.ult "array index out of bounds")
        endforeach()
        ultima_add_run_test(program_view_bind examples/view_bind.ult tests/expected/view_bind.txt)
        ultima_add_run_test(program_view_layout examples/view_layout.ult tests/expected/view_layout.txt)
        foreach(fixture view_upper view_negative view_null view_misaligned view_extent_overflow)
          ultima_add_arithmetic_runtime_error_test(runtime_${fixture} examples/${fixture}.ult "array index out of bounds")
        endforeach()
        ultima_add_run_test(program_soa examples/aggregates/soa.ult tests/expected/soa.txt)
        ultima_add_run_test(program_soa_views examples/aggregates/soa_views.ult tests/expected/soa_views.txt)
        ultima_add_run_test(program_soa_records examples/aggregates/soa_records.ult tests/expected/soa_records.txt)
        ultima_add_run_test(program_soa_initialization examples/aggregates/soa_initialization.ult tests/expected/soa_initialization.txt)
        ultima_add_run_test(program_soa_conversion examples/aggregates/soa_conversion.ult tests/expected/soa_conversion.txt)
        ultima_add_run_test(program_soa_assignments examples/aggregates/soa_assignments.ult tests/expected/soa_assignments.txt)
        ultima_add_run_test(program_aosoa examples/aggregates/aosoa.ult tests/expected/aosoa.txt)
        ultima_add_run_test(program_aosoa_logical examples/aggregates/aosoa_logical.ult tests/expected/aosoa_logical.txt)
        ultima_add_run_test(program_aosoa_records examples/aggregates/aosoa_records.ult tests/expected/aosoa_records.txt)
        ultima_add_run_test(program_aosoa_recursive_assignments examples/aggregates/aosoa_recursive_assignments.ult tests/expected/aosoa_recursive_assignments.txt)
        ultima_add_run_test(program_aosoa_recursive_conversion examples/aggregates/aosoa_recursive_conversion.ult tests/expected/aosoa_recursive_conversion.txt)
        ultima_add_run_test(program_aosoa_recursive_initialization examples/aggregates/aosoa_recursive_initialization.ult tests/expected/aosoa_recursive_initialization.txt)
        ultima_add_run_test(program_aosoa_recursive_records examples/aggregates/aosoa_recursive_records.ult tests/expected/aosoa_recursive_records.txt)
        ultima_add_arithmetic_runtime_error_test(runtime_aosoa_recursive_records_upper examples/aggregates/aosoa_recursive_records_upper.ult "array index out of bounds")
        ultima_add_arithmetic_runtime_error_test(runtime_aosoa_recursive_records_negative examples/aggregates/aosoa_recursive_records_negative.ult "array index out of bounds")
        ultima_add_run_test(program_aosoa_recursive_vectors examples/aggregates/aosoa_recursive_vectors.ult tests/expected/aosoa_recursive_vectors.txt)
        ultima_add_arithmetic_runtime_error_test(runtime_aosoa_recursive_vectors_upper examples/aggregates/aosoa_recursive_vectors_upper.ult "array index out of bounds")
        ultima_add_arithmetic_runtime_error_test(runtime_aosoa_recursive_vectors_negative examples/aggregates/aosoa_recursive_vectors_negative.ult "array index out of bounds")
        ultima_add_run_test(program_aosoa_recursive_logical examples/aggregates/aosoa_recursive_logical.ult tests/expected/aosoa_recursive_logical.txt)
        ultima_add_arithmetic_runtime_error_test(runtime_aosoa_recursive_logical_upper examples/aggregates/aosoa_recursive_logical_upper.ult "array index out of bounds")
        ultima_add_arithmetic_runtime_error_test(runtime_aosoa_recursive_logical_negative examples/aggregates/aosoa_recursive_logical_negative.ult "array index out of bounds")
        ultima_add_run_test(program_aosoa_recursive_storage examples/aggregates/aosoa_recursive_storage.ult tests/expected/aosoa_recursive_storage.txt)
        ultima_add_arithmetic_runtime_error_test(runtime_aosoa_recursive_upper examples/aggregates/aosoa_recursive_upper.ult "array index out of bounds")
        ultima_add_run_test(program_aosoa_component_assignments examples/aggregates/aosoa_component_assignments.ult tests/expected/aosoa_component_assignments.txt)
        ultima_add_run_test(program_aosoa_component_conversion examples/aggregates/aosoa_component_conversion.ult tests/expected/aosoa_component_conversion.txt)
        ultima_add_run_test(program_aosoa_component_initialization examples/aggregates/aosoa_component_initialization.ult tests/expected/aosoa_component_initialization.txt)
        ultima_add_run_test(program_aosoa_component_records examples/aggregates/aosoa_component_records.ult tests/expected/aosoa_component_records.txt)
        ultima_add_arithmetic_runtime_error_test(runtime_aosoa_component_record_upper examples/aggregates/aosoa_component_record_upper.ult "array index out of bounds")
        ultima_add_arithmetic_runtime_error_test(runtime_aosoa_component_record_negative examples/aggregates/aosoa_component_record_negative.ult "array index out of bounds")
        ultima_add_run_test(program_aosoa_component_vectors examples/aggregates/aosoa_component_vectors.ult tests/expected/aosoa_component_vectors.txt)
        ultima_add_arithmetic_runtime_error_test(runtime_aosoa_component_vector_upper examples/aggregates/aosoa_component_vector_upper.ult "array index out of bounds")
        ultima_add_arithmetic_runtime_error_test(runtime_aosoa_component_vector_negative examples/aggregates/aosoa_component_vector_negative.ult "array index out of bounds")
        ultima_add_run_test(program_aosoa_component_logical examples/aggregates/aosoa_component_logical.ult tests/expected/aosoa_component_logical.txt)
        ultima_add_arithmetic_runtime_error_test(runtime_aosoa_component_logical_upper examples/aggregates/aosoa_component_logical_upper.ult "array index out of bounds")
        ultima_add_arithmetic_runtime_error_test(runtime_aosoa_component_logical_negative examples/aggregates/aosoa_component_logical_negative.ult "array index out of bounds")
        ultima_add_run_test(program_aosoa_components examples/aggregates/aosoa_components.ult tests/expected/aosoa_components.txt)
        ultima_add_arithmetic_runtime_error_test(runtime_aosoa_component_upper examples/aggregates/aosoa_component_upper.ult "array index out of bounds")
        ultima_add_run_test(program_aosoa_assignments examples/aggregates/aosoa_assignments.ult tests/expected/aosoa_assignments.txt)
        ultima_add_run_test(program_aosoa_conversion examples/aggregates/aosoa_conversion.ult tests/expected/aosoa_conversion.txt)
        ultima_add_run_test(program_aosoa_initialization examples/aggregates/aosoa_initialization.ult tests/expected/aosoa_initialization.txt)
        ultima_add_arithmetic_runtime_error_test(runtime_aosoa_record_upper examples/aggregates/aosoa_record_upper.ult "array index out of bounds")
        ultima_add_arithmetic_runtime_error_test(runtime_aosoa_record_scatter_negative examples/aggregates/aosoa_record_scatter_negative.ult "array index out of bounds")
        ultima_add_arithmetic_runtime_error_test(runtime_aosoa_logical_upper examples/aggregates/aosoa_logical_upper.ult "array index out of bounds")
        ultima_add_arithmetic_runtime_error_test(runtime_aosoa_logical_negative examples/aggregates/aosoa_logical_negative.ult "array index out of bounds")
        ultima_add_arithmetic_runtime_error_test(runtime_aosoa_block_upper examples/aggregates/aosoa_block_upper.ult "array index out of bounds")
        ultima_add_arithmetic_runtime_error_test(runtime_aosoa_lane_upper examples/aggregates/aosoa_lane_upper.ult "array index out of bounds")
        ultima_add_error_test(reject_aosoa_bad_width examples/aggregates/aosoa_bad_width.ult "aosoa block width must be a power of two")
        ultima_add_error_test(reject_aosoa_pointer_fields examples/aggregates/aosoa_bad_pointer.ult "aosoa currently requires")
        ultima_add_arithmetic_runtime_error_test(runtime_soa_record_upper examples/aggregates/soa_record_upper.ult "array index out of bounds")
        ultima_add_arithmetic_runtime_error_test(runtime_soa_record_scatter_negative examples/aggregates/soa_record_scatter_negative.ult "array index out of bounds")
        ultima_add_arithmetic_runtime_error_test(runtime_soa_view_upper examples/aggregates/soa_view_upper.ult "array index out of bounds")
        ultima_add_run_test(program_math_library examples/vectors/matrix_orthographic.ult tests/expected/matrix_orthographic.txt)
        add_test(NAME math_library_separate COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/examples/vectors"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/math_library_separate"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/matrix_orthographic.txt"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_math_library_link.cmake")
        ultima_add_run_test(program_matrix_indexing examples/vectors/matrix_indexing.ult tests/expected/matrix_indexing.txt)
        ultima_add_run_test(program_matrix_constructors examples/vectors/matrix_constructors.ult tests/expected/matrix_constructors.txt)
        ultima_add_run_test(program_matrix_types examples/vectors/matrices.ult tests/expected/matrix_types.txt)
        ultima_add_run_test(program_simd_real_math examples/vectors/real_math.ult tests/expected/simd_real_math.txt)
        ultima_add_run_test(program_simd_limits examples/vectors/limits.ult tests/expected/simd_limits.txt)
        ultima_add_run_test(program_simd_surface_math examples/vectors/surface_math.ult tests/expected/simd_surface_math.txt)
        ultima_add_run_test(program_simd_geometry examples/vectors/geometry.ult tests/expected/simd_geometry.txt)
        ultima_add_run_test(program_simd_constructors examples/vectors/constructors.ult tests/expected/simd_constructors.txt)
        ultima_add_arithmetic_runtime_error_test(runtime_simd_constructor_overflow examples/vectors/constructor_overflow.ult "floating-point cast out of range")
        ultima_add_run_test(program_simd_temporaries examples/vectors/temporaries.ult tests/expected/simd_temporaries.txt)
        ultima_add_arithmetic_runtime_error_test(runtime_soa_upper examples/aggregates/soa_upper.ult "array index out of bounds")
        ultima_add_error_test(reject_soa_pointer_fields examples/aggregates/soa_bad_pointer.ult "soa currently requires")
        ultima_add_error_test(reject_soa_zero_count examples/aggregates/soa_bad_count.ult "Array length must be a positive representable integer")
        ultima_add_arithmetic_runtime_error_test(runtime_matrix_column_upper examples/vectors/matrix_column_upper.ult "array index out of bounds")
        ultima_add_arithmetic_runtime_error_test(runtime_matrix_row_negative examples/vectors/matrix_row_negative.ult "array index out of bounds")
        ultima_add_arithmetic_runtime_error_test(runtime_matrix_temporary_column_upper examples/vectors/matrix_temporary_column_upper.ult "array index out of bounds")
        ultima_add_arithmetic_runtime_error_test(runtime_matrix_temporary_row_negative examples/vectors/matrix_temporary_row_negative.ult "array index out of bounds")
        ultima_add_arithmetic_runtime_error_test(runtime_simd_temporary_upper examples/vectors/temporary_upper.ult "array index out of bounds")
        ultima_add_arithmetic_runtime_error_test(runtime_simd_temporary_negative examples/vectors/temporary_negative.ult "array index out of bounds")
        ultima_add_run_test(program_simd_swizzles examples/vectors/swizzles.ult tests/expected/simd_swizzles.txt)
        ultima_add_run_test(program_simd_components examples/vectors/named_components.ult tests/expected/simd_components.txt)
        ultima_add_run_test(program_simd_compound examples/vectors/compound_updates.ult tests/expected/simd_compound.txt)
        ultima_add_run_test(program_simd_broadcast examples/vectors/implicit_broadcast.ult tests/expected/simd_broadcast.txt)
        ultima_add_error_test(reject_simd_broadcast_narrow examples/vectors/bad_broadcast_narrow.ult "cannot implicitly convert")
        ultima_add_error_test(reject_vector_division examples/vectors/bad_division.ult "unsupported vector operator")
        ultima_add_error_test(reject_vector_comparison examples/vectors/bad_comparison.ult "incompatible types in equality comparison")
        ultima_add_error_test(reject_vector_print examples/vectors/bad_print.ult "cannot print a vector value")
        ultima_add_error_test(reject_vector_index examples/vectors/bad_index.ult "array index out of bounds")
        ultima_add_run_test(program_vector_const examples/vectors/bad_const.ult tests/expected/ct_vector_one.txt)
        ultima_add_run_test(program_vector_ct examples/vectors/bad_ct.ult tests/expected/ct_vector_one.txt)
        ultima_add_error_test(reject_vector_ffi examples/vectors/bad_ffi.ult "unsupported external return type")
        ultima_add_arithmetic_runtime_error_test(runtime_vector_dynamic_upper examples/vectors/dynamic_upper.ult "array index out of bounds")
        ultima_add_arithmetic_runtime_error_test(runtime_vector_dynamic_negative examples/vectors/dynamic_negative.ult "array index out of bounds")
        add_test(NAME program_vector_separate
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/examples/vectors/separate"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/program_vector_separate"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_aggregate_separate.cmake")

        # Explicit vector broadcasts and conversions.
        ultima_add_run_test(program_vector_cast_broadcast examples/vector_casts/broadcast.ult tests/expected/vector_cast_broadcast.txt)
        ultima_add_run_test(program_vector_cast_integer examples/vector_casts/integer.ult tests/expected/vector_cast_integer.txt)
        ultima_add_run_test(program_vector_cast_float examples/vector_casts/float.ult tests/expected/vector_cast_float.txt)
        ultima_add_run_test(program_vector_cast_float_edges examples/vector_casts/float_edges.ult tests/expected/vector_cast_float_edges.txt)
        ultima_add_run_test(program_vector_cast_nested examples/vector_casts/nested.ult tests/expected/vector_cast_nested.txt)
        ultima_add_run_test(program_vector_cast_wide examples/vector_casts/wide.ult tests/expected/vector_cast_wide.txt)
        ultima_add_run_test(program_vector_cast_places examples/vector_casts/places.ult tests/expected/vector_cast_places.txt)
        ultima_add_error_test(reject_vector_cast_lane_count examples/vector_casts/bad_lane_count.ult "vector cast requires identical lane counts")
        ultima_add_error_test(reject_vector_cast_scalar examples/vector_casts/bad_scalar.ult "vector-to-scalar cast requires explicit lane selection")
        ultima_add_error_test(reject_vector_cast_bool examples/vector_casts/bad_bool.ult "vector broadcast requires a numeric scalar source")
        ultima_add_error_test(reject_vector_cast_enum examples/vector_casts/bad_enum.ult "vector broadcast requires a numeric scalar source")
        ultima_add_error_test(reject_vector_cast_pointer examples/vector_casts/bad_pointer.ult "pointer cast requires a pointer or u64 target")
        ultima_add_error_test(reject_vector_cast_array examples/vector_casts/bad_array.ult "pointer cast requires a pointer or u64 target")
        ultima_add_error_test(reject_vector_cast_implicit examples/vector_casts/bad_implicit.ult "cannot implicitly convert")
        ultima_add_error_test(reject_vector_cast_implicit_broadcast examples/vector_casts/bad_implicit_broadcast.ult "cannot implicitly convert integer")
        ultima_add_error_test(reject_vector_cast_static examples/vector_casts/bad_static.ult "global and persist initializers must be compile-time constants")
        ultima_add_run_test(program_vector_cast_ct examples/vector_casts/bad_ct.ult tests/expected/ct_vector_one.txt)
        ultima_add_arithmetic_runtime_error_test(runtime_vector_cast_overflow examples/vector_casts/overflow.ult "floating-point cast out of range")
        ultima_add_arithmetic_runtime_error_test(runtime_vector_cast_negative examples/vector_casts/negative.ult "floating-point cast out of range")
        ultima_add_arithmetic_runtime_error_test(runtime_vector_cast_nan examples/vector_casts/nan.ult "floating-point cast out of range")
        ultima_add_arithmetic_runtime_error_test(runtime_vector_cast_infinity examples/vector_casts/infinity.ult "floating-point cast out of range")
        ultima_add_arithmetic_runtime_error_test(runtime_vector_cast_broadcast_overflow examples/vector_casts/broadcast_overflow.ult "floating-point cast out of range")

        # Vector comparisons, masks and selection.
        ultima_add_run_test(program_vector_mask_tail examples/vector_masks/tail.ult tests/expected/vector_mask_tail.txt)
        ultima_add_run_test(program_vector_mask_select examples/vector_masks/select.ult tests/expected/vector_mask_select.txt)
        ultima_add_run_test(program_vector_mask_signed examples/vector_masks/signed.ult tests/expected/vector_mask_signed.txt)
        ultima_add_run_test(program_vector_mask_unsigned examples/vector_masks/unsigned.ult tests/expected/vector_mask_unsigned.txt)
        ultima_add_run_test(program_vector_mask_nan examples/vector_masks/nan.ult tests/expected/vector_mask_nan.txt)
        ultima_add_run_test(program_vector_mask_logic examples/vector_masks/logic.ult tests/expected/vector_mask_logic.txt)
        ultima_add_run_test(program_vector_mask_storage examples/vector_masks/storage.ult tests/expected/vector_mask_storage.txt)
        ultima_add_run_test(program_vector_mask_wide examples/vector_masks/wide.ult tests/expected/vector_mask_wide.txt)
        ultima_add_run_test(program_vector_mask_evaluation examples/vector_masks/evaluation.ult tests/expected/vector_mask_evaluation.txt)
        ultima_add_run_test(program_vector_mask_static examples/vector_masks/static.ult tests/expected/vector_mask_static.txt)
        ultima_add_error_test(reject_vector_mask_count examples/vector_masks/bad_count.ult "Mask lane count must be 3 or a power of two")
        ultima_add_error_test(reject_vector_mask_literal examples/vector_masks/bad_literal.ult "bool")
        ultima_add_error_test(reject_vector_mask_scalar_condition examples/vector_masks/bad_scalar_condition.ult "bool")
        ultima_add_error_test(reject_vector_mask_comparison_condition examples/vector_masks/bad_comparison_condition.ult "comparison")
        ultima_add_error_test(reject_vector_mask_numeric_cast examples/vector_masks/bad_numeric_cast.ult "mask casts require identical mask types")
        ultima_add_error_test(reject_vector_mask_mask_cast examples/vector_masks/bad_mask_cast.ult "mask casts require identical mask types")
        ultima_add_error_test(reject_vector_mask_arithmetic examples/vector_masks/bad_arithmetic.ult "unsupported vector operator")
        ultima_add_error_test(reject_vector_mask_logical examples/vector_masks/bad_logical.ult "unsupported vector operator")
        ultima_add_error_test(reject_vector_mask_select_mask examples/vector_masks/bad_select_mask.ult "select requires a mask")
        ultima_add_error_test(reject_vector_mask_select_values examples/vector_masks/bad_select_values.ult "select requires identical vector or mask value types")
        ultima_add_error_test(reject_vector_mask_select_lanes examples/vector_masks/bad_select_lanes.ult "select requires matching mask and value lane counts")
        ultima_add_error_test(reject_vector_mask_select_scalar examples/vector_masks/bad_select_scalar.ult "select requires identical vector or mask value types")
        ultima_add_error_test(reject_vector_mask_select_arity examples/vector_masks/bad_select_arity.ult "select expects three arguments")
        ultima_add_error_test(reject_vector_mask_discard examples/vector_masks/bad_discard.ult "cannot discard result")
        ultima_add_error_test(reject_vector_mask_lane_address examples/vector_masks/bad_lane_address.ult "cannot take the address of a mask lane")
        ultima_add_error_test(reject_vector_mask_index examples/vector_masks/bad_index.ult "array index out of bounds")
        ultima_add_error_test(reject_vector_mask_ct examples/vector_masks/bad_ct.ult "comptime")

        ultima_add_arithmetic_runtime_error_test(runtime_vector_mask_dynamic_upper examples/vector_masks/dynamic_upper.ult "array index out of bounds")
        add_test(NAME program_vector_mask_separate
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/examples/vector_masks/separate"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/program_vector_mask_separate"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_aggregate_separate.cmake")

        # Native vector shuffles.
        ultima_add_run_test(program_vector_shuffle_reverse examples/vector_shuffles/reverse.ult tests/expected/vector_shuffle_reverse.txt)
        ultima_add_run_test(program_vector_shuffle_two examples/vector_shuffles/two.ult tests/expected/vector_shuffle_two.txt)
        ultima_add_run_test(program_vector_shuffle_resize examples/vector_shuffles/resize.ult tests/expected/vector_shuffle_resize.txt)
        ultima_add_run_test(program_vector_shuffle_constant_indices examples/vector_shuffles/constant_indices.ult tests/expected/vector_shuffle_constant_indices.txt)
        ultima_add_run_test(program_vector_shuffle_masks examples/vector_shuffles/masks.ult tests/expected/vector_shuffle_masks.txt)
        ultima_add_run_test(program_vector_shuffle_evaluate examples/vector_shuffles/evaluate.ult tests/expected/vector_shuffle_evaluate.txt)
        ultima_add_run_test(program_vector_shuffle_wide examples/vector_shuffles/wide.ult tests/expected/vector_shuffle_wide.txt)
        ultima_add_run_test(program_vector_shuffle_shadow examples/vector_shuffles/shadow.ult tests/expected/vector_shuffle_shadow.txt)
        ultima_add_run_test(program_vector_shuffle_nested examples/vector_shuffles/nested.ult tests/expected/vector_shuffle_nested.txt)
        ultima_add_run_test(program_vector_shuffle_layout examples/vector_shuffles/layout.ult tests/expected/vector_shuffle_layout.txt)
        ultima_add_run_test(program_vector_shuffle_prefix examples/vector_shuffles/prefix.ult tests/expected/vector_shuffle_prefix.txt)
        ultima_add_error_test(reject_vector_shuffle_arity examples/vector_shuffles/bad_arity.ult "shuffle requires a vector")
        ultima_add_error_test(reject_vector_shuffle_source examples/vector_shuffles/bad_source.ult "shuffle requires a vector or mask source")
        ultima_add_error_test(reject_vector_shuffle_different examples/vector_shuffles/bad_different.ult "shuffle requires identical source")
        ultima_add_error_test(reject_vector_shuffle_width examples/vector_shuffles/bad_width.ult "shuffle result lane count")
        ultima_add_error_test(reject_vector_shuffle_oversize examples/vector_shuffles/bad_oversize.ult "shuffle result lane count")
        ultima_add_error_test(reject_vector_shuffle_negative examples/vector_shuffles/bad_negative.ult "shuffle lane index must be a nonnegative")
        ultima_add_error_test(reject_vector_shuffle_float examples/vector_shuffles/bad_float.ult "shuffle lane index must be a nonnegative")
        ultima_add_error_test(reject_vector_shuffle_bool examples/vector_shuffles/bad_bool.ult "shuffle lane index must be a nonnegative")
        ultima_add_error_test(reject_vector_shuffle_out_of_bounds examples/vector_shuffles/bad_out_of_bounds.ult "shuffle lane index out of bounds")
        ultima_add_error_test(reject_vector_shuffle_out_of_bounds_two examples/vector_shuffles/bad_out_of_bounds_two.ult "shuffle lane index out of bounds")
        ultima_add_error_test(reject_vector_shuffle_dynamic examples/vector_shuffles/bad_dynamic.ult "comptime currently requires constant expressions")
        ultima_add_error_test(reject_vector_shuffle_discard examples/vector_shuffles/bad_discard.ult "cannot discard result")
        ultima_add_error_test(reject_vector_shuffle_ct examples/vector_shuffles/bad_ct.ult "comptime")

        add_test(NAME program_vector_shuffle_separate
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/examples/vector_shuffles/separate"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/program_vector_shuffle_separate"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_aggregate_separate.cmake")

        # Native vector reductions.
        ultima_add_run_test(program_vector_reduce_integer examples/vector_reductions/integer.ult tests/expected/vector_reduce_integer.txt)
        ultima_add_run_test(program_vector_reduce_float examples/vector_reductions/float.ult tests/expected/vector_reduce_float.txt)
        ultima_add_run_test(program_vector_reduce_double examples/vector_reductions/double.ult tests/expected/vector_reduce_double.txt)
        ultima_add_run_test(program_vector_reduce_pairwise examples/vector_reductions/pairwise.ult tests/expected/vector_reduce_pairwise.txt)
        ultima_add_run_test(program_vector_reduce_unsigned examples/vector_reductions/unsigned.ult tests/expected/vector_reduce_unsigned.txt)
        ultima_add_run_test(program_vector_reduce_wrap examples/vector_reductions/wrap.ult tests/expected/vector_reduce_wrap.txt)
        ultima_add_run_test(program_vector_reduce_mask examples/vector_reductions/mask.ult tests/expected/vector_reduce_mask.txt)
        ultima_add_run_test(program_vector_reduce_wide examples/vector_reductions/wide.ult tests/expected/vector_reduce_wide.txt)
        ultima_add_run_test(program_vector_reduce_nan examples/vector_reductions/nan.ult tests/expected/vector_reduce_nan.txt)
        ultima_add_run_test(program_vector_reduce_signed_zero examples/vector_reductions/signed_zero.ult tests/expected/vector_reduce_signed_zero.txt)
        ultima_add_run_test(program_vector_reduce_infinity examples/vector_reductions/infinity.ult tests/expected/vector_reduce_infinity.txt)
        ultima_add_run_test(program_vector_reduce_evaluate examples/vector_reductions/evaluate.ult tests/expected/vector_reduce_evaluate.txt)
        ultima_add_run_test(program_vector_reduce_nested examples/vector_reductions/nested.ult tests/expected/vector_reduce_nested.txt)
        ultima_add_run_test(program_vector_reduce_shadow examples/vector_reductions/shadow.ult tests/expected/vector_reduce_shadow.txt)
        ultima_add_run_test(program_vector_reduce_widen examples/vector_reductions/widen.ult tests/expected/vector_reduce_widen.txt)
        ultima_add_error_test(reject_vector_reduce_scalar examples/vector_reductions/bad_scalar.ult "numeric reduction requires a numeric vector")
        ultima_add_error_test(reject_vector_reduce_mask_numeric examples/vector_reductions/bad_mask_numeric.ult "numeric reduction requires a numeric vector")
        ultima_add_error_test(reject_vector_reduce_numeric_mask examples/vector_reductions/bad_numeric_mask.ult "mask reduction requires a mask")
        ultima_add_error_test(reject_vector_reduce_arity examples/vector_reductions/bad_arity.ult "requires 1 argument")
        ultima_add_error_test(reject_vector_reduce_dot_arity examples/vector_reductions/bad_dot_arity.ult "requires 2 argument")
        ultima_add_error_test(reject_vector_reduce_dot_mismatch examples/vector_reductions/bad_dot_mismatch.ult "dot requires identical numeric vector types")
        ultima_add_error_test(reject_vector_reduce_dot_width examples/vector_reductions/bad_dot_width.ult "dot requires identical numeric vector types")
        ultima_add_error_test(reject_vector_reduce_discard examples/vector_reductions/bad_discard.ult "cannot discard result")
        ultima_add_error_test(reject_vector_reduce_ct examples/vector_reductions/bad_ct.ult "comptime")
        add_test(NAME program_vector_reduce_separate
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/examples/vector_reductions/separate"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/program_vector_reduce_separate"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_aggregate_separate.cmake")

        ultima_add_run_test(program_vector_compaction examples/vector_masks/compaction.ult tests/expected/vector_compaction.txt)
        # Explicit vector memory operations.
        ultima_add_error_test(reject_fundamental_escape_numeric examples/fundamental_escape_numeric.ult "escape requires a named loop label")
        ultima_add_error_test(reject_fundamental_escape_nonloop examples/fundamental_escape_nonloop.ult "A loop label must prefix a for or while loop")
        ultima_add_error_test(reject_fundamental_defer_transfer examples/fundamental_defer_transfer.ult "defer requires calls, assignments or blocks of deferred actions")
        ultima_add_error_test(reject_fundamental_defer_nested examples/fundamental_defer_nested.ult "defer requires calls, assignments or blocks of deferred actions")
        ultima_add_run_test(program_fundamental_defer examples/fundamental_defer.ult tests/expected/fundamental_defer.txt)
        ultima_add_run_test(program_fundamental_labeled_escapes examples/fundamental_labeled_escapes.ult tests/expected/fundamental_labeled_escapes.txt)
        ultima_add_run_test(program_fundamental_embedded_views examples/fundamental_embedded_views.ult tests/expected/fundamental_embedded_views.txt)
        ultima_add_run_test(program_fundamental_temporary_aggregates examples/fundamental_temporary_aggregates.ult tests/expected/fundamental_temporary_aggregates.txt)
        ultima_add_run_test(program_fundamental_aggregate_alignment examples/fundamental_aggregate_alignment.ult tests/expected/fundamental_aggregate_alignment.txt)
        ultima_add_error_test(reject_fundamental_alignment_bad_value examples/fundamental_alignment_bad_value.ult "aggregate alignment requires a literal power of two")
        ultima_add_error_test(reject_fundamental_alignment_field_value examples/fundamental_alignment_field_value.ult "aggregate alignment requires a literal power of two")
        ultima_add_error_test(reject_fundamental_alignment_union examples/fundamental_alignment_union.ult "explicit union alignment is not supported")
        ultima_add_error_test(reject_fundamental_alignment_union_field examples/fundamental_alignment_union_field.ult "explicit union field alignment is not supported")
        ultima_add_error_test(reject_fundamental_alignment_split examples/fundamental_alignment_split.ult "explicitly aligned records are not supported in split layouts")
        ultima_add_error_test(reject_fundamental_alignment_recursive_split examples/fundamental_alignment_recursive_split.ult "explicitly aligned records are not supported in split layouts")
        ultima_add_error_test(reject_fundamental_alignment_method examples/fundamental_alignment_method.ult "alignment applies to fields, not methods")
        ultima_add_run_test(program_fundamental_uninitialized examples/fundamental_uninitialized.ult tests/expected/fundamental_uninitialized.txt)
        ultima_add_error_test(reject_fundamental_uninitialized_constant examples/fundamental_uninitialized_constant.ult "uninitialized constants are not supported")
        ultima_add_error_test(reject_fundamental_uninitialized_view examples/fundamental_uninitialized_view.ult "uninitialized view descriptors are not supported")
        ultima_add_error_test(reject_fundamental_uninitialized_persistent examples/fundamental_uninitialized_persistent.ult "uninitialized storage requires automatic local storage")
        ultima_add_error_test(reject_fundamental_uninitialized_comptime examples/fundamental_uninitialized_comptime.ult "uninitialized storage is not supported during comptime execution")
        ultima_add_run_test(program_fundamental_type_aliases examples/fundamental_type_aliases.ult tests/expected/fundamental_type_aliases.txt)
        ultima_add_run_test(program_fundamental_alias_header examples/fundamental_alias_header.ult tests/expected/fundamental_type_aliases.txt)
        ultima_add_error_test(reject_fundamental_alias_duplicate examples/fundamental_alias_duplicate.ult "Duplicate nominal type name")
        ultima_add_error_test(reject_fundamental_alias_unknown examples/fundamental_alias_unknown.ult "Alias requires an earlier declared type")
        ultima_add_error_test(reject_fundamental_alias_shape examples/fundamental_alias_shape.ult "Additional suffixes on shaped aliases")
        ultima_add_run_test(program_fundamental_array_pointers examples/fundamental_array_pointers.ult tests/expected/fundamental_array_pointers.txt)
        ultima_add_arithmetic_runtime_error_test(runtime_fundamental_array_pointer_bounds examples/fundamental_array_pointer_bounds.ult "array index out of bounds")
        ultima_add_run_test(program_fundamental_multidim_arrays examples/fundamental_multidim_arrays.ult tests/expected/fundamental_multidim_arrays.txt)
        ultima_add_arithmetic_runtime_error_test(runtime_fundamental_multidim_bounds examples/fundamental_multidim_bounds.ult "array index out of bounds")
        ultima_add_run_test(program_fundamental_pointer_arrays examples/fundamental_pointer_arrays.ult tests/expected/fundamental_pointer_arrays.txt)
        ultima_add_arithmetic_runtime_error_test(runtime_fundamental_pointer_array_bounds examples/fundamental_pointer_array_bounds.ult "array index out of bounds")
        ultima_add_run_test(program_fundamental_array_fields examples/fundamental_array_fields.ult tests/expected/fundamental_array_fields.txt)
        ultima_add_arithmetic_runtime_error_test(runtime_fundamental_array_field_bounds examples/fundamental_array_field_bounds.ult "array index out of bounds")
        ultima_add_run_test(program_fundamental_updates examples/fundamental_updates.ult tests/expected/fundamental_updates.txt)
        ultima_add_arithmetic_runtime_error_test(runtime_fundamental_field_division examples/fundamental_field_division.ult "division by zero")
        ultima_add_error_test(reject_fundamental_bare_deref_postfix examples/fundamental_bare_deref_postfix.ult "Parenthesize dereference for postfix update")
        ultima_add_run_test(program_vector_memory_compacted examples/vector_memory/compacted.ult tests/expected/vector_memory_compacted.txt)
        ultima_add_arithmetic_runtime_error_test(runtime_vector_memory_compress_bounds examples/vector_memory/compress_bounds.ult "array index out of bounds")
        ultima_add_arithmetic_runtime_error_test(runtime_vector_memory_expand_bounds examples/vector_memory/expand_bounds.ult "array index out of bounds")
        ultima_add_run_test(program_vector_memory_indexed_masked examples/vector_memory/indexed_masked.ult tests/expected/vector_memory_indexed_masked.txt)
        ultima_add_arithmetic_runtime_error_test(runtime_vector_memory_indexed_masked_gather_bounds examples/vector_memory/indexed_masked_gather_bounds.ult "array index out of bounds")
        ultima_add_arithmetic_runtime_error_test(runtime_vector_memory_indexed_masked_scatter_bounds examples/vector_memory/indexed_masked_scatter_bounds.ult "array index out of bounds")
        ultima_add_arithmetic_runtime_error_test(runtime_vector_memory_indexed_masked_negative examples/vector_memory/indexed_masked_negative.ult "array index out of bounds")
        ultima_add_arithmetic_runtime_error_test(runtime_vector_memory_indexed_masked_wide_offset examples/vector_memory/indexed_masked_wide_offset.ult "array index out of bounds")
        ultima_add_run_test(program_vector_memory_indexed examples/vector_memory/indexed.ult tests/expected/vector_memory_indexed.txt)
        ultima_add_arithmetic_runtime_error_test(runtime_vector_memory_indexed_gather_bounds examples/vector_memory/indexed_gather_bounds.ult "array index out of bounds")
        ultima_add_arithmetic_runtime_error_test(runtime_vector_memory_indexed_scatter_bounds examples/vector_memory/indexed_scatter_bounds.ult "array index out of bounds")
        ultima_add_arithmetic_runtime_error_test(runtime_vector_memory_indexed_negative examples/vector_memory/indexed_negative.ult "array index out of bounds")
        ultima_add_arithmetic_runtime_error_test(runtime_vector_memory_indexed_wide_offset examples/vector_memory/indexed_wide_offset.ult "array index out of bounds")
        ultima_add_run_test(program_vector_memory_masked examples/vector_memory/masked.ult tests/expected/vector_memory_masked.txt)
        ultima_add_arithmetic_runtime_error_test(runtime_vector_memory_masked_load_bounds examples/vector_memory/masked_load_bounds.ult "array index out of bounds")
        ultima_add_arithmetic_runtime_error_test(runtime_vector_memory_masked_store_bounds examples/vector_memory/masked_store_bounds.ult "array index out of bounds")
        ultima_add_run_test(program_vector_memory_aligned examples/vector_memory/aligned.ult tests/expected/vector_memory_aligned.txt)
        ultima_add_run_test(program_vector_memory_offset examples/vector_memory/offset.ult tests/expected/vector_memory_offset.txt)
        ultima_add_run_test(program_vector_memory_byte_unaligned examples/vector_memory/byte_unaligned.ult tests/expected/vector_memory_byte_unaligned.txt)
        ultima_add_run_test(program_vector_memory_wide examples/vector_memory/wide.ult tests/expected/vector_memory_wide.txt)
        ultima_add_run_test(program_vector_memory_double examples/vector_memory/double.ult tests/expected/vector_memory_double.txt)
        ultima_add_run_test(program_vector_memory_computed examples/vector_memory/computed.ult tests/expected/vector_memory_computed.txt)
        ultima_add_run_test(program_vector_memory_borrowed examples/vector_memory/borrowed.ult tests/expected/vector_memory_borrowed.txt)
        ultima_add_run_test(program_vector_memory_unsized examples/vector_memory/unsized.ult tests/expected/vector_memory_unsized.txt)
        ultima_add_run_test(program_vector_memory_evaluate examples/vector_memory/evaluate.ult tests/expected/vector_memory_evaluate.txt)
        ultima_add_run_test(program_vector_memory_shadow examples/vector_memory/shadow.ult tests/expected/vector_memory_shadow.txt)
        ultima_add_run_test(program_vector_memory_overlap examples/vector_memory/overlap.ult tests/expected/vector_memory_overlap.txt)
        ultima_add_error_test(reject_vector_memory_arity examples/vector_memory/bad_arity.ult "requires 3 argument")
        ultima_add_error_test(reject_vector_memory_width examples/vector_memory/bad_width.ult "Vector lane count")
        ultima_add_error_test(reject_vector_memory_invalid_lanes examples/vector_memory/bad_invalid_lanes.ult "vector load lane count must be 3 or a power of two")
        ultima_add_error_test(reject_vector_memory_too_wide examples/vector_memory/bad_too_wide.ult "vector load lane count must be 3 or a power of two")
        ultima_add_error_test(reject_vector_memory_negative examples/vector_memory/bad_negative.ult "vector load lane count must be a positive")
        ultima_add_error_test(reject_vector_memory_dynamic examples/vector_memory/bad_dynamic.ult "comptime")
        ultima_add_error_test(reject_vector_memory_alignment examples/vector_memory/bad_alignment.ult "vector memory alignment must be a power of two")
        ultima_add_error_test(reject_vector_memory_alignment_zero examples/vector_memory/bad_alignment_zero.ult "vector memory alignment must be a positive")
        ultima_add_error_test(reject_vector_memory_bounds_load examples/vector_memory/bad_bounds_load.ult "exceeds known array bounds")
        ultima_add_error_test(reject_vector_memory_bounds_store examples/vector_memory/bad_bounds_store.ult "exceeds known array bounds")
        ultima_add_error_test(reject_vector_memory_store_type examples/vector_memory/bad_store_type.ult "matching the destination element type")
        ultima_add_error_test(reject_vector_memory_scalar_store examples/vector_memory/bad_scalar_store.ult "matching the destination element type")
        ultima_add_error_test(reject_vector_memory_mask_store examples/vector_memory/bad_mask_store.ult "numeric scalar pointer or array")
        ultima_add_error_test(reject_vector_memory_pointer_depth examples/vector_memory/bad_pointer_depth.ult "numeric scalar pointer or array")
        ultima_add_error_test(reject_vector_memory_const_array examples/vector_memory/bad_const_array.ult "constant cannot be borrowed")
        ultima_add_error_test(reject_vector_memory_discard examples/vector_memory/bad_discard.ult "cannot discard result")
        ultima_add_error_test(reject_vector_memory_ct examples/vector_memory/bad_ct.ult "vector memory operation cannot execute at compile time")

        ultima_add_error_test(reject_vector_memory_dynamic_alignment examples/vector_memory/bad_dynamic_alignment.ult "comptime")
        add_test(NAME program_vector_memory_separate
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/examples/vector_memory/separate"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/program_vector_memory_separate"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_aggregate_separate.cmake")

        # Explicit numeric bit reinterpretation.
        ultima_add_run_test(program_bitcast_scalar examples/bitcast/scalar.ult tests/expected/bitcast_scalar.txt)
        ultima_add_run_test(program_bitcast_signed examples/bitcast/signed.ult tests/expected/bitcast_signed.txt)
        ultima_add_run_test(program_bitcast_vector examples/bitcast/vector.ult tests/expected/bitcast_vector.txt)
        ultima_add_run_test(program_bitcast_reshape examples/bitcast/reshape.ult tests/expected/bitcast_reshape.txt)
        ultima_add_run_test(program_bitcast_scalar_vector examples/bitcast/scalar_vector.ult tests/expected/bitcast_scalar_vector.txt)
        ultima_add_run_test(program_bitcast_nan_payload examples/bitcast/nan_payload.ult tests/expected/bitcast_nan_payload.txt)
        ultima_add_run_test(program_bitcast_signed_zero examples/bitcast/signed_zero.ult tests/expected/bitcast_signed_zero.txt)
        ultima_add_run_test(program_bitcast_wide examples/bitcast/wide.ult tests/expected/bitcast_wide.txt)
        ultima_add_run_test(program_bitcast_evaluate examples/bitcast/evaluate.ult tests/expected/bitcast_evaluate.txt)
        ultima_add_run_test(program_bitcast_layout examples/bitcast/layout.ult tests/expected/bitcast_layout.txt)
        ultima_add_run_test(program_bitcast_cast_difference examples/bitcast/cast_difference.ult tests/expected/bitcast_cast_difference.txt)
        ultima_add_run_test(program_bitcast_nested examples/bitcast/nested.ult tests/expected/bitcast_nested.txt)
        ultima_add_error_test(reject_bitcast_width examples/bitcast/bad_width.ult "bitcast requires equal total bit widths")
        ultima_add_error_test(reject_bitcast_vector_width examples/bitcast/bad_vector_width.ult "bitcast requires equal total bit widths")
        ultima_add_error_test(reject_bitcast_mask_target examples/bitcast/bad_mask_target.ult "bitcast target must be a numeric scalar or vector")
        ultima_add_error_test(reject_bitcast_mask_source examples/bitcast/bad_mask_source.ult "bitcast source must be a numeric scalar or vector")
        ultima_add_error_test(reject_bitcast_bool_source examples/bitcast/bad_bool_source.ult "bitcast source must be a numeric scalar or vector")
        ultima_add_error_test(reject_bitcast_pointer_target examples/bitcast/bad_pointer_target.ult "bitcast target must be a numeric scalar or vector")
        ultima_add_error_test(reject_bitcast_pointer_source examples/bitcast/bad_pointer_source.ult "address-of requires a pointer context")
        ultima_add_error_test(reject_bitcast_array_source examples/bitcast/bad_array_source.ult "array cannot be used as a value")
        ultima_add_error_test(reject_bitcast_array_target examples/bitcast/bad_array_target.ult "bitcast target must be a numeric scalar or vector")
        ultima_add_error_test(reject_bitcast_enum_source examples/bitcast/bad_enum_source.ult "bitcast source must be a numeric scalar or vector")
        ultima_add_run_test(program_ct_bitcast_old examples/bitcast/bad_ct.ult tests/expected/ct_bitcast_old.txt)
        ultima_add_error_test(reject_bitcast_missing_comma examples/bitcast/bad_missing_comma.ult "Expected ',' before bitcast value")

        ultima_add_run_test(program_bitcast_native_bytes examples/bitcast/native_bytes.ult tests/expected/bitcast_native_bytes.txt)
        ultima_add_error_test(reject_bitcast_global examples/bitcast/bad_global.ult "global and persist initializers must be compile-time constants")
        add_test(NAME program_bitcast_separate
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/examples/bitcast/separate"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/program_bitcast_separate"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_aggregate_separate.cmake")

        set(cpu_test_modes default generic native bad_cpu bad_feature bad_syntax empty_feature
                bad_cpu_syntax missing_cpu missing_features duplicate_cpu duplicate_features)
        if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64|x64)$")
                list(APPEND cpu_test_modes x64 v2 v3 v4 avx2 override native_override feature_only baseline)
                find_program(ULTIMA_TEST_OBJDUMP NAMES llvm-objdump objdump)
                if(ULTIMA_TEST_OBJDUMP)
                        add_test(NAME cpu_options_instructions
                                COMMAND ${CMAKE_COMMAND}
                                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                                "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/examples/cpu"
                                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/cpu_options_instructions"
                                "-DOBJDUMP=${ULTIMA_TEST_OBJDUMP}"
                                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_cpu_instructions.cmake")
                endif()
        endif()
        foreach(mode IN LISTS cpu_test_modes)
                add_test(NAME cpu_options_${mode}
                        COMMAND ${CMAKE_COMMAND}
                        "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                        "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/examples/cpu"
                        "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/cpu_options_${mode}"
                        "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                        "-DMODE=${mode}"
                        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_cpu_options.cmake")
        endforeach()

        # Explicit fused multiply-add.
        ultima_add_run_test(program_fma_scalar examples/fma/scalar.ult tests/expected/fma_scalar.txt)
        ultima_add_run_test(program_fma_literal examples/fma/literal.ult tests/expected/fma_literal.txt)
        ultima_add_run_test(program_fma_round_f32 examples/fma/round_f32.ult tests/expected/fma_round_f32.txt)
        ultima_add_run_test(program_fma_round_f64 examples/fma/round_f64.ult tests/expected/fma_round_f64.txt)
        ultima_add_run_test(program_fma_vector examples/fma/vector.ult tests/expected/fma_vector.txt)
        ultima_add_run_test(program_fma_vector_round examples/fma/vector_round.ult tests/expected/fma_vector_round.txt)
        ultima_add_run_test(program_fma_wide examples/fma/wide.ult tests/expected/fma_wide.txt)
        ultima_add_run_test(program_fma_evaluate examples/fma/evaluate.ult tests/expected/fma_evaluate.txt)
        ultima_add_run_test(program_fma_special examples/fma/special.ult tests/expected/fma_special.txt)
        ultima_add_run_test(program_fma_shadow examples/fma/shadow.ult tests/expected/fma_shadow.txt)
        ultima_add_error_test(reject_fma_arity examples/fma/bad_arity.ult "fma requires 3 arguments")
        ultima_add_error_test(reject_fma_integer examples/fma/bad_integer.ult "fma requires floating-point scalars or vectors")
        ultima_add_error_test(reject_fma_mask examples/fma/bad_mask.ult "fma requires floating-point scalars or vectors")
        ultima_add_error_test(reject_fma_integer_vector examples/fma/bad_integer_vector.ult "fma requires floating-point scalars or vectors")
        ultima_add_error_test(reject_fma_scalar_mismatch examples/fma/bad_scalar_mismatch.ult "fma requires identical floating-point operand types")
        ultima_add_error_test(reject_fma_vector_mismatch examples/fma/bad_vector_mismatch.ult "fma requires identical floating-point operand types")
        ultima_add_error_test(reject_fma_vector_width examples/fma/bad_vector_width.ult "fma requires identical floating-point operand types")
        ultima_add_error_test(reject_fma_broadcast examples/fma/bad_broadcast.ult "fma requires identical floating-point operand types")
        ultima_add_error_test(reject_fma_discard examples/fma/bad_discard.ult "cannot discard result")
        ultima_add_run_test(program_ct_math_old_fma examples/fma/bad_ct.ult tests/expected/ct_math_old_fma.txt)
        add_test(NAME program_fma_separate
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/examples/fma/separate"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/program_fma_separate"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_aggregate_separate.cmake")
        if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64|x64)$" AND ULTIMA_TEST_OBJDUMP)
                add_test(NAME fma_instructions
                        COMMAND ${CMAKE_COMMAND}
                        "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                        "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/fma/instructions.ult"
                        "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/fma_instructions"
                        "-DOBJDUMP=${ULTIMA_TEST_OBJDUMP}"
                        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_fma_instructions.cmake")
        endif()

        # Native mathematical intrinsics.
        ultima_add_run_test(program_math_sqrt examples/math/sqrt.ult tests/expected/math_sqrt.txt)
        ultima_add_run_test(program_math_rounding examples/math/rounding.ult tests/expected/math_rounding.txt)
        ultima_add_run_test(program_math_vector_sqrt examples/math/vector_sqrt.ult tests/expected/math_vector_sqrt.txt)
        ultima_add_run_test(program_math_vector_round examples/math/vector_round.ult tests/expected/math_vector_round.txt)
        ultima_add_run_test(program_math_abs examples/math/abs.ult tests/expected/math_abs.txt)
        ultima_add_run_test(program_math_abs_wrap examples/math/abs_wrap.ult tests/expected/math_abs_wrap.txt)
        ultima_add_run_test(program_math_special examples/math/special.ult tests/expected/math_special.txt)
        ultima_add_run_test(program_math_nan examples/math/nan.ult tests/expected/math_nan.txt)
        ultima_add_run_test(program_math_approx_scalar examples/math/approx_scalar.ult tests/expected/math_approx_scalar.txt)
        ultima_add_run_test(program_math_approx_vector examples/math/approx_vector.ult tests/expected/math_approx_vector.txt)
        ultima_add_run_test(program_math_approx_wide examples/math/approx_wide.ult tests/expected/math_approx_wide.txt)
        ultima_add_run_test(program_math_approx_special examples/math/approx_special.ult tests/expected/math_approx_special.txt)
        ultima_add_run_test(program_math_evaluate examples/math/evaluate.ult tests/expected/math_evaluate.txt)
        ultima_add_run_test(program_math_shadow examples/math/shadow.ult tests/expected/math_shadow.txt)
        ultima_add_error_test(reject_math_arity examples/math/bad_arity.ult "math intrinsic requires 1 argument")
        ultima_add_error_test(reject_math_integer examples/math/bad_integer.ult "math intrinsic requires floating-point")
        ultima_add_error_test(reject_math_mask examples/math/bad_mask.ult "math intrinsic requires floating-point")
        ultima_add_error_test(reject_math_approx_double examples/math/bad_approx_double.ult "approximate math requires f32")
        ultima_add_error_test(reject_math_approx_intvec examples/math/bad_approx_intvec.ult "approximate math requires f32")
        ultima_add_error_test(reject_math_discard examples/math/bad_discard.ult "cannot discard result")
        ultima_add_run_test(program_ct_math_old_math examples/math/bad_ct.ult tests/expected/ct_math_old_math.txt)
        add_test(NAME program_math_separate
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/examples/math/separate"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/program_math_separate"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_aggregate_separate.cmake")
        if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64|x64)$" AND ULTIMA_TEST_OBJDUMP)
                add_test(NAME math_instructions
                        COMMAND ${CMAKE_COMMAND}
                        "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                        "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/math/instructions.ult"
                        "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/math_instructions"
                        "-DOBJDUMP=${ULTIMA_TEST_OBJDUMP}"
                        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_math_instructions.cmake")
        endif()

        add_executable(ultima_cpu_detect_test tests/cpu_detect_test.c src/runtime.c)
        if(UNIX)
                target_link_libraries(ultima_cpu_detect_test PRIVATE m)
        endif()
        add_test(NAME cpu_detect_decoder COMMAND $<TARGET_FILE:ultima_cpu_detect_test>)
        add_executable(ultima_real_math_runtime_test tests/real_math_runtime_test.c src/runtime.c)
        if(UNIX)
                target_link_libraries(ultima_real_math_runtime_test PRIVATE m)
        endif()
        add_test(NAME real_math_runtime COMMAND $<TARGET_FILE:ultima_real_math_runtime_test>)

        ultima_add_run_test(program_cpu_detect_query examples/cpu_detect/query.ult tests/expected/cpu_detect_query.txt)
        ultima_add_run_test(program_cpu_detect_dispatch examples/cpu_detect/dispatch.ult tests/expected/cpu_detect_dispatch.txt)
        ultima_add_run_test(program_cpu_detect_evaluate examples/cpu_detect/evaluate.ult tests/expected/cpu_detect_evaluate.txt)
        ultima_add_run_test(program_cpu_detect_constant examples/cpu_detect/constant.ult tests/expected/cpu_detect_constant.txt)
        ultima_add_run_test(program_cpu_detect_shadow examples/cpu_detect/shadow.ult tests/expected/cpu_detect_shadow.txt)
        ultima_add_error_test(reject_cpu_detect_arity examples/cpu_detect/arity.ult "cpu_supports requires 1 argument")
        ultima_add_error_test(reject_cpu_detect_many examples/cpu_detect/many.ult "cpu_supports requires 1 argument")
        ultima_add_error_test(reject_cpu_detect_integer examples/cpu_detect/integer.ult "enum")
        ultima_add_error_test(reject_cpu_detect_wrong_enum examples/cpu_detect/wrong_enum.ult "enum")
        ultima_add_error_test(reject_cpu_detect_ct examples/cpu_detect/ct.ult "CPU feature queries cannot execute at compile time")
        ultima_add_error_test(reject_cpu_detect_ct_if examples/cpu_detect/ct_if.ult "CPU feature queries cannot execute at compile time")
        ultima_add_error_test(reject_cpu_detect_discard examples/cpu_detect/discard.ult "cannot discard result")
        ultima_add_error_test(reject_cpu_detect_duplicate_enum examples/cpu_detect/duplicate_enum.ult "duplicate")
        add_test(NAME program_cpu_detect_separate
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/examples/cpu_detect/separate"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/program_cpu_detect_separate"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_aggregate_separate.cmake")

        # Per-function ISA specialization (x86-64 fixtures).
        if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64|x64)$")
        ultima_add_run_test(program_cpu_specialization_dispatch examples/cpu_specialization/dispatch.ult tests/expected/cpu_specialization_dispatch.txt)
        ultima_add_run_test(program_cpu_specialization_callback examples/cpu_specialization/callback.ult tests/expected/cpu_specialization_callback.txt)
        ultima_add_run_test(program_cpu_specialization_prefix examples/cpu_specialization/prefix.ult tests/expected/cpu_specialization_prefix.txt)
        ultima_add_run_test(program_cpu_specialization_internal examples/cpu_specialization/internal.ult tests/expected/cpu_specialization_internal.txt)
        ultima_add_run_test(program_cpu_specialization_prototype examples/cpu_specialization/prototype.ult tests/expected/cpu_specialization_prototype.txt)
        ultima_add_run_test(program_cpu_specialization_borrowed examples/cpu_specialization/borrowed.ult tests/expected/cpu_specialization_borrowed.txt)
        ultima_add_run_test(program_cpu_specialization_aggregate_comptime examples/cpu_specialization/aggregate_comptime.ult tests/expected/cpu_specialization_aggregate_comptime.txt)
        ultima_add_run_test(program_cpu_specialization_scalar_calls examples/cpu_specialization/scalar_calls.ult tests/expected/cpu_specialization_scalar_calls.txt)
        ultima_add_error_test(reject_cpu_specialization_unknown examples/cpu_specialization/unknown.ult "Unsupported @cpu feature")
        ultima_add_error_test(reject_cpu_specialization_baseline examples/cpu_specialization/baseline.ult "Unsupported @cpu feature")
        ultima_add_error_test(reject_cpu_specialization_empty examples/cpu_specialization/empty.ult "Invalid @cpu feature list")
        ultima_add_error_test(reject_cpu_specialization_syntax examples/cpu_specialization/syntax.ult "Invalid @cpu feature list")
        ultima_add_error_test(reject_cpu_specialization_trailing examples/cpu_specialization/trailing.ult "Invalid @cpu feature list")
        ultima_add_error_test(reject_cpu_specialization_nonliteral examples/cpu_specialization/nonliteral.ult "@cpu requires a feature string literal")
        ultima_add_error_test(reject_cpu_specialization_duplicate examples/cpu_specialization/duplicate.ult "Duplicate @cpu attribute")
        ultima_add_error_test(reject_cpu_specialization_prototype examples/cpu_specialization/bad_prototype.ult "@cpu requires a function definition")
        ultima_add_error_test(reject_cpu_specialization_extern examples/cpu_specialization/extern.ult "@cpu requires a function definition")
        ultima_add_error_test(reject_cpu_specialization_callback examples/cpu_specialization/bad_callback.ult "@cpu requires a function definition")
        ultima_add_error_test(reject_cpu_specialization_main examples/cpu_specialization/main.ult "@cpu cannot specialize main")
        ultima_add_error_test(reject_cpu_specialization_vector_return examples/cpu_specialization/vector_return.ult "@cpu functions require scalar or pointer call boundaries")
        ultima_add_error_test(reject_cpu_specialization_vector_parameter examples/cpu_specialization/vector_parameter.ult "@cpu functions require scalar or pointer call boundaries")
        ultima_add_error_test(reject_cpu_specialization_struct_parameter examples/cpu_specialization/struct_parameter.ult "@cpu functions require scalar or pointer call boundaries")
        ultima_add_error_test(reject_cpu_specialization_array_return examples/cpu_specialization/array_return.ult "@cpu functions require scalar or pointer call boundaries")
        ultima_add_error_test(reject_cpu_specialization_cross_call examples/cpu_specialization/cross_call.ult "@cpu functions require scalar or pointer call boundaries")
        ultima_add_error_test(reject_cpu_specialization_ct examples/cpu_specialization/ct.ult "@cpu functions cannot execute at compile time")
        add_test(NAME program_cpu_specialization_separate COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/examples/cpu_specialization/separate"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/program_cpu_specialization_separate"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_aggregate_separate.cmake")
        if(ULTIMA_TEST_OBJDUMP)
                add_test(NAME cpu_specialization_instructions COMMAND ${CMAKE_COMMAND}
                        "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                        "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/cpu_specialization/instructions.ult"
                        "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/cpu_specialization_instructions"
                        "-DOBJDUMP=${ULTIMA_TEST_OBJDUMP}"
                        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_cpu_specialization_instructions.cmake")
        endif()
        endif()

        ultima_add_run_test(program_vector_shift_uniform examples/vector_shifts/uniform.ult tests/expected/vector_shift_uniform.txt)
        ultima_add_run_test(program_vector_shift_signed examples/vector_shifts/signed.ult tests/expected/vector_shift_signed.txt)
        ultima_add_run_test(program_vector_shift_per_lane examples/vector_shifts/per_lane.ult tests/expected/vector_shift_per_lane.txt)
        ultima_add_run_test(program_vector_shift_mixed_width examples/vector_shifts/mixed_width.ult tests/expected/vector_shift_mixed_width.txt)
        ultima_add_run_test(program_vector_shift_narrow_counts examples/vector_shifts/narrow_counts.ult tests/expected/vector_shift_narrow_counts.txt)
        ultima_add_run_test(program_vector_shift_wrap examples/vector_shifts/wrap.ult tests/expected/vector_shift_wrap.txt)
        ultima_add_run_test(program_vector_shift_wide examples/vector_shifts/wide.ult tests/expected/vector_shift_wide.txt)
        ultima_add_run_test(program_vector_shift_unsigned64 examples/vector_shifts/unsigned64.ult tests/expected/vector_shift_unsigned64.txt)
        ultima_add_run_test(program_vector_shift_computed examples/vector_shifts/computed.ult tests/expected/vector_shift_computed.txt)
        ultima_add_run_test(program_vector_shift_expression examples/vector_shifts/expression.ult tests/expected/vector_shift_expression.txt)
        ultima_add_run_test(program_vector_shift_eval_order examples/vector_shifts/eval_order.ult tests/expected/vector_shift_eval_order.txt)
        ultima_add_error_test(reject_vector_shift_float_left examples/vector_shifts/float_left.ult "vector shift requires an integer vector")
        ultima_add_error_test(reject_vector_shift_mask_left examples/vector_shifts/mask_left.ult "vector shift requires an integer vector")
        ultima_add_error_test(reject_vector_shift_scalar_left examples/vector_shifts/scalar_left.ult "vector shift requires an integer vector")
        ultima_add_error_test(reject_vector_shift_float_count examples/vector_shifts/float_count.ult "shift count requires integer type")
        ultima_add_error_test(reject_vector_shift_bool_count examples/vector_shifts/bool_count.ult "shift count requires integer type")
        ultima_add_error_test(reject_vector_shift_float_vector_count examples/vector_shifts/float_vector_count.ult "vector shift counts require integers")
        ultima_add_error_test(reject_vector_shift_mask_count examples/vector_shifts/mask_count.ult "vector shift counts require integers")
        ultima_add_error_test(reject_vector_shift_lanes examples/vector_shifts/lanes.ult "vector shift counts require matching lane counts")
        ultima_add_error_test(reject_vector_shift_negative_literal examples/vector_shifts/negative_literal.ult "shift count out of range")
        ultima_add_error_test(reject_vector_shift_width_literal examples/vector_shifts/width_literal.ult "shift count out of range")
        ultima_add_error_test(reject_vector_shift_constant examples/vector_shifts/constant.ult "shift count out of range")
        ultima_add_error_test(reject_vector_shift_wrong_result examples/vector_shifts/wrong_result.ult "incompatible vector types")
        ultima_add_arithmetic_runtime_error_test(runtime_vector_shift_scalar_negative examples/vector_shifts/scalar_negative.ult "shift count out of range")
        ultima_add_arithmetic_runtime_error_test(runtime_vector_shift_scalar_wide examples/vector_shifts/scalar_wide.ult "shift count out of range")
        ultima_add_arithmetic_runtime_error_test(runtime_vector_shift_vector_negative examples/vector_shifts/vector_negative.ult "shift count out of range")
        ultima_add_arithmetic_runtime_error_test(runtime_vector_shift_vector_wide examples/vector_shifts/vector_wide.ult "shift count out of range")
        ultima_add_arithmetic_runtime_error_test(runtime_vector_shift_last_lane examples/vector_shifts/last_lane.ult "shift count out of range")
        add_test(NAME program_vector_shift_separate COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/examples/vector_shifts/separate"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/program_vector_shift_separate"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_aggregate_separate.cmake")

        ultima_add_run_test(program_saturating_u8 examples/saturating/u8.ult tests/expected/saturating_u8.txt)
        ultima_add_run_test(program_saturating_i8 examples/saturating/i8.ult tests/expected/saturating_i8.txt)
        ultima_add_run_test(program_saturating_u16 examples/saturating/u16.ult tests/expected/saturating_u16.txt)
        ultima_add_run_test(program_saturating_i16 examples/saturating/i16.ult tests/expected/saturating_i16.txt)
        ultima_add_run_test(program_saturating_u32 examples/saturating/u32.ult tests/expected/saturating_u32.txt)
        ultima_add_run_test(program_saturating_i32 examples/saturating/i32.ult tests/expected/saturating_i32.txt)
        ultima_add_run_test(program_saturating_u64 examples/saturating/u64.ult tests/expected/saturating_u64.txt)
        ultima_add_run_test(program_saturating_i64 examples/saturating/i64.ult tests/expected/saturating_i64.txt)
        ultima_add_run_test(program_saturating_packed_unsigned examples/saturating/packed_unsigned.ult tests/expected/saturating_packed_unsigned.txt)
        ultima_add_run_test(program_saturating_packed_signed examples/saturating/packed_signed.ult tests/expected/saturating_packed_signed.txt)
        ultima_add_run_test(program_saturating_wide examples/saturating/wide.ult tests/expected/saturating_wide.txt)
        ultima_add_run_test(program_saturating_vector64 examples/saturating/vector64.ult tests/expected/saturating_vector64.txt)
        ultima_add_run_test(program_saturating_vector_u32 examples/saturating/vector_u32.ult tests/expected/saturating_vector_u32.txt)
        ultima_add_run_test(program_saturating_literal examples/saturating/literal.ult tests/expected/saturating_literal.txt)
        ultima_add_run_test(program_saturating_eval_order examples/saturating/eval_order.ult tests/expected/saturating_eval_order.txt)
        ultima_add_run_test(program_saturating_shadow examples/saturating/shadow.ult tests/expected/saturating_shadow.txt)
        ultima_add_run_test(program_saturating_wrap examples/saturating/wrap.ult tests/expected/saturating_wrap.txt)
        ultima_add_error_test(reject_saturating_arity examples/saturating/arity.ult "saturating arithmetic requires 2 arguments")
        ultima_add_error_test(reject_saturating_float examples/saturating/float.ult "saturating arithmetic requires integer")
        ultima_add_error_test(reject_saturating_mask examples/saturating/mask.ult "saturating arithmetic requires integer")
        ultima_add_error_test(reject_saturating_bool examples/saturating/bool.ult "saturating arithmetic requires integer")
        ultima_add_error_test(reject_saturating_signedness examples/saturating/signedness.ult "saturating arithmetic requires identical integer operand types")
        ultima_add_error_test(reject_saturating_width examples/saturating/width.ult "saturating arithmetic requires identical integer operand types")
        ultima_add_error_test(reject_saturating_lanes examples/saturating/lanes.ult "saturating arithmetic requires identical integer operand types")
        ultima_add_error_test(reject_saturating_broadcast examples/saturating/broadcast.ult "saturating arithmetic requires identical integer operand types")
        ultima_add_error_test(reject_saturating_literal_range examples/saturating/literal_range.ult "integer literal does not fit in u8")
        ultima_add_run_test(program_ct_integer_old_saturating examples/saturating/ct.ult tests/expected/ct_integer_old_saturating.txt)
        ultima_add_error_test(reject_saturating_discard examples/saturating/discard.ult "nodiscard")
        add_test(NAME program_saturating_separate COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/examples/saturating/separate"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/program_saturating_separate"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_aggregate_separate.cmake")

        ultima_add_run_test(program_rotate_u8 examples/rotate/u8.ult tests/expected/rotate_u8.txt)
        ultima_add_run_test(program_rotate_i8 examples/rotate/i8.ult tests/expected/rotate_i8.txt)
        ultima_add_run_test(program_rotate_u16 examples/rotate/u16.ult tests/expected/rotate_u16.txt)
        ultima_add_run_test(program_rotate_i16 examples/rotate/i16.ult tests/expected/rotate_i16.txt)
        ultima_add_run_test(program_rotate_u32 examples/rotate/u32.ult tests/expected/rotate_u32.txt)
        ultima_add_run_test(program_rotate_i32 examples/rotate/i32.ult tests/expected/rotate_i32.txt)
        ultima_add_run_test(program_rotate_u64 examples/rotate/u64.ult tests/expected/rotate_u64.txt)
        ultima_add_run_test(program_rotate_i64 examples/rotate/i64.ult tests/expected/rotate_i64.txt)
        ultima_add_run_test(program_rotate_uniform examples/rotate/uniform.ult tests/expected/rotate_uniform.txt)
        ultima_add_run_test(program_rotate_per_lane examples/rotate/per_lane.ult tests/expected/rotate_per_lane.txt)
        ultima_add_run_test(program_rotate_large_count examples/rotate/large_count.ult tests/expected/rotate_large_count.txt)
        ultima_add_run_test(program_rotate_signed_count_extend examples/rotate/signed_count_extend.ult tests/expected/rotate_signed_count_extend.txt)
        ultima_add_run_test(program_rotate_wide examples/rotate/wide.ult tests/expected/rotate_wide.txt)
        ultima_add_run_test(program_rotate_signed_vector examples/rotate/signed_vector.ult tests/expected/rotate_signed_vector.txt)
        ultima_add_run_test(program_rotate_eval_order examples/rotate/eval_order.ult tests/expected/rotate_eval_order.txt)
        ultima_add_run_test(program_rotate_shadow examples/rotate/shadow.ult tests/expected/rotate_shadow.txt)
        ultima_add_run_test(program_rotate_nested examples/rotate/nested.ult tests/expected/rotate_nested.txt)
        ultima_add_run_test(program_rotate_pointer_width examples/rotate/pointer_width.ult tests/expected/rotate_pointer_width.txt)
        ultima_add_error_test(reject_rotate_arity examples/rotate/arity.ult "rotation requires 2 arguments")
        ultima_add_error_test(reject_rotate_float_value examples/rotate/float_value.ult "rotation requires integer")
        ultima_add_error_test(reject_rotate_float_count examples/rotate/float_count.ult "rotation requires integer")
        ultima_add_error_test(reject_rotate_bool examples/rotate/bool.ult "rotation requires integer")
        ultima_add_error_test(reject_rotate_mask examples/rotate/mask.ult "rotation requires integer")
        ultima_add_error_test(reject_rotate_lanes examples/rotate/lanes.ult "rotation counts require matching lane counts")
        ultima_add_error_test(reject_rotate_scalar_vector examples/rotate/scalar_vector.ult "rotation counts require matching lane counts")
        ultima_add_run_test(program_ct_integer_old_rotate examples/rotate/ct.ult tests/expected/ct_integer_old_rotate.txt)
        ultima_add_error_test(reject_rotate_discard examples/rotate/discard.ult "nodiscard")
        add_test(NAME program_rotate_separate COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/examples/rotate/separate"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/program_rotate_separate"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_aggregate_separate.cmake")

        ultima_add_run_test(program_bitops_u8 examples/bitops/u8.ult tests/expected/bitops_u8.txt)
        ultima_add_run_test(program_bitops_vector_u8 examples/bitops/vector_u8.ult tests/expected/bitops_vector_u8.txt)
        ultima_add_run_test(program_bitops_i8 examples/bitops/i8.ult tests/expected/bitops_i8.txt)
        ultima_add_run_test(program_bitops_vector_i8 examples/bitops/vector_i8.ult tests/expected/bitops_vector_i8.txt)
        ultima_add_run_test(program_bitops_u16 examples/bitops/u16.ult tests/expected/bitops_u16.txt)
        ultima_add_run_test(program_bitops_vector_u16 examples/bitops/vector_u16.ult tests/expected/bitops_vector_u16.txt)
        ultima_add_run_test(program_bitops_i16 examples/bitops/i16.ult tests/expected/bitops_i16.txt)
        ultima_add_run_test(program_bitops_vector_i16 examples/bitops/vector_i16.ult tests/expected/bitops_vector_i16.txt)
        ultima_add_run_test(program_bitops_u32 examples/bitops/u32.ult tests/expected/bitops_u32.txt)
        ultima_add_run_test(program_bitops_vector_u32 examples/bitops/vector_u32.ult tests/expected/bitops_vector_u32.txt)
        ultima_add_run_test(program_bitops_i32 examples/bitops/i32.ult tests/expected/bitops_i32.txt)
        ultima_add_run_test(program_bitops_vector_i32 examples/bitops/vector_i32.ult tests/expected/bitops_vector_i32.txt)
        ultima_add_run_test(program_bitops_u64 examples/bitops/u64.ult tests/expected/bitops_u64.txt)
        ultima_add_run_test(program_bitops_vector_u64 examples/bitops/vector_u64.ult tests/expected/bitops_vector_u64.txt)
        ultima_add_run_test(program_bitops_i64 examples/bitops/i64.ult tests/expected/bitops_i64.txt)
        ultima_add_run_test(program_bitops_vector_i64 examples/bitops/vector_i64.ult tests/expected/bitops_vector_i64.txt)
        ultima_add_run_test(program_bitops_wide examples/bitops/wide.ult tests/expected/bitops_wide.txt)
        ultima_add_run_test(program_bitops_roundtrip examples/bitops/roundtrip.ult tests/expected/bitops_roundtrip.txt)
        ultima_add_run_test(program_bitops_eval_once examples/bitops/eval_once.ult tests/expected/bitops_eval_once.txt)
        ultima_add_run_test(program_bitops_shadow examples/bitops/shadow.ult tests/expected/bitops_shadow.txt)
        ultima_add_run_test(program_bitops_pointer_width examples/bitops/pointer_width.ult tests/expected/bitops_pointer_width.txt)
        ultima_add_error_test(reject_bitops_float examples/bitops/float.ult "bit intrinsic requires integer")
        ultima_add_error_test(reject_bitops_vector_float examples/bitops/vector_float.ult "bit intrinsic requires integer")
        ultima_add_error_test(reject_bitops_bool examples/bitops/bool.ult "bit intrinsic requires integer")
        ultima_add_error_test(reject_bitops_mask examples/bitops/mask.ult "bit intrinsic requires integer")
        ultima_add_error_test(reject_bitops_enum examples/bitops/enum.ult "bit intrinsic requires integer")
        ultima_add_error_test(reject_bitops_arity examples/bitops/arity.ult "math intrinsic requires 1 argument")
        ultima_add_run_test(program_ct_integer_old_bitops examples/bitops/ct.ult tests/expected/ct_integer_old_bitops.txt)
        ultima_add_error_test(reject_bitops_discard examples/bitops/discard.ult "nodiscard")
        add_test(NAME program_bitops_separate COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/examples/bitops/separate"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/program_bitops_separate"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_aggregate_separate.cmake")

        ultima_add_run_test(program_ct_vector_constants examples/ct_vectors/constants.ult tests/expected/ct_vector_constants.txt)
        ultima_add_run_test(program_ct_vector_function examples/ct_vectors/function.ult tests/expected/ct_vector_function.txt)
        ultima_add_run_test(program_ct_vector_loop examples/ct_vectors/loop.ult tests/expected/ct_vector_loop.txt)
        ultima_add_run_test(program_ct_vector_wrap examples/ct_vectors/wrap.ult tests/expected/ct_vector_wrap.txt)
        ultima_add_run_test(program_ct_vector_casts examples/ct_vectors/casts.ult tests/expected/ct_vector_casts.txt)
        ultima_add_run_test(program_ct_vector_shifts examples/ct_vectors/shifts.ult tests/expected/ct_vector_shifts.txt)
        ultima_add_run_test(program_ct_vector_masks examples/ct_vectors/masks.ult tests/expected/ct_vector_masks.txt)
        ultima_add_run_test(program_ct_vector_wide examples/ct_vectors/wide.ult tests/expected/ct_vector_wide.txt)
        ultima_add_run_test(program_ct_vector_array examples/ct_vectors/array.ult tests/expected/ct_vector_array.txt)
        ultima_add_run_test(program_ct_vector_struct examples/ct_vectors/struct.ult tests/expected/ct_vector_struct.txt)
        ultima_add_run_test(program_ct_vector_nested examples/ct_vectors/nested.ult tests/expected/ct_vector_nested.txt)
        ultima_add_run_test(program_ct_vector_static examples/ct_vectors/static.ult tests/expected/ct_vector_static.txt)
        ultima_add_run_test(program_ct_vector_condition examples/ct_vectors/condition.ult tests/expected/ct_vector_condition.txt)
        ultima_add_run_test(program_ct_vector_runtime_index examples/ct_vectors/runtime_index.ult tests/expected/ct_vector_runtime_index.txt)
        ultima_add_error_test(reject_ct_vector_runtime_capture examples/ct_vectors/runtime_capture.ult "comptime")
        ultima_add_error_test(reject_ct_vector_const_write examples/ct_vectors/const_write.ult "constant")
        ultima_add_error_test(reject_ct_vector_const_address examples/ct_vectors/const_address.ult "constant")
        ultima_add_error_test(reject_ct_vector_shift_invalid examples/ct_vectors/shift_invalid.ult "shift count out of range")
        ultima_add_error_test(reject_ct_vector_cast_invalid examples/ct_vectors/cast_invalid.ult "floating-point cast out of range")
        ultima_add_error_test(reject_ct_vector_bad_width examples/ct_vectors/bad_width.ult "vector cast requires identical lane counts")
        ultima_add_error_test(reject_ct_vector_lane_invalid examples/ct_vectors/lane_invalid.ult "out of bounds")
        ultima_add_error_test(reject_ct_vector_static_capture examples/ct_vectors/static_capture.ult "comptime aggregate requires")
        ultima_add_error_test(reject_ct_vector_braces examples/ct_vectors/braces.ult "comptime aggregate literal requires a type")
        ultima_add_run_test(program_ct_integer_old_ct_vectors examples/ct_vectors/intrinsic_deferred.ult tests/expected/ct_integer_old_ct_vectors.txt)

        add_test(NAME program_ct_vector_separate COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/examples/ct_vectors/separate"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/program_ct_vector_separate"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_aggregate_separate.cmake")
        ultima_add_run_test(program_ct_vector_float_rounding examples/ct_vectors/float_rounding.ult tests/expected/ct_vector_float_rounding.txt)
        ultima_add_run_test(program_ct_vector_mask_function examples/ct_vectors/mask_function.ult tests/expected/ct_vector_mask_function.txt)
        ultima_add_error_test(reject_ct_vector_budget examples/ct_vectors/budget.ult "comptime evaluation step limit exceeded")

        ultima_add_run_test(program_ct_simd_normalize examples/ct_simd/normalize.ult tests/expected/ct_simd_normalize.txt)
        ultima_add_run_test(program_ct_simd_select examples/ct_simd/select.ult tests/expected/ct_simd_select.txt)
        ultima_add_run_test(program_ct_simd_mask_select examples/ct_simd/mask_select.ult tests/expected/ct_simd_mask_select.txt)
        ultima_add_run_test(program_ct_simd_shuffle examples/ct_simd/shuffle.ult tests/expected/ct_simd_shuffle.txt)
        ultima_add_run_test(program_ct_simd_computed_indices examples/ct_simd/computed_indices.ult tests/expected/ct_simd_computed_indices.txt)
        ultima_add_run_test(program_ct_simd_wide examples/ct_simd/wide.ult tests/expected/ct_simd_wide.txt)
        ultima_add_run_test(program_ct_simd_mask_shuffle examples/ct_simd/mask_shuffle.ult tests/expected/ct_simd_mask_shuffle.txt)
        ultima_add_run_test(program_ct_simd_integer examples/ct_simd/integer.ult tests/expected/ct_simd_integer.txt)
        ultima_add_run_test(program_ct_simd_unsigned examples/ct_simd/unsigned.ult tests/expected/ct_simd_unsigned.txt)
        ultima_add_run_test(program_ct_simd_pairwise examples/ct_simd/pairwise.ult tests/expected/ct_simd_pairwise.txt)
        ultima_add_run_test(program_ct_simd_nan examples/ct_simd/nan.ult tests/expected/ct_simd_nan.txt)
        ultima_add_run_test(program_ct_simd_signed_zero examples/ct_simd/signed_zero.ult tests/expected/ct_simd_signed_zero.txt)
        ultima_add_run_test(program_ct_simd_infinity examples/ct_simd/infinity.ult tests/expected/ct_simd_infinity.txt)
        ultima_add_run_test(program_ct_simd_frame examples/ct_simd/frame.ult tests/expected/ct_simd_frame.txt)
        ultima_add_run_test(program_ct_simd_conditional examples/ct_simd/conditional.ult tests/expected/ct_simd_conditional.txt)
        ultima_add_run_test(program_ct_simd_shadow examples/ct_simd/shadow.ult tests/expected/ct_simd_shadow.txt)
        ultima_add_run_test(program_ct_simd_explicit examples/ct_simd/explicit.ult tests/expected/ct_simd_explicit.txt)
        ultima_add_run_test(program_ct_simd_widen examples/ct_simd/widen.ult tests/expected/ct_simd_widen.txt)
        ultima_add_error_test(reject_ct_simd_eager_select examples/ct_simd/eager_select.ult "out of bounds")
        ultima_add_error_test(reject_ct_simd_bad_index examples/ct_simd/bad_index.ult "shuffle lane index out of bounds")
        ultima_add_error_test(reject_ct_simd_runtime_index examples/ct_simd/runtime_index.ult "comptime")
        ultima_add_error_test(reject_ct_simd_bad_dot examples/ct_simd/bad_dot.ult "dot requires identical")
        ultima_add_error_test(reject_ct_simd_bad_mask examples/ct_simd/bad_mask.ult "mask reduction requires a mask")
        ultima_add_error_test(reject_ct_simd_bad_select examples/ct_simd/bad_select.ult "select requires a mask")
        ultima_add_error_test(reject_ct_simd_budget examples/ct_simd/budget.ult "comptime evaluation step limit exceeded")

        add_test(NAME program_ct_simd_separate COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/examples/ct_simd/separate"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/program_ct_simd_separate"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_aggregate_separate.cmake")

        ultima_add_run_test(program_ct_integer_signed8 examples/ct_integer/signed8.ult tests/expected/ct_integer_signed8.txt)
        ultima_add_run_test(program_ct_integer_unsigned8 examples/ct_integer/unsigned8.ult tests/expected/ct_integer_unsigned8.txt)
        ultima_add_run_test(program_ct_integer_bits8 examples/ct_integer/bits8.ult tests/expected/ct_integer_bits8.txt)
        ultima_add_run_test(program_ct_integer_signed16 examples/ct_integer/signed16.ult tests/expected/ct_integer_signed16.txt)
        ultima_add_run_test(program_ct_integer_unsigned16 examples/ct_integer/unsigned16.ult tests/expected/ct_integer_unsigned16.txt)
        ultima_add_run_test(program_ct_integer_bits16 examples/ct_integer/bits16.ult tests/expected/ct_integer_bits16.txt)
        ultima_add_run_test(program_ct_integer_signed32 examples/ct_integer/signed32.ult tests/expected/ct_integer_signed32.txt)
        ultima_add_run_test(program_ct_integer_unsigned32 examples/ct_integer/unsigned32.ult tests/expected/ct_integer_unsigned32.txt)
        ultima_add_run_test(program_ct_integer_bits32 examples/ct_integer/bits32.ult tests/expected/ct_integer_bits32.txt)
        ultima_add_run_test(program_ct_integer_signed64 examples/ct_integer/signed64.ult tests/expected/ct_integer_signed64.txt)
        ultima_add_run_test(program_ct_integer_unsigned64 examples/ct_integer/unsigned64.ult tests/expected/ct_integer_unsigned64.txt)
        ultima_add_run_test(program_ct_integer_bits64 examples/ct_integer/bits64.ult tests/expected/ct_integer_bits64.txt)
        ultima_add_run_test(program_ct_integer_vector_sat examples/ct_integer/vector_sat.ult tests/expected/ct_integer_vector_sat.txt)
        ultima_add_run_test(program_ct_integer_signed_vector examples/ct_integer/signed_vector.ult tests/expected/ct_integer_signed_vector.txt)
        ultima_add_run_test(program_ct_integer_rotate_mixed examples/ct_integer/rotate_mixed.ult tests/expected/ct_integer_rotate_mixed.txt)
        ultima_add_run_test(program_ct_integer_wide examples/ct_integer/wide.ult tests/expected/ct_integer_wide.txt)
        ultima_add_run_test(program_ct_integer_vector_zero examples/ct_integer/vector_zero.ult tests/expected/ct_integer_vector_zero.txt)
        ultima_add_run_test(program_ct_integer_native_match examples/ct_integer/native_match.ult tests/expected/ct_integer_native_match.txt)
        ultima_add_run_test(program_ct_integer_signed_raw examples/ct_integer/signed_raw.ult tests/expected/ct_integer_signed_raw.txt)
        ultima_add_run_test(program_ct_integer_conditional examples/ct_integer/conditional.ult tests/expected/ct_integer_conditional.txt)
        ultima_add_run_test(program_ct_integer_shadow examples/ct_integer/shadow.ult tests/expected/ct_integer_shadow.txt)
        ultima_add_run_test(program_ct_integer_explicit examples/ct_integer/explicit.ult tests/expected/ct_integer_explicit.txt)
        ultima_add_run_test(program_ct_integer_widen examples/ct_integer/widen.ult tests/expected/ct_integer_widen.txt)
        ultima_add_run_test(program_ct_integer_exhaustive8 examples/ct_integer/exhaustive8.ult tests/expected/ct_integer_exhaustive8.txt)
        ultima_add_error_test(reject_ct_integer_runtime examples/ct_integer/runtime.ult "comptime")
        ultima_add_error_test(reject_ct_integer_bad_float examples/ct_integer/bad_float.ult "bit intrinsic requires integer")
        ultima_add_error_test(reject_ct_integer_bad_sat examples/ct_integer/bad_sat.ult "identical integer operand types")
        ultima_add_error_test(reject_ct_integer_bad_rotate examples/ct_integer/bad_rotate.ult "matching lane counts")
        ultima_add_error_test(reject_ct_integer_budget examples/ct_integer/budget.ult "comptime evaluation step limit exceeded")

        add_test(NAME program_ct_integer_separate COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/examples/ct_integer/separate"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/program_ct_integer_separate"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_aggregate_separate.cmake")

        # Semantic tests also execute the compiler-side precise math evaluator.
        if(UNIX)
                foreach(test_target IN ITEMS ultima_void_semantic_test ultima_semantic_test
                        ultima_float_semantic_test ultima_text_semantic_test
                        ultima_arrays_semantic_test ultima_structs_semantic_test)
                        target_link_libraries(${test_target} PRIVATE m)
                endforeach()
        endif()

        ultima_add_run_test(program_ct_math_round32 examples/ct_math/round32.ult tests/expected/ct_math_round32.txt)
        ultima_add_run_test(program_ct_math_special32 examples/ct_math/special32.ult tests/expected/ct_math_special32.txt)
        ultima_add_run_test(program_ct_math_nan32 examples/ct_math/nan32.ult tests/expected/ct_math_nan32.txt)
        ultima_add_run_test(program_ct_math_fused32 examples/ct_math/fused32.ult tests/expected/ct_math_fused32.txt)
        ultima_add_run_test(program_ct_math_round64 examples/ct_math/round64.ult tests/expected/ct_math_round64.txt)
        ultima_add_run_test(program_ct_math_special64 examples/ct_math/special64.ult tests/expected/ct_math_special64.txt)
        ultima_add_run_test(program_ct_math_nan64 examples/ct_math/nan64.ult tests/expected/ct_math_nan64.txt)
        ultima_add_run_test(program_ct_math_fused64 examples/ct_math/fused64.ult tests/expected/ct_math_fused64.txt)
        ultima_add_run_test(program_ct_math_abs8 examples/ct_math/abs8.ult tests/expected/ct_math_abs8.txt)
        ultima_add_run_test(program_ct_math_abs16 examples/ct_math/abs16.ult tests/expected/ct_math_abs16.txt)
        ultima_add_run_test(program_ct_math_abs32 examples/ct_math/abs32.ult tests/expected/ct_math_abs32.txt)
        ultima_add_run_test(program_ct_math_abs64 examples/ct_math/abs64.ult tests/expected/ct_math_abs64.txt)
        ultima_add_run_test(program_ct_math_normalize examples/ct_math/normalize.ult tests/expected/ct_math_normalize.txt)
        ultima_add_run_test(program_ct_math_vector_round examples/ct_math/vector_round.ult tests/expected/ct_math_vector_round.txt)
        ultima_add_run_test(program_ct_math_vector_fma examples/ct_math/vector_fma.ult tests/expected/ct_math_vector_fma.txt)
        ultima_add_run_test(program_ct_math_wide examples/ct_math/wide.ult tests/expected/ct_math_wide.txt)
        ultima_add_run_test(program_ct_math_abs_vector examples/ct_math/abs_vector.ult tests/expected/ct_math_abs_vector.txt)
        ultima_add_run_test(program_ct_math_conditional examples/ct_math/conditional.ult tests/expected/ct_math_conditional.txt)
        ultima_add_run_test(program_ct_math_explicit examples/ct_math/explicit.ult tests/expected/ct_math_explicit.txt)
        ultima_add_run_test(program_ct_math_shadow examples/ct_math/shadow.ult tests/expected/ct_math_shadow.txt)
        ultima_add_run_test(program_ct_math_context examples/ct_math/context.ult tests/expected/ct_math_context.txt)
        ultima_add_error_test(reject_ct_math_runtime examples/ct_math/runtime.ult "comptime")
        ultima_add_error_test(reject_ct_math_reciprocal examples/ct_math/reciprocal.ult "math intrinsic cannot execute at compile time")
        ultima_add_error_test(reject_ct_math_rsqrt examples/ct_math/rsqrt.ult "math intrinsic cannot execute at compile time")
        ultima_add_error_test(reject_ct_math_integer examples/ct_math/integer.ult "math intrinsic requires floating-point")
        ultima_add_error_test(reject_ct_math_mismatch examples/ct_math/mismatch.ult "identical floating-point operand types")
        ultima_add_error_test(reject_ct_math_budget examples/ct_math/budget.ult "comptime evaluation step limit exceeded")

        ultima_add_run_test(program_ct_math_double_rounding examples/ct_math/double_rounding.ult tests/expected/ct_math_double_rounding.txt)
        add_test(NAME program_ct_math_separate
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/examples/ct_math/separate"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/program_ct_math_separate"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_aggregate_separate.cmake")

        ultima_add_run_test(program_ct_bitcast_raw32_0 examples/ct_bitcast/raw32_0.ult tests/expected/ct_bitcast_raw32_0.txt)
        ultima_add_run_test(program_ct_bitcast_raw32_1 examples/ct_bitcast/raw32_1.ult tests/expected/ct_bitcast_raw32_1.txt)
        ultima_add_run_test(program_ct_bitcast_raw32_2 examples/ct_bitcast/raw32_2.ult tests/expected/ct_bitcast_raw32_2.txt)
        ultima_add_run_test(program_ct_bitcast_raw32_3 examples/ct_bitcast/raw32_3.ult tests/expected/ct_bitcast_raw32_3.txt)
        ultima_add_run_test(program_ct_bitcast_raw32_4 examples/ct_bitcast/raw32_4.ult tests/expected/ct_bitcast_raw32_4.txt)
        ultima_add_run_test(program_ct_bitcast_raw32_5 examples/ct_bitcast/raw32_5.ult tests/expected/ct_bitcast_raw32_5.txt)
        ultima_add_run_test(program_ct_bitcast_raw32_6 examples/ct_bitcast/raw32_6.ult tests/expected/ct_bitcast_raw32_6.txt)
        ultima_add_run_test(program_ct_bitcast_raw32_7 examples/ct_bitcast/raw32_7.ult tests/expected/ct_bitcast_raw32_7.txt)
        ultima_add_run_test(program_ct_bitcast_raw32_8 examples/ct_bitcast/raw32_8.ult tests/expected/ct_bitcast_raw32_8.txt)
        ultima_add_run_test(program_ct_bitcast_raw64_0 examples/ct_bitcast/raw64_0.ult tests/expected/ct_bitcast_raw64_0.txt)
        ultima_add_run_test(program_ct_bitcast_raw64_1 examples/ct_bitcast/raw64_1.ult tests/expected/ct_bitcast_raw64_1.txt)
        ultima_add_run_test(program_ct_bitcast_raw64_2 examples/ct_bitcast/raw64_2.ult tests/expected/ct_bitcast_raw64_2.txt)
        ultima_add_run_test(program_ct_bitcast_raw64_3 examples/ct_bitcast/raw64_3.ult tests/expected/ct_bitcast_raw64_3.txt)
        ultima_add_run_test(program_ct_bitcast_raw64_4 examples/ct_bitcast/raw64_4.ult tests/expected/ct_bitcast_raw64_4.txt)
        ultima_add_run_test(program_ct_bitcast_raw64_5 examples/ct_bitcast/raw64_5.ult tests/expected/ct_bitcast_raw64_5.txt)
        ultima_add_run_test(program_ct_bitcast_raw64_6 examples/ct_bitcast/raw64_6.ult tests/expected/ct_bitcast_raw64_6.txt)
        ultima_add_run_test(program_ct_bitcast_raw64_7 examples/ct_bitcast/raw64_7.ult tests/expected/ct_bitcast_raw64_7.txt)
        ultima_add_run_test(program_ct_bitcast_raw64_8 examples/ct_bitcast/raw64_8.ult tests/expected/ct_bitcast_raw64_8.txt)
        ultima_add_run_test(program_ct_bitcast_vector examples/ct_bitcast/vector.ult tests/expected/ct_bitcast_vector.txt)
        ultima_add_run_test(program_ct_bitcast_reshape examples/ct_bitcast/reshape.ult tests/expected/ct_bitcast_reshape.txt)
        ultima_add_run_test(program_ct_bitcast_scalar_vector examples/ct_bitcast/scalar_vector.ult tests/expected/ct_bitcast_scalar_vector.txt)
        ultima_add_run_test(program_ct_bitcast_wide examples/ct_bitcast/wide.ult tests/expected/ct_bitcast_wide.txt)
        ultima_add_run_test(program_ct_bitcast_function examples/ct_bitcast/function.ult tests/expected/ct_bitcast_function.txt)
        ultima_add_run_test(program_ct_bitcast_sign_ops examples/ct_bitcast/sign_ops.ult tests/expected/ct_bitcast_sign_ops.txt)
        ultima_add_run_test(program_ct_bitcast_explicit examples/ct_bitcast/explicit.ult tests/expected/ct_bitcast_explicit.txt)
        ultima_add_run_test(program_ct_bitcast_aggregate examples/ct_bitcast/aggregate.ult tests/expected/ct_bitcast_aggregate.txt)
        ultima_add_run_test(program_ct_bitcast_conditional examples/ct_bitcast/conditional.ult tests/expected/ct_bitcast_conditional.txt)
        ultima_add_error_test(reject_ct_bitcast_runtime examples/ct_bitcast/runtime.ult "comptime")
        ultima_add_error_test(reject_ct_bitcast_width examples/ct_bitcast/width.ult "bitcast requires equal total bit widths")
        ultima_add_error_test(reject_ct_bitcast_mask examples/ct_bitcast/mask.ult "bitcast source must be a numeric scalar or vector")
        ultima_add_error_test(reject_ct_bitcast_budget examples/ct_bitcast/budget.ult "comptime evaluation step limit exceeded")
        add_test(NAME program_ct_bitcast_separate
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/examples/ct_bitcast/separate"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/program_ct_bitcast_separate"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_aggregate_separate.cmake")

        if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64|x64)$")
          ultima_add_run_test(program_asm_immediate_literal examples/asm_immediate/literal.ult tests/expected/asm_immediate_literal.txt)
          ultima_add_run_test(program_asm_immediate_computed examples/asm_immediate/computed.ult tests/expected/asm_immediate_computed.txt)
          ultima_add_run_test(program_asm_immediate_narrow examples/asm_immediate/narrow.ult tests/expected/asm_immediate_narrow.txt)
          ultima_add_run_test(program_asm_immediate_wide examples/asm_immediate/wide.ult tests/expected/asm_immediate_wide.txt)
          ultima_add_run_test(program_asm_immediate_local_const examples/asm_immediate/local_const.ult tests/expected/asm_immediate_local_const.txt)
          ultima_add_run_test(program_asm_immediate_layout examples/asm_immediate/layout.ult tests/expected/asm_immediate_layout.txt)
          ultima_add_run_test(program_asm_immediate_aggregate examples/asm_immediate/aggregate.ult tests/expected/asm_immediate_aggregate.txt)
          ultima_add_run_test(program_asm_immediate_void examples/asm_immediate/void.ult tests/expected/asm_immediate_void.txt)
          ultima_add_run_test(program_asm_immediate_outputs examples/asm_immediate/outputs.ult tests/expected/asm_immediate_outputs.txt)
          ultima_add_run_test(program_asm_immediate_tied_outputs examples/asm_immediate/tied_outputs.ult tests/expected/asm_immediate_tied_outputs.txt)
          ultima_add_run_test(program_asm_immediate_shuffle examples/asm_immediate/shuffle.ult tests/expected/asm_immediate_shuffle.txt)
          ultima_add_run_test(program_asm_immediate_wide_shuffle examples/asm_immediate/wide_shuffle.ult tests/expected/asm_immediate_wide_shuffle.txt)
          ultima_add_run_test(program_asm_immediate_clobber examples/asm_immediate/clobber.ult tests/expected/asm_immediate_clobber.txt)
          ultima_add_run_test(program_asm_immediate_explicit examples/asm_immediate/explicit.ult tests/expected/asm_immediate_explicit.txt)
          ultima_add_run_test(program_asm_immediate_eval_order examples/asm_immediate/eval_order.ult tests/expected/asm_immediate_eval_order.txt)
          ultima_add_error_test(reject_asm_immediate_parameter examples/asm_immediate/parameter.ult "comptime currently requires constant expressions or scalar frame locals")
          ultima_add_error_test(reject_asm_immediate_local examples/asm_immediate/local.ult "comptime currently requires constant expressions or scalar frame locals")
          ultima_add_error_test(reject_asm_immediate_global examples/asm_immediate/global.ult "comptime currently requires constant expressions or scalar frame locals")
          ultima_add_error_test(reject_asm_immediate_call examples/asm_immediate/call.ult "comptime currently requires constant expressions or scalar frame locals")
          ultima_add_error_test(reject_asm_immediate_float examples/asm_immediate/float.ult "asm i constraint requires a compile-time integer scalar")
          ultima_add_error_test(reject_asm_immediate_vector examples/asm_immediate/vector.ult "asm i constraint requires a compile-time integer scalar")
          ultima_add_error_test(reject_asm_immediate_pointer examples/asm_immediate/pointer.ult "asm i constraint requires a compile-time integer scalar")
          ultima_add_error_test(reject_asm_immediate_null examples/asm_immediate/null.ult "asm i constraint requires a compile-time integer scalar")
          ultima_add_error_test(reject_asm_immediate_output examples/asm_immediate/output.ult "unsupported asm constraint")
          ultima_add_error_test(reject_asm_immediate_output_multi examples/asm_immediate/output_multi.ult "unsupported asm constraint")
          ultima_add_error_test(reject_asm_immediate_clobber_i examples/asm_immediate/clobber_i.ult "unsupported asm constraint")
          ultima_add_error_test(reject_asm_immediate_missing examples/asm_immediate/missing.ult "asm constraint/input count mismatch")
          ultima_add_error_test(reject_asm_immediate_extra examples/asm_immediate/extra.ult "asm constraint/input count mismatch")
          ultima_add_error_test(reject_asm_immediate_zero_div examples/asm_immediate/zero_div.ult "division by zero")
          ultima_add_error_test(reject_asm_immediate_comptime examples/asm_immediate/comptime.ult "inline assembly cannot execute at compile time")
          add_test(NAME program_asm_immediate_separate COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/examples/asm_immediate/separate"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/program_asm_immediate_separate"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_aggregate_separate.cmake")
          if(ULTIMA_TEST_OBJDUMP)
            add_test(NAME asm_immediate_instructions COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/asm_immediate/instructions.ult"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/asm_immediate_instructions"
                "-DOBJDUMP=${ULTIMA_TEST_OBJDUMP}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_asm_immediate_instructions.cmake")
          endif()
          ultima_add_run_test(program_asm_pure_volatile_unused examples/asm_pure/volatile_unused.ult tests/expected/asm_pure_volatile_unused.txt)
          ultima_add_error_test(reject_asm_pure_mixed_memory examples/asm_pure/mixed_memory.ult "@pure asm does not support memory operands")
          ultima_add_run_test(program_asm_naked_constant examples/asm_naked/constant.ult tests/expected/asm_naked_constant.txt)
          ultima_add_run_test(program_asm_naked_native_abi examples/asm_naked/native_abi.ult tests/expected/asm_naked_native_abi.txt)
          ultima_add_run_test(program_asm_naked_float32 examples/asm_naked/float32.ult tests/expected/asm_naked_float32.txt)
          ultima_add_run_test(program_asm_naked_float64 examples/asm_naked/float64.ult tests/expected/asm_naked_float64.txt)
          ultima_add_run_test(program_asm_naked_pointer examples/asm_naked/pointer.ult tests/expected/asm_naked_pointer.txt)
          ultima_add_run_test(program_asm_naked_void_store examples/asm_naked/void_store.ult tests/expected/asm_naked_void_store.txt)
          ultima_add_run_test(program_asm_naked_stack examples/asm_naked/stack.ult tests/expected/asm_naked_stack.txt)
          ultima_add_run_test(program_asm_naked_branch examples/asm_naked/branch.ult tests/expected/asm_naked_branch.txt)
          ultima_add_run_test(program_asm_naked_callback examples/asm_naked/callback.ult tests/expected/asm_naked_callback.txt)
          ultima_add_run_test(program_asm_naked_prefix examples/asm_naked/prefix.ult tests/expected/asm_naked_prefix.txt)
          ultima_add_run_test(program_asm_naked_prototype examples/asm_naked/prototype.ult tests/expected/asm_naked_prototype.txt)
          ultima_add_run_test(program_asm_naked_cpu examples/asm_naked/cpu.ult tests/expected/asm_naked_cpu.txt)
          ultima_add_run_test(program_asm_naked_signed examples/asm_naked/signed.ult tests/expected/asm_naked_signed.txt)
          ultima_add_run_test(program_asm_naked_stack_argument examples/asm_naked/stack_argument.ult tests/expected/asm_naked_stack_argument.txt)
          ultima_add_error_test(reject_asm_naked_ordinary_body examples/asm_naked/ordinary_body.ult "@naked requires exactly one native assembly block")
          ultima_add_error_test(reject_asm_naked_second_block examples/asm_naked/second_block.ult "@naked requires exactly one native assembly block")
          ultima_add_error_test(reject_asm_naked_extra_statement examples/asm_naked/extra_statement.ult "@naked requires exactly one native assembly block")
          ultima_add_error_test(reject_asm_naked_pure examples/asm_naked/pure.ult "@naked requires exactly one native assembly block")
          ultima_add_error_test(reject_asm_naked_string examples/asm_naked/string.ult "@naked requires exactly one native assembly block")
          ultima_add_error_test(reject_asm_naked_output examples/asm_naked/output.ult "@naked assembly cannot declare operands or clobbers")
          ultima_add_error_test(reject_asm_naked_input examples/asm_naked/input.ult "@naked assembly cannot declare operands or clobbers")
          ultima_add_error_test(reject_asm_naked_clobber examples/asm_naked/clobber.ult "@naked assembly cannot declare operands or clobbers")
          ultima_add_error_test(reject_asm_naked_prototype examples/asm_naked/bad_prototype.ult "@naked requires a function definition")
          ultima_add_error_test(reject_asm_naked_external examples/asm_naked/external.ult "@naked requires a function definition")
          ultima_add_error_test(reject_asm_naked_main examples/asm_naked/main.ult "@naked cannot annotate main")
          ultima_add_error_test(reject_asm_naked_expression examples/asm_naked/expression.ult "@naked cannot be combined with @expression")
          ultima_add_error_test(reject_asm_naked_duplicate examples/asm_naked/duplicate.ult "Duplicate @naked attribute")
          ultima_add_error_test(reject_asm_naked_method examples/asm_naked/method.ult "@naked requires a file-scope function")
          ultima_add_error_test(reject_asm_naked_callback_attribute examples/asm_naked/callback_attribute.ult "@naked requires a function definition")
          ultima_add_error_test(reject_asm_naked_narrow_return examples/asm_naked/narrow_return.ult "@naked requires 32- or 64-bit scalar or raw pointer ABI types")
          ultima_add_error_test(reject_asm_naked_narrow_param examples/asm_naked/narrow_param.ult "@naked requires 32- or 64-bit scalar or raw pointer ABI types")
          ultima_add_error_test(reject_asm_naked_vector examples/asm_naked/vector.ult "@naked requires 32- or 64-bit scalar or raw pointer ABI types")
          ultima_add_error_test(reject_asm_naked_aggregate examples/asm_naked/aggregate.ult "@naked requires 32- or 64-bit scalar or raw pointer ABI types")
          ultima_add_error_test(reject_asm_naked_borrowed examples/asm_naked/borrowed.ult "@naked requires 32- or 64-bit scalar or raw pointer ABI types")
          ultima_add_error_test(reject_asm_naked_ct examples/asm_naked/ct.ult "@naked functions cannot execute at compile time")
          ultima_add_error_test(reject_asm_naked_nodiscard examples/asm_naked/nodiscard.ult "nodiscard")
          add_test(NAME program_asm_naked_separate COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/examples/asm_naked/separate"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/program_asm_naked_separate"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_aggregate_separate.cmake")
          if(ULTIMA_TEST_OBJDUMP)
            add_test(NAME asm_naked_instructions COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/asm_naked/instructions.ult"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/asm_naked_instructions"
                "-DOBJDUMP=${ULTIMA_TEST_OBJDUMP}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_asm_naked_instructions.cmake")
          endif()
          ultima_add_run_test(program_asm_block_inactive_file examples/asm_block/inactive_file.ult tests/expected/asm_block_inactive_file.txt)
          ultima_add_error_test(reject_asm_block_dollar_outside examples/asm_block/dollar_outside.ult "Unexpected character")
          ultima_add_run_test(program_asm_block_wide examples/asm_block/wide.ult tests/expected/asm_block_wide.txt)
          ultima_add_run_test(program_asm_block_fixed_mask examples/asm_block/fixed_mask.ult tests/expected/asm_block_fixed_mask.txt)
          ultima_add_run_test(program_asm_block_fixed examples/asm_block/fixed.ult tests/expected/asm_block_fixed.txt)
          ultima_add_run_test(program_asm_block_fixed_input examples/asm_block/fixed_input.ult tests/expected/asm_block_fixed_input.txt)
          ultima_add_run_test(program_asm_block_named examples/asm_block/named.ult tests/expected/asm_block_named.txt)
          ultima_add_run_test(program_asm_block_tied examples/asm_block/tied.ult tests/expected/asm_block_tied.txt)
          ultima_add_run_test(program_asm_block_fixed_tied examples/asm_block/fixed_tied.ult tests/expected/asm_block_fixed_tied.txt)
          ultima_add_run_test(program_asm_block_multi_tied examples/asm_block/multi_tied.ult tests/expected/asm_block_multi_tied.txt)
          ultima_add_run_test(program_asm_block_clobber examples/asm_block/clobber.ult tests/expected/asm_block_clobber.txt)
          ultima_add_run_test(program_asm_block_no_output examples/asm_block/no_output.ult tests/expected/asm_block_no_output.txt)
          ultima_add_run_test(program_asm_block_memory_input examples/asm_block/memory_input.ult tests/expected/asm_block_memory_input.txt)
          ultima_add_run_test(program_asm_block_memory_output examples/asm_block/memory_output.ult tests/expected/asm_block_memory_output.txt)
          ultima_add_run_test(program_asm_block_readwrite examples/asm_block/readwrite.ult tests/expected/asm_block_readwrite.txt)
          ultima_add_run_test(program_asm_block_mixed examples/asm_block/mixed.ult tests/expected/asm_block_mixed.txt)
          ultima_add_run_test(program_asm_block_simd examples/asm_block/simd.ult tests/expected/asm_block_simd.txt)
          ultima_add_run_test(program_asm_block_mask examples/asm_block/mask.ult tests/expected/asm_block_mask.txt)
          ultima_add_run_test(program_asm_block_hex_and_newlines examples/asm_block/hex_and_newlines.ult tests/expected/asm_block_hex_and_newlines.txt)
          ultima_add_run_test(program_asm_block_place examples/asm_block/place.ult tests/expected/asm_block_place.txt)
          ultima_add_run_test(program_asm_block_evaluation_order examples/asm_block/evaluation_order.ult tests/expected/asm_block_evaluation_order.txt)
          ultima_add_run_test(program_asm_block_conditional examples/asm_block/conditional.ult tests/expected/asm_block_conditional.txt)
          ultima_add_run_test(program_asm_block_expression_function examples/asm_block/expression_function.ult tests/expected/asm_block_expression_function.txt)
          ultima_add_run_test(program_asm_block_class_binding examples/asm_block/class_binding.ult tests/expected/asm_block_class_binding.txt)
          ultima_add_error_test(reject_asm_block_missing_binding examples/asm_block/missing_binding.ult "Unknown named assembly operand")
          ultima_add_error_test(reject_asm_block_positional examples/asm_block/positional.ult "Expected named assembly operand after '$'")
          ultima_add_error_test(reject_asm_block_duplicate examples/asm_block/duplicate.ult "Duplicate or invalid tied assembly binding")
          ultima_add_error_test(reject_asm_block_duplicate_input examples/asm_block/duplicate_input.ult "Duplicate or invalid tied assembly binding")
          ultima_add_error_test(reject_asm_block_duplicate_tie examples/asm_block/duplicate_tie.ult "Duplicate or invalid tied assembly binding")
          ultima_add_error_test(reject_asm_block_memory_tie examples/asm_block/memory_tie.ult "Duplicate or invalid tied assembly binding")
          ultima_add_error_test(reject_asm_block_clause_order examples/asm_block/clause_order.ult "Assembly clauses must appear once")
          ultima_add_error_test(reject_asm_block_empty_clause examples/asm_block/empty_clause.ult "Empty assembly operand clause")
          ultima_add_error_test(reject_asm_block_empty examples/asm_block/empty.ult "Empty assembly block")
          ultima_add_error_test(reject_asm_block_invalid_reg examples/asm_block/invalid_reg.ult "unsupported asm register constraint")
          ultima_add_error_test(reject_asm_block_overlap examples/asm_block/overlap.ult "overlapping asm fixed register or clobber")
          ultima_add_error_test(reject_asm_block_bad_width examples/asm_block/bad_width.ult "asm fixed register width mismatch")
          ultima_add_error_test(reject_asm_block_pure_memory examples/asm_block/pure_memory.ult "@pure asm does not support memory operands")
          ultima_add_error_test(reject_asm_block_pure_void examples/asm_block/pure_void.ult "@pure asm requires at least one register output")
          ultima_add_error_test(reject_asm_block_runtime_immediate examples/asm_block/runtime_immediate.ult "comptime")
          ultima_add_error_test(reject_asm_block_constant_output examples/asm_block/constant_output.ult "constant")
          ultima_add_error_test(reject_asm_block_non_place examples/asm_block/non_place.ult "expected assignable variable")
          ultima_add_error_test(reject_asm_block_comptime examples/asm_block/comptime.ult "inline assembly cannot execute at compile time")
          ultima_add_error_test(reject_asm_block_missing_semi examples/asm_block/missing_semi.ult "Expected ';' after assembly block")
          ultima_add_error_test(reject_asm_block_immediate_output examples/asm_block/immediate_output.ult "Assembly immediate cannot be an output")
          ultima_add_error_test(reject_asm_block_readwrite_reg examples/asm_block/readwrite_reg.ult "Assembly +m requires a memory output")
          ultima_add_error_test(reject_asm_block_mask_feature examples/asm_block/mask_feature.ult "asm mask registers require AVX512F")
          ultima_add_error_test(reject_asm_block_too_many examples/asm_block/too_many.ult "at most eight outputs")
          if(ULTIMA_TEST_OBJDUMP)
            add_test(NAME asm_block_instructions COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/asm_block/instructions.ult"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/asm_block_instructions"
                "-DOBJDUMP=${ULTIMA_TEST_OBJDUMP}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_asm_block_instructions.cmake")
          endif()
          add_test(NAME program_asm_block_separate COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/examples/asm_block/separate"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/program_asm_block_separate"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_aggregate_separate.cmake")
          add_test(NAME asm_block_header_cache COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/asm_block_header_cache"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_asm_block_cache.cmake")
          add_test(NAME program_asm_mask_separate COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/examples/asm_mask/separate"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/program_asm_mask_separate"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_aggregate_separate.cmake")
          ultima_add_run_test(program_asm_mask_lanes2 examples/asm_mask/lanes2.ult tests/expected/asm_mask_lanes2.txt)
          ultima_add_run_test(program_asm_mask_lanes4 examples/asm_mask/lanes4.ult tests/expected/asm_mask_lanes4.txt)
          ultima_add_run_test(program_asm_mask_lanes8 examples/asm_mask/lanes8.ult tests/expected/asm_mask_lanes8.txt)
          ultima_add_run_test(program_asm_mask_lanes16 examples/asm_mask/lanes16.ult tests/expected/asm_mask_lanes16.txt)
          ultima_add_run_test(program_asm_mask_lanes32 examples/asm_mask/lanes32.ult tests/expected/asm_mask_lanes32.txt)
          ultima_add_run_test(program_asm_mask_lanes64 examples/asm_mask/lanes64.ult tests/expected/asm_mask_lanes64.txt)
          ultima_add_run_test(program_asm_mask_packing examples/asm_mask/packing.ult tests/expected/asm_mask_packing.txt)
          ultima_add_run_test(program_asm_mask_unpacking examples/asm_mask/unpacking.ult tests/expected/asm_mask_unpacking.txt)
          ultima_add_run_test(program_asm_mask_fixed examples/asm_mask/fixed.ult tests/expected/asm_mask_fixed.txt)
          ultima_add_run_test(program_asm_mask_tied examples/asm_mask/tied.ult tests/expected/asm_mask_tied.txt)
          ultima_add_run_test(program_asm_mask_early examples/asm_mask/early.ult tests/expected/asm_mask_early.txt)
          ultima_add_run_test(program_asm_mask_clobber examples/asm_mask/clobber.ult tests/expected/asm_mask_clobber.txt)
          ultima_add_run_test(program_asm_mask_multi examples/asm_mask/multi.ult tests/expected/asm_mask_multi.txt)
          ultima_add_run_test(program_asm_mask_multi_memory examples/asm_mask/multi_memory.ult tests/expected/asm_mask_multi_memory.txt)
          ultima_add_run_test(program_asm_mask_predicated examples/asm_mask/predicated.ult tests/expected/asm_mask_predicated.txt)
          ultima_add_run_test(program_asm_mask_merge examples/asm_mask/merge.ult tests/expected/asm_mask_merge.txt)
          ultima_add_error_test(reject_asm_mask_disabled examples/asm_mask/disabled.ult "asm mask registers require AVX512F")
          ultima_add_error_test(reject_asm_mask_bw_disabled examples/asm_mask/bw_disabled.ult "mask registers require AVX512BW")
          ultima_add_error_test(reject_asm_mask_bw_override examples/asm_mask/bw_override.ult "mask registers require AVX512BW")
          ultima_add_error_test(reject_asm_mask_f_override examples/asm_mask/f_override.ult "asm mask registers require AVX512F")
          ultima_add_error_test(reject_asm_mask_bad_operand examples/asm_mask/bad_operand.ult "asm k constraint requires a mask operand")
          ultima_add_error_test(reject_asm_mask_bad_input examples/asm_mask/bad_input.ult "asm k constraint requires a mask operand")
          ultima_add_error_test(reject_asm_mask_bad_register examples/asm_mask/bad_register.ult "unsupported asm register constraint")
          ultima_add_error_test(reject_asm_mask_overlap examples/asm_mask/overlap.ult "overlapping asm fixed register or clobber")
          ultima_add_error_test(reject_asm_mask_fixed_disabled examples/asm_mask/fixed_disabled.ult "asm mask registers require AVX512F")
          ultima_add_error_test(reject_asm_mask_clobber_disabled examples/asm_mask/clobber_disabled.ult "asm mask registers require AVX512F")
          ultima_add_error_test(reject_asm_mask_tied_mismatch examples/asm_mask/tied_mismatch.ult "asm tied input must match")
          ultima_add_error_test(reject_asm_mask_memory_output examples/asm_mask/memory_output.ult "asm memory outputs do not support masks")
          ultima_add_error_test(reject_asm_mask_comptime examples/asm_mask/comptime.ult "inline assembly cannot execute at compile time")
          add_test(NAME asm_mask_profile_v4 COMMAND ${CMAKE_COMMAND}
            "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
            "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/asm_mask/global.ult"
            "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/asm_mask_profile_v4"
            "-DFLAGS=--cpu;x86-64-v4" "-DFAIL="
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_asm_mask_profile.cmake")
          add_test(NAME asm_mask_flags COMMAND ${CMAKE_COMMAND}
            "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
            "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/asm_mask/global.ult"
            "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/asm_mask_flags"
            "-DFLAGS=--features;+avx512f,+avx512bw" "-DFAIL="
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_asm_mask_profile.cmake")
          add_test(NAME asm_mask_v4_disable_bw COMMAND ${CMAKE_COMMAND}
            "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
            "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/asm_mask/global.ult"
            "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/asm_mask_v4_disable_bw"
            "-DFLAGS=--cpu;x86-64-v4;--features;-avx512bw" "-DFAIL=AVX512BW"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_asm_mask_profile.cmake")
          add_test(NAME asm_mask_v4_disable_f COMMAND ${CMAKE_COMMAND}
            "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
            "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/asm_mask/global.ult"
            "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/asm_mask_v4_disable_f"
            "-DFLAGS=--cpu;x86-64-v4;--features;-avx512f" "-DFAIL=AVX512F"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_asm_mask_profile.cmake")
          if(ULTIMA_TEST_OBJDUMP)
            add_test(NAME asm_mask_instructions COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/asm_mask/instructions.ult"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/asm_mask_instructions"
                "-DOBJDUMP=${ULTIMA_TEST_OBJDUMP}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_asm_mask_instructions.cmake")
          endif()
          ultima_add_run_test(program_asm_pure_scalar examples/asm_pure/scalar.ult tests/expected/asm_pure_scalar.txt)
          ultima_add_run_test(program_asm_pure_immediate examples/asm_pure/immediate.ult tests/expected/asm_pure_immediate.txt)
          ultima_add_run_test(program_asm_pure_multi examples/asm_pure/multi.ult tests/expected/asm_pure_multi.txt)
          ultima_add_run_test(program_asm_pure_fixed examples/asm_pure/fixed.ult tests/expected/asm_pure_fixed.txt)
          ultima_add_run_test(program_asm_pure_early_clobber examples/asm_pure/early_clobber.ult tests/expected/asm_pure_early_clobber.txt)
          ultima_add_run_test(program_asm_pure_clobber examples/asm_pure/clobber.ult tests/expected/asm_pure_clobber.txt)
          ultima_add_run_test(program_asm_pure_simd examples/asm_pure/simd.ult tests/expected/asm_pure_simd.txt)
          ultima_add_run_test(program_asm_pure_precedence examples/asm_pure/precedence.ult tests/expected/asm_pure_precedence.txt)
          ultima_add_run_test(program_asm_pure_wide examples/asm_pure/wide.ult tests/expected/asm_pure_wide.txt)
          ultima_add_run_test(program_asm_pure_input_order examples/asm_pure/input_order.ult tests/expected/asm_pure_input_order.txt)
          ultima_add_run_test(program_asm_pure_destination_order examples/asm_pure/destination_order.ult tests/expected/asm_pure_destination_order.txt)
          ultima_add_run_test(program_asm_pure_alias examples/asm_pure/alias.ult tests/expected/asm_pure_alias.txt)
          ultima_add_run_test(program_asm_pure_contextual examples/asm_pure/contextual.ult tests/expected/asm_pure_contextual.txt)
          ultima_add_run_test(program_asm_pure_volatile_unchanged examples/asm_pure/volatile_unchanged.ult tests/expected/asm_pure_volatile_unchanged.txt)
          ultima_add_error_test(reject_asm_pure_void examples/asm_pure/void.ult "@pure asm requires at least one register output")
          ultima_add_error_test(reject_asm_pure_memory_input examples/asm_pure/memory_input.ult "@pure asm does not support memory operands")
          ultima_add_error_test(reject_asm_pure_memory_output examples/asm_pure/memory_output.ult "@pure asm does not support memory operands")
          ultima_add_error_test(reject_asm_pure_memory_readwrite examples/asm_pure/memory_readwrite.ult "@pure asm does not support memory operands")
          ultima_add_error_test(reject_asm_pure_pointer examples/asm_pure/pointer.ult "@pure asm does not support pointer inputs")
          ultima_add_error_test(reject_asm_pure_null examples/asm_pure/null.ult "@pure asm does not support pointer inputs")
          ultima_add_error_test(reject_asm_pure_nodiscard examples/asm_pure/nodiscard.ult "cannot discard result of @nodiscard function")
          ultima_add_error_test(reject_asm_pure_comptime examples/asm_pure/comptime.ult "inline assembly cannot execute at compile time")
          ultima_add_error_test(reject_asm_pure_comptime_outputs examples/asm_pure/comptime_outputs.ult "inline assembly cannot execute at compile time")
          ultima_add_error_test(reject_asm_pure_ordinary_function examples/asm_pure/ordinary_function.ult "@pure requires asm or asm_outputs")
          ultima_add_error_test(reject_asm_pure_function_attribute examples/asm_pure/function_attribute.ult "Unknown function attribute")
          ultima_add_error_test(reject_asm_pure_wide_disabled examples/asm_pure/wide_disabled.ult "asm 256-bit registers require")
          add_test(NAME program_asm_pure_separate COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/examples/asm_pure/separate"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/program_asm_pure_separate"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_aggregate_separate.cmake")
          if(ULTIMA_TEST_OBJDUMP)
            add_test(NAME asm_pure_instructions COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/asm_pure/instructions.ult"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/asm_pure_instructions"
                "-DOBJDUMP=${ULTIMA_TEST_OBJDUMP}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_asm_pure_instructions.cmake")
          endif()
          ultima_add_run_test(program_asm_memory_persistent examples/asm_memory/persistent.ult tests/expected/asm_memory_persistent.txt)
          ultima_add_run_test(program_asm_memory_local examples/asm_memory/local.ult tests/expected/asm_memory_local.txt)
          ultima_add_run_test(program_asm_memory_dereference examples/asm_memory/dereference.ult tests/expected/asm_memory_dereference.txt)
          ultima_add_run_test(program_asm_memory_field examples/asm_memory/field.ult tests/expected/asm_memory_field.txt)
          ultima_add_run_test(program_asm_memory_array examples/asm_memory/array.ult tests/expected/asm_memory_array.txt)
          ultima_add_run_test(program_asm_memory_global examples/asm_memory/global.ult tests/expected/asm_memory_global.txt)
          ultima_add_run_test(program_asm_memory_store examples/asm_memory/store.ult tests/expected/asm_memory_store.txt)
          ultima_add_run_test(program_asm_memory_readwrite examples/asm_memory/readwrite.ult tests/expected/asm_memory_readwrite.txt)
          ultima_add_run_test(program_asm_memory_mixed examples/asm_memory/mixed.ult tests/expected/asm_memory_mixed.txt)
          ultima_add_run_test(program_asm_memory_mixed_reverse examples/asm_memory/mixed_reverse.ult tests/expected/asm_memory_mixed_reverse.txt)
          ultima_add_run_test(program_asm_memory_multiple_readwrite examples/asm_memory/multiple_readwrite.ult tests/expected/asm_memory_multiple_readwrite.txt)
          ultima_add_run_test(program_asm_memory_mixed_tied examples/asm_memory/mixed_tied.ult tests/expected/asm_memory_mixed_tied.txt)
          ultima_add_run_test(program_asm_memory_multiple_reg examples/asm_memory/multiple_reg.ult tests/expected/asm_memory_multiple_reg.txt)
          ultima_add_run_test(program_asm_memory_simd examples/asm_memory/simd.ult tests/expected/asm_memory_simd.txt)
          ultima_add_run_test(program_asm_memory_simd_store examples/asm_memory/simd_store.ult tests/expected/asm_memory_simd_store.txt)
          ultima_add_run_test(program_asm_memory_wide examples/asm_memory/wide.ult tests/expected/asm_memory_wide.txt)
          ultima_add_run_test(program_asm_memory_order examples/asm_memory/order.ult tests/expected/asm_memory_order.txt)
          ultima_add_run_test(program_asm_memory_void_read examples/asm_memory/void_read.ult tests/expected/asm_memory_void_read.txt)
          ultima_add_run_test(program_asm_memory_narrow examples/asm_memory/narrow.ult tests/expected/asm_memory_narrow.txt)
          ultima_add_run_test(program_asm_memory_unaligned examples/asm_memory/unaligned.ult tests/expected/asm_memory_unaligned.txt)
          ultima_add_error_test(reject_asm_memory_rvalue examples/asm_memory/rvalue.ult "m requires an addressable place")
          ultima_add_error_test(reject_asm_memory_constant examples/asm_memory/constant.ult "asm m cannot address constant storage")
          ultima_add_error_test(reject_asm_memory_constant_lane examples/asm_memory/constant_lane.ult "asm m cannot address constant storage")
          ultima_add_error_test(reject_asm_memory_array_whole examples/asm_memory/array_whole.ult "asm m requires a numeric scalar")
          ultima_add_error_test(reject_asm_memory_pointer examples/asm_memory/pointer.ult "asm m requires a numeric scalar")
          ultima_add_error_test(reject_asm_memory_mask examples/asm_memory/mask.ult "asm m requires a numeric scalar")
          ultima_add_error_test(reject_asm_memory_single_output examples/asm_memory/single_output.ult "asm memory outputs require asm_outputs")
          ultima_add_error_test(reject_asm_memory_tied_memory examples/asm_memory/tied_memory.ult "asm tied input must match")
          ultima_add_error_test(reject_asm_memory_late_output examples/asm_memory/late_output.ult "unsupported asm constraint")
          ultima_add_error_test(reject_asm_memory_const_dest examples/asm_memory/const_dest.ult "constant has no address")
          ultima_add_error_test(reject_asm_memory_nonmemory_plus examples/asm_memory/nonmemory_plus.ult "asm requires one output constraint first")
          if(ULTIMA_TEST_OBJDUMP)
            add_test(NAME asm_memory_instructions COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/asm_memory/instructions.ult"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/asm_memory_instructions"
                "-DOBJDUMP=${ULTIMA_TEST_OBJDUMP}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_asm_memory_instructions.cmake")
          endif()
          ultima_add_run_test(program_asm_wide_add8 examples/asm_wide/add8.ult tests/expected/asm_wide_add8.txt)
          ultima_add_run_test(program_asm_wide_add8_fixed examples/asm_wide/add8_fixed.ult tests/expected/asm_wide_add8_fixed.txt)
          ultima_add_run_test(program_asm_wide_add16 examples/asm_wide/add16.ult tests/expected/asm_wide_add16.txt)
          ultima_add_run_test(program_asm_wide_add16_fixed examples/asm_wide/add16_fixed.ult tests/expected/asm_wide_add16_fixed.txt)
          ultima_add_run_test(program_asm_wide_integer examples/asm_wide/integer.ult tests/expected/asm_wide_integer.txt)
          ultima_add_run_test(program_asm_wide_clobber examples/asm_wide/clobber.ult tests/expected/asm_wide_clobber.txt)
          ultima_add_run_test(program_asm_wide_mixed examples/asm_wide/mixed.ult tests/expected/asm_wide_mixed.txt)
          ultima_add_run_test(program_asm_wide_independent examples/asm_wide/independent.ult tests/expected/asm_wide_independent.txt)
          ultima_add_error_test(reject_asm_wide_wide_input examples/asm_wide/wide_input.ult "asm 256-bit registers require AVX enabled")
          ultima_add_error_test(reject_asm_wide_zmm_without_f examples/asm_wide/zmm_without_f.ult "asm 512-bit registers require AVX512F enabled")
          ultima_add_error_test(reject_asm_wide_disabled_avx examples/asm_wide/disabled_avx.ult "asm 256-bit registers require AVX enabled")
          ultima_add_error_test(reject_asm_wide_disabled_f examples/asm_wide/disabled_f.ult "asm 512-bit registers require AVX512F enabled")
          ultima_add_error_test(reject_asm_wide_disabled_fma examples/asm_wide/disabled_fma.ult "asm 512-bit registers require AVX512F enabled")
          ultima_add_error_test(reject_asm_wide_disabled_f16c examples/asm_wide/disabled_f16c.ult "asm 512-bit registers require AVX512F enabled")
          ultima_add_error_test(reject_asm_wide_fixed_width examples/asm_wide/fixed_width.ult "asm fixed register width mismatch")
          ultima_add_error_test(reject_asm_wide_fixed_width2 examples/asm_wide/fixed_width2.ult "asm fixed register width mismatch")
          ultima_add_error_test(reject_asm_wide_alias examples/asm_wide/alias.ult "overlapping asm fixed register or clobber")
          ultima_add_error_test(reject_asm_wide_alias2 examples/asm_wide/alias2.ult "overlapping asm fixed register or clobber")
          ultima_add_error_test(reject_asm_wide_output_alias examples/asm_wide/output_alias.ult "overlapping asm fixed register or clobber")
          ultima_add_error_test(reject_asm_wide_clobber_disabled examples/asm_wide/clobber_disabled.ult "asm 256-bit registers require AVX enabled")
          ultima_add_error_test(reject_asm_wide_high_register examples/asm_wide/high_register.ult "unsupported asm register constraint")
          ultima_add_error_test(reject_asm_wide_wrong_tied examples/asm_wide/wrong_tied.ult "asm tied input must match")
          ultima_add_error_test(reject_asm_wide_wide_mask examples/asm_wide/wide_mask.ult "asm x constraint requires")
          ultima_add_error_test(reject_asm_wide_no_feature_output examples/asm_wide/no_feature_output.ult "asm 256-bit registers require AVX enabled")
          add_test(NAME asm_wide_profile_v3 COMMAND ${CMAKE_COMMAND}
            "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
            "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/asm_wide/global_ymm.ult"
            "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/asm_wide_profile_v3"
            "-DFLAGS=--cpu;x86-64-v3" "-DFAIL=OFF"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_asm_wide_profile.cmake")
          add_test(NAME asm_wide_profile_v4 COMMAND ${CMAKE_COMMAND}
            "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
            "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/asm_wide/global_zmm.ult"
            "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/asm_wide_profile_v4"
            "-DFLAGS=--cpu;x86-64-v4" "-DFAIL=OFF"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_asm_wide_profile.cmake")
          add_test(NAME asm_wide_flag_avx COMMAND ${CMAKE_COMMAND}
            "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
            "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/asm_wide/global_ymm.ult"
            "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/asm_wide_flag_avx"
            "-DFLAGS=--features;+avx" "-DFAIL=OFF"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_asm_wide_profile.cmake")
          add_test(NAME asm_wide_flag_f COMMAND ${CMAKE_COMMAND}
            "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
            "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/asm_wide/global_zmm.ult"
            "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/asm_wide_flag_f"
            "-DFLAGS=--features;+avx512f" "-DFAIL=OFF"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_asm_wide_profile.cmake")
          add_test(NAME asm_wide_disable COMMAND ${CMAKE_COMMAND}
            "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
            "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/asm_wide/global_zmm.ult"
            "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/asm_wide_disable"
            "-DFLAGS=--cpu;x86-64-v4;--features;-avx512f" "-DFAIL=ON"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_asm_wide_profile.cmake")
          add_test(NAME asm_wide_local_disable COMMAND ${CMAKE_COMMAND}
            "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
            "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/asm_wide/override.ult"
            "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/asm_wide_local_disable"
            "-DFLAGS=--cpu;x86-64-v3" "-DFAIL=ON"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_asm_wide_profile.cmake")
          if(ULTIMA_TEST_OBJDUMP)
            add_test(NAME asm_wide_instructions COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/asm_wide/instructions.ult"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/asm_wide_instructions"
                "-DOBJDUMP=${ULTIMA_TEST_OBJDUMP}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_asm_wide_instructions.cmake")
          endif()
          ultima_add_run_test(program_asm_outputs_fixed examples/asm_outputs/fixed.ult tests/expected/asm_outputs_fixed.txt)
          ultima_add_run_test(program_asm_outputs_four examples/asm_outputs/four.ult tests/expected/asm_outputs_four.txt)
          ultima_add_run_test(program_asm_outputs_tied examples/asm_outputs/tied.ult tests/expected/asm_outputs_tied.txt)
          ultima_add_run_test(program_asm_outputs_mixed examples/asm_outputs/mixed.ult tests/expected/asm_outputs_mixed.txt)
          ultima_add_run_test(program_asm_outputs_single examples/asm_outputs/single.ult tests/expected/asm_outputs_single.txt)
          ultima_add_run_test(program_asm_outputs_alias examples/asm_outputs/alias.ult tests/expected/asm_outputs_alias.txt)
          ultima_add_run_test(program_asm_outputs_early examples/asm_outputs/early.ult tests/expected/asm_outputs_early.txt)
          ultima_add_run_test(program_asm_outputs_clobber examples/asm_outputs/clobber.ult tests/expected/asm_outputs_clobber.txt)
          ultima_add_run_test(program_asm_outputs_order examples/asm_outputs/order.ult tests/expected/asm_outputs_order.txt)
          ultima_add_run_test(program_asm_outputs_element examples/asm_outputs/element.ult tests/expected/asm_outputs_element.txt)
          ultima_add_run_test(program_asm_outputs_field examples/asm_outputs/field.ult tests/expected/asm_outputs_field.txt)
          ultima_add_run_test(program_asm_outputs_fixed_tied examples/asm_outputs/fixed_tied.ult tests/expected/asm_outputs_fixed_tied.txt)
          ultima_add_run_test(program_asm_outputs_conditional examples/asm_outputs/conditional.ult tests/expected/asm_outputs_conditional.txt)
          ultima_add_error_test(reject_asm_outputs_no_output examples/asm_outputs/no_output.ult "asm_outputs requires at least one output constraint")
          ultima_add_error_test(reject_asm_outputs_missing_destination examples/asm_outputs/missing_destination.ult "asm constraint/input count mismatch")
          ultima_add_error_test(reject_asm_outputs_invalid_destination examples/asm_outputs/invalid_destination.ult "expected an array or pointer")
          ultima_add_error_test(reject_asm_outputs_null_destination examples/asm_outputs/null_destination.ult "expected an array or pointer")
          ultima_add_error_test(reject_asm_outputs_array_destination examples/asm_outputs/array_destination.ult "asm output destination must be a raw pointer")
          ultima_add_error_test(reject_asm_outputs_pointer_destination examples/asm_outputs/pointer_destination.ult "asm output destination must be a raw pointer")
          ultima_add_error_test(reject_asm_outputs_constant_destination examples/asm_outputs/constant_destination.ult "constant has no address")
          ultima_add_error_test(reject_asm_outputs_width examples/asm_outputs/width.ult "asm fixed register width mismatch")
          ultima_add_error_test(reject_asm_outputs_overlap examples/asm_outputs/overlap.ult "overlapping asm fixed register or clobber")
          ultima_add_error_test(reject_asm_outputs_tied_index examples/asm_outputs/tied_index.ult "asm tied input must match")
          ultima_add_error_test(reject_asm_outputs_tied_twice examples/asm_outputs/tied_twice.ult "asm tied input must match")
          ultima_add_error_test(reject_asm_outputs_tied_type examples/asm_outputs/tied_type.ult "asm tied input must match")
          ultima_add_error_test(reject_asm_outputs_late_output examples/asm_outputs/late_output.ult "unsupported asm constraint")
          ultima_add_error_test(reject_asm_outputs_too_many examples/asm_outputs/too_many.ult "asm_outputs supports at most eight outputs")
          ultima_add_error_test(reject_asm_outputs_comptime examples/asm_outputs/comptime.ult "inline assembly cannot execute at compile time")
          ultima_add_error_test(reject_asm_outputs_reserved examples/asm_outputs/reserved.ult "Reserved inline assembly function name")
          ultima_add_error_test(reject_asm_outputs_mask examples/asm_outputs/mask.ult "asm x constraint requires")
          ultima_add_error_test(reject_asm_outputs_missing_input examples/asm_outputs/missing_input.ult "asm constraint/input count mismatch")
          ultima_add_run_test(program_asm_outputs_eight examples/asm_outputs/eight.ult tests/expected/asm_outputs_eight.txt)
          ultima_add_run_test(program_asm_outputs_unaligned examples/asm_outputs/unaligned.ult tests/expected/asm_outputs_unaligned.txt)
          add_test(NAME program_asm_outputs_separate
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/examples/asm_outputs/separate"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/program_asm_outputs_separate"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_aggregate_separate.cmake")
          ultima_add_run_test(program_inline_asm_bswap examples/inline_asm/bswap.ult tests/expected/inline_asm_bswap.txt)
          ultima_add_run_test(program_inline_asm_registers examples/inline_asm/registers.ult tests/expected/inline_asm_registers.txt)
          ultima_add_run_test(program_inline_asm_early examples/inline_asm/early.ult tests/expected/inline_asm_early.txt)
          ultima_add_run_test(program_inline_asm_mem examples/inline_asm/mem.ult tests/expected/inline_asm_mem.txt)
          ultima_add_run_test(program_inline_asm_clobber examples/inline_asm/clobber.ult tests/expected/inline_asm_clobber.txt)
          ultima_add_run_test(program_inline_asm_simd examples/inline_asm/simd.ult tests/expected/inline_asm_simd.txt)
          ultima_add_run_test(program_inline_asm_float examples/inline_asm/float.ult tests/expected/inline_asm_float.txt)
          ultima_add_run_test(program_inline_asm_fixed_xmm examples/inline_asm/fixed_xmm.ult tests/expected/inline_asm_fixed_xmm.txt)
          ultima_add_run_test(program_inline_asm_order examples/inline_asm/order.ult tests/expected/inline_asm_order.txt)
          ultima_add_run_test(program_inline_asm_small examples/inline_asm/small.ult tests/expected/inline_asm_small.txt)
          ultima_add_run_test(program_inline_asm_barrier examples/inline_asm/barrier.ult tests/expected/inline_asm_barrier.txt)
          ultima_add_run_test(program_inline_asm_layout examples/inline_asm/layout.ult tests/expected/inline_asm_layout.txt)
          ultima_add_error_test(reject_inline_asm_comptime examples/inline_asm/comptime.ult "inline assembly cannot execute at compile time")
          ultima_add_error_test(reject_inline_asm_comptime_nested examples/inline_asm/comptime_nested.ult "inline assembly cannot execute at compile time")
          ultima_add_error_test(reject_inline_asm_output examples/inline_asm/output.ult "asm requires one output constraint first")
          ultima_add_error_test(reject_inline_asm_missing_output examples/inline_asm/missing_output.ult "asm constraint/input count mismatch")
          ultima_add_error_test(reject_inline_asm_missing_input examples/inline_asm/missing_input.ult "asm constraint/input count mismatch")
          ultima_add_error_test(reject_inline_asm_extra_input examples/inline_asm/extra_input.ult "asm constraint/input count mismatch")
          ultima_add_error_test(reject_inline_asm_invalid_constraint examples/inline_asm/invalid_constraint.ult "unsupported asm constraint")
          ultima_add_error_test(reject_inline_asm_stack examples/inline_asm/stack.ult "unsupported asm register constraint")
          ultima_add_error_test(reject_inline_asm_register_width examples/inline_asm/register_width.ult "asm fixed register width mismatch")
          ultima_add_error_test(reject_inline_asm_overlap examples/inline_asm/overlap.ult "overlapping asm fixed register or clobber")
          ultima_add_error_test(reject_inline_asm_overlap_input examples/inline_asm/overlap_input.ult "overlapping asm fixed register or clobber")
          ultima_add_error_test(reject_inline_asm_clobber_order examples/inline_asm/clobber_order.ult "asm register clobbers must follow operands")
          ultima_add_error_test(reject_inline_asm_tied examples/inline_asm/tied.ult "asm tied input must match")
          ultima_add_error_test(reject_inline_asm_tied_void examples/inline_asm/tied_void.ult "asm tied input must match")
          ultima_add_error_test(reject_inline_asm_float_gpr examples/inline_asm/float_gpr.ult "asm r constraint requires")
          ultima_add_error_test(reject_inline_asm_integer_xmm examples/inline_asm/integer_xmm.ult "asm x constraint requires")
          ultima_add_error_test(reject_inline_asm_wide examples/inline_asm/wide.ult "asm 256-bit registers require AVX enabled")
          ultima_add_error_test(reject_inline_asm_mask examples/inline_asm/mask.ult "asm x constraint requires")
          ultima_add_error_test(reject_inline_asm_not_literal examples/inline_asm/not_literal.ult "asm requires literal instruction and constraint strings")
          ultima_add_error_test(reject_inline_asm_discard examples/inline_asm/discard.ult "cannot discard result")
          ultima_add_error_test(reject_inline_asm_trailing examples/inline_asm/trailing.ult "empty asm constraint")
          ultima_add_error_test(reject_inline_asm_reserved examples/inline_asm/reserved.ult "Reserved inline assembly function name")
          ultima_add_error_test(reject_inline_asm_comptime_statement examples/inline_asm/comptime_statement.ult "inline assembly cannot execute at compile time")
          ultima_add_run_test(program_inline_asm_conditional examples/inline_asm/conditional.ult tests/expected/inline_asm_conditional.txt)
          add_test(NAME program_inline_asm_separate
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/examples/inline_asm/separate"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/program_inline_asm_separate"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_aggregate_separate.cmake")
          if(ULTIMA_TEST_OBJDUMP)
            add_test(NAME inline_asm_instructions COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/inline_asm/instructions.ult"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/inline_asm_instructions"
                "-DOBJDUMP=${ULTIMA_TEST_OBJDUMP}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_inline_asm_instructions.cmake")
          endif()
        endif()

        ultima_add_run_test(program_asm_arm_portable examples/asm_arm/portable.ult tests/expected/asm_arm_portable.txt)
        ultima_add_error_test(reject_asm_arm_hash_outside examples/asm_arm/hash_outside.ult "Unexpected character")
        if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|AARCH64|arm64|ARM64)$")
          ultima_add_run_test(program_asm_arm_integer32 examples/asm_arm/integer32.ult tests/expected/asm_arm_integer32.txt)
          ultima_add_run_test(program_asm_arm_integer64 examples/asm_arm/integer64.ult tests/expected/asm_arm_integer64.txt)
          ultima_add_run_test(program_asm_arm_named examples/asm_arm/named.ult tests/expected/asm_arm_named.txt)
          ultima_add_run_test(program_asm_arm_fixed examples/asm_arm/fixed.ult tests/expected/asm_arm_fixed.txt)
          ultima_add_run_test(program_asm_arm_immediate examples/asm_arm/immediate.ult tests/expected/asm_arm_immediate.txt)
          ultima_add_run_test(program_asm_arm_hash examples/asm_arm/hash.ult tests/expected/asm_arm_hash.txt)
          ultima_add_run_test(program_asm_arm_float32 examples/asm_arm/float32.ult tests/expected/asm_arm_float32.txt)
          ultima_add_run_test(program_asm_arm_float64 examples/asm_arm/float64.ult tests/expected/asm_arm_float64.txt)
          ultima_add_run_test(program_asm_arm_fixed_float examples/asm_arm/fixed_float.ult tests/expected/asm_arm_fixed_float.txt)
          ultima_add_run_test(program_asm_arm_neon128 examples/asm_arm/neon128.ult tests/expected/asm_arm_neon128.txt)
          ultima_add_run_test(program_asm_arm_neon64 examples/asm_arm/neon64.ult tests/expected/asm_arm_neon64.txt)
          ultima_add_run_test(program_asm_arm_fixed_vector examples/asm_arm/fixed_vector.ult tests/expected/asm_arm_fixed_vector.txt)
          ultima_add_run_test(program_asm_arm_fixed_high examples/asm_arm/fixed_high.ult tests/expected/asm_arm_fixed_high.txt)
          ultima_add_run_test(program_asm_arm_memory_read examples/asm_arm/memory_read.ult tests/expected/asm_arm_memory_read.txt)
          ultima_add_run_test(program_asm_arm_memory_write examples/asm_arm/memory_write.ult tests/expected/asm_arm_memory_write.txt)
          ultima_add_run_test(program_asm_arm_memory_readwrite examples/asm_arm/memory_readwrite.ult tests/expected/asm_arm_memory_readwrite.txt)
          ultima_add_run_test(program_asm_arm_multi examples/asm_arm/multi.ult tests/expected/asm_arm_multi.txt)
          ultima_add_run_test(program_asm_arm_mixed examples/asm_arm/mixed.ult tests/expected/asm_arm_mixed.txt)
          ultima_add_run_test(program_asm_arm_pointer examples/asm_arm/pointer.ult tests/expected/asm_arm_pointer.txt)
          ultima_add_run_test(program_asm_arm_naked examples/asm_arm/naked.ult tests/expected/asm_arm_naked.txt)
          ultima_add_run_test(program_asm_arm_naked_float examples/asm_arm/naked_float.ult tests/expected/asm_arm_naked_float.txt)
          ultima_add_run_test(program_asm_arm_naked_pointer examples/asm_arm/naked_pointer.ult tests/expected/asm_arm_naked_pointer.txt)
          ultima_add_error_test(reject_asm_arm_alias_gpr examples/asm_arm/alias_gpr.ult "overlapping asm fixed register or clobber")
          ultima_add_error_test(reject_asm_arm_alias_simd examples/asm_arm/alias_simd.ult "overlapping asm fixed register or clobber")
          ultima_add_error_test(reject_asm_arm_reserved examples/asm_arm/reserved.ult "unsupported asm register constraint")
          ultima_add_error_test(reject_asm_arm_frame examples/asm_arm/frame.ult "unsupported asm register constraint")
          ultima_add_error_test(reject_asm_arm_link examples/asm_arm/link.ult "unsupported asm register constraint")
          ultima_add_error_test(reject_asm_arm_wrong_width examples/asm_arm/wrong_width.ult "asm fixed register width mismatch")
          ultima_add_error_test(reject_asm_arm_wrong_float examples/asm_arm/wrong_float.ult "asm fixed register width mismatch")
          ultima_add_error_test(reject_asm_arm_narrow examples/asm_arm/narrow.ult "asm ARM64 r constraint requires a 32- or 64-bit integer or pointer")
          ultima_add_error_test(reject_asm_arm_wide examples/asm_arm/wide.ult "asm ARM64 SIMD registers require 64- or 128-bit vectors")
          ultima_add_error_test(reject_asm_arm_x86_constraint examples/asm_arm/x86_constraint.ult "unsupported asm constraint")
          ultima_add_error_test(reject_asm_arm_mask examples/asm_arm/mask.ult "asm k mask registers are x86-64 only")
          ultima_add_error_test(reject_asm_arm_pure_memory examples/asm_arm/pure_memory.ult "@pure asm does not support memory operands")
          ultima_add_error_test(reject_asm_arm_comptime examples/asm_arm/comptime.ult "inline assembly cannot execute at compile time")
          add_test(NAME program_asm_arm_separate COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/examples/asm_arm/separate"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/program_asm_arm_separate"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_aggregate_separate.cmake")
          if(ULTIMA_TEST_OBJDUMP)
            add_test(NAME asm_arm_instructions COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/asm_arm/instructions.ult"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/asm_arm_instructions"
                "-DOBJDUMP=${ULTIMA_TEST_OBJDUMP}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_asm_arm_instructions.cmake")
          endif()
        endif()

        # Check each optimization pipeline against ordinary, naked, and precise FP code.
        foreach(level IN ITEMS O0 O1 O2 O3 Os Oz)
          foreach(case IN ITEMS kernel naked fma bitcast atomics)
            if(case STREQUAL "kernel" OR case STREQUAL "naked")
              set(source examples/optimization/${case}.ult)
              set(expected tests/expected/optimization_${case}.txt)
            elseif(case STREQUAL "fma")
              set(source examples/fma/round_f32.ult)
              set(expected tests/expected/fma_round_f32.txt)
            elseif(case STREQUAL "bitcast")
              set(source examples/ct_bitcast/raw32_7.ult)
              set(expected tests/expected/ct_bitcast_raw32_7.txt)
            else()
              set(source examples/atomics/basic.ult)
              set(expected tests/expected/atomic_basic.txt)
            endif()
            add_test(NAME optimization_${level}_${case} COMMAND ${CMAKE_COMMAND}
              "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
              "-DOPT_LEVEL=-${level}"
              "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/${source}"
              "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/${expected}"
              "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/optimization_${level}_${case}"
              "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
              -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
          endforeach()
          foreach(case IN ITEMS bounds division)
            if(case STREQUAL "bounds")
              set(source examples/aggregates_runtime_upper.ult)
              set(expected "array index out of bounds")
            else()
              set(source examples/arithmetic_dynamic_zero_div.ult)
              set(expected "division by zero")
            endif()
            add_test(NAME optimization_${level}_${case} COMMAND ${CMAKE_COMMAND}
              "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
              "-DOPT_LEVEL=-${level}"
              "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/${source}"
              "-DEXPECTED_ERROR=${expected}"
              "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/optimization_${level}_${case}"
              "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
              -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_arithmetic_runtime_error.cmake")
          endforeach()
        endforeach()
        foreach(mode IN ITEMS bad missing duplicate repeated)
          add_test(NAME optimization_cli_${mode} COMMAND ${CMAKE_COMMAND}
            "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
            "-DMODE=${mode}"
            "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/optimization/kernel.ult"
            "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/optimization_cli_${mode}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_optimization_cli.cmake")
        endforeach()
        if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64|x64|X86_64)$")
          foreach(case IN ITEMS volatile_unused dispatch)
            if(case STREQUAL "dispatch")
              set(source examples/cpu_specialization/dispatch.ult)
              set(expected tests/expected/cpu_specialization_dispatch.txt)
            else()
              set(source examples/asm_pure/volatile_unused.ult)
              set(expected tests/expected/asm_pure_volatile_unused.txt)
            endif()
            add_test(NAME optimization_O2_${case} COMMAND ${CMAKE_COMMAND}
              "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
              "-DOPT_LEVEL=-O2"
              "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/${source}"
              "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/${expected}"
              "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/optimization_O2_${case}"
              "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
              -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
          endforeach()
          add_test(NAME optimization_O2_separate COMMAND ${CMAKE_COMMAND}
            "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
            "-DOPT_LEVEL=-O2"
            "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/examples/asm_naked/separate"
            "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/optimization_O2_separate"
            "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_aggregate_separate.cmake")
          if(ULTIMA_TEST_OBJDUMP)
            add_test(NAME optimization_O2_instructions COMMAND ${CMAKE_COMMAND}
              "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
              "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/optimization/pure.ult"
              "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/optimization_O2_instructions"
              "-DOBJDUMP=${ULTIMA_TEST_OBJDUMP}"
              -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_optimization_instructions.cmake")
          endif()
        endif()

        ultima_add_run_test(program_function_optimization_mixed examples/function_optimization/mixed.ult tests/expected/function_optimization_mixed.txt)
        ultima_add_run_test(program_function_optimization_comptime examples/function_optimization/comptime.ult tests/expected/function_optimization_comptime.txt)
        ultima_add_run_test(program_function_optimization_methods examples/function_optimization/methods.ult tests/expected/function_optimization_methods.txt)
        ultima_add_run_test(program_function_optimization_callback examples/function_optimization/callback.ult tests/expected/function_optimization_callback.txt)
        ultima_add_run_test(program_function_optimization_recursion examples/function_optimization/recursion.ult tests/expected/function_optimization_recursion.txt)
        ultima_add_run_test(program_function_optimization_loop examples/function_optimization/loop.ult tests/expected/function_optimization_loop.txt)
        ultima_add_run_test(program_function_optimization_precise examples/function_optimization/precise.ult tests/expected/function_optimization_precise.txt)
        ultima_add_run_test(program_function_optimization_naked examples/function_optimization/naked.ult tests/expected/function_optimization_naked.txt)
        ultima_add_run_test(program_function_optimization_global examples/function_optimization/global.ult tests/expected/function_optimization_global.txt)
        ultima_add_run_test(program_function_optimization_assembly examples/function_optimization/assembly.ult tests/expected/function_optimization_assembly.txt)
        ultima_add_run_test(program_function_optimization_cpu examples/function_optimization/cpu.ult tests/expected/function_optimization_cpu.txt)
        ultima_add_error_test(reject_function_optimization_duplicate_inline examples/function_optimization/duplicate_inline.ult "Duplicate or conflicting inlining attributes")
        ultima_add_error_test(reject_function_optimization_duplicate_noinline examples/function_optimization/duplicate_noinline.ult "Duplicate or conflicting inlining attributes")
        ultima_add_error_test(reject_function_optimization_conflict examples/function_optimization/conflict.ult "Duplicate or conflicting inlining attributes")
        ultima_add_error_test(reject_function_optimization_duplicate_level examples/function_optimization/duplicate_level.ult "Duplicate @optimize attribute")
        ultima_add_error_test(reject_function_optimization_level_large examples/function_optimization/level_large.ult "@optimize requires a literal level from 0 to 3")
        ultima_add_error_test(reject_function_optimization_level_negative examples/function_optimization/level_negative.ult "@optimize requires a literal level from 0 to 3")
        ultima_add_error_test(reject_function_optimization_level_float examples/function_optimization/level_float.ult "@optimize requires a literal level from 0 to 3")
        ultima_add_error_test(reject_function_optimization_level_name examples/function_optimization/level_name.ult "@optimize requires a literal level from 0 to 3")
        ultima_add_error_test(reject_function_optimization_level_expr examples/function_optimization/level_expr.ult "Expected ')' after @optimize level")
        ultima_add_error_test(reject_function_optimization_conflict_level examples/function_optimization/conflict_level.ult "@inline conflicts with @cpu or @optimize")
        ultima_add_error_test(reject_function_optimization_conflict_naked examples/function_optimization/conflict_naked.ult "Optimization attributes cannot annotate @naked functions")
        ultima_add_error_test(reject_function_optimization_conflict_naked_level examples/function_optimization/conflict_naked_level.ult "Optimization attributes cannot annotate @naked functions")
        ultima_add_error_test(reject_function_optimization_prototype examples/function_optimization/prototype.ult "Optimization attributes require a function definition")
        ultima_add_error_test(reject_function_optimization_external examples/function_optimization/external.ult "Optimization attributes require a function definition")
        ultima_add_error_test(reject_function_optimization_callback_inline examples/function_optimization/callback_inline.ult "Inlining attributes require a function definition")
        ultima_add_error_test(reject_function_optimization_callback_level examples/function_optimization/callback_level.ult "@optimize requires a function definition")
        ultima_add_error_test(reject_function_optimization_prefix_duplicate examples/function_optimization/prefix_duplicate.ult "Duplicate or conflicting inlining attributes")
        ultima_add_error_test(reject_function_optimization_cpu_conflict examples/function_optimization/cpu_conflict.ult "@inline conflicts with @cpu or @optimize")
        add_test(NAME function_optimization_separate COMMAND ${CMAKE_COMMAND}
          "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
          "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/examples/function_optimization/separate"
          "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/function_optimization_separate"
          "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
          -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_aggregate_separate.cmake")
        foreach(level IN ITEMS O0 O1 O2 O3 Os Oz)
          foreach(case IN ITEMS mixed loop assembly naked precise)
            add_test(NAME function_optimization_${level}_${case} COMMAND ${CMAKE_COMMAND}
              "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
              "-DOPT_LEVEL=-${level}"
              "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/function_optimization/${case}.ult"
              "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/function_optimization_${case}.txt"
              "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/function_optimization_${level}_${case}"
              "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
              -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
          endforeach()
        endforeach()
        if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64|x64|X86_64)$" AND ULTIMA_TEST_OBJDUMP)
          foreach(mode IN ITEMS legacy O2)
            add_test(NAME function_optimization_instructions_${mode} COMMAND ${CMAKE_COMMAND}
              "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
              "-DMODE=${mode}"
              "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/function_optimization/mixed.ult"
              "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/function_optimization_instructions_${mode}"
              "-DOBJDUMP=${ULTIMA_TEST_OBJDUMP}"
              -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_function_optimization_instructions.cmake")
          endforeach()
        endif()

        ultima_add_run_test(program_loop_optimization_machine examples/loop_optimization/machine.ult tests/expected/loop_optimization_machine.txt)
        ultima_add_run_test(program_loop_optimization_control_flow examples/loop_optimization/control_flow.ult tests/expected/loop_optimization_control_flow.txt)
        ultima_add_run_test(program_loop_optimization_nested examples/loop_optimization/nested.ult tests/expected/loop_optimization_nested.txt)
        ultima_add_run_test(program_loop_optimization_comptime examples/loop_optimization/comptime.ult tests/expected/loop_optimization_comptime.txt)
        ultima_add_run_test(program_loop_optimization_aliases examples/loop_optimization/aliases.ult tests/expected/loop_optimization_aliases.txt)
        ultima_add_run_test(program_loop_optimization_dependency examples/loop_optimization/dependency.ult tests/expected/loop_optimization_dependency.txt)
        ultima_add_run_test(program_loop_optimization_optnone examples/loop_optimization/optnone.ult tests/expected/loop_optimization_optnone.txt)
        ultima_add_run_test(program_loop_optimization_empty_and_return examples/loop_optimization/empty_and_return.ult tests/expected/loop_optimization_empty_and_return.txt)
        ultima_add_run_test(program_loop_optimization_unbraced examples/loop_optimization/unbraced.ult tests/expected/loop_optimization_unbraced.txt)
        ultima_add_run_test(program_loop_optimization_for_no_condition examples/loop_optimization/for_no_condition.ult tests/expected/loop_optimization_for_no_condition.txt)
        ultima_add_run_test(program_loop_optimization_conditional examples/loop_optimization/conditional.ult tests/expected/loop_optimization_conditional.txt)
        ultima_add_run_test(program_loop_optimization_method examples/loop_optimization/method.ult tests/expected/loop_optimization_method.txt)
        ultima_add_run_test(program_loop_optimization_literal_limits examples/loop_optimization/literal_limits.ult tests/expected/loop_optimization_literal_limits.txt)
        ultima_add_error_test(reject_loop_optimization_dup_unroll examples/loop_optimization/dup_unroll.ult "Duplicate or conflicting")
        ultima_add_error_test(reject_loop_optimization_dup_nounroll examples/loop_optimization/dup_nounroll.ult "Duplicate or conflicting")
        ultima_add_error_test(reject_loop_optimization_conflict_unroll examples/loop_optimization/conflict_unroll.ult "Duplicate or conflicting")
        ultima_add_error_test(reject_loop_optimization_dup_vec examples/loop_optimization/dup_vec.ult "Duplicate or conflicting")
        ultima_add_error_test(reject_loop_optimization_dup_novec examples/loop_optimization/dup_novec.ult "Duplicate or conflicting")
        ultima_add_error_test(reject_loop_optimization_conflict_vec examples/loop_optimization/conflict_vec.ult "Duplicate or conflicting")
        ultima_add_error_test(reject_loop_optimization_unroll_zero examples/loop_optimization/unroll_zero.ult "@unroll requires a literal")
        ultima_add_error_test(reject_loop_optimization_unroll_one examples/loop_optimization/unroll_one.ult "@unroll requires a literal")
        ultima_add_error_test(reject_loop_optimization_unroll_large examples/loop_optimization/unroll_large.ult "@unroll requires a literal")
        ultima_add_error_test(reject_loop_optimization_unroll_negative examples/loop_optimization/unroll_negative.ult "@unroll requires a literal")
        ultima_add_error_test(reject_loop_optimization_unroll_float examples/loop_optimization/unroll_float.ult "@unroll requires a literal")
        ultima_add_error_test(reject_loop_optimization_unroll_name examples/loop_optimization/unroll_name.ult "@unroll requires a literal")
        ultima_add_error_test(reject_loop_optimization_unroll_overflow examples/loop_optimization/unroll_overflow.ult "@unroll requires a literal")
        ultima_add_error_test(reject_loop_optimization_vector_zero examples/loop_optimization/vector_zero.ult "@vectorize requires a literal")
        ultima_add_error_test(reject_loop_optimization_vector_one examples/loop_optimization/vector_one.ult "@vectorize requires a literal")
        ultima_add_error_test(reject_loop_optimization_vector_odd examples/loop_optimization/vector_odd.ult "@vectorize requires a literal")
        ultima_add_error_test(reject_loop_optimization_vector_large examples/loop_optimization/vector_large.ult "@vectorize requires a literal")
        ultima_add_error_test(reject_loop_optimization_vector_negative examples/loop_optimization/vector_negative.ult "@vectorize requires a literal")
        ultima_add_error_test(reject_loop_optimization_vector_float examples/loop_optimization/vector_float.ult "@vectorize requires a literal")
        ultima_add_error_test(reject_loop_optimization_vector_name examples/loop_optimization/vector_name.ult "@vectorize requires a literal")
        ultima_add_error_test(reject_loop_optimization_count_expr examples/loop_optimization/count_expr.ult "Expected ')' after loop optimization count")
        ultima_add_error_test(reject_loop_optimization_missing_count examples/loop_optimization/missing_count.ult "@vectorize requires a literal")
        ultima_add_error_test(reject_loop_optimization_missing_parens examples/loop_optimization/missing_parens.ult "Expected '(' after loop optimization attribute")
        ultima_add_error_test(reject_loop_optimization_disable_args examples/loop_optimization/disable_args.ult "Loop optimization attributes require a for or while loop")
        ultima_add_error_test(reject_loop_optimization_placement_decl examples/loop_optimization/placement_decl.ult "Loop optimization attributes require a for or while loop")
        ultima_add_error_test(reject_loop_optimization_placement_if examples/loop_optimization/placement_if.ult "Loop optimization attributes require a for or while loop")
        ultima_add_error_test(reject_loop_optimization_placement_block examples/loop_optimization/placement_block.ult "Loop optimization attributes require a for or while loop")
        ultima_add_error_test(reject_loop_optimization_placement_return examples/loop_optimization/placement_return.ult "Loop optimization attributes require a for or while loop")
        add_test(NAME loop_optimization_separate COMMAND ${CMAKE_COMMAND}
          "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
          "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/examples/loop_optimization/separate"
          "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/loop_optimization_separate"
          "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
          -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_aggregate_separate.cmake")
        foreach(level IN ITEMS O0 O1 O2 O3 Os Oz)
          foreach(case IN ITEMS machine control_flow nested aliases dependency optnone)
            add_test(NAME loop_optimization_${level}_${case} COMMAND ${CMAKE_COMMAND}
              "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
              "-DOPT_LEVEL=-${level}"
              "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/loop_optimization/${case}.ult"
              "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/loop_optimization_${case}.txt"
              "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/loop_optimization_${level}_${case}"
              "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
              -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
          endforeach()
        endforeach()
        add_test(NAME loop_optimization_bounds_O2 COMMAND ${CMAKE_COMMAND}
          "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
          "-DOPT_LEVEL=-O2"
          "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/loop_optimization/bounds.ult"
          "-DEXPECTED_ERROR=array index out of bounds"
          "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/loop_optimization_bounds_O2"
          "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
          -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_arithmetic_runtime_error.cmake")
        if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64|x64|X86_64)$" AND ULTIMA_TEST_OBJDUMP)
          add_test(NAME loop_optimization_instructions COMMAND ${CMAKE_COMMAND}
            "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
            "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/examples/loop_optimization/machine.ult"
            "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/loop_optimization_instructions"
            "-DOBJDUMP=${ULTIMA_TEST_OBJDUMP}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_loop_optimization_instructions.cmake")
        endif()

        # Python is optional; the compiler profiler has no Python dependency.
        find_package(Python3 COMPONENTS Interpreter QUIET)
        if(Python3_Interpreter_FOUND)
          foreach(case IN ITEMS disabled text check diagnostic_json layout cache depfile link duplicate invalid failure default local O0 O1 O2 O3 Os Oz Odev)
            add_test(NAME compile_profile_${case} COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_compile_profile.py"
              "$<TARGET_FILE:Ultima>" "${CMAKE_CURRENT_SOURCE_DIR}" "${case}")
          endforeach()
        endif()

        if(Python3_Interpreter_FOUND)
          foreach(case IN ITEMS dev_profile legacy_dump force_dump suppress_dump check check_dump duplicate conflict level_duplicate invalid_source runtime local separate cache depfile assembly)
            add_test(NAME fast_compile_${case} COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_fast_compile.py"
              "$<TARGET_FILE:Ultima>" "${CMAKE_CURRENT_SOURCE_DIR}" "${case}")
          endforeach()
        endif()

        if(Python3_Interpreter_FOUND)
          foreach(case IN ITEMS reuse source compare separate parallel object check duplicate collision depfile_collision alias_collision runtime_error external_c)
            add_test(NAME runtime_link_${case} COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_runtime_link.py"
              "$<TARGET_FILE:Ultima>" "${CMAKE_CURRENT_SOURCE_DIR}" "${ultima_runtime_object}" "${case}")
          endforeach()
        endif()

        add_executable(ultima_compiler_arena_test tests/compiler_arena_test.c src/compiler_arena.c)
        target_include_directories(ultima_compiler_arena_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
        add_test(NAME compiler_arena_unit COMMAND $<TARGET_FILE:ultima_compiler_arena_test>)
        add_test(NAME compiler_arena_recycle COMMAND $<TARGET_FILE:ultima_compiler_arena_test> recycle)
        add_test(NAME compiler_arena_zero_ranges COMMAND $<TARGET_FILE:ultima_compiler_arena_test> zero_ranges)
        add_test(NAME compiler_arena_semantic_lifetime COMMAND $<TARGET_FILE:ultima_semantic_test> arena)
        add_test(NAME compiler_arena_frame_lifetime COMMAND $<TARGET_FILE:ultima_semantic_test> frames)
        if(Python3_Interpreter_FOUND)
          foreach(case IN ITEMS parser prefix scratch repeated_scratch prefix_vectors empty_scratch method semantic_constants semantic_empty semantic_method frame_calls frame_recursive frame_prefix frame_signature)
            add_test(NAME compiler_arena_${case} COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_compiler_arenas.py"
              "$<TARGET_FILE:Ultima>" "${CMAKE_CURRENT_SOURCE_DIR}" "${case}")
          endforeach()
        endif()

        if(Python3_Interpreter_FOUND)
          foreach(case IN ITEMS nested_constants aggregate_arrays optimization dependency_growth link_arguments check_empty)
            add_test(NAME compiler_backend_arena_${case} COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_backend_arenas.py"
              "$<TARGET_FILE:Ultima>" "${CMAKE_CURRENT_SOURCE_DIR}" "${case}")
          endforeach()
        endif()

        add_executable(ultima_compiler_strings_test tests/compiler_strings_test.c
                src/compiler_strings.c src/compiler_arena.c src/parser.c src/token.c src/diagnostic.c)
        target_include_directories(ultima_compiler_strings_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
        add_test(NAME compiler_strings_unit COMMAND $<TARGET_FILE:ultima_compiler_strings_test>)
        add_executable(ultima_parser_storage_test tests/parser_storage_test.c
                src/compiler_strings.c src/compiler_arena.c src/parser.c src/token.c src/diagnostic.c)
        target_include_directories(ultima_parser_storage_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
        add_test(NAME compiler_parser_storage COMMAND $<TARGET_FILE:ultima_parser_storage_test>)
        if(Python3_Interpreter_FOUND)
          foreach(case IN ITEMS repeated headers literals)
            add_test(NAME compiler_strings_${case} COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_compiler_strings.py"
              "$<TARGET_FILE:Ultima>" "${case}")
          endforeach()
        endif()

        if(Python3_Interpreter_FOUND)
          foreach(case IN ITEMS root nested reuse diagnostic numbers growth)
            add_test(NAME compiler_sources_${case} COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_compiler_sources.py"
              "$<TARGET_FILE:Ultima>" "${case}")
          endforeach()
        endif()

        if(Python3_Interpreter_FOUND)
          foreach(case IN ITEMS compact calls methods aggregates blocks assembly)
            add_test(NAME compiler_arrays_${case} COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_compiler_arrays.py"
              "$<TARGET_FILE:Ultima>" "${case}")
          endforeach()
        endif()

        add_test(NAME compiler_ast_layout COMMAND $<TARGET_FILE:ultima_semantic_test> compact_ast)
        if(Python3_Interpreter_FOUND)
          foreach(case IN ITEMS density materialization assembly)
            add_test(NAME compiler_ast_${case} COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_compiler_ast.py"
              "$<TARGET_FILE:Ultima>" "${case}")
          endforeach()
        endif()

        add_test(NAME compiler_context_lifetime COMMAND $<TARGET_FILE:ultima_semantic_test> contexts)
        if(Python3_Interpreter_FOUND)
          foreach(case IN ITEMS parameters scopes deep limit_ok limit_expanded signature)
            add_test(NAME compiler_context_${case} COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_compiler_contexts.py"
              "$<TARGET_FILE:Ultima>" "${case}")
          endforeach()
        endif()

        add_executable(ultima_diagnostic_storage_test tests/diagnostic_storage_test.c
                src/diagnostic.c src/compiler_arena.c)
        target_include_directories(ultima_diagnostic_storage_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
        if(Python3_Interpreter_FOUND)
          add_test(NAME compiler_diagnostic_storage COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_diagnostic_storage.py"
            "$<TARGET_FILE:ultima_diagnostic_storage_test>")
          add_test(NAME compiler_no_direct_heap COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_no_compiler_heap.py"
            "${CMAKE_CURRENT_SOURCE_DIR}")
        endif()

        if(Python3_Interpreter_FOUND)
          foreach(case IN ITEMS functions globals types collision prefix hidden duplicates order header small)
            add_test(NAME compiler_symbols_${case} COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_semantic_symbols.py"
              "$<TARGET_FILE:Ultima>" "${case}")
          endforeach()
        endif()

        if(Python3_Interpreter_FOUND)
          foreach(case IN ITEMS shadow collision churn threshold aggregate isolation duplicates expired limit small)
            add_test(NAME compiler_local_symbols_${case} COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_local_symbols.py"
              "$<TARGET_FILE:Ultima>" "${case}")
          endforeach()
        endif()

        if(Python3_Interpreter_FOUND)
          foreach(case IN ITEMS fields collision methods constants enums prefix union unknowns duplicates)
            add_test(NAME compiler_member_symbols_${case} COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_member_symbols.py"
              "$<TARGET_FILE:Ultima>" "${case}")
          endforeach()
        endif()

        add_test(NAME compiler_member_ordinals COMMAND $<TARGET_FILE:ultima_semantic_test> member_ordinals)
        add_test(NAME compiler_semantic_bindings COMMAND $<TARGET_FILE:ultima_semantic_test> bindings)

        if(Python3_Interpreter_FOUND)
          foreach(case IN ITEMS functions types globals churn threshold layout callbacks capacity)
            add_test(NAME compiler_backend_symbols_${case} COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_backend_symbols.py"
              "$<TARGET_FILE:Ultima>" "${case}")
          endforeach()
        endif()

        if(Python3_Interpreter_FOUND)
          foreach(case IN ITEMS functions methods types optimization prefix duplicates cycle large_check separate)
            add_test(NAME compiler_declaration_capacity_${case} COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_declaration_capacity.py"
              "$<TARGET_FILE:Ultima>" "${case}")
          endforeach()
        endif()

        if(Python3_Interpreter_FOUND)
          foreach(case IN ITEMS globals locals recursive shadow collision prefix duplicate expired large_check aggregate)
            add_test(NAME compiler_binding_capacity_${case} COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_binding_capacity.py"
              "$<TARGET_FILE:Ultima>" "${case}")
          endforeach()
        endif()

        if(Python3_Interpreter_FOUND)
          foreach(case IN ITEMS native expression nested prefix large_check late_error missing_return budget)
            add_test(NAME compiler_block_capacity_${case} COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_block_capacity.py"
              "$<TARGET_FILE:Ultima>" "${case}")
          endforeach()
        endif()

        if(Python3_Interpreter_FOUND)
          foreach(case IN ITEMS native nested comptime constants union prefix large_fields large_constants invalid)
            add_test(NAME compiler_field_capacity_${case} COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_field_capacity.py"
              "$<TARGET_FILE:Ultima>" "${case}")
          endforeach()
        endif()

        if(Python3_Interpreter_FOUND)
          foreach(case IN ITEMS native signed aliases large_native duplicate collision overflow prefix separate)
            add_test(NAME compiler_enum_capacity_${case} COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_enum_capacity.py"
              "$<TARGET_FILE:Ultima>" "${case}")
          endforeach()
        endif()

        if(Python3_Interpreter_FOUND)
          foreach(case IN ITEMS native methods callbacks comptime nested mixed separate ffi invalid large_check)
            add_test(NAME compiler_parameter_capacity_${case} COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_parameter_capacity.py"
              "$<TARGET_FILE:Ultima>" "${case}")
          endforeach()
        endif()

        if(Python3_Interpreter_FOUND)
          foreach(case IN ITEMS enums callbacks mixed underlying nominal duplicate collision prefix separate large_check)
            add_test(NAME compiler_nominal_capacity_${case} COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_nominal_capacity.py"
              "$<TARGET_FILE:Ultima>" "${case}")
          endforeach()
        endif()

        if(Python3_Interpreter_FOUND)
          foreach(case IN ITEMS root_nul include_nul oversize long_path deep_include deep_conditions wide_types)
            if(WIN32 AND (case STREQUAL "oversize" OR case STREQUAL "long_path"))
              continue()
            endif()
            add_test(NAME compiler_capacity_audit_${case} COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_capacity_audit.py"
              "$<TARGET_FILE:Ultima>" "${case}")
          endforeach()
        endif()

        if(Python3_Interpreter_FOUND)
          foreach(case IN ITEMS basic transitive conditional alias options corruption concurrent errors bypass output_alias cwd toolchain header_cache unavailable)
            add_test(NAME compiler_object_cache_${case} COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_object_cache.py"
              "$<TARGET_FILE:Ultima>" "${case}")
          endforeach()
        endif()

        if(Python3_Interpreter_FOUND)
          foreach(case IN ITEMS basic cache failure link_failure external concurrent options link_cache link_cache_failure)
            add_test(NAME compiler_parallel_build_${case} COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_parallel_build.py"
              "$<TARGET_FILE:UltimaBuild>" "${case}")
          endforeach()
          foreach(case IN ITEMS object optimized cache reject naked direct parallel scalars scopes optimized_vars mixed_signature wide_signature pointers fixed_arrays borrowed_arrays aggregate_shapes composite_layout recursive_composite union_composite wide_composite partial_composite enum_types enum_shapes callback_types callback_cycle wide_callback simd_vectors simd_masks simd_shapes simd_signatures storage_globals storage_persist storage_tls storage_shapes constant_globals constant_locals constant_no_storage)
            if((case STREQUAL "direct" OR case STREQUAL "parallel") AND NOT (CMAKE_SYSTEM_NAME STREQUAL "Linux" OR WIN32))
              continue()
            endif()
            add_test(NAME compiler_debug_${case} COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_debug_info.py"
              "$<TARGET_FILE:Ultima>" "$<TARGET_FILE:UltimaBuild>" "${case}")
          endforeach()
          if(WIN32)
            add_test(NAME compiler_debug_pdb_failure COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_debug_info.py"
              "$<TARGET_FILE:Ultima>" "$<TARGET_FILE:UltimaBuild>" pdb_failure)
          endif()
          add_executable(ultima_pdb_publication_fixture tests/pdb_publication_fixture.c
            src/compiler_pdb.c src/compiler_arena.c src/compiler_object_cache.c)
          target_include_directories(ultima_pdb_publication_fixture PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
          target_link_libraries(ultima_pdb_publication_fixture PRIVATE ${CMAKE_DL_LIBS})
          add_test(NAME compiler_debug_pdb_publication COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_pdb_publication.py"
            "$<TARGET_FILE:ultima_pdb_publication_fixture>" "${CMAKE_C_COMPILER}")
          set_tests_properties(compiler_debug_pdb_publication PROPERTIES SKIP_RETURN_CODE 77)
          add_test(NAME compiler_link_cache_coff_archive COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_coff_link_dependencies.py"
            "$<TARGET_FILE:ultima_pdb_publication_fixture>" "${CMAKE_C_COMPILER}")
          set_tests_properties(compiler_link_cache_coff_archive PROPERTIES SKIP_RETURN_CODE 77)
          if(WIN32)
            add_test(NAME compiler_link_cache_coff_native COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_coff_link_dependencies.py"
              "$<TARGET_FILE:UltimaBuild>" "${CMAKE_C_COMPILER}" native)
            set_tests_properties(compiler_link_cache_coff_native PROPERTIES SKIP_RETURN_CODE 77)
          endif()
          foreach(case IN ITEMS object cache reject cross_unit dispatch link_cache failure)
            add_test(NAME compiler_lto_${case} COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_lto.py"
              "$<TARGET_FILE:Ultima>" "$<TARGET_FILE:UltimaBuild>" "${CMAKE_C_COMPILER}" "${case}")
            set_tests_properties(compiler_lto_${case} PROPERTIES SKIP_RETURN_CODE 77)
          endforeach()
          foreach(case IN ITEMS object cache reject cross_unit dispatch link_cache failure backend_cache)
            add_test(NAME compiler_thinlto_${case} COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_lto.py"
              "$<TARGET_FILE:Ultima>" "$<TARGET_FILE:UltimaBuild>" "${CMAKE_C_COMPILER}" "${case}" "--lto=thin")
            set_tests_properties(compiler_thinlto_${case} PROPERTIES SKIP_RETURN_CODE 77)
          endforeach()
          if(CMAKE_SYSTEM_NAME STREQUAL "Linux" OR WIN32)
            foreach(mode IN ITEMS full thin)
              if(mode STREQUAL "thin")
                set(debug_lto_flag "--lto=thin")
              else()
                set(debug_lto_flag "--lto")
              endif()
              add_test(NAME compiler_debug_lto_${mode} COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_debug_lto.py"
                "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:Ultima>" "${CMAKE_C_COMPILER}" "${debug_lto_flag}" ultima)
              set_tests_properties(compiler_debug_lto_${mode} PROPERTIES SKIP_RETURN_CODE 77)
              if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
                add_test(NAME compiler_debug_lto_driver_${mode} COMMAND "${Python3_EXECUTABLE}"
                  "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_debug_lto.py"
                  "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:ultima_build_worker_fixture>" "${CMAKE_C_COMPILER}" "${debug_lto_flag}" worker)
                set_tests_properties(compiler_debug_lto_driver_${mode} PROPERTIES SKIP_RETURN_CODE 77)
              endif()
            endforeach()
          endif()
          add_executable(ultima_thinlto_serializer_fixture tests/thinlto_serializer_fixture.c
            src/compiler_thinlto.c src/compiler_arena.c)
          target_include_directories(ultima_thinlto_serializer_fixture PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
          add_test(NAME compiler_thinlto_serializer COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_thinlto_serializer.py"
            "$<TARGET_FILE:ultima_thinlto_serializer_fixture>" "${CMAKE_C_COMPILER}")
          set_tests_properties(compiler_thinlto_serializer PROPERTIES SKIP_RETURN_CODE 77)
          foreach(mode IN ITEMS ultima profile)
            add_test(NAME compiler_persistent_workers_${mode} COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_persistent_workers.py" "${mode}"
              "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:Ultima>")
          endforeach()
          add_test(NAME compiler_worker_notifications_ultima COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_worker_notifications.py" ultima
            "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:Ultima>")
          set_tests_properties(compiler_worker_notifications_ultima PROPERTIES TIMEOUT 90)
          if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
            add_test(NAME compiler_worker_ipc_ultima COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_worker_ipc.py" ultima
              "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:Ultima>")
            set_tests_properties(compiler_worker_ipc_ultima PROPERTIES TIMEOUT 120)
          elseif(WIN32)
            add_executable(ultima_worker_pipe_fixture tests/worker_pipe_fixture.c src/compiler_arena.c)
            target_include_directories(ultima_worker_pipe_fixture PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
            add_test(NAME compiler_worker_ipc_windows COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_worker_pipe.py"
              "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:Ultima>" "$<TARGET_FILE:ultima_worker_pipe_fixture>")
            set_tests_properties(compiler_worker_ipc_windows PROPERTIES TIMEOUT 240)
          endif()
          add_test(NAME compiler_daemon_session_ultima COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_daemon_session.py" ultima
            "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:Ultima>")
          set_tests_properties(compiler_daemon_session_ultima PROPERTIES TIMEOUT 180)
          add_test(NAME compiler_daemon_broker_ultima COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_daemon_broker.py" ultima
            "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:Ultima>")
          set_tests_properties(compiler_daemon_broker_ultima PROPERTIES TIMEOUT 240)
          add_test(NAME compiler_daemon_lifecycle_ultima COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_daemon_lifecycle.py" ultima
            "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:Ultima>")
          set_tests_properties(compiler_daemon_lifecycle_ultima PROPERTIES TIMEOUT 240)
          add_test(NAME compiler_engine_benchmark_oracle COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_engine_benchmark.py" oracle)
          add_test(NAME compiler_engine_benchmark_native COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_engine_benchmark.py" native
            "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:Ultima>")
          if(CMAKE_SYSTEM_NAME STREQUAL "Linux" OR WIN32)
            add_test(NAME compiler_engine_benchmark_pgo COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_engine_benchmark.py" pgo
              "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:Ultima>" "${CMAKE_C_COMPILER}")
            set_tests_properties(compiler_engine_benchmark_pgo PROPERTIES SKIP_RETURN_CODE 77)
          endif()
          add_executable(ultima_pgo_cache_fixture tests/pgo_cache_fixture.c
            src/compiler_object_cache.c src/compiler_arena.c)
          target_include_directories(ultima_pgo_cache_fixture PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
          target_link_libraries(ultima_pgo_cache_fixture PRIVATE ${CMAKE_DL_LIBS})
          add_test(NAME compiler_pgo_cache_keys COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_pgo_cache.py"
            "$<TARGET_FILE:ultima_pgo_cache_fixture>" "${CMAKE_C_COMPILER}")
          add_executable(ultima_pgo_serializer_fixture tests/pgo_serializer_fixture.c
            src/compiler_thinlto.c src/compiler_arena.c)
          target_include_directories(ultima_pgo_serializer_fixture PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
          add_test(NAME compiler_pgo_serializer COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_pgo.py" serializer "${CMAKE_C_COMPILER}"
            "$<TARGET_FILE:ultima_pgo_serializer_fixture>")
          set_tests_properties(compiler_pgo_serializer PROPERTIES SKIP_RETURN_CODE 77)
          add_test(NAME compiler_pgo_integration COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_pgo.py" ultima "${CMAKE_C_COMPILER}"
            "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:Ultima>")
          set_tests_properties(compiler_pgo_integration PROPERTIES SKIP_RETURN_CODE 77)
          foreach(mode IN ITEMS full thin)
            add_test(NAME compiler_pgo_serializer_${mode} COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_pgo.py" serializer "${CMAKE_C_COMPILER}"
              "$<TARGET_FILE:ultima_pgo_serializer_fixture>" "${mode}")
            add_test(NAME compiler_pgo_integration_${mode} COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_pgo.py" ultima "${CMAKE_C_COMPILER}"
              "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:Ultima>" "${mode}")
            set_tests_properties(compiler_pgo_serializer_${mode} compiler_pgo_integration_${mode} PROPERTIES SKIP_RETURN_CODE 77)
          endforeach()
          if(UNIX)
            add_executable(ultima_build_worker_fixture tests/build_worker_fixture.c src/compiler_arena.c)
            target_include_directories(ultima_build_worker_fixture PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
            target_compile_definitions(ultima_build_worker_fixture PRIVATE
                TEST_CLANG="${CMAKE_C_COMPILER}")
            add_test(NAME compiler_pgo_driver COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_pgo.py" worker "${CMAKE_C_COMPILER}"
              "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:ultima_build_worker_fixture>")
            set_tests_properties(compiler_pgo_driver PROPERTIES SKIP_RETURN_CODE 77)
            foreach(mode IN ITEMS full thin)
              add_test(NAME compiler_pgo_driver_${mode} COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_pgo.py" worker "${CMAKE_C_COMPILER}"
                "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:ultima_build_worker_fixture>" "${mode}")
              set_tests_properties(compiler_pgo_driver_${mode} PROPERTIES SKIP_RETURN_CODE 77)
            endforeach()
            if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
              add_test(NAME compiler_debug_driver COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_debug_driver.py"
                "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:ultima_build_worker_fixture>")
            endif()
            add_test(NAME compiler_persistent_workers_native COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_persistent_workers.py" worker
              "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:ultima_build_worker_fixture>")
            add_test(NAME compiler_daemon_session_native COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_daemon_session.py" worker
              "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:ultima_build_worker_fixture>")
            set_tests_properties(compiler_daemon_session_native PROPERTIES TIMEOUT 180)
            add_test(NAME compiler_daemon_broker_native COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_daemon_broker.py" worker
              "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:ultima_build_worker_fixture>")
            set_tests_properties(compiler_daemon_broker_native PROPERTIES TIMEOUT 240)
            add_test(NAME compiler_daemon_lifecycle_native COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_daemon_lifecycle.py" worker
              "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:ultima_build_worker_fixture>")
            set_tests_properties(compiler_daemon_lifecycle_native PROPERTIES TIMEOUT 240)
            add_test(NAME compiler_worker_notifications_native COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_worker_notifications.py" worker
              "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:ultima_build_worker_fixture>")
            set_tests_properties(compiler_worker_notifications_native PROPERTIES TIMEOUT 90)
            if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
              add_test(NAME compiler_worker_ipc_native COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_worker_ipc.py" worker
                "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:ultima_build_worker_fixture>")
              set_tests_properties(compiler_worker_ipc_native PROPERTIES TIMEOUT 120)
            endif()
            add_test(NAME compiler_dynamic_workers_native COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_dynamic_workers.py"
              "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:ultima_build_worker_fixture>")
            add_test(NAME compiler_parallel_build_scheduler COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_build_scheduler.py"
              "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:ultima_build_worker_fixture>")
            foreach(case IN ITEMS cross_unit cache failure)
              add_test(NAME compiler_lto_driver_${case} COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_lto_driver.py"
                "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:ultima_build_worker_fixture>"
                "${CMAKE_C_COMPILER}" "${case}")
              set_tests_properties(compiler_lto_driver_${case} PROPERTIES SKIP_RETURN_CODE 77)
            endforeach()
            foreach(case IN ITEMS backend modes failure)
              add_test(NAME compiler_thinlto_driver_${case} COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_thinlto_driver.py"
                "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:ultima_build_worker_fixture>"
                "${CMAKE_C_COMPILER}" "${case}")
              set_tests_properties(compiler_thinlto_driver_${case} PROPERTIES SKIP_RETURN_CODE 77)
            endforeach()
            if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
              add_test(NAME compiler_link_cache_automatic COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_link_cache.py"
                "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:ultima_build_worker_fixture>"
                "${CMAKE_C_COMPILER}" automatic)
              set_tests_properties(compiler_link_cache_automatic PROPERTIES SKIP_RETURN_CODE 77)
            endif()
            foreach(case IN ITEMS basic invalidation output corruption external bypass failure concurrent)
              add_test(NAME compiler_link_cache_${case} COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_link_cache.py"
                "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:ultima_build_worker_fixture>"
                "${CMAKE_C_COMPILER}" "${case}")
            endforeach()
          endif()
        endif()

        add_executable(ultima_debug_scalar_fixture tests/debug_scalar_fixture.c src/compiler_debug.c)
        target_include_directories(ultima_debug_scalar_fixture PRIVATE ${LLVM_INCLUDE_DIRS} "${CMAKE_CURRENT_SOURCE_DIR}/include")
        target_compile_definitions(ultima_debug_scalar_fixture PRIVATE ${LLVM_DEFINITIONS})
        target_link_libraries(ultima_debug_scalar_fixture PRIVATE LLVM-C ${CMAKE_DL_LIBS})
        add_test(NAME compiler_debug_scalar_metadata COMMAND ultima_debug_scalar_fixture)

        # Runs only in build profiles with BUILD_TESTING=ON.
        add_custom_target(ultima_check ALL
                COMMAND ${CMAKE_CTEST_COMMAND} --output-on-failure -C $<CONFIG>
                DEPENDS Ultima UltimaBuild ultima_debug_scalar_fixture
                        ultima_compiler_arena_test
                        ultima_diagnostic_storage_test
                        ultima_compiler_strings_test
                        ultima_parser_storage_test
                        ultima_cpu_detect_test
                        ultima_ffi_fixture
                        ultima_structs_parser_test
                        ultima_structs_semantic_test
                        ultima_arrays_parser_test
                        ultima_arrays_semantic_test
                        ultima_text_parser_test
                        ultima_text_semantic_test
                        ultima_float_parser_test
                        ultima_float_semantic_test
                        ultima_integer_types_parser_test
                        ultima_void_parser_test
                        ultima_void_semantic_test
                        ultima_logical_parser_test
                        ultima_arithmetic_parser_test
                        ultima_locations_test
                        ultima_semantic_test
                        ultima_functions_parser_test
                        ultima_lexer_test
                        ultima_parser_types_test
                        ultima_large_literals_test
                        ultima_bool_parser_test
                        ultima_if_parser_test
                        ultima_assignment_parser_test
                        ultima_while_parser_test
                        ultima_loop_control_parser_test
                        ultima_for_parser_test
                        ultima_updates_parser_test
                WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
                COMMENT "Running Ultima lexer, parser, and native program tests"
                USES_TERMINAL
                VERBATIM)
        if(TARGET ultima_pdb_publication_fixture)
                add_dependencies(ultima_check ultima_pdb_publication_fixture)
        endif()
        if(TARGET ultima_pgo_cache_fixture)
                add_dependencies(ultima_check ultima_pgo_cache_fixture)
        endif()
        if(TARGET ultima_pgo_serializer_fixture)
                add_dependencies(ultima_check ultima_pgo_serializer_fixture)
        endif()
        if(TARGET ultima_thinlto_serializer_fixture)
                add_dependencies(ultima_check ultima_thinlto_serializer_fixture)
        endif()
        if(TARGET ultima_build_worker_fixture)
                add_dependencies(ultima_check ultima_build_worker_fixture)
        endif()
        if(TARGET ultima_virtual_memory_test)
                add_dependencies(ultima_check ultima_virtual_memory_test ultima_memory_protect_test)
        endif()
endif()
