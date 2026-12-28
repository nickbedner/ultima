# Included from the root CMakeLists.txt in registration order.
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

