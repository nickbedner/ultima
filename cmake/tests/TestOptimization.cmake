# Included from the root CMakeLists.txt in registration order.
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

