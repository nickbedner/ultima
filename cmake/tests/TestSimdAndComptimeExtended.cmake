# Included from the root CMakeLists.txt in registration order.
        ultima_add_run_test(program_vector_shift_mixed_width examples/vector_shifts/mixed_width.ult tests/expected/vector_shift_mixed_width.txt)
        ultima_add_run_test(program_vector_shift_narrow_counts examples/vector_shifts/narrow_counts.ult tests/expected/vector_shift_narrow_counts.txt)
        ultima_add_run_test(program_vector_shift_wrap examples/vector_shifts/wrap.ult tests/expected/vector_shift_wrap.txt)
        ultima_add_run_test(program_vector_shift_wide examples/vector_shifts/wide.ult tests/expected/vector_shift_wide.txt)
        ultima_add_run_test(program_vector_shift_unsigned64 examples/vector_shifts/unsigned64.ult tests/expected/vector_shift_unsigned64.txt)
        ultima_add_run_test(program_vector_shift_computed examples/vector_shifts/computed.ult tests/expected/vector_shift_computed.txt)
        ultima_add_run_test(program_vector_shift_expression examples/vector_shifts/expression.ult tests/expected/vector_shift_expression.txt)
        ultima_add_run_test(program_vector_shift_eval_order examples/vector_shifts/eval_order.ult tests/expected/vector_shift_eval_order.txt)
        ultima_add_error_test(reject_vector_shift_float_left examples/vector_shifts/float_left.ult "vector shift requires an integer vector")
        ultima_add_error_test(reject_vector_shift_mask_left examples/vector_shifts/mask_left.ult "vector shift requires an integer vector")
        ultima_add_error_test(reject_vector_shift_scalar_left examples/vector_shifts/scalar_left.ult "vector shift requires an integer vector")
        ultima_add_error_test(reject_vector_shift_float_count examples/vector_shifts/float_count.ult "shift count requires integer type")
        ultima_add_error_test(reject_vector_shift_bool_count examples/vector_shifts/bool_count.ult "shift count requires integer type")
        ultima_add_error_test(reject_vector_shift_float_vector_count examples/vector_shifts/float_vector_count.ult "vector shift counts require integers")
        ultima_add_error_test(reject_vector_shift_mask_count examples/vector_shifts/mask_count.ult "vector shift counts require integers")
        ultima_add_error_test(reject_vector_shift_lanes examples/vector_shifts/lanes.ult "vector shift counts require matching lane counts")
        ultima_add_error_test(reject_vector_shift_negative_literal examples/vector_shifts/negative_literal.ult "shift count out of range")
        ultima_add_error_test(reject_vector_shift_width_literal examples/vector_shifts/width_literal.ult "shift count out of range")
        ultima_add_error_test(reject_vector_shift_constant examples/vector_shifts/constant.ult "shift count out of range")
        ultima_add_error_test(reject_vector_shift_wrong_result examples/vector_shifts/wrong_result.ult "incompatible vector types")
        ultima_add_arithmetic_runtime_error_test(runtime_vector_shift_scalar_negative examples/vector_shifts/scalar_negative.ult "shift count out of range")
        ultima_add_arithmetic_runtime_error_test(runtime_vector_shift_scalar_wide examples/vector_shifts/scalar_wide.ult "shift count out of range")
        ultima_add_arithmetic_runtime_error_test(runtime_vector_shift_vector_negative examples/vector_shifts/vector_negative.ult "shift count out of range")
        ultima_add_arithmetic_runtime_error_test(runtime_vector_shift_vector_wide examples/vector_shifts/vector_wide.ult "shift count out of range")
        ultima_add_arithmetic_runtime_error_test(runtime_vector_shift_last_lane examples/vector_shifts/last_lane.ult "shift count out of range")
        add_test(NAME program_vector_shift_separate COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/examples/vector_shifts/separate"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/program_vector_shift_separate"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_aggregate_separate.cmake")

        ultima_add_run_test(program_saturating_u8 examples/saturating/u8.ult tests/expected/saturating_u8.txt)
        ultima_add_run_test(program_saturating_i8 examples/saturating/i8.ult tests/expected/saturating_i8.txt)
        ultima_add_run_test(program_saturating_u16 examples/saturating/u16.ult tests/expected/saturating_u16.txt)
        ultima_add_run_test(program_saturating_i16 examples/saturating/i16.ult tests/expected/saturating_i16.txt)
        ultima_add_run_test(program_saturating_u32 examples/saturating/u32.ult tests/expected/saturating_u32.txt)
        ultima_add_run_test(program_saturating_i32 examples/saturating/i32.ult tests/expected/saturating_i32.txt)
        ultima_add_run_test(program_saturating_u64 examples/saturating/u64.ult tests/expected/saturating_u64.txt)
        ultima_add_run_test(program_saturating_i64 examples/saturating/i64.ult tests/expected/saturating_i64.txt)
        ultima_add_run_test(program_saturating_packed_unsigned examples/saturating/packed_unsigned.ult tests/expected/saturating_packed_unsigned.txt)
        ultima_add_run_test(program_saturating_packed_signed examples/saturating/packed_signed.ult tests/expected/saturating_packed_signed.txt)
        ultima_add_run_test(program_saturating_wide examples/saturating/wide.ult tests/expected/saturating_wide.txt)
        ultima_add_run_test(program_saturating_vector64 examples/saturating/vector64.ult tests/expected/saturating_vector64.txt)
        ultima_add_run_test(program_saturating_vector_u32 examples/saturating/vector_u32.ult tests/expected/saturating_vector_u32.txt)
        ultima_add_run_test(program_saturating_literal examples/saturating/literal.ult tests/expected/saturating_literal.txt)
        ultima_add_run_test(program_saturating_eval_order examples/saturating/eval_order.ult tests/expected/saturating_eval_order.txt)
        ultima_add_run_test(program_saturating_shadow examples/saturating/shadow.ult tests/expected/saturating_shadow.txt)
        ultima_add_run_test(program_saturating_wrap examples/saturating/wrap.ult tests/expected/saturating_wrap.txt)
        ultima_add_error_test(reject_saturating_arity examples/saturating/arity.ult "saturating arithmetic requires 2 arguments")
        ultima_add_error_test(reject_saturating_float examples/saturating/float.ult "saturating arithmetic requires integer")
        ultima_add_error_test(reject_saturating_mask examples/saturating/mask.ult "saturating arithmetic requires integer")
        ultima_add_error_test(reject_saturating_bool examples/saturating/bool.ult "saturating arithmetic requires integer")
        ultima_add_error_test(reject_saturating_signedness examples/saturating/signedness.ult "saturating arithmetic requires identical integer operand types")
        ultima_add_error_test(reject_saturating_width examples/saturating/width.ult "saturating arithmetic requires identical integer operand types")
        ultima_add_error_test(reject_saturating_lanes examples/saturating/lanes.ult "saturating arithmetic requires identical integer operand types")
        ultima_add_error_test(reject_saturating_broadcast examples/saturating/broadcast.ult "saturating arithmetic requires identical integer operand types")
        ultima_add_error_test(reject_saturating_literal_range examples/saturating/literal_range.ult "integer literal does not fit in u8")
        ultima_add_run_test(program_ct_integer_old_saturating examples/saturating/ct.ult tests/expected/ct_integer_old_saturating.txt)
        ultima_add_error_test(reject_saturating_discard examples/saturating/discard.ult "nodiscard")
        add_test(NAME program_saturating_separate COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/examples/saturating/separate"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/program_saturating_separate"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_aggregate_separate.cmake")

        ultima_add_run_test(program_rotate_u8 examples/rotate/u8.ult tests/expected/rotate_u8.txt)
        ultima_add_run_test(program_rotate_i8 examples/rotate/i8.ult tests/expected/rotate_i8.txt)
        ultima_add_run_test(program_rotate_u16 examples/rotate/u16.ult tests/expected/rotate_u16.txt)
        ultima_add_run_test(program_rotate_i16 examples/rotate/i16.ult tests/expected/rotate_i16.txt)
        ultima_add_run_test(program_rotate_u32 examples/rotate/u32.ult tests/expected/rotate_u32.txt)
        ultima_add_run_test(program_rotate_i32 examples/rotate/i32.ult tests/expected/rotate_i32.txt)
        ultima_add_run_test(program_rotate_u64 examples/rotate/u64.ult tests/expected/rotate_u64.txt)
        ultima_add_run_test(program_rotate_i64 examples/rotate/i64.ult tests/expected/rotate_i64.txt)
        ultima_add_run_test(program_rotate_uniform examples/rotate/uniform.ult tests/expected/rotate_uniform.txt)
        ultima_add_run_test(program_rotate_per_lane examples/rotate/per_lane.ult tests/expected/rotate_per_lane.txt)
        ultima_add_run_test(program_rotate_large_count examples/rotate/large_count.ult tests/expected/rotate_large_count.txt)
        ultima_add_run_test(program_rotate_signed_count_extend examples/rotate/signed_count_extend.ult tests/expected/rotate_signed_count_extend.txt)
        ultima_add_run_test(program_rotate_wide examples/rotate/wide.ult tests/expected/rotate_wide.txt)
        ultima_add_run_test(program_rotate_signed_vector examples/rotate/signed_vector.ult tests/expected/rotate_signed_vector.txt)
        ultima_add_run_test(program_rotate_eval_order examples/rotate/eval_order.ult tests/expected/rotate_eval_order.txt)
        ultima_add_run_test(program_rotate_shadow examples/rotate/shadow.ult tests/expected/rotate_shadow.txt)
        ultima_add_run_test(program_rotate_nested examples/rotate/nested.ult tests/expected/rotate_nested.txt)
        ultima_add_run_test(program_rotate_pointer_width examples/rotate/pointer_width.ult tests/expected/rotate_pointer_width.txt)
        ultima_add_error_test(reject_rotate_arity examples/rotate/arity.ult "rotation requires 2 arguments")
        ultima_add_error_test(reject_rotate_float_value examples/rotate/float_value.ult "rotation requires integer")
        ultima_add_error_test(reject_rotate_float_count examples/rotate/float_count.ult "rotation requires integer")
        ultima_add_error_test(reject_rotate_bool examples/rotate/bool.ult "rotation requires integer")
        ultima_add_error_test(reject_rotate_mask examples/rotate/mask.ult "rotation requires integer")
        ultima_add_error_test(reject_rotate_lanes examples/rotate/lanes.ult "rotation counts require matching lane counts")
        ultima_add_error_test(reject_rotate_scalar_vector examples/rotate/scalar_vector.ult "rotation counts require matching lane counts")
        ultima_add_run_test(program_ct_integer_old_rotate examples/rotate/ct.ult tests/expected/ct_integer_old_rotate.txt)
        ultima_add_error_test(reject_rotate_discard examples/rotate/discard.ult "nodiscard")
        add_test(NAME program_rotate_separate COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/examples/rotate/separate"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/program_rotate_separate"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_aggregate_separate.cmake")

        ultima_add_run_test(program_bitops_u8 examples/bitops/u8.ult tests/expected/bitops_u8.txt)
        ultima_add_run_test(program_bitops_vector_u8 examples/bitops/vector_u8.ult tests/expected/bitops_vector_u8.txt)
        ultima_add_run_test(program_bitops_i8 examples/bitops/i8.ult tests/expected/bitops_i8.txt)
        ultima_add_run_test(program_bitops_vector_i8 examples/bitops/vector_i8.ult tests/expected/bitops_vector_i8.txt)
        ultima_add_run_test(program_bitops_u16 examples/bitops/u16.ult tests/expected/bitops_u16.txt)
        ultima_add_run_test(program_bitops_vector_u16 examples/bitops/vector_u16.ult tests/expected/bitops_vector_u16.txt)
        ultima_add_run_test(program_bitops_i16 examples/bitops/i16.ult tests/expected/bitops_i16.txt)
        ultima_add_run_test(program_bitops_vector_i16 examples/bitops/vector_i16.ult tests/expected/bitops_vector_i16.txt)
        ultima_add_run_test(program_bitops_u32 examples/bitops/u32.ult tests/expected/bitops_u32.txt)
        ultima_add_run_test(program_bitops_vector_u32 examples/bitops/vector_u32.ult tests/expected/bitops_vector_u32.txt)
        ultima_add_run_test(program_bitops_i32 examples/bitops/i32.ult tests/expected/bitops_i32.txt)
        ultima_add_run_test(program_bitops_vector_i32 examples/bitops/vector_i32.ult tests/expected/bitops_vector_i32.txt)
        ultima_add_run_test(program_bitops_u64 examples/bitops/u64.ult tests/expected/bitops_u64.txt)
        ultima_add_run_test(program_bitops_vector_u64 examples/bitops/vector_u64.ult tests/expected/bitops_vector_u64.txt)
        ultima_add_run_test(program_bitops_i64 examples/bitops/i64.ult tests/expected/bitops_i64.txt)
        ultima_add_run_test(program_bitops_vector_i64 examples/bitops/vector_i64.ult tests/expected/bitops_vector_i64.txt)
        ultima_add_run_test(program_bitops_wide examples/bitops/wide.ult tests/expected/bitops_wide.txt)
        ultima_add_run_test(program_bitops_roundtrip examples/bitops/roundtrip.ult tests/expected/bitops_roundtrip.txt)
        ultima_add_run_test(program_bitops_eval_once examples/bitops/eval_once.ult tests/expected/bitops_eval_once.txt)
        ultima_add_run_test(program_bitops_shadow examples/bitops/shadow.ult tests/expected/bitops_shadow.txt)
        ultima_add_run_test(program_bitops_pointer_width examples/bitops/pointer_width.ult tests/expected/bitops_pointer_width.txt)
        ultima_add_error_test(reject_bitops_float examples/bitops/float.ult "bit intrinsic requires integer")
        ultima_add_error_test(reject_bitops_vector_float examples/bitops/vector_float.ult "bit intrinsic requires integer")
        ultima_add_error_test(reject_bitops_bool examples/bitops/bool.ult "bit intrinsic requires integer")
        ultima_add_error_test(reject_bitops_mask examples/bitops/mask.ult "bit intrinsic requires integer")
        ultima_add_error_test(reject_bitops_enum examples/bitops/enum.ult "bit intrinsic requires integer")
        ultima_add_error_test(reject_bitops_arity examples/bitops/arity.ult "math intrinsic requires 1 argument")
        ultima_add_run_test(program_ct_integer_old_bitops examples/bitops/ct.ult tests/expected/ct_integer_old_bitops.txt)
        ultima_add_error_test(reject_bitops_discard examples/bitops/discard.ult "nodiscard")
        add_test(NAME program_bitops_separate COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/examples/bitops/separate"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/program_bitops_separate"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_aggregate_separate.cmake")

        ultima_add_run_test(program_ct_vector_constants examples/ct_vectors/constants.ult tests/expected/ct_vector_constants.txt)
        ultima_add_run_test(program_ct_vector_function examples/ct_vectors/function.ult tests/expected/ct_vector_function.txt)
        ultima_add_run_test(program_ct_vector_loop examples/ct_vectors/loop.ult tests/expected/ct_vector_loop.txt)
        ultima_add_run_test(program_ct_vector_wrap examples/ct_vectors/wrap.ult tests/expected/ct_vector_wrap.txt)
        ultima_add_run_test(program_ct_vector_casts examples/ct_vectors/casts.ult tests/expected/ct_vector_casts.txt)
        ultima_add_run_test(program_ct_vector_shifts examples/ct_vectors/shifts.ult tests/expected/ct_vector_shifts.txt)
        ultima_add_run_test(program_ct_vector_masks examples/ct_vectors/masks.ult tests/expected/ct_vector_masks.txt)
        ultima_add_run_test(program_ct_vector_wide examples/ct_vectors/wide.ult tests/expected/ct_vector_wide.txt)
        ultima_add_run_test(program_ct_vector_array examples/ct_vectors/array.ult tests/expected/ct_vector_array.txt)
        ultima_add_run_test(program_ct_vector_struct examples/ct_vectors/struct.ult tests/expected/ct_vector_struct.txt)
        ultima_add_run_test(program_ct_vector_nested examples/ct_vectors/nested.ult tests/expected/ct_vector_nested.txt)
        ultima_add_run_test(program_ct_vector_static examples/ct_vectors/static.ult tests/expected/ct_vector_static.txt)
        ultima_add_run_test(program_ct_vector_condition examples/ct_vectors/condition.ult tests/expected/ct_vector_condition.txt)
        ultima_add_run_test(program_ct_vector_runtime_index examples/ct_vectors/runtime_index.ult tests/expected/ct_vector_runtime_index.txt)
        ultima_add_error_test(reject_ct_vector_runtime_capture examples/ct_vectors/runtime_capture.ult "comptime")
        ultima_add_error_test(reject_ct_vector_const_write examples/ct_vectors/const_write.ult "constant")
        ultima_add_error_test(reject_ct_vector_const_address examples/ct_vectors/const_address.ult "constant")
        ultima_add_error_test(reject_ct_vector_shift_invalid examples/ct_vectors/shift_invalid.ult "shift count out of range")
        ultima_add_error_test(reject_ct_vector_cast_invalid examples/ct_vectors/cast_invalid.ult "floating-point cast out of range")
        ultima_add_error_test(reject_ct_vector_bad_width examples/ct_vectors/bad_width.ult "vector cast requires identical lane counts")
        ultima_add_error_test(reject_ct_vector_lane_invalid examples/ct_vectors/lane_invalid.ult "out of bounds")
        ultima_add_error_test(reject_ct_vector_static_capture examples/ct_vectors/static_capture.ult "comptime aggregate requires")
        ultima_add_error_test(reject_ct_vector_braces examples/ct_vectors/braces.ult "comptime aggregate literal requires a type")
        ultima_add_run_test(program_ct_integer_old_ct_vectors examples/ct_vectors/intrinsic_deferred.ult tests/expected/ct_integer_old_ct_vectors.txt)

        add_test(NAME program_ct_vector_separate COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/examples/ct_vectors/separate"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/program_ct_vector_separate"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_aggregate_separate.cmake")
        ultima_add_run_test(program_ct_vector_float_rounding examples/ct_vectors/float_rounding.ult tests/expected/ct_vector_float_rounding.txt)
        ultima_add_run_test(program_ct_vector_mask_function examples/ct_vectors/mask_function.ult tests/expected/ct_vector_mask_function.txt)
        ultima_add_error_test(reject_ct_vector_budget examples/ct_vectors/budget.ult "comptime evaluation step limit exceeded")

        ultima_add_run_test(program_ct_simd_normalize examples/ct_simd/normalize.ult tests/expected/ct_simd_normalize.txt)
        ultima_add_run_test(program_ct_simd_select examples/ct_simd/select.ult tests/expected/ct_simd_select.txt)
        ultima_add_run_test(program_ct_simd_mask_select examples/ct_simd/mask_select.ult tests/expected/ct_simd_mask_select.txt)
        ultima_add_run_test(program_ct_simd_shuffle examples/ct_simd/shuffle.ult tests/expected/ct_simd_shuffle.txt)
        ultima_add_run_test(program_ct_simd_computed_indices examples/ct_simd/computed_indices.ult tests/expected/ct_simd_computed_indices.txt)
        ultima_add_run_test(program_ct_simd_wide examples/ct_simd/wide.ult tests/expected/ct_simd_wide.txt)
        ultima_add_run_test(program_ct_simd_mask_shuffle examples/ct_simd/mask_shuffle.ult tests/expected/ct_simd_mask_shuffle.txt)
        ultima_add_run_test(program_ct_simd_integer examples/ct_simd/integer.ult tests/expected/ct_simd_integer.txt)
        ultima_add_run_test(program_ct_simd_unsigned examples/ct_simd/unsigned.ult tests/expected/ct_simd_unsigned.txt)
        ultima_add_run_test(program_ct_simd_pairwise examples/ct_simd/pairwise.ult tests/expected/ct_simd_pairwise.txt)
        ultima_add_run_test(program_ct_simd_nan examples/ct_simd/nan.ult tests/expected/ct_simd_nan.txt)
        ultima_add_run_test(program_ct_simd_signed_zero examples/ct_simd/signed_zero.ult tests/expected/ct_simd_signed_zero.txt)
        ultima_add_run_test(program_ct_simd_infinity examples/ct_simd/infinity.ult tests/expected/ct_simd_infinity.txt)
        ultima_add_run_test(program_ct_simd_frame examples/ct_simd/frame.ult tests/expected/ct_simd_frame.txt)
        ultima_add_run_test(program_ct_simd_conditional examples/ct_simd/conditional.ult tests/expected/ct_simd_conditional.txt)
        ultima_add_run_test(program_ct_simd_shadow examples/ct_simd/shadow.ult tests/expected/ct_simd_shadow.txt)
        ultima_add_run_test(program_ct_simd_explicit examples/ct_simd/explicit.ult tests/expected/ct_simd_explicit.txt)
        ultima_add_run_test(program_ct_simd_widen examples/ct_simd/widen.ult tests/expected/ct_simd_widen.txt)
        ultima_add_error_test(reject_ct_simd_eager_select examples/ct_simd/eager_select.ult "out of bounds")
        ultima_add_error_test(reject_ct_simd_bad_index examples/ct_simd/bad_index.ult "shuffle lane index out of bounds")
        ultima_add_error_test(reject_ct_simd_runtime_index examples/ct_simd/runtime_index.ult "comptime")
        ultima_add_error_test(reject_ct_simd_bad_dot examples/ct_simd/bad_dot.ult "dot requires identical")
        ultima_add_error_test(reject_ct_simd_bad_mask examples/ct_simd/bad_mask.ult "mask reduction requires a mask")
        ultima_add_error_test(reject_ct_simd_bad_select examples/ct_simd/bad_select.ult "select requires a mask")
        ultima_add_error_test(reject_ct_simd_budget examples/ct_simd/budget.ult "comptime evaluation step limit exceeded")

        add_test(NAME program_ct_simd_separate COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/examples/ct_simd/separate"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/program_ct_simd_separate"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_aggregate_separate.cmake")

        ultima_add_run_test(program_ct_integer_signed8 examples/ct_integer/signed8.ult tests/expected/ct_integer_signed8.txt)
        ultima_add_run_test(program_ct_integer_unsigned8 examples/ct_integer/unsigned8.ult tests/expected/ct_integer_unsigned8.txt)
        ultima_add_run_test(program_ct_integer_bits8 examples/ct_integer/bits8.ult tests/expected/ct_integer_bits8.txt)
        ultima_add_run_test(program_ct_integer_signed16 examples/ct_integer/signed16.ult tests/expected/ct_integer_signed16.txt)
        ultima_add_run_test(program_ct_integer_unsigned16 examples/ct_integer/unsigned16.ult tests/expected/ct_integer_unsigned16.txt)
        ultima_add_run_test(program_ct_integer_bits16 examples/ct_integer/bits16.ult tests/expected/ct_integer_bits16.txt)
        ultima_add_run_test(program_ct_integer_signed32 examples/ct_integer/signed32.ult tests/expected/ct_integer_signed32.txt)
        ultima_add_run_test(program_ct_integer_unsigned32 examples/ct_integer/unsigned32.ult tests/expected/ct_integer_unsigned32.txt)
        ultima_add_run_test(program_ct_integer_bits32 examples/ct_integer/bits32.ult tests/expected/ct_integer_bits32.txt)
        ultima_add_run_test(program_ct_integer_signed64 examples/ct_integer/signed64.ult tests/expected/ct_integer_signed64.txt)
        ultima_add_run_test(program_ct_integer_unsigned64 examples/ct_integer/unsigned64.ult tests/expected/ct_integer_unsigned64.txt)
        ultima_add_run_test(program_ct_integer_bits64 examples/ct_integer/bits64.ult tests/expected/ct_integer_bits64.txt)
        ultima_add_run_test(program_ct_integer_vector_sat examples/ct_integer/vector_sat.ult tests/expected/ct_integer_vector_sat.txt)
        ultima_add_run_test(program_ct_integer_signed_vector examples/ct_integer/signed_vector.ult tests/expected/ct_integer_signed_vector.txt)
        ultima_add_run_test(program_ct_integer_rotate_mixed examples/ct_integer/rotate_mixed.ult tests/expected/ct_integer_rotate_mixed.txt)
        ultima_add_run_test(program_ct_integer_wide examples/ct_integer/wide.ult tests/expected/ct_integer_wide.txt)
        ultima_add_run_test(program_ct_integer_vector_zero examples/ct_integer/vector_zero.ult tests/expected/ct_integer_vector_zero.txt)
        ultima_add_run_test(program_ct_integer_native_match examples/ct_integer/native_match.ult tests/expected/ct_integer_native_match.txt)
        ultima_add_run_test(program_ct_integer_signed_raw examples/ct_integer/signed_raw.ult tests/expected/ct_integer_signed_raw.txt)
        ultima_add_run_test(program_ct_integer_conditional examples/ct_integer/conditional.ult tests/expected/ct_integer_conditional.txt)
        ultima_add_run_test(program_ct_integer_shadow examples/ct_integer/shadow.ult tests/expected/ct_integer_shadow.txt)
        ultima_add_run_test(program_ct_integer_explicit examples/ct_integer/explicit.ult tests/expected/ct_integer_explicit.txt)
        ultima_add_run_test(program_ct_integer_widen examples/ct_integer/widen.ult tests/expected/ct_integer_widen.txt)
        ultima_add_run_test(program_ct_integer_exhaustive8 examples/ct_integer/exhaustive8.ult tests/expected/ct_integer_exhaustive8.txt)
        ultima_add_error_test(reject_ct_integer_runtime examples/ct_integer/runtime.ult "comptime")
        ultima_add_error_test(reject_ct_integer_bad_float examples/ct_integer/bad_float.ult "bit intrinsic requires integer")
        ultima_add_error_test(reject_ct_integer_bad_sat examples/ct_integer/bad_sat.ult "identical integer operand types")
        ultima_add_error_test(reject_ct_integer_bad_rotate examples/ct_integer/bad_rotate.ult "matching lane counts")
        ultima_add_error_test(reject_ct_integer_budget examples/ct_integer/budget.ult "comptime evaluation step limit exceeded")

        add_test(NAME program_ct_integer_separate COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/examples/ct_integer/separate"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/program_ct_integer_separate"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_aggregate_separate.cmake")

        # Semantic tests also execute the compiler-side precise math evaluator.
        if(UNIX)
                foreach(test_target IN ITEMS ultima_void_semantic_test ultima_semantic_test
                        ultima_float_semantic_test ultima_text_semantic_test
                        ultima_arrays_semantic_test ultima_structs_semantic_test)
                        target_link_libraries(${test_target} PRIVATE m)
                endforeach()
        endif()

        ultima_add_run_test(program_ct_math_round32 examples/ct_math/round32.ult tests/expected/ct_math_round32.txt)
        ultima_add_run_test(program_ct_math_special32 examples/ct_math/special32.ult tests/expected/ct_math_special32.txt)
        ultima_add_run_test(program_ct_math_nan32 examples/ct_math/nan32.ult tests/expected/ct_math_nan32.txt)
        ultima_add_run_test(program_ct_math_fused32 examples/ct_math/fused32.ult tests/expected/ct_math_fused32.txt)
        ultima_add_run_test(program_ct_math_round64 examples/ct_math/round64.ult tests/expected/ct_math_round64.txt)
        ultima_add_run_test(program_ct_math_special64 examples/ct_math/special64.ult tests/expected/ct_math_special64.txt)
        ultima_add_run_test(program_ct_math_nan64 examples/ct_math/nan64.ult tests/expected/ct_math_nan64.txt)
        ultima_add_run_test(program_ct_math_fused64 examples/ct_math/fused64.ult tests/expected/ct_math_fused64.txt)
        ultima_add_run_test(program_ct_math_abs8 examples/ct_math/abs8.ult tests/expected/ct_math_abs8.txt)
        ultima_add_run_test(program_ct_math_abs16 examples/ct_math/abs16.ult tests/expected/ct_math_abs16.txt)
        ultima_add_run_test(program_ct_math_abs32 examples/ct_math/abs32.ult tests/expected/ct_math_abs32.txt)
        ultima_add_run_test(program_ct_math_abs64 examples/ct_math/abs64.ult tests/expected/ct_math_abs64.txt)
        ultima_add_run_test(program_ct_math_normalize examples/ct_math/normalize.ult tests/expected/ct_math_normalize.txt)
        ultima_add_run_test(program_ct_math_vector_round examples/ct_math/vector_round.ult tests/expected/ct_math_vector_round.txt)
        ultima_add_run_test(program_ct_math_vector_fma examples/ct_math/vector_fma.ult tests/expected/ct_math_vector_fma.txt)
        ultima_add_run_test(program_ct_math_wide examples/ct_math/wide.ult tests/expected/ct_math_wide.txt)
        ultima_add_run_test(program_ct_math_abs_vector examples/ct_math/abs_vector.ult tests/expected/ct_math_abs_vector.txt)
        ultima_add_run_test(program_ct_math_conditional examples/ct_math/conditional.ult tests/expected/ct_math_conditional.txt)
        ultima_add_run_test(program_ct_math_explicit examples/ct_math/explicit.ult tests/expected/ct_math_explicit.txt)
        ultima_add_run_test(program_ct_math_shadow examples/ct_math/shadow.ult tests/expected/ct_math_shadow.txt)
        ultima_add_run_test(program_ct_math_context examples/ct_math/context.ult tests/expected/ct_math_context.txt)
        ultima_add_error_test(reject_ct_math_runtime examples/ct_math/runtime.ult "comptime")
        ultima_add_error_test(reject_ct_math_reciprocal examples/ct_math/reciprocal.ult "math intrinsic cannot execute at compile time")
        ultima_add_error_test(reject_ct_math_rsqrt examples/ct_math/rsqrt.ult "math intrinsic cannot execute at compile time")
        ultima_add_error_test(reject_ct_math_integer examples/ct_math/integer.ult "math intrinsic requires floating-point")
        ultima_add_error_test(reject_ct_math_mismatch examples/ct_math/mismatch.ult "identical floating-point operand types")
        ultima_add_error_test(reject_ct_math_budget examples/ct_math/budget.ult "comptime evaluation step limit exceeded")

        ultima_add_run_test(program_ct_math_double_rounding examples/ct_math/double_rounding.ult tests/expected/ct_math_double_rounding.txt)
        add_test(NAME program_ct_math_separate
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/examples/ct_math/separate"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/program_ct_math_separate"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_aggregate_separate.cmake")

        ultima_add_run_test(program_ct_bitcast_raw32_0 examples/ct_bitcast/raw32_0.ult tests/expected/ct_bitcast_raw32_0.txt)
        ultima_add_run_test(program_ct_bitcast_raw32_1 examples/ct_bitcast/raw32_1.ult tests/expected/ct_bitcast_raw32_1.txt)
        ultima_add_run_test(program_ct_bitcast_raw32_2 examples/ct_bitcast/raw32_2.ult tests/expected/ct_bitcast_raw32_2.txt)
        ultima_add_run_test(program_ct_bitcast_raw32_3 examples/ct_bitcast/raw32_3.ult tests/expected/ct_bitcast_raw32_3.txt)
        ultima_add_run_test(program_ct_bitcast_raw32_4 examples/ct_bitcast/raw32_4.ult tests/expected/ct_bitcast_raw32_4.txt)
        ultima_add_run_test(program_ct_bitcast_raw32_5 examples/ct_bitcast/raw32_5.ult tests/expected/ct_bitcast_raw32_5.txt)
        ultima_add_run_test(program_ct_bitcast_raw32_6 examples/ct_bitcast/raw32_6.ult tests/expected/ct_bitcast_raw32_6.txt)
        ultima_add_run_test(program_ct_bitcast_raw32_7 examples/ct_bitcast/raw32_7.ult tests/expected/ct_bitcast_raw32_7.txt)
        ultima_add_run_test(program_ct_bitcast_raw32_8 examples/ct_bitcast/raw32_8.ult tests/expected/ct_bitcast_raw32_8.txt)
        ultima_add_run_test(program_ct_bitcast_raw64_0 examples/ct_bitcast/raw64_0.ult tests/expected/ct_bitcast_raw64_0.txt)
        ultima_add_run_test(program_ct_bitcast_raw64_1 examples/ct_bitcast/raw64_1.ult tests/expected/ct_bitcast_raw64_1.txt)
        ultima_add_run_test(program_ct_bitcast_raw64_2 examples/ct_bitcast/raw64_2.ult tests/expected/ct_bitcast_raw64_2.txt)
        ultima_add_run_test(program_ct_bitcast_raw64_3 examples/ct_bitcast/raw64_3.ult tests/expected/ct_bitcast_raw64_3.txt)
        ultima_add_run_test(program_ct_bitcast_raw64_4 examples/ct_bitcast/raw64_4.ult tests/expected/ct_bitcast_raw64_4.txt)
        ultima_add_run_test(program_ct_bitcast_raw64_5 examples/ct_bitcast/raw64_5.ult tests/expected/ct_bitcast_raw64_5.txt)
        ultima_add_run_test(program_ct_bitcast_raw64_6 examples/ct_bitcast/raw64_6.ult tests/expected/ct_bitcast_raw64_6.txt)
        ultima_add_run_test(program_ct_bitcast_raw64_7 examples/ct_bitcast/raw64_7.ult tests/expected/ct_bitcast_raw64_7.txt)
        ultima_add_run_test(program_ct_bitcast_raw64_8 examples/ct_bitcast/raw64_8.ult tests/expected/ct_bitcast_raw64_8.txt)
        ultima_add_run_test(program_ct_bitcast_vector examples/ct_bitcast/vector.ult tests/expected/ct_bitcast_vector.txt)
        ultima_add_run_test(program_ct_bitcast_reshape examples/ct_bitcast/reshape.ult tests/expected/ct_bitcast_reshape.txt)
        ultima_add_run_test(program_ct_bitcast_scalar_vector examples/ct_bitcast/scalar_vector.ult tests/expected/ct_bitcast_scalar_vector.txt)
        ultima_add_run_test(program_ct_bitcast_wide examples/ct_bitcast/wide.ult tests/expected/ct_bitcast_wide.txt)
        ultima_add_run_test(program_ct_bitcast_function examples/ct_bitcast/function.ult tests/expected/ct_bitcast_function.txt)
        ultima_add_run_test(program_ct_bitcast_sign_ops examples/ct_bitcast/sign_ops.ult tests/expected/ct_bitcast_sign_ops.txt)
        ultima_add_run_test(program_ct_bitcast_explicit examples/ct_bitcast/explicit.ult tests/expected/ct_bitcast_explicit.txt)
        ultima_add_run_test(program_ct_bitcast_aggregate examples/ct_bitcast/aggregate.ult tests/expected/ct_bitcast_aggregate.txt)
        ultima_add_run_test(program_ct_bitcast_conditional examples/ct_bitcast/conditional.ult tests/expected/ct_bitcast_conditional.txt)
        ultima_add_error_test(reject_ct_bitcast_runtime examples/ct_bitcast/runtime.ult "comptime")
        ultima_add_error_test(reject_ct_bitcast_width examples/ct_bitcast/width.ult "bitcast requires equal total bit widths")
        ultima_add_error_test(reject_ct_bitcast_mask examples/ct_bitcast/mask.ult "bitcast source must be a numeric scalar or vector")
        ultima_add_error_test(reject_ct_bitcast_budget examples/ct_bitcast/budget.ult "comptime evaluation step limit exceeded")
        add_test(NAME program_ct_bitcast_separate
                COMMAND ${CMAKE_COMMAND}
                "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
                "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/examples/ct_bitcast/separate"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/program_ct_bitcast_separate"
                "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_aggregate_separate.cmake")

