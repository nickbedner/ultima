# Included from the root CMakeLists.txt in registration order.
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
        ultima_add_error_test(reject_union_array_assignment examples/unions/bad_array_assignment.ult "array copy requires matching known lengths")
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

