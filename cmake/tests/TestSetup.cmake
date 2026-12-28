# Included from the root CMakeLists.txt in registration order.
        # Frontend tests share assertion-enabled objects, never production
        # objects: the production lexer has a cache version and Release may
        # define NDEBUG. Test lexer caching remains disabled as before.
        function(ultima_configure_frontend_test target)
                target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
                target_compile_options(${target} PRIVATE
                        $<$<C_COMPILER_ID:MSVC>:/UNDEBUG>
                        $<$<NOT:$<C_COMPILER_ID:MSVC>>:-UNDEBUG>)
                if(WIN32)
                        target_compile_definitions(${target} PRIVATE _CRT_SECURE_NO_WARNINGS)
                endif()
        endfunction()

        add_library(ultima_test_lexer_objects OBJECT ${ultima_lexer_sources})
        add_library(ultima_test_parser_objects OBJECT ${ultima_parser_sources})
        add_library(ultima_test_semantic_objects OBJECT ${ultima_semantic_sources})
        foreach(target IN ITEMS ultima_test_lexer_objects ultima_test_parser_objects ultima_test_semantic_objects)
                ultima_configure_frontend_test(${target})
        endforeach()

        function(ultima_add_frontend_test target source kind)
                add_executable(${target} ${source})
                ultima_configure_frontend_test(${target})
                target_sources(${target} PRIVATE $<TARGET_OBJECTS:ultima_test_lexer_objects>)
                if(kind STREQUAL "parser" OR kind STREQUAL "semantic")
                        target_sources(${target} PRIVATE $<TARGET_OBJECTS:ultima_test_parser_objects>)
                endif()
                if(kind STREQUAL "semantic")
                        target_sources(${target} PRIVATE $<TARGET_OBJECTS:ultima_test_semantic_objects>)
                elseif(NOT kind STREQUAL "parser" AND NOT kind STREQUAL "lexer")
                        message(FATAL_ERROR "Unknown frontend test kind: ${kind}")
                endif()
        endfunction()

        ultima_add_frontend_test(ultima_lexer_test tests/lexer_test.c lexer)

        ultima_add_frontend_test(ultima_parser_types_test tests/parser_types_test.c parser)

        ultima_add_frontend_test(ultima_large_literals_test tests/large_literals_test.c parser)

        ultima_add_frontend_test(ultima_bool_parser_test tests/bool_parser_test.c parser)

        ultima_add_frontend_test(ultima_if_parser_test tests/if_parser_test.c parser)

        ultima_add_frontend_test(ultima_assignment_parser_test tests/assignment_parser_test.c parser)

        ultima_add_frontend_test(ultima_while_parser_test tests/while_parser_test.c parser)

        ultima_add_frontend_test(ultima_loop_control_parser_test tests/loop_control_parser_test.c parser)

        ultima_add_frontend_test(ultima_for_parser_test tests/for_parser_test.c parser)

        ultima_add_frontend_test(ultima_functions_parser_test tests/functions_parser_test.c parser)

        ultima_add_frontend_test(ultima_updates_parser_test tests/updates_parser_test.c parser)

        # Void function parser and semantic checks.
        ultima_add_frontend_test(ultima_void_parser_test tests/void_parser_test.c parser)
        ultima_add_frontend_test(ultima_void_semantic_test tests/void_semantic_test.c semantic)

        # Logical expression parser checks (no LLVM dependency).
        ultima_add_frontend_test(ultima_logical_parser_test tests/logical_parser_test.c parser)

        # Arithmetic expression parser checks.
        ultima_add_frontend_test(ultima_arithmetic_parser_test tests/arithmetic_parser_test.c parser)

        # Semantic checking is independently testable without LLVM.
        ultima_add_frontend_test(ultima_semantic_test tests/semantic_test.c semantic)


        add_test(NAME void_parser COMMAND $<TARGET_FILE:ultima_void_parser_test>)
        add_test(NAME void_semantic COMMAND $<TARGET_FILE:ultima_void_semantic_test>)
        add_test(NAME logical_parser COMMAND $<TARGET_FILE:ultima_logical_parser_test>)
        add_test(NAME arithmetic_parser COMMAND $<TARGET_FILE:ultima_arithmetic_parser_test>)
        add_test(NAME semantic COMMAND $<TARGET_FILE:ultima_semantic_test>)
        add_test(NAME semantic_unknown_mode COMMAND $<TARGET_FILE:ultima_semantic_test> --invalid-test-mode)
        set_tests_properties(semantic_unknown_mode PROPERTIES WILL_FAIL TRUE)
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

