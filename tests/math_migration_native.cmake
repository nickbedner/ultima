# Opt-in native gate for the source mathematics cutover. No production changes.
# Included at the end of BUILD_TESTING, after the ordinary tests are registered.
option(ULTIMA_MATH_MIGRATION_TESTS "Enable extended native mathematics migration checks" OFF)
if(NOT ULTIMA_MATH_MIGRATION_TESTS)
  return()
endif()

function(ultima_math_native_case kind name source expected level)
  set(test_name "math_native_${level}_${name}")
  set(args "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
    "-DULTIMA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/${source}"
    "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/${test_name}"
    "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}" "-DOPT_LEVEL=-${level}")
  if(kind STREQUAL "run")
    list(APPEND args "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/${expected}")
    set(script run_ultima_test.cmake)
  elseif(kind STREQUAL "reject")
    list(APPEND args "-DEXPECTED_ERROR=${expected}")
    set(script run_ultima_test.cmake)
  elseif(kind STREQUAL "bounds")
    list(APPEND args "-DEXPECTED_ERROR=${expected}")
    set(script run_arithmetic_runtime_error.cmake)
  else()
    message(FATAL_ERROR "Unknown mathematics migration test kind: ${kind}")
  endif()
  add_test(NAME ${test_name} COMMAND ${CMAKE_COMMAND} ${args}
    "-DTEST_SCRIPT=${CMAKE_CURRENT_SOURCE_DIR}/tests/${script}"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_math_migration_case.cmake")
  set_tests_properties(${test_name} PROPERTIES LABELS math_migration_native TIMEOUT 100)
endfunction()

foreach(level IN ITEMS O0 O2)
  ultima_math_native_case(run fundamental_simd_iteration examples/fundamental_simd_iteration.ult tests/expected/fundamental_simd_iteration.txt ${level})
  ultima_math_native_case(run vector_arithmetic examples/vectors/arithmetic.ult tests/expected/vector_arithmetic.txt ${level})
  ultima_math_native_case(run vector_integer examples/vectors/integer.ult tests/expected/vector_integer.txt ${level})
  ultima_math_native_case(run vector_layout examples/vectors/layout.ult tests/expected/vector_layout.txt ${level})
  ultima_math_native_case(run vector_wide examples/vectors/wide.ult tests/expected/vector_wide.txt ${level})
  ultima_math_native_case(run simd_three examples/vectors/three.ult tests/expected/simd_three.txt ${level})
  ultima_math_native_case(run library_vector_aliases examples/library_vector_aliases.ult tests/expected/library_vector_aliases.txt ${level})
  ultima_math_native_case(run library_matrix_types examples/library_matrix_types.ult tests/expected/library_matrix_types.txt ${level})
  ultima_math_native_case(run library_matrix_algorithms examples/library_matrix_algorithms.ult tests/expected/library_matrix_algorithms.txt ${level})
  ultima_math_native_case(run library_matrix_rotation examples/library_matrix_rotation.ult tests/expected/library_matrix_rotation.txt ${level})
  ultima_math_native_case(run library_matrix_camera examples/library_matrix_camera.ult tests/expected/library_matrix_camera.txt ${level})
  ultima_math_native_case(run library_vector_geometry examples/library_vector_geometry.ult tests/expected/library_vector_geometry.txt ${level})
  ultima_math_native_case(run library_geometry_wide examples/library_geometry_wide.ult tests/expected/library_vector_geometry.txt ${level})
  ultima_math_native_case(run library_math_canonical examples/library_math_canonical.ult tests/expected/library_math_canonical.txt ${level})
  ultima_math_native_case(run library_math_header_vector examples/library_math_header_vector.ult tests/expected/library_math_canonical.txt ${level})
  ultima_math_native_case(run library_math_header_matrix examples/library_math_header_matrix.ult tests/expected/library_math_canonical.txt ${level})
  ultima_math_native_case(run library_math_header_camera examples/library_math_header_camera.ult tests/expected/library_math_canonical.txt ${level})
  ultima_math_native_case(run library_math_header_composed examples/library_math_header_composed.ult tests/expected/library_math_canonical.txt ${level})
  ultima_math_native_case(run library_matrix_compat examples/library_matrix_compat.ult tests/expected/library_matrix_compat.txt ${level})
  ultima_math_native_case(run library_matrix_arithmetic_migrated examples/vectors/source_matrix_arithmetic.ult tests/expected/matrix_arithmetic.txt ${level})
  ultima_math_native_case(run library_matrix_camera_migrated examples/vectors/source_matrix_camera.ult tests/expected/matrix_camera.txt ${level})
  ultima_math_native_case(run library_matrix_composition_migrated examples/vectors/source_matrix_composition.ult tests/expected/matrix_composition.txt ${level})
  ultima_math_native_case(run library_matrix_constructors_migrated examples/vectors/source_matrix_constructors.ult tests/expected/matrix_constructors.txt ${level})
  ultima_math_native_case(run library_matrix_determinant_migrated examples/vectors/source_matrix_determinant.ult tests/expected/matrix_determinant.txt ${level})
  ultima_math_native_case(run library_matrix_indexing_migrated examples/vectors/source_matrix_indexing.ult tests/expected/matrix_indexing.txt ${level})
  ultima_math_native_case(run library_matrix_inverse_migrated examples/vectors/source_matrix_inverse.ult tests/expected/matrix_inverse.txt ${level})
  ultima_math_native_case(run library_matrix_orthographic_migrated examples/vectors/source_matrix_orthographic.ult tests/expected/matrix_orthographic.txt ${level})
  ultima_math_native_case(run library_matrix_perspective_migrated examples/vectors/source_matrix_perspective.ult tests/expected/matrix_perspective.txt ${level})
  ultima_math_native_case(run library_matrix_products_migrated examples/vectors/source_matrix_products.ult tests/expected/matrix_products.txt ${level})
  ultima_math_native_case(run library_matrix_rotation_migrated examples/vectors/source_matrix_rotation.ult tests/expected/matrix_rotation.txt ${level})
  ultima_math_native_case(run library_matrix_temporaries_migrated examples/vectors/source_matrix_temporaries.ult tests/expected/matrix_temporaries.txt ${level})
  ultima_math_native_case(run library_matrix_transform_migrated examples/vectors/source_matrix_transform.ult tests/expected/matrix_transform.txt ${level})
  ultima_math_native_case(run library_matrix_transpose_migrated examples/vectors/source_matrix_transpose.ult tests/expected/matrix_transpose.txt ${level})
  ultima_math_native_case(run library_geometry_migrated examples/vectors/source_geometry.ult tests/expected/simd_geometry.txt ${level})
  ultima_math_native_case(run library_surface_math_migrated examples/vectors/source_surface_math.ult tests/expected/simd_surface_math.txt ${level})
  ultima_math_native_case(run library_matrix_try_inverse_migrated examples/vectors/source_matrix_try_inverse.ult tests/expected/matrix_try_inverse.txt ${level})
  ultima_math_native_case(run library_matrices_migrated examples/vectors/source_matrices.ult tests/expected/matrix_types.txt ${level})
  ultima_math_native_case(run library_game_aliases_migrated examples/vectors/source_game_aliases.ult tests/expected/game_aliases.txt ${level})
  ultima_math_native_case(run simd_real_math examples/vectors/real_math.ult tests/expected/simd_real_math.txt ${level})
  ultima_math_native_case(run simd_swizzles examples/vectors/swizzles.ult tests/expected/simd_swizzles.txt ${level})
  ultima_math_native_case(run vector_mask_tail examples/vector_masks/tail.ult tests/expected/vector_mask_tail.txt ${level})
  ultima_math_native_case(run vector_mask_logic examples/vector_masks/logic.ult tests/expected/vector_mask_logic.txt ${level})
  ultima_math_native_case(run vector_compaction examples/vector_masks/compaction.ult tests/expected/vector_compaction.txt ${level})
  ultima_math_native_case(run vector_memory_compacted examples/vector_memory/compacted.ult tests/expected/vector_memory_compacted.txt ${level})
  ultima_math_native_case(run vector_memory_indexed_masked examples/vector_memory/indexed_masked.ult tests/expected/vector_memory_indexed_masked.txt ${level})
  ultima_math_native_case(run vector_memory_indexed examples/vector_memory/indexed.ult tests/expected/vector_memory_indexed.txt ${level})
  ultima_math_native_case(run vector_memory_masked examples/vector_memory/masked.ult tests/expected/vector_memory_masked.txt ${level})
  ultima_math_native_case(run ct_simd_pairwise examples/ct_simd/pairwise.ult tests/expected/ct_simd_pairwise.txt ${level})
  ultima_math_native_case(bounds runtime_library_matrix_column_upper_migrated examples/vectors/source_matrix_column_upper.ult "array index out of bounds" ${level})
  ultima_math_native_case(bounds runtime_library_matrix_row_negative_migrated examples/vectors/source_matrix_row_negative.ult "array index out of bounds" ${level})
  ultima_math_native_case(bounds runtime_library_matrix_temporary_column_upper_migrated examples/vectors/source_matrix_temporary_column_upper.ult "array index out of bounds" ${level})
  ultima_math_native_case(bounds runtime_library_matrix_temporary_row_negative_migrated examples/vectors/source_matrix_temporary_row_negative.ult "array index out of bounds" ${level})
endforeach()

# Rejections are frontend behavior, so there is no need to repeat at O2.
ultima_math_native_case(reject reject_library_matrix_bad_column_migrated examples/vectors/source_matrix_bad_column.ult "array index out of bounds" O0)
ultima_math_native_case(reject reject_library_matrix_bad_row_migrated examples/vectors/source_matrix_bad_row.ult "array index out of bounds" O0)
ultima_math_native_case(reject reject_library_matrix_bad_index_type_migrated examples/vectors/source_matrix_bad_index_type.ult "array index must be an integer" O0)
ultima_math_native_case(reject reject_library_matrix_bad_column_type_migrated examples/vectors/source_matrix_bad_column_type.ult "cannot implicitly convert simd to simd" O0)
ultima_math_native_case(reject reject_library_matrix_bad_const_write_migrated examples/vectors/source_matrix_bad_const_write.ult "cannot modify constant" O0)
ultima_math_native_case(reject reject_library_matrix_bad_temporary_address_migrated examples/vectors/source_matrix_bad_temporary_address.ult "expected an array or pointer" O0)
ultima_math_native_case(reject reject_library_matrix_bad_product_migrated examples/vectors/source_matrix_bad_product.ult "no matching overload: Matrix3.$operator_mul" O0)
ultima_math_native_case(reject reject_library_matrix_bad_update_migrated examples/vectors/source_matrix_bad_update.ult "custom compound operator must return destination type" O0)
ultima_math_native_case(reject reject_library_matrix_bad_ct_index_migrated examples/vectors/source_matrix_bad_ct_index.ult "array index out of bounds in comptime expression" O0)
ultima_math_native_case(reject reject_library_matrix_bad_conversion_migrated examples/vectors/source_matrix_bad_conversion.ult "no matching overload: matrix3_from" O0)

# Mix optimization levels across object boundaries as well as matching levels.
foreach(caller IN ITEMS O0 O2)
  foreach(callee IN ITEMS O0 O2)
    set(name "math_native_abi_${caller}_${callee}")
    add_test(NAME ${name} COMMAND ${CMAKE_COMMAND}
      "-DULTIMA_COMPILER=$<TARGET_FILE:Ultima>"
      "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/examples/vectors"
      "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ultima-tests/${name}"
      "-DEXPECTED_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/expected/matrix_types.txt"
      "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
      "-DCALLER_OPT=-${caller}" "-DCALLEE_OPT=-${callee}"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_math_migration_abi.cmake")
    set_tests_properties(${name} PROPERTIES LABELS math_migration_native TIMEOUT 170)
  endforeach()
endforeach()

add_test(NAME math_native_abi_main_audit COMMAND $<TARGET_FILE:ultima_semantic_test>
  math_source_runtime_audit "${CMAKE_CURRENT_SOURCE_DIR}/examples/vectors/source_math_abi_main.ult")
add_test(NAME math_native_abi_other_audit COMMAND $<TARGET_FILE:ultima_semantic_test>
  math_source_object_audit "${CMAKE_CURRENT_SOURCE_DIR}/examples/vectors/source_math_abi_other.ult")
set_tests_properties(math_native_abi_main_audit math_native_abi_other_audit PROPERTIES LABELS math_migration_native)

# Include the existing source-origin checks in the same gate.
get_property(registered_tests DIRECTORY PROPERTY TESTS)
foreach(name IN LISTS registered_tests)
  if(name MATCHES "^library_.*_source_audit$" OR name MATCHES "^vector_source_.*_audit$" OR name STREQUAL "matrix_source_cutover_semantic" OR name STREQUAL "game_vector_aliases_semantic" OR name STREQUAL "geometry_source_cutover_semantic")
    set_property(TEST ${name} APPEND PROPERTY LABELS math_migration_native)
  endif()
endforeach()
# This target builds only the required executables, not the ordinary ALL test target.
set(math_ctest_args)
if(CMAKE_VERSION VERSION_GREATER_EQUAL "3.17")
  list(APPEND math_ctest_args --no-tests=error)
endif()
add_custom_target(ultima_math_migration_check
  COMMAND ${CMAKE_CTEST_COMMAND} -C $<CONFIG> -L "^math_migration_native$" --output-on-failure ${math_ctest_args}
  DEPENDS Ultima ultima_semantic_test
  WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
  USES_TERMINAL VERBATIM)
