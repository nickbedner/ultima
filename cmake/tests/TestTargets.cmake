# Included from the root CMakeLists.txt in registration order.
        add_executable(ultima_native_symbols_test tests/native_symbols_test.c
                src/backend/compiler_native_symbols.c src/backend/compiler_native_types.c src/common/compiler_arena.c)
        ultima_configure_frontend_test(ultima_native_symbols_test)
        target_include_directories(ultima_native_symbols_test PRIVATE ${LLVM_INCLUDE_DIRS} "${CMAKE_CURRENT_SOURCE_DIR}/src/backend")
        target_compile_definitions(ultima_native_symbols_test PRIVATE ${LLVM_DEFINITIONS})
        target_link_libraries(ultima_native_symbols_test PRIVATE LLVM-C ${CMAKE_DL_LIBS})
        foreach(mode IN ITEMS bindings functions stack types)
                add_test(NAME compiler_native_symbols_${mode} COMMAND $<TARGET_FILE:ultima_native_symbols_test> ${mode})
        endforeach()

        add_executable(ultima_debug_scalar_fixture tests/debug_scalar_fixture.c src/backend/compiler_debug.c)
        target_include_directories(ultima_debug_scalar_fixture PRIVATE ${LLVM_INCLUDE_DIRS} "${CMAKE_CURRENT_SOURCE_DIR}/include")
        target_compile_definitions(ultima_debug_scalar_fixture PRIVATE ${LLVM_DEFINITIONS})
        target_link_libraries(ultima_debug_scalar_fixture PRIVATE LLVM-C ${CMAKE_DL_LIBS})
        add_test(NAME compiler_debug_scalar_metadata COMMAND ultima_debug_scalar_fixture)

        include("${CMAKE_CURRENT_SOURCE_DIR}/tests/math_migration_native.cmake")
        if(TARGET ultima_math_migration_check)
                add_dependencies(ultima_math_migration_check ultima_native_symbols_test)
                set_tests_properties(compiler_native_symbols_bindings compiler_native_symbols_functions
                        compiler_native_symbols_stack compiler_native_symbols_types PROPERTIES LABELS math_migration_native)
        endif()

        # Keep the full gate's build prerequisites explicit. Check them against
        # the configured fixture targets so adding a test executable cannot
        # silently leave a fresh full-validation build incomplete.
        set(ultima_check_dependencies
                Ultima UltimaBuild ultima_debug_scalar_fixture ultima_native_symbols_test
                        ultima_bootstrap_lexer_reference
                        ultima_compiler_arena_test
                        ultima_driver_utilities_test
                        ultima_driver_link_test
                        ultima_diagnostic_storage_test
                        ultima_compiler_strings_test
                        ultima_parser_storage_test
                        ultima_cpu_detect_test
                        ultima_real_math_runtime_test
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
        )
        foreach(fixture IN ITEMS ultima_pdb_publication_fixture ultima_pgo_cache_fixture
                ultima_pgo_serializer_fixture ultima_thinlto_serializer_fixture
                ultima_build_worker_fixture ultima_worker_pipe_fixture
                ultima_virtual_memory_test ultima_memory_protect_test ultima_bootstrap_file_host
                ultima_bootstrap_link_host_test)
                if(TARGET ${fixture})
                        list(APPEND ultima_check_dependencies ${fixture})
                endif()
        endforeach()
        get_property(ultima_registered_targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
        foreach(target IN LISTS ultima_registered_targets)
                get_target_property(kind ${target} TYPE)
                if(kind STREQUAL "EXECUTABLE" OR kind STREQUAL "STATIC_LIBRARY")
                        if(NOT target IN_LIST ultima_check_dependencies)
                                message(FATAL_ERROR "Full regression gate is missing fixture dependency: ${target}")
                        endif()
                endif()
        endforeach()

        # Keep the text report even on failure. JUnit is optional on old CMake.
        set(ultima_check_report_dir "${CMAKE_BINARY_DIR}/validation/$<CONFIG>")
        set(ultima_check_args --output-on-failure -C $<CONFIG>
                --output-log "${ultima_check_report_dir}/ctest.log")
        if(CMAKE_VERSION VERSION_GREATER_EQUAL "3.17")
                list(APPEND ultima_check_args --no-tests=error)
        endif()
        if(CMAKE_VERSION VERSION_GREATER_EQUAL "3.21")
                list(APPEND ultima_check_args --output-junit "${ultima_check_report_dir}/ctest.xml")
        endif()
        add_custom_target(ultima_check ALL
                COMMAND ${CMAKE_COMMAND} -E make_directory "${ultima_check_report_dir}"
                COMMAND ${CMAKE_CTEST_COMMAND} ${ultima_check_args}
                DEPENDS ${ultima_check_dependencies}
                WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
                COMMENT "Running Ultima lexer, parser, and native program tests"
                USES_TERMINAL
                VERBATIM)

        # Recheck the reported Part 182 failures without replacing the full report.
        set(ultima_stabilization_report_dir "${ultima_check_report_dir}/stabilization")
        set(ultima_stabilization_args --output-on-failure -C $<CONFIG>
                --output-log "${ultima_stabilization_report_dir}/ctest.log"
                -R "^(reject_arrays_missing_assignment|reject_structs_bad_array_field|reject_structs_bad_whole_assignment|reject_struct_values_bad_compound|reject_dimension_object_overflow|reject_signature_overflow|reject_union_array_assignment|library_math_separate_migrated|program_view_pointer_parameters|math_library_separate|asm_memory_instructions|compiler_arrays_compact|compiler_arrays_aggregates|compiler_link_cache_coff_archive|compiler_link_cache_coff_native|compiler_persistent_workers_profile|compiler_worker_notifications_ultima|compiler_worker_ipc_windows|compiler_pgo_cache_keys|compiler_debug_scalar_metadata|program_regression_array_operations)$")
        if(CMAKE_VERSION VERSION_GREATER_EQUAL "3.17")
                list(APPEND ultima_stabilization_args --no-tests=error)
        endif()
        if(CMAKE_VERSION VERSION_GREATER_EQUAL "3.21")
                list(APPEND ultima_stabilization_args --output-junit "${ultima_stabilization_report_dir}/ctest.xml")
        endif()
        add_custom_target(ultima_stabilization_check
                COMMAND ${CMAKE_COMMAND} -E make_directory "${ultima_stabilization_report_dir}"
                COMMAND ${CMAKE_CTEST_COMMAND} ${ultima_stabilization_args}
                DEPENDS ${ultima_check_dependencies}
                WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
                USES_TERMINAL VERBATIM)

        # Verify actual configured production source ownership, not a second
        # hand-maintained list in the audit script.
        if(Python3_Interpreter_FOUND)
                get_target_property(audit_compiler_sources Ultima SOURCES)
                get_target_property(audit_build_sources UltimaBuild SOURCES)
                file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/compiler-source-ownership.txt"
                        CONTENT "compiler=${audit_compiler_sources}\nbuild=${audit_build_sources}\nruntime=${ultima_runtime_source}\n")
                add_test(NAME compiler_architecture_boundaries
                        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_compiler_architecture.py"
                                "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_BINARY_DIR}/compiler-source-ownership.txt")
        endif()
