# Stage 0 compiles the experimental native lexer; the old C lexer is only
# a differential oracle. Neither the production lexer nor its cache changes.
add_library(ultima_bootstrap_lexer_reference STATIC tests/bootstrap_lexer_reference.c)
ultima_configure_frontend_test(ultima_bootstrap_lexer_reference)
# Stage 0 links generated programs with the native Clang driver's default
# static release CRT on Windows/MSVC. CMake's default DLL CRT produces
# __imp_* references and conflicting default libraries in these archives.
# Compile a separate, assertion-enabled oracle for that ABI; do not change
# the shared lexer objects consumed by the ordinary C test executables.
if(WIN32 AND (MSVC OR CMAKE_C_SIMULATE_ID STREQUAL "MSVC"))
        target_sources(ultima_bootstrap_lexer_reference PRIVATE ${ultima_lexer_sources})
        set_property(TARGET ultima_bootstrap_lexer_reference PROPERTY MSVC_RUNTIME_LIBRARY MultiThreaded)
else()
        target_sources(ultima_bootstrap_lexer_reference PRIVATE $<TARGET_OBJECTS:ultima_test_lexer_objects>)
endif()
target_compile_definitions(ultima_bootstrap_lexer_reference PRIVATE
        ULTIMA_BOOTSTRAP_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME bootstrap_lexer_parity
        COMMAND ${CMAKE_COMMAND}
        "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
        "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_lexer.ult"
        "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_lexer.txt"
        "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_lexer_parity"
        "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
        "-DLINK_FILE=$<TARGET_FILE:ultima_bootstrap_lexer_reference>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
set_tests_properties(bootstrap_lexer_parity PROPERTIES LABELS bootstrap)

# The bootstrap arena uses the same explicitly linked VM API as native programs.
if(WIN32 OR CMAKE_SYSTEM_NAME STREQUAL "Linux")
        set(bootstrap_vm_link_args)
        if(WIN32)
                list(APPEND bootstrap_vm_link_args "-DLINK_LIBRARY=kernel32")
        endif()
        add_test(NAME bootstrap_memory
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_memory.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_memory.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_memory"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=${CMAKE_CURRENT_SOURCE_DIR}/lib/memory.c"
                ${bootstrap_vm_link_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        set_tests_properties(bootstrap_memory PROPERTIES LABELS bootstrap)
        add_test(NAME bootstrap_tokens
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_tokens.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_tokens.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_tokens"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=${CMAKE_CURRENT_SOURCE_DIR}/lib/memory.c"
                ${bootstrap_vm_link_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        set_tests_properties(bootstrap_tokens PROPERTIES LABELS bootstrap)
        add_test(NAME bootstrap_ast
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_ast.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_ast.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_ast"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=${CMAKE_CURRENT_SOURCE_DIR}/lib/memory.c"
                ${bootstrap_vm_link_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        set_tests_properties(bootstrap_ast PROPERTIES LABELS bootstrap)
        add_test(NAME bootstrap_expression
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_expression.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_expression.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_expression"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=${CMAKE_CURRENT_SOURCE_DIR}/lib/memory.c"
                ${bootstrap_vm_link_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        set_tests_properties(bootstrap_expression PROPERTIES LABELS bootstrap)
        add_test(NAME bootstrap_statement
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_statement.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_statement.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_statement"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=${CMAKE_CURRENT_SOURCE_DIR}/lib/memory.c"
                ${bootstrap_vm_link_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        set_tests_properties(bootstrap_statement PROPERTIES LABELS bootstrap)
        add_test(NAME bootstrap_type
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_type.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_type.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_type"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=${CMAKE_CURRENT_SOURCE_DIR}/lib/memory.c"
                ${bootstrap_vm_link_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        set_tests_properties(bootstrap_type PROPERTIES LABELS bootstrap)
        add_test(NAME bootstrap_declaration
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_declaration.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_declaration.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_declaration"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=${CMAKE_CURRENT_SOURCE_DIR}/lib/memory.c"
                ${bootstrap_vm_link_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        set_tests_properties(bootstrap_declaration PROPERTIES LABELS bootstrap)
        add_test(NAME bootstrap_program
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_program.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_program.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_program"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=${CMAKE_CURRENT_SOURCE_DIR}/lib/memory.c"
                ${bootstrap_vm_link_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        set_tests_properties(bootstrap_program PROPERTIES LABELS bootstrap)
        add_test(NAME bootstrap_record
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_record.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_record.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_record"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=${CMAKE_CURRENT_SOURCE_DIR}/lib/memory.c"
                ${bootstrap_vm_link_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        set_tests_properties(bootstrap_record PROPERTIES LABELS bootstrap)
        add_test(NAME bootstrap_enum_callback
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_enum_callback.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_enum_callback.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_enum_callback"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=${CMAKE_CURRENT_SOURCE_DIR}/lib/memory.c"
                ${bootstrap_vm_link_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        set_tests_properties(bootstrap_enum_callback PROPERTIES LABELS bootstrap)
        add_test(NAME bootstrap_method
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_method.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_method.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_method"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=${CMAKE_CURRENT_SOURCE_DIR}/lib/memory.c"
                ${bootstrap_vm_link_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        set_tests_properties(bootstrap_method PROPERTIES LABELS bootstrap)
        add_test(NAME bootstrap_operator
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_operator.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_operator.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_operator"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=${CMAKE_CURRENT_SOURCE_DIR}/lib/memory.c"
                ${bootstrap_vm_link_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        set_tests_properties(bootstrap_operator PROPERTIES LABELS bootstrap)
        add_test(NAME bootstrap_loops
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_loops.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_loops.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_loops"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=${CMAKE_CURRENT_SOURCE_DIR}/lib/memory.c"
                ${bootstrap_vm_link_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        set_tests_properties(bootstrap_loops PROPERTIES LABELS bootstrap)
        add_test(NAME bootstrap_iteration
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_iteration.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_iteration.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_iteration"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=${CMAKE_CURRENT_SOURCE_DIR}/lib/memory.c"
                ${bootstrap_vm_link_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        set_tests_properties(bootstrap_iteration PROPERTIES LABELS bootstrap)
        add_test(NAME bootstrap_switch
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_switch.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_switch.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_switch"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=${CMAKE_CURRENT_SOURCE_DIR}/lib/memory.c"
                ${bootstrap_vm_link_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        set_tests_properties(bootstrap_switch PROPERTIES LABELS bootstrap)
        add_test(NAME bootstrap_switch_expression
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_switch_expression.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_switch_expression.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_switch_expression"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=${CMAKE_CURRENT_SOURCE_DIR}/lib/memory.c"
                ${bootstrap_vm_link_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        set_tests_properties(bootstrap_switch_expression PROPERTIES LABELS bootstrap)
        add_test(NAME bootstrap_scope_exit
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_scope_exit.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_scope_exit.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_scope_exit"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=${CMAKE_CURRENT_SOURCE_DIR}/lib/memory.c"
                ${bootstrap_vm_link_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        set_tests_properties(bootstrap_scope_exit PROPERTIES LABELS bootstrap)
        add_test(NAME bootstrap_type_queries
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_type_queries.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_type_queries.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_type_queries"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=${CMAKE_CURRENT_SOURCE_DIR}/lib/memory.c"
                ${bootstrap_vm_link_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        set_tests_properties(bootstrap_type_queries PROPERTIES LABELS bootstrap)
        add_test(NAME bootstrap_simd
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_simd.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_simd.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_simd"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=${CMAKE_CURRENT_SOURCE_DIR}/lib/memory.c"
                ${bootstrap_vm_link_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        set_tests_properties(bootstrap_simd PROPERTIES LABELS bootstrap)
        add_test(NAME bootstrap_layout
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_layout.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_layout.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_layout"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=${CMAKE_CURRENT_SOURCE_DIR}/lib/memory.c"
                ${bootstrap_vm_link_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        set_tests_properties(bootstrap_layout PROPERTIES LABELS bootstrap)
        add_test(NAME bootstrap_views
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_views.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_views.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_views"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=${CMAKE_CURRENT_SOURCE_DIR}/lib/memory.c"
                ${bootstrap_vm_link_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        set_tests_properties(bootstrap_views PROPERTIES LABELS bootstrap)
        add_test(NAME bootstrap_alignment
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_alignment.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_alignment.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_alignment"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=${CMAKE_CURRENT_SOURCE_DIR}/lib/memory.c"
                ${bootstrap_vm_link_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        set_tests_properties(bootstrap_alignment PROPERTIES LABELS bootstrap)
        add_test(NAME bootstrap_attributes
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_attributes.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_attributes.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_attributes"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=${CMAKE_CURRENT_SOURCE_DIR}/lib/memory.c"
                ${bootstrap_vm_link_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        set_tests_properties(bootstrap_attributes PROPERTIES LABELS bootstrap)
        add_test(NAME bootstrap_assembly
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_assembly.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_assembly.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_assembly"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=${CMAKE_CURRENT_SOURCE_DIR}/lib/memory.c"
                ${bootstrap_vm_link_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        set_tests_properties(bootstrap_assembly PROPERTIES LABELS bootstrap)
        add_test(NAME bootstrap_conditional
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_conditional.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_conditional.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_conditional"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=${CMAKE_CURRENT_SOURCE_DIR}/lib/memory.c"
                ${bootstrap_vm_link_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        set_tests_properties(bootstrap_conditional PROPERTIES LABELS bootstrap)
        # Test-only OS ABI bridge plus the existing virtual-memory implementation.
        add_library(ultima_bootstrap_file_host STATIC bootstrap/file_host.c bootstrap/native_host.c bootstrap/link_host.c lib/memory.c)
        target_include_directories(ultima_bootstrap_file_host PRIVATE ${LLVM_INCLUDE_DIRS})
        target_compile_definitions(ultima_bootstrap_file_host PRIVATE ${LLVM_DEFINITIONS})
        # This archive is also linked by Stage 0 and later bootstrap stages,
        # not by CMake. Match their static release CRT in every configuration.
        if(WIN32 AND (MSVC OR CMAKE_C_SIMULATE_ID STREQUAL "MSVC"))
                set_property(TARGET ultima_bootstrap_file_host PROPERTY MSVC_RUNTIME_LIBRARY MultiThreaded)
        endif()
        add_dependencies(ultima_bootstrap_lexer_reference ultima_bootstrap_file_host)
        # Exercise the platform bridge directly, independently of LLVM and Stage 0.
        add_executable(ultima_bootstrap_link_host_test tests/bootstrap_link_host_test.c
                bootstrap/link_host.c bootstrap/file_host.c)
        add_dependencies(ultima_bootstrap_lexer_reference ultima_bootstrap_link_host_test)
        add_test(NAME bootstrap_link_host
                COMMAND $<TARGET_FILE:ultima_bootstrap_link_host_test>
                "$<TARGET_FILE:ultima_bootstrap_link_host_test>" "${CMAKE_CURRENT_BINARY_DIR}")
        set_tests_properties(bootstrap_link_host PROPERTIES LABELS bootstrap TIMEOUT 60)
        file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_file_fixtures/"
                DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_files")
        add_test(NAME bootstrap_files
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_files.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_files.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_files"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=$<TARGET_FILE:ultima_bootstrap_file_host>"
                ${bootstrap_vm_link_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        set_tests_properties(bootstrap_files PROPERTIES LABELS bootstrap)
        add_test(NAME bootstrap_symbols
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_symbols.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_symbols.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_symbols"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=${CMAKE_CURRENT_SOURCE_DIR}/lib/memory.c"
                ${bootstrap_vm_link_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        set_tests_properties(bootstrap_symbols PROPERTIES LABELS bootstrap)
        file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_collect_fixtures/"
                DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_collect")
        add_test(NAME bootstrap_collect
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_collect.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_collect.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_collect"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=$<TARGET_FILE:ultima_bootstrap_file_host>"
                ${bootstrap_vm_link_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        set_tests_properties(bootstrap_collect PROPERTIES LABELS bootstrap)
        add_test(NAME bootstrap_semantic_types
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_semantic_types.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_semantic_types.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_semantic_types"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=${CMAKE_CURRENT_SOURCE_DIR}/lib/memory.c"
                ${bootstrap_vm_link_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        set_tests_properties(bootstrap_semantic_types PROPERTIES LABELS bootstrap)
        file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_resolve_fixtures/"
                DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_resolve_types")
        add_test(NAME bootstrap_resolve_types
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_resolve_types.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_resolve_types.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_resolve_types"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=$<TARGET_FILE:ultima_bootstrap_file_host>"
                ${bootstrap_vm_link_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        set_tests_properties(bootstrap_resolve_types PROPERTIES LABELS bootstrap)
        file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_physical_fixtures/"
                DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_physical_layout")
        add_test(NAME bootstrap_physical_layout
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_physical_layout.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_physical_layout.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_physical_layout"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=$<TARGET_FILE:ultima_bootstrap_file_host>"
                ${bootstrap_vm_link_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        set_tests_properties(bootstrap_physical_layout PROPERTIES LABELS bootstrap)
        file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_vector_fixtures/"
                DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_semantic_vectors")
        add_test(NAME bootstrap_semantic_vectors
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_semantic_vectors.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_semantic_vectors.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_semantic_vectors"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=$<TARGET_FILE:ultima_bootstrap_file_host>"
                ${bootstrap_vm_link_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        set_tests_properties(bootstrap_semantic_vectors PROPERTIES LABELS bootstrap)
        file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_view_semantic_fixtures/"
                DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_semantic_views")
        add_test(NAME bootstrap_semantic_views
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_semantic_views.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_semantic_views.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_semantic_views"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=$<TARGET_FILE:ultima_bootstrap_file_host>"
                ${bootstrap_vm_link_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        set_tests_properties(bootstrap_semantic_views PROPERTIES LABELS bootstrap)
        file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_split_fixtures/"
                DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_split_layout")
        add_test(NAME bootstrap_split_layout
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_split_layout.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_split_layout.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_split_layout"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=$<TARGET_FILE:ultima_bootstrap_file_host>"
                ${bootstrap_vm_link_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        set_tests_properties(bootstrap_split_layout PROPERTIES LABELS bootstrap)
        file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_signature_fixtures/"
                DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_signatures")
        add_test(NAME bootstrap_signatures
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_signatures.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_signatures.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_signatures"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=$<TARGET_FILE:ultima_bootstrap_file_host>"
                ${bootstrap_vm_link_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        set_tests_properties(bootstrap_signatures PROPERTIES LABELS bootstrap)
        file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_overload_fixtures/"
                DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_overloads")
        add_test(NAME bootstrap_overloads
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_overloads.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_overloads.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_overloads"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=$<TARGET_FILE:ultima_bootstrap_file_host>"
                ${bootstrap_vm_link_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        set_tests_properties(bootstrap_overloads PROPERTIES LABELS bootstrap)
        file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_binding_fixtures/"
                DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_bindings")
        add_test(NAME bootstrap_bindings
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_bindings.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_bindings.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_bindings"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=$<TARGET_FILE:ultima_bootstrap_file_host>"
                ${bootstrap_vm_link_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        set_tests_properties(bootstrap_bindings PROPERTIES LABELS bootstrap)
        file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_expr_type_fixtures/"
                DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_expression_types")
        add_test(NAME bootstrap_expression_types
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_expression_types.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_expression_types.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_expression_types"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=$<TARGET_FILE:ultima_bootstrap_file_host>"
                ${bootstrap_vm_link_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        set_tests_properties(bootstrap_expression_types PROPERTIES LABELS bootstrap)
        file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_pointer_fixtures/"
                DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_pointer_types")
        add_test(NAME bootstrap_pointer_types
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_pointer_types.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_pointer_types.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_pointer_types"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=$<TARGET_FILE:ultima_bootstrap_file_host>"
                ${bootstrap_vm_link_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        set_tests_properties(bootstrap_pointer_types PROPERTIES LABELS bootstrap)
        file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_access_fixtures/"
                DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_access_types")
        add_test(NAME bootstrap_access_types
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_access_types.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_access_types.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_access_types"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=$<TARGET_FILE:ultima_bootstrap_file_host>"
                ${bootstrap_vm_link_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        set_tests_properties(bootstrap_access_types PROPERTIES LABELS bootstrap)
        file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_cast_fixtures/"
                DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_cast_types")
        add_test(NAME bootstrap_cast_types
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_cast_types.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_cast_types.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_cast_types"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=$<TARGET_FILE:ultima_bootstrap_file_host>"
                ${bootstrap_vm_link_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        set_tests_properties(bootstrap_cast_types PROPERTIES LABELS bootstrap)
        file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_call_fixtures/"
                DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_call_types")
        add_test(NAME bootstrap_call_types
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_call_types.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_call_types.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_call_types"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=$<TARGET_FILE:ultima_bootstrap_file_host>"
                ${bootstrap_vm_link_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        set_tests_properties(bootstrap_call_types PROPERTIES LABELS bootstrap)
        file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_init_fixtures/"
                DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_initializer_types")
        add_test(NAME bootstrap_initializer_types
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_initializer_types.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_initializer_types.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_initializer_types"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=$<TARGET_FILE:ultima_bootstrap_file_host>"
                ${bootstrap_vm_link_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        set_tests_properties(bootstrap_initializer_types PROPERTIES LABELS bootstrap)
        file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_statement_type_fixtures/"
                DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_statement_types")
        add_test(NAME bootstrap_statement_types
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_statement_types.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_statement_types.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_statement_types"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=$<TARGET_FILE:ultima_bootstrap_file_host>"
                ${bootstrap_vm_link_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        set_tests_properties(bootstrap_statement_types PROPERTIES LABELS bootstrap)
        file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_flow_fixtures/"
                DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_flow_types")
        add_test(NAME bootstrap_flow_types
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_flow_types.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_flow_types.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_flow_types"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=$<TARGET_FILE:ultima_bootstrap_file_host>"
                ${bootstrap_vm_link_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        set_tests_properties(bootstrap_flow_types PROPERTIES LABELS bootstrap)
        file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_constant_fixtures/"
                DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_constant_eval")
        add_test(NAME bootstrap_constant_eval
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_constant_eval.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_constant_eval.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_constant_eval"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=$<TARGET_FILE:ultima_bootstrap_file_host>"
                ${bootstrap_vm_link_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        set_tests_properties(bootstrap_constant_eval PROPERTIES LABELS bootstrap)
        file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_global_fixtures/"
                DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_global_types")
        add_test(NAME bootstrap_global_types
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_global_types.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_global_types.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_global_types"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=$<TARGET_FILE:ultima_bootstrap_file_host>"
                ${bootstrap_vm_link_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        set_tests_properties(bootstrap_global_types PROPERTIES LABELS bootstrap)
        file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_unit_fixtures/"
                DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_unit")
        add_test(NAME bootstrap_unit
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_unit.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_unit.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_unit"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=$<TARGET_FILE:ultima_bootstrap_file_host>"
                ${bootstrap_vm_link_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_ultima_test.cmake")
        set_tests_properties(bootstrap_unit PROPERTIES LABELS bootstrap)
        # Standalone semantic-only checker, built by Stage 0 rather than C.
        set(bootstrap_checkpoint_args
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/bootstrap/check.ult"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=$<TARGET_FILE:ultima_bootstrap_file_host>"
                ${bootstrap_vm_link_args})
        add_custom_target(ultima_bootstrap_frontend
                COMMAND ${CMAKE_COMMAND} ${bootstrap_checkpoint_args}
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/bootstrap-frontend"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_bootstrap_checkpoint.cmake"
                DEPENDS Ultima ultima_bootstrap_file_host
                VERBATIM USES_TERMINAL)
        add_test(NAME bootstrap_checkpoint
                COMMAND ${CMAKE_COMMAND} ${bootstrap_checkpoint_args}
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_checkpoint"
                "-DFIXTURES=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_unit_fixtures"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_bootstrap_checkpoint.cmake")
        set_tests_properties(bootstrap_checkpoint PROPERTIES LABELS bootstrap TIMEOUT 420)
        add_custom_target(ultima_bootstrap_self_check
                COMMAND ${CMAKE_COMMAND}
                "-DPROGRAM=${CMAKE_CURRENT_BINARY_DIR}/bootstrap-frontend/UltimaBootstrap${CMAKE_EXECUTABLE_SUFFIX}"
                "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/bootstrap/check.ult"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_bootstrap_self_check.cmake"
                DEPENDS ultima_bootstrap_frontend
                VERBATIM USES_TERMINAL)
        # The original checker gate covers only the frontend. This additional
        # gate exercises the complete compiler source including LLVM lowering.
        add_custom_target(ultima_bootstrap_compiler_self_check
                COMMAND ${CMAKE_COMMAND}
                "-DPROGRAM=${CMAKE_CURRENT_BINARY_DIR}/bootstrap-frontend/UltimaBootstrap${CMAKE_EXECUTABLE_SUFFIX}"
                "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/bootstrap/compile.ult"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_bootstrap_self_check.cmake"
                DEPENDS ultima_bootstrap_frontend
                VERBATIM USES_TERMINAL)
        unset(bootstrap_checkpoint_args)
        unset(bootstrap_vm_link_args)
endif()

# Direct LLVM C ABI smoke test; no frontend or VM host dependency. Use the
# exact library selected by the production compiler, including its import lib.
if(WIN32)
        set(bootstrap_llvm_link "$<TARGET_LINKER_FILE:LLVM-C>")
else()
        set(bootstrap_llvm_link "$<TARGET_FILE:LLVM-C>")
endif()
add_test(NAME bootstrap_llvm_backend
        COMMAND ${CMAKE_COMMAND}
        "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
        "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_llvm.ult"
        "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_llvm.txt"
        "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_llvm_backend"
        "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
        "-DLINK_FILE=${bootstrap_llvm_link}"
        "-DLLVM_RUNTIME=$<TARGET_FILE:LLVM-C>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_bootstrap_llvm.cmake")
set_tests_properties(bootstrap_llvm_backend PROPERTIES LABELS bootstrap TIMEOUT 120)
# The type lowering test also uses semantic tables and the VM/file host.
if(TARGET ultima_bootstrap_file_host)
        set(bootstrap_llvm_type_vm_args)
        if(WIN32)
                list(APPEND bootstrap_llvm_type_vm_args "-DLINK_LIBRARY=kernel32")
        endif()
        add_test(NAME bootstrap_llvm_types
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_llvm_types.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_llvm_types.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_llvm_types"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=${bootstrap_llvm_link}"
                "-DEXTRA_LINK_FILE=$<TARGET_FILE:ultima_bootstrap_file_host>"
                "-DLLVM_RUNTIME=$<TARGET_FILE:LLVM-C>"
                ${bootstrap_llvm_type_vm_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_bootstrap_llvm.cmake")
        set_tests_properties(bootstrap_llvm_types PROPERTIES LABELS bootstrap TIMEOUT 120)
        add_test(NAME bootstrap_llvm_records
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_llvm_records.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_llvm_records.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_llvm_records"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=${bootstrap_llvm_link}"
                "-DEXTRA_LINK_FILE=$<TARGET_FILE:ultima_bootstrap_file_host>"
                "-DLLVM_RUNTIME=$<TARGET_FILE:LLVM-C>"
                ${bootstrap_llvm_type_vm_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_bootstrap_llvm.cmake")
        set_tests_properties(bootstrap_llvm_records PROPERTIES LABELS bootstrap TIMEOUT 120)
        file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_llvm_function_fixtures/"
                DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_llvm_functions")
        add_test(NAME bootstrap_llvm_functions
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_llvm_functions.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_llvm_functions.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_llvm_functions"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=${bootstrap_llvm_link}"
                "-DEXTRA_LINK_FILE=$<TARGET_FILE:ultima_bootstrap_file_host>"
                "-DLLVM_RUNTIME=$<TARGET_FILE:LLVM-C>"
                ${bootstrap_llvm_type_vm_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_bootstrap_llvm.cmake")
        set_tests_properties(bootstrap_llvm_functions PROPERTIES LABELS bootstrap TIMEOUT 120)
        file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_llvm_scalar_fixtures/"
                DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_llvm_scalar")
        add_test(NAME bootstrap_llvm_scalar
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_llvm_scalar.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_llvm_scalar.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_llvm_scalar"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=${bootstrap_llvm_link}"
                "-DEXTRA_LINK_FILE=$<TARGET_FILE:ultima_bootstrap_file_host>"
                "-DLLVM_RUNTIME=$<TARGET_FILE:LLVM-C>"
                ${bootstrap_llvm_type_vm_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_bootstrap_llvm.cmake")
        set_tests_properties(bootstrap_llvm_scalar PROPERTIES LABELS bootstrap TIMEOUT 120)
        file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_llvm_global_fixtures/"
                DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_llvm_globals")
        add_test(NAME bootstrap_llvm_globals
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_llvm_globals.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_llvm_globals.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_llvm_globals"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=${bootstrap_llvm_link}"
                "-DEXTRA_LINK_FILE=$<TARGET_FILE:ultima_bootstrap_file_host>"
                "-DLLVM_RUNTIME=$<TARGET_FILE:LLVM-C>"
                ${bootstrap_llvm_type_vm_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_bootstrap_llvm.cmake")
        set_tests_properties(bootstrap_llvm_globals PROPERTIES LABELS bootstrap TIMEOUT 120)
        file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_compile_fixtures/"
                DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_compile_ir")
        add_test(NAME bootstrap_compile_ir
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_compile_ir.ult"
                "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/bootstrap_compile_ir.txt"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_compile_ir"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=${bootstrap_llvm_link}"
                "-DEXTRA_LINK_FILE=$<TARGET_FILE:ultima_bootstrap_file_host>"
                "-DLLVM_RUNTIME=$<TARGET_FILE:LLVM-C>"
                ${bootstrap_llvm_type_vm_args}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_bootstrap_llvm.cmake")
        set_tests_properties(bootstrap_compile_ir PROPERTIES LABELS bootstrap TIMEOUT 180)
        set(bootstrap_compile_args
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/bootstrap/compile.ult"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DLINK_FILE=${bootstrap_llvm_link}"
                "-DEXTRA_LINK_FILE=$<TARGET_FILE:ultima_bootstrap_file_host>"
                "-DLLVM_RUNTIME=$<TARGET_FILE:LLVM-C>"
                ${bootstrap_llvm_type_vm_args})
        add_custom_target(ultima_bootstrap_ir
                COMMAND ${CMAKE_COMMAND} ${bootstrap_compile_args}
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/bootstrap-ir"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_bootstrap_compile.cmake"
                DEPENDS Ultima ultima_bootstrap_file_host
                VERBATIM USES_TERMINAL)
        add_custom_target(ultima_bootstrap_stage2
                COMMAND ${CMAKE_COMMAND}
                "-DPROGRAM=${CMAKE_CURRENT_BINARY_DIR}/bootstrap-ir/UltimaBootstrapIR${CMAKE_EXECUTABLE_SUFFIX}"
                "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/bootstrap/compile.ult"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/bootstrap-stage2"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DNATIVE_LINKER=${CMAKE_C_COMPILER}"
                "-DRUNTIME_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/src/runtime.c"
                "-DHOST_LIBRARY=$<TARGET_FILE:ultima_bootstrap_file_host>"
                "-DLLVM_LIBRARY=${bootstrap_llvm_link}"
                "-DLLVM_RUNTIME=$<TARGET_FILE:LLVM-C>"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_bootstrap_stage2.cmake"
                DEPENDS ultima_bootstrap_ir
                VERBATIM USES_TERMINAL)
        # Opt-in clean, strict Stage 1 -> 2 -> 3 fixed-point verification.
        # Separate from the manual Stage 2 target, so its output is not reused.
        set(ULTIMA_BOOTSTRAP_VERIFY_WORK_DIR "${CMAKE_CURRENT_BINARY_DIR}/bootstrap-verify"
                CACHE PATH "Fresh directory for strict bootstrap verification artifacts")
        add_custom_target(ultima_bootstrap_verify
                COMMAND ${CMAKE_COMMAND}
                "-DPROGRAM=${CMAKE_CURRENT_BINARY_DIR}/bootstrap-ir/UltimaBootstrapIR${CMAKE_EXECUTABLE_SUFFIX}"
                "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/bootstrap/compile.ult"
                "-DFIXTURES=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_compile_fixtures"
                "-DWORK_DIR=${ULTIMA_BOOTSTRAP_VERIFY_WORK_DIR}"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                "-DNATIVE_LINKER=${CMAKE_C_COMPILER}"
                "-DRUNTIME_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/src/runtime.c"
                "-DHOST_LIBRARY=$<TARGET_FILE:ultima_bootstrap_file_host>"
                "-DLLVM_LIBRARY=${bootstrap_llvm_link}"
                "-DLLVM_RUNTIME=$<TARGET_FILE:LLVM-C>"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_bootstrap_verify.cmake"
                DEPENDS ultima_bootstrap_ir
                VERBATIM USES_TERMINAL)
        add_test(NAME bootstrap_compile_driver
                COMMAND ${CMAKE_COMMAND} ${bootstrap_compile_args}
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/bootstrap_compile_driver"
                "-DFIXTURES=${CMAKE_CURRENT_SOURCE_DIR}/tests/bootstrap_compile_fixtures"
                "-DNATIVE_LINKER=${CMAKE_C_COMPILER}"
                "-DRUNTIME_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/src/runtime.c"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_bootstrap_compile.cmake")
        set_tests_properties(bootstrap_compile_driver PROPERTIES LABELS bootstrap TIMEOUT 1440)
        unset(bootstrap_compile_args)
        unset(bootstrap_llvm_type_vm_args)
endif()
unset(bootstrap_llvm_link)
