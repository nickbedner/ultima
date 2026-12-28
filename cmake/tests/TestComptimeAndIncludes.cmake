# Included from the root CMakeLists.txt in registration order.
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

