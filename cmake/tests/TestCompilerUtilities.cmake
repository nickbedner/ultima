# Included from the root CMakeLists.txt in registration order.
        # Python is optional; the compiler profiler has no Python dependency.
        find_package(Python3 COMPONENTS Interpreter QUIET)
        if(Python3_Interpreter_FOUND)
          add_test(NAME compiler_pipeline_benchmark_runner COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_benchmark_pipeline.py")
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

        add_executable(ultima_driver_utilities_test tests/driver_utilities_test.c
                tests/compiler_interfaces_test.c
                src/driver/compiler_dependencies.c src/driver/compiler_profile.c src/common/compiler_arena.c)
        ultima_configure_frontend_test(ultima_driver_utilities_test)
        file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/driver-utilities-test")
        add_test(NAME compiler_driver_dependencies COMMAND $<TARGET_FILE:ultima_driver_utilities_test> dependencies)
        set_tests_properties(compiler_driver_dependencies PROPERTIES
                WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/driver-utilities-test")
        add_test(NAME compiler_driver_profile_reset COMMAND $<TARGET_FILE:ultima_driver_utilities_test> reset)
        foreach(mode IN ITEMS json text)
                add_test(NAME compiler_driver_profile_${mode} COMMAND ${CMAKE_COMMAND}
                        "-DTEST_EXE=$<TARGET_FILE:ultima_driver_utilities_test>" "-DMODE=${mode}"
                        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_driver_profile.cmake")
        endforeach()

        add_executable(ultima_driver_link_test tests/driver_link_test.c
                src/driver/compiler_link.c src/driver/compiler_process.c src/driver/compiler_pdb.c src/common/compiler_arena.c)
        ultima_configure_frontend_test(ultima_driver_link_test)
        foreach(mode IN ITEMS quoting process link debug_link link_failure debug_failure)
                file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/driver-link-test/${mode}")
                add_test(NAME compiler_driver_link_${mode} COMMAND ${CMAKE_COMMAND}
                        "-DTEST_EXE=$<TARGET_FILE:ultima_driver_link_test>" "-DMODE=${mode}"
                        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_driver_link.cmake")
                set_tests_properties(compiler_driver_link_${mode} PROPERTIES
                        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/driver-link-test/${mode}")
        endforeach()

        add_executable(ultima_compiler_arena_test tests/compiler_arena_test.c src/common/compiler_arena.c)
        target_include_directories(ultima_compiler_arena_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
        add_test(NAME compiler_arena_unit COMMAND $<TARGET_FILE:ultima_compiler_arena_test>)
        add_test(NAME compiler_arena_recycle COMMAND $<TARGET_FILE:ultima_compiler_arena_test> recycle)
        add_test(NAME compiler_arena_worker_idle COMMAND $<TARGET_FILE:ultima_compiler_arena_test> worker_idle)
        add_test(NAME compiler_arena_zero_ranges COMMAND $<TARGET_FILE:ultima_compiler_arena_test> zero_ranges)
        add_test(NAME compiler_parser_scratch_lifetime COMMAND $<TARGET_FILE:ultima_semantic_test> parser_scratch)
        add_test(NAME compiler_parser_metadata_lifetime COMMAND $<TARGET_FILE:ultima_semantic_test> parser_metadata)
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

        ultima_add_frontend_test(ultima_compiler_strings_test tests/compiler_strings_test.c parser)
        add_test(NAME compiler_strings_unit COMMAND $<TARGET_FILE:ultima_compiler_strings_test>)
        ultima_add_frontend_test(ultima_parser_storage_test tests/parser_storage_test.c parser)
        add_test(NAME compiler_parser_storage COMMAND $<TARGET_FILE:ultima_parser_storage_test>)
        add_test(NAME compiler_parser_source_traversal COMMAND ${CMAKE_COMMAND}
                "-DTEST_EXE=$<TARGET_FILE:ultima_parser_storage_test>"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/parser-source-traversal"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_parser_sources.cmake")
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
                src/common/diagnostic.c src/common/compiler_arena.c)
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
        add_test(NAME compiler_semantic_alias_index COMMAND $<TARGET_FILE:ultima_semantic_test> alias_index)
        add_test(NAME compiler_comptime_fill COMMAND $<TARGET_FILE:ultima_semantic_test> comptime_fill)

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

