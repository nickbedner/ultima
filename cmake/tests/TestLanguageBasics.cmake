# Included from the root CMakeLists.txt in registration order.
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
        ultima_add_frontend_test(ultima_locations_test tests/locations_test.c parser)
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
        ultima_add_frontend_test(ultima_integer_types_parser_test tests/integer_types_parser_test.c parser)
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
        ultima_add_frontend_test(ultima_float_parser_test tests/float_parser_test.c parser)
        ultima_add_frontend_test(ultima_float_semantic_test tests/float_semantic_test.c semantic)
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
        ultima_add_frontend_test(ultima_text_parser_test tests/text_parser_test.c parser)
        ultima_add_frontend_test(ultima_text_semantic_test tests/text_semantic_test.c semantic)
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

