# Included from the root CMakeLists.txt in registration order.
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

